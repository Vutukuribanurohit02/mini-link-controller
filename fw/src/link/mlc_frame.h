/**
 * @file mlc_frame.h
 * @brief Link frame format (v1).
 *
 * Unstuffed frame ("raw"):
 *   byte 0   : version[7:4] | type[3:0]
 *   byte 1   : seq   — sequence number of this DATA frame (0 for ACK/NACK)
 *   byte 2   : ack   — next sequence number the sender of this frame expects (cumulative ACK)
 *   byte 3   : len   — payload length, 0..MLC_FRAME_MAX_PAYLOAD
 *   4..4+len : payload
 *   then FCS : CRC-16 (2 bytes) or CRC-32 (4 bytes), little-endian, over bytes 0..3+len
 * On the wire the raw frame is HDLC byte-stuffed between 0x7E flags (mlc_stuff.h).
 */
#ifndef MLC_FRAME_H
#define MLC_FRAME_H

#include <stddef.h>
#include <stdint.h>

#include "mlc/mlc_status.h"
#include "mlc_stuff.h"

#define MLC_FRAME_VERSION      (1U)
#define MLC_FRAME_HDR_LEN      (4U)
#define MLC_FRAME_MAX_PAYLOAD  (64U)
#define MLC_FRAME_MAX_FCS      (4U)
#define MLC_FRAME_MAX_RAW      (MLC_FRAME_HDR_LEN + MLC_FRAME_MAX_PAYLOAD + MLC_FRAME_MAX_FCS)
#define MLC_FRAME_MAX_WIRE     MLC_STUFF_MAX_ENCODED(MLC_FRAME_MAX_RAW)

typedef enum
{
    MLC_FT_DATA = 1,
    MLC_FT_ACK  = 2,
    MLC_FT_NACK = 3,
    MLC_FT_CTRL = 4      /**< reserved for the configure/manage API (Week 4) */
} mlc_frame_type_t;

typedef enum
{
    MLC_FCS_CRC16 = 0,
    MLC_FCS_CRC32 = 1
} mlc_fcs_t;

typedef struct
{
    uint8_t        type;     /**< mlc_frame_type_t */
    uint8_t        seq;
    uint8_t        ack;
    uint8_t        len;
    const uint8_t *payload;  /**< len bytes; may be NULL when len == 0 */
} mlc_frame_t;

/** FCS length in bytes for a given mode (2 or 4). */
size_t mlc_frame_fcs_len(mlc_fcs_t fcs);

/**
 * Build a complete, stuffed, flag-delimited frame.
 * @return MLC_OK, MLC_E_NULL, MLC_E_ARG (bad type/len/fcs) or MLC_E_NOSPACE.
 */
mlc_status_t mlc_frame_encode(const mlc_frame_t *f, mlc_fcs_t fcs,
                              uint8_t *wire, size_t cap, size_t *wire_len);

/**
 * Parse an unstuffed frame as produced by the deframer.
 * On success @p out->payload points into @p raw.
 * @return MLC_OK, MLC_E_NULL, MLC_E_CRC (FCS mismatch), MLC_E_VERSION, or MLC_E_ARG
 *         (too short, length field inconsistent, unknown type).
 */
mlc_status_t mlc_frame_decode(const uint8_t *raw, size_t raw_len, mlc_fcs_t fcs, mlc_frame_t *out);

#endif /* MLC_FRAME_H */
