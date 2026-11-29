/**
 * @file mlc_mgmt.h
 * @brief Management protocol carried over the link, and the device-side service that answers it.
 *
 * Every link message starts with a channel byte:
 *   MLC_CHAN_DATA (0) : application data. The reference device app echoes it back unchanged.
 *   MLC_CHAN_MGMT (1) : management request / response.
 *
 * Request : [1][op][tag][args...]
 * Response: [1][op | 0x80][tag][status (int8, mlc_status_t)][payload...]
 * The tag is chosen by the host and echoed, so a response can be matched to its request.
 * All multi-byte values are little-endian.
 *
 *   op                  args                     response payload
 *   MLC_OP_VERSION      -                        u32 api version, u32 max message, u32 firmware id
 *   MLC_OP_GET_STATS    u8 page                  u8 page, u8 pages, u8 count, count x u32
 *                                                (pages of MLC_MGMT_STATS_PER_PAGE values from
 *                                                the MLC_STAT_* order below)
 *   MLC_OP_GET_HEALTH   -                        u8 state, 8 x u32 (mlc_health_t order)
 *   MLC_OP_GET_CONFIG   -                        config block (see below)
 *   MLC_OP_SET_CONFIG   config block             config block now in force
 *   MLC_OP_RESET_STATS  -                        -
 *   MLC_OP_UPDATE       u32 size, u32 crc32      -  (then the device hands over to its update
 *                                                    loader once this reply is acknowledged)
 *
 * Config block: u8 window, u8 fcs, then u32 rto_ms, keepalive_ms, down_after_ms,
 * health_period_ms, degraded_frame_err_ppm, degraded_retx_ppm, then u8 arq (27 bytes, API 1.1).
 */
#ifndef MLC_MGMT_H
#define MLC_MGMT_H

#include <stddef.h>
#include <stdint.h>

#include "mlc/mlc_api.h"

#define MLC_CHAN_DATA        (0U)
#define MLC_CHAN_MGMT        (1U)

#define MLC_OP_VERSION       (0x01U)
#define MLC_OP_GET_STATS     (0x02U)
#define MLC_OP_GET_HEALTH    (0x03U)
#define MLC_OP_GET_CONFIG    (0x04U)
#define MLC_OP_SET_CONFIG    (0x05U)
#define MLC_OP_RESET_STATS   (0x06U)
#define MLC_OP_UPDATE        (0x07U)
#define MLC_OP_RESPONSE      (0x80U)

#define MLC_MGMT_STATS_COUNT     (25U)  /**< 21 link counters + 4 API counters */
#define MLC_MGMT_STATS_PER_PAGE  (14U)
#define MLC_MGMT_CONFIG_LEN      (27U)

/** Device-side service: the reference application run by the firmware (and by the host tests). */
typedef struct
{
    mlc_handle_t *h;
    uint8_t       pend[MLC_MAX_MESSAGE];   /**< reply waiting for a free send slot */
    size_t        pend_len;
    uint32_t      data_echoed;
    uint32_t      mgmt_requests;
    uint32_t      fw_id;            /**< reported by VERSION (e.g. build id); set by the platform */
    uint32_t      update_max;       /**< largest image accepted by UPDATE; 0 = not supported */
    uint8_t       update_pending;   /**< UPDATE accepted: the platform hands over when the link is idle */
    uint32_t      update_size;
    uint32_t      update_crc;
} mlc_dev_t;

mlc_status_t mlc_dev_init(mlc_dev_t *d, mlc_handle_t *h);

/**
 * Drain received messages: echo channel 0, answer channel 1, drop anything else.
 * Replies that do not fit the send window wait and go out on a later call (no message is lost).
 * Call after mlc_rx_bytes / mlc_poll.
 */
void mlc_dev_service(mlc_dev_t *d);

/** Build the response to one request (exposed for unit tests). @return response length. */
size_t mlc_mgmt_handle(mlc_handle_t *h, const uint8_t *req, size_t len, uint8_t *resp, size_t cap);

#endif /* MLC_MGMT_H */
