/**
 * @file mlc_status.h
 * @brief Status codes shared by every Mini Link Controller module and the public API.
 *
 * Rules: 0 is success, every error is negative, values are never reused or renumbered
 * once released (append only). The Python host tool mirrors this table.
 */
#ifndef MLC_STATUS_H
#define MLC_STATUS_H

typedef enum
{
    MLC_OK              =  0,  /**< Success. */
    MLC_E_NULL          = -1,  /**< A required pointer argument was NULL. */
    MLC_E_ARG           = -2,  /**< An argument was out of range. */
    MLC_E_NOSPACE       = -3,  /**< Output buffer too small; nothing useful was written. */
    MLC_E_FRAME_ABORT   = -4,  /**< Frame aborted (escape followed by flag, or bad escape). */
    MLC_E_FRAME_TOOLONG = -5,  /**< Received frame exceeded the receive buffer. */
    MLC_E_CRC           = -6,  /**< Frame check sequence mismatch. */
    MLC_E_TIMEOUT       = -7,  /**< Operation did not complete in time. */
    MLC_E_STATE         = -8,  /**< Call not valid in the current state. */
    MLC_E_VERSION       = -9   /**< Header/library version mismatch. */
} mlc_status_t;

#endif /* MLC_STATUS_H */
