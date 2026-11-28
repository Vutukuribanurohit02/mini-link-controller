/**
 * @file mlc_link.h
 * @brief Go-Back-N / Selective-Repeat data-link engine (RTOS- and hardware-independent).
 *
 * One mlc_link_t is one end of a full-duplex link. It is driven by three calls:
 *   mlc_link_send()     — application queues a payload (fails with MLC_E_NOSPACE if the window is full)
 *   mlc_link_rx_bytes() — feed raw bytes received from the UART
 *   mlc_link_poll()     — call periodically (e.g. every tick) to run the retransmit timer
 * Wire bytes leave through the tx callback; in-order payloads arrive through the deliver callback.
 * Time is a free-running millisecond counter supplied by the caller (wrap-safe).
 *
 * Protocol:
 *   - 8-bit sequence numbers, sender window 1..MLC_LINK_MAX_WINDOW.
 *   - Receiver accepts only the next expected DATA frame and answers every DATA frame with a
 *     cumulative ACK (ack = next expected). Every DATA frame also piggybacks the sender's own ACK.
 *   - Gap detected (out-of-order DATA or a frame that fails its CRC): one NACK(next expected)
 *     per gap; the peer goes back and resends everything from that point.
 *   - Retransmit timeout: resend everything outstanding, double the RTO (capped at 8x), reset it
 *     when an ACK makes progress. RTT samples only from frames sent once (Karn's rule).
 *
 * Selective repeat (cfg.arq = MLC_ARQ_SR):
 *   - The receiver keeps DATA that arrives ahead of the expected one (up to the window) and
 *     delivers it in order once the gap is filled. Every ACK carries a SACK bitmap
 *     (MLC_LINK_SACK_BYTES, little-endian bits): bit i = frame (ack + 1 + i) is held. A gap is
 *     NACKed once with the missing sequence number.
 *   - The sender resends only that frame on a NACK, and on a timeout only frames not SACKed.
 *   - The retransmit timeout adapts to the measured RTT (RFC 6298: SRTT + 4 RTTVAR, Karn's rule),
 *     between MLC_LINK_RTO_MIN_MS and cfg.rto_ms x MLC_LINK_RTO_MAX_MULT; cfg.rto_ms is the
 *     starting value. Go-Back-N keeps the fixed cfg.rto_ms.
 *   - Both ends must use the same mode: the side that starts a session puts its mode in the
 *     CTRL RESET (payload [RESET, arq]) and the peer adopts it.
 * Not thread-safe: call all functions for one link from one task (or protect externally).
 */
#ifndef MLC_LINK_H
#define MLC_LINK_H

#include <stddef.h>
#include <stdint.h>

#include "mlc/mlc_status.h"
#include "mlc_frame.h"
#include "mlc_stuff.h"

#define MLC_LINK_MAX_WINDOW   (16U)
#define MLC_LINK_SACK_BYTES   ((MLC_LINK_MAX_WINDOW + 6U) / 8U)   /**< bits for frames ack+1 .. ack+W-1 */
#define MLC_LINK_RTO_MIN_MS   (20U)     /**< adaptive RTO floor (SR mode) */

/* CTRL frame payload byte 0 (an empty CTRL frame is a keepalive) */
#define MLC_CTRL_RESET        (0x01U)   /**< peer restarted its session: restart ours, answer RESET_ACK */
#define MLC_CTRL_RESET_ACK    (0x02U)

#define MLC_ARQ_GBN           (0U)      /**< Go-Back-N: resend everything from the gap */
#define MLC_ARQ_SR            (1U)      /**< Selective repeat: resend only what was lost */
#define MLC_LINK_RTO_MAX_MULT (8U)

typedef void (*mlc_link_tx_fn)(void *ctx, const uint8_t *wire, size_t len);
typedef void (*mlc_link_deliver_fn)(void *ctx, const uint8_t *payload, size_t len);

typedef struct
{
    uint8_t   window;    /**< 1..MLC_LINK_MAX_WINDOW */
    mlc_fcs_t fcs;       /**< MLC_FCS_CRC16 or MLC_FCS_CRC32 */
    uint32_t  rto_ms;    /**< initial retransmit timeout, > 0 */
    uint8_t   arq;       /**< MLC_ARQ_GBN (0, default) or MLC_ARQ_SR */
} mlc_link_cfg_t;

typedef struct
{
    uint32_t tx_data;          /**< DATA frames sent for the first time */
    uint32_t tx_retx;          /**< DATA frames re-sent (timeout or NACK) */
    uint32_t tx_ack;
    uint32_t tx_nack;
    uint32_t rx_frames;        /**< frames that passed FCS and format checks */
    uint32_t rx_delivered;     /**< payloads handed to the application */
    uint32_t rx_dup;           /**< DATA already delivered (our ACK was lost) */
    uint32_t rx_out_of_order;  /**< DATA ahead of the expected sequence number */
    uint32_t rx_crc_err;
    uint32_t rx_bad_frame;     /**< wrong version/length/type, or oversized */
    uint32_t rx_abort;         /**< HDLC abort sequences */
    uint32_t rx_ack;
    uint32_t rx_nack;
    uint32_t timeouts;
    uint32_t rtt_min_ms;
    uint32_t rtt_max_ms;
    uint32_t rtt_sum_ms;
    uint32_t rtt_samples;
    uint32_t tx_ctrl;          /**< CTRL frames sent (keepalives) */
    uint32_t rx_ctrl;          /**< CTRL frames received */
    uint32_t rx_busy;          /**< in-order DATA refused (not ACKed) while the receiver was full */
} mlc_link_stats_t;

typedef struct
{
    uint32_t sent_at;
    uint8_t  len;
    uint8_t  retx;           /**< 1 once re-sent: excluded from RTT (Karn) */
    uint8_t  sacked;         /**< SR: the peer reported it holds this frame */
    uint8_t  data[MLC_FRAME_MAX_PAYLOAD];
} mlc_link_slot_t;

typedef struct
{
    mlc_link_cfg_t       cfg;
    mlc_link_tx_fn       tx;
    mlc_link_deliver_fn  deliver;
    void                *ctx;
    /* sender */
    mlc_link_slot_t      slots[MLC_LINK_MAX_WINDOW];
    uint8_t              base;        /**< oldest unacknowledged seq */
    uint8_t              next;        /**< next seq to assign */
    uint8_t              timer_on;
    uint32_t             timer_start;
    uint32_t             rto_cur;
    uint32_t             rto_base;    /**< RTO before backoff: cfg.rto_ms, or the adaptive estimate */
    uint32_t             srtt8;       /**< smoothed RTT x 8 (0 = no sample yet) */
    uint32_t             rttvar4;     /**< RTT variation x 4 */
    /* receiver */
    uint8_t              rx_expected;
    uint8_t              nack_sent;
    uint8_t              reset_acked;  /**< set when the peer answered our RESET */
    uint8_t              rx_paused;    /**< receiver full: in-order DATA is refused, not ACKed */
    mlc_deframer_t       deframer;
    uint8_t              rx_raw[MLC_FRAME_MAX_RAW];
    mlc_link_stats_t     stats;
    /* SR receiver: frames held ahead of rx_expected, indexed by seq % window */
    uint8_t              rx_held[MLC_LINK_MAX_WINDOW];
    uint8_t              rx_held_len[MLC_LINK_MAX_WINDOW];
    uint8_t              rx_held_data[MLC_LINK_MAX_WINDOW][MLC_FRAME_MAX_PAYLOAD];
} mlc_link_t;

mlc_status_t mlc_link_init(mlc_link_t *l, const mlc_link_cfg_t *cfg,
                           mlc_link_tx_fn tx, mlc_link_deliver_fn deliver, void *ctx);

/** Queue and transmit one payload (1..MLC_FRAME_MAX_PAYLOAD bytes). */
mlc_status_t mlc_link_send(mlc_link_t *l, const uint8_t *payload, size_t len, uint32_t now_ms);

/** Feed received wire bytes. */
void mlc_link_rx_bytes(mlc_link_t *l, const uint8_t *data, size_t len, uint32_t now_ms);

/** Run the retransmit timer. */
void mlc_link_poll(mlc_link_t *l, uint32_t now_ms);

/** Send a CTRL frame (no payload). It carries the cumulative ACK like every frame and tells the
 *  peer the link is alive; used for keepalives by the API layer. */
void mlc_link_send_ctrl(mlc_link_t *l);

/** Start a new session: drop unacknowledged frames, restart both sequence numbers at 0 and ask
 *  the peer to do the same (CTRL RESET). mlc_link_reset_acked() turns 1 when the peer has answered.
 *  Used when a host connects to a device whose session state it does not know. */
void mlc_link_send_reset(mlc_link_t *l);
int  mlc_link_reset_acked(const mlc_link_t *l);

/** Change the send window (1..MLC_LINK_MAX_WINDOW) at any time; frames already in flight beyond a
 *  smaller window simply drain. @return MLC_OK, MLC_E_NULL or MLC_E_ARG. */
mlc_status_t mlc_link_set_window(mlc_link_t *l, uint8_t window);

/** Receive flow control. While paused, in-order DATA is neither delivered nor ACKed, so the peer
 *  keeps it and retransmits later; nothing is lost when the application's buffer is full. */
void mlc_link_set_rx_paused(mlc_link_t *l, int paused);

/** Free slots in the send window. */
uint32_t mlc_link_window_free(const mlc_link_t *l);

/** 1 when every sent DATA frame has been acknowledged. */
int mlc_link_idle(const mlc_link_t *l);

#endif /* MLC_LINK_H */
