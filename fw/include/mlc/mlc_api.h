/**
 * @file mlc_api.h
 * @brief Mini Link Controller - public C API (configure, manage, monitor).
 *
 * One mlc_handle_t is one link endpoint: Go-Back-N data link (framing, CRC, ACK/NACK,
 * retransmission), a receive queue for delivered messages, keepalives and link-health monitoring.
 * The library allocates nothing: the caller owns the handle (static storage is fine) and supplies a
 * platform port (transmit function, millisecond clock, optional lock).
 *
 * Typical use (see fw/app/boot/main.c for the FreeRTOS integration):
 * @code
 *   static mlc_handle_t link;
 *   mlc_config_t cfg;
 *   mlc_config_default(&cfg);
 *   cfg.window = 8;
 *   const mlc_port_t port = { uart_tx, ms_clock, mutex_lock, mutex_unlock, NULL };
 *   if (mlc_open(&link, &cfg, &port) != MLC_OK) { ... }
 *   for (;;) {                                    // platform task
 *       n = uart_read(buf, sizeof buf, 1 ms);
 *       mlc_rx_bytes(&link, buf, n);
 *       mlc_poll(&link);                           // timers, keepalive, health
 *       while (mlc_recv(&link, msg, sizeof msg, &len) == MLC_OK) { ... }
 *   }
 *   mlc_send(&link, data, len);                    // any task
 *
 * Flow control: when the receive queue is full, new in-order frames are not acknowledged, so the
 * peer keeps them and retransmits. A slow reader slows the peer down; no message is lost.
 *   mlc_get_health(&link, &health);                // any task
 * @endcode
 *
 * Thread safety: every function that takes a handle runs under port.lock/port.unlock, so the
 * platform task and application tasks may call the API concurrently. port.tx is called with the
 * lock held and must not call back into the API.
 *
 * Versioning: MLC_API_VERSION is (major << 16) | (minor << 8) | patch. Pass it to mlc_open() via
 * mlc_config_t.api_version (set by mlc_config_default); a library with a different major version
 * refuses with MLC_E_VERSION. Minor versions only add fields at the end of structs and new calls.
 */
#ifndef MLC_API_H
#define MLC_API_H

#include <stddef.h>
#include <stdint.h>

#include "mlc/mlc_status.h"
#include "mlc_link.h"

#define MLC_API_VERSION_MAJOR  (1U)
#define MLC_API_VERSION_MINOR  (1U)   /* 1.1: arq field (selective repeat) */
#define MLC_API_VERSION_PATCH  (0U)
#define MLC_API_VERSION        (((uint32_t)MLC_API_VERSION_MAJOR << 16) | ((uint32_t)MLC_API_VERSION_MINOR << 8) | (uint32_t)MLC_API_VERSION_PATCH)

#define MLC_MAX_MESSAGE        (MLC_FRAME_MAX_PAYLOAD)  /**< largest message, bytes */
#define MLC_RXQ_DEPTH          (32U)                    /**< delivered messages buffered in the handle */

/** Link health, evaluated every config.health_period_ms (DOWN also on every poll). */
typedef enum
{
    MLC_HEALTH_DOWN     = 0,   /**< nothing valid received for config.down_after_ms */
    MLC_HEALTH_DEGRADED = 1,   /**< receiving, but error / retransmit / drop rate above threshold */
    MLC_HEALTH_UP       = 2
} mlc_health_state_t;

typedef struct
{
    uint32_t  api_version;          /**< MLC_API_VERSION of the caller's header */
    uint8_t   window;               /**< send window, 1..8 (changeable at run time) */
    mlc_fcs_t fcs;                  /**< MLC_FCS_CRC16 or MLC_FCS_CRC32; both ends must match */
    uint32_t  rto_ms;               /**< initial retransmit timeout, 10..10000 */
    uint32_t  keepalive_ms;         /**< send a keepalive after this long without sending; 0 = off */
    uint32_t  down_after_ms;        /**< DOWN after this long without receiving a valid frame */
    uint32_t  health_period_ms;     /**< evaluation period for the DEGRADED thresholds */
    uint32_t  degraded_frame_err_ppm;  /**< bad frames / all frames received in a period */
    uint32_t  degraded_retx_ppm;       /**< retransmitted / new DATA frames in a period */
    uint8_t   arq;                  /**< MLC_ARQ_GBN or MLC_ARQ_SR (since 1.1). A peer that starts a
                                         session (CTRL RESET) sets it for both ends; mlc_get_config
                                         reports the mode in force */
} mlc_config_t;

/** Platform hooks. tx and now_ms are required; lock/unlock may be NULL (single-threaded use). */
typedef struct
{
    void     (*tx)(void *ctx, const uint8_t *wire, size_t len);
    uint32_t (*now_ms)(void *ctx);
    void     (*lock)(void *ctx);
    void     (*unlock)(void *ctx);
    void      *ctx;
} mlc_port_t;

/** Cumulative counters since mlc_open() / mlc_reset_stats(). */
typedef struct
{
    mlc_link_stats_t link;          /**< data-link counters (frames, CRC errors, retransmits, RTT) */
    uint32_t msg_sent;              /**< messages accepted by mlc_send() */
    uint32_t msg_received;          /**< messages delivered into the receive queue */
    uint32_t msg_dropped;           /**< lost because the receive queue was full; stays 0 because a
                                         full queue pauses the link (link.rx_busy counts refusals) */
    uint32_t health_changes;        /**< health state transitions */
} mlc_stats_t;

/** Health snapshot. Rates are over the last completed evaluation period. */
typedef struct
{
    mlc_health_state_t state;
    uint32_t period_ms;             /**< length of the period the rates cover */
    uint32_t frames_ok;             /**< valid frames received in the period */
    uint32_t frames_bad;            /**< CRC / format / abort errors in the period */
    uint32_t frame_err_ppm;
    uint32_t retx_ppm;
    uint32_t rtt_avg_ms;            /**< over RTT samples in the period (0 = none) */
    uint32_t ms_since_rx;           /**< time since the last valid frame */
    uint32_t drops;                 /**< receive-queue drops in the period */
} mlc_health_t;

/** Opaque in use, visible for static allocation. Do not access the fields directly. */
typedef struct
{
    mlc_link_t       link;
    mlc_config_t     cfg;
    mlc_port_t       port;
    uint32_t         magic;
    uint8_t          q[MLC_RXQ_DEPTH][MLC_MAX_MESSAGE];
    uint8_t          qlen[MLC_RXQ_DEPTH];
    uint32_t         qhead;
    uint32_t         qtail;
    mlc_stats_t      stats;
    mlc_health_t     health;
    mlc_link_stats_t period_base;   /**< link counters at the start of the current period */
    uint32_t         period_drops;
    uint32_t         period_start;
    uint32_t         last_rx_ms;
    uint32_t         last_tx_ms;
    uint32_t         rx_frames_seen;
} mlc_handle_t;

/** Library version (MLC_API_VERSION of the compiled library). */
uint32_t mlc_version(void);

/** Short name of a status code ("OK", "E_ARG", ...), never NULL. */
const char *mlc_status_str(mlc_status_t st);

/** Name of a health state ("DOWN", "DEGRADED", "UP"). */
const char *mlc_health_str(mlc_health_state_t s);

/** Fill @p cfg with defaults: window 8, CRC-16, RTO 100 ms, keepalive 500 ms, down after 2000 ms,
 *  health period 1000 ms, DEGRADED above 1 % bad frames or 5 % retransmissions. */
mlc_status_t mlc_config_default(mlc_config_t *cfg);

/** Check a configuration without opening anything. @return MLC_OK, MLC_E_NULL, MLC_E_ARG or MLC_E_VERSION. */
mlc_status_t mlc_config_check(const mlc_config_t *cfg);

/** Open a link endpoint. @return MLC_OK, MLC_E_NULL, MLC_E_ARG, MLC_E_VERSION or MLC_E_STATE (already open). */
mlc_status_t mlc_open(mlc_handle_t *h, const mlc_config_t *cfg, const mlc_port_t *port);

/** Close the endpoint; the handle may be opened again. Queued messages are discarded. */
mlc_status_t mlc_close(mlc_handle_t *h);

/**
 * Apply a new configuration to an open link. window, rto_ms, keepalive_ms, down_after_ms,
 * health_period_ms and the thresholds change at once; changing fcs or arq would break the link
 * with a peer that still uses the old one and is refused with MLC_E_STATE (arq changes with a new
 * session started by the peer).
 */
mlc_status_t mlc_set_config(mlc_handle_t *h, const mlc_config_t *cfg);
mlc_status_t mlc_get_config(const mlc_handle_t *h, mlc_config_t *cfg);

/** Queue one message (1..MLC_MAX_MESSAGE bytes). @return MLC_OK, MLC_E_NOSPACE (window full, retry),
 *  MLC_E_ARG, MLC_E_NULL or MLC_E_STATE (not open). Delivery is reliable and in order. */
mlc_status_t mlc_send(mlc_handle_t *h, const uint8_t *data, size_t len);

/** Free send-window slots right now (0 = mlc_send would return MLC_E_NOSPACE). */
uint32_t mlc_send_space(mlc_handle_t *h);

/** Take the oldest received message. @return MLC_OK, MLC_E_TIMEOUT (queue empty), MLC_E_NOSPACE
 *  (@p cap too small; the message stays queued and *len holds its size), MLC_E_NULL, MLC_E_STATE. */
mlc_status_t mlc_recv(mlc_handle_t *h, uint8_t *buf, size_t cap, size_t *len);

/** Feed bytes received from the wire (platform task). */
void mlc_rx_bytes(mlc_handle_t *h, const uint8_t *data, size_t len);

/** Run timers: retransmission, keepalive, health evaluation. Call at least every few ms. */
void mlc_poll(mlc_handle_t *h);

mlc_status_t mlc_get_stats(const mlc_handle_t *h, mlc_stats_t *out);
mlc_status_t mlc_reset_stats(mlc_handle_t *h);
mlc_status_t mlc_get_health(const mlc_handle_t *h, mlc_health_t *out);

#endif /* MLC_API_H */
