/**
 * @file mlc_stuff.h
 * @brief HDLC-style byte stuffing (RFC 1662 asynchronous framing).
 *
 * On the wire a frame is:  FLAG  stuffed(payload)  FLAG
 * Inside the frame, FLAG (0x7E) and ESC (0x7D) are sent as ESC, (byte ^ 0x20).
 *
 * The encoder works on whole buffers. The decoder is a byte-at-a-time state machine so it can be
 * fed straight from a UART RX ISR or queue; it never allocates and never writes past its buffer.
 */
#ifndef MLC_STUFF_H
#define MLC_STUFF_H

#include <stddef.h>
#include <stdint.h>

#include "mlc/mlc_status.h"

#define MLC_STUFF_FLAG (0x7EU)
#define MLC_STUFF_ESC  (0x7DU)
#define MLC_STUFF_XOR  (0x20U)

/** Worst-case encoded size: every byte escaped, plus opening and closing flags. */
#define MLC_STUFF_MAX_ENCODED(n) ((2U * (n)) + 2U)

/**
 * Encode @p src into a complete flagged frame in @p dst.
 * @return MLC_OK, MLC_E_NULL, or MLC_E_NOSPACE (dst too small; *out_len is set to 0).
 */
mlc_status_t mlc_stuff_encode(const uint8_t *src, size_t src_len,
                              uint8_t *dst, size_t dst_cap, size_t *out_len);

typedef enum
{
    MLC_DEFRAME_HUNT = 0,   /**< Discarding bytes until a FLAG is seen. */
    MLC_DEFRAME_DATA,       /**< Inside a frame. */
    MLC_DEFRAME_ESCAPED     /**< Previous byte was ESC. */
} mlc_deframe_state_t;

typedef struct
{
    uint8_t            *buf;    /**< Caller-owned receive buffer. */
    size_t              cap;    /**< Capacity of buf in bytes. */
    size_t              len;    /**< Bytes of the current frame received so far. */
    mlc_deframe_state_t state;
    uint8_t             frame_ready; /**< 1 after a FRAME event; next push starts a new frame. */
} mlc_deframer_t;

/** Result of pushing one byte into the deframer. */
typedef enum
{
    MLC_DEFRAME_NONE = 0,   /**< Byte consumed, no frame boundary yet. */
    MLC_DEFRAME_FRAME,      /**< A non-empty frame is complete in buf[0..len). */
    MLC_DEFRAME_ERROR       /**< Frame dropped; see the status out-parameter. */
} mlc_deframe_event_t;

/** Bind a deframer to a caller buffer. @return MLC_OK, MLC_E_NULL or MLC_E_ARG (cap == 0). */
mlc_status_t mlc_deframer_init(mlc_deframer_t *d, uint8_t *buf, size_t cap);

/**
 * Push one received byte.
 * On MLC_DEFRAME_FRAME the frame is in d->buf[0..d->len) and stays valid until the next push.
 * On MLC_DEFRAME_ERROR, *err (if non-NULL) is MLC_E_FRAME_ABORT or MLC_E_FRAME_TOOLONG.
 * Empty frames (back-to-back flags) are ignored, so FLAG can be used as inter-frame fill.
 */
mlc_deframe_event_t mlc_deframer_push(mlc_deframer_t *d, uint8_t byte, mlc_status_t *err);

#endif /* MLC_STUFF_H */
