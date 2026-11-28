/**
 * @file uart_v2_regs.h
 * @brief Register map of the UART/APB v2 link UART (docs/uart_v2_spec.md).
 *
 * The peripheral is APB3 (no PSTRB): every access must be a full 32-bit load/store.
 * Accessing it through `volatile uint32_t` members guarantees lw/sw, never lb/sb.
 */
#ifndef UART_V2_REGS_H
#define UART_V2_REGS_H

#include <stdint.h>

#define UART_V2_BASE (0xF0000000U)

typedef struct
{
    volatile uint32_t TXDATA;   /* 0x00 W : push [7:0]                                  */
    volatile uint32_t RXDATA;   /* 0x04 R : pop; [31] = EMPTY                           */
    volatile uint32_t STATUS;   /* 0x08 R/W1C                                           */
    volatile uint32_t BAUDDIV;  /* 0x0C RW: 16x oversampling divisor                    */
    volatile uint32_t CTRL;     /* 0x10 RW                                              */
    volatile uint32_t ID;       /* 0x14 R : 0x55410002                                  */
} uart_v2_regs_t;

#define UART_V2 ((uart_v2_regs_t *)UART_V2_BASE)

#define UART_V2_ID_VALUE         (0x55410002U)

/* STATUS */
#define UART_V2_ST_TX_BUSY       (1U << 0)
#define UART_V2_ST_RX_AVAIL      (1U << 1)
#define UART_V2_ST_TX_FULL       (1U << 2)
#define UART_V2_ST_TX_IDLE       (1U << 3)
#define UART_V2_ST_RX_OVERRUN    (1U << 4)
#define UART_V2_ST_TX_OVERFLOW   (1U << 5)
#define UART_V2_ST_FRAME_ERR     (1U << 6)
#define UART_V2_ST_ERRORS        (UART_V2_ST_RX_OVERRUN | UART_V2_ST_TX_OVERFLOW | UART_V2_ST_FRAME_ERR)
#define UART_V2_ST_RX_COUNT(s)   (((s) >> 8) & 0xFFU)
#define UART_V2_ST_TX_COUNT(s)   (((s) >> 16) & 0xFFU)

/* RXDATA */
#define UART_V2_RX_EMPTY         (1U << 31)

/* CTRL */
#define UART_V2_CTRL_RX_IE       (1U << 0)
#define UART_V2_CTRL_TX_IE       (1U << 1)
#define UART_V2_CTRL_ERR_IE      (1U << 2)
#define UART_V2_CTRL_LOOPBACK    (1U << 3)
#define UART_V2_CTRL_RX_THRESH(n) (((uint32_t)(n) & 0x1FU) << 8)

/** BAUDDIV for a given clock and baud: round(clk / (16 * baud)). */
#define UART_V2_DIV(clk_hz, baud) \
    ((uint32_t)(((clk_hz) + (8U * (baud))) / (16U * (baud))))

#endif /* UART_V2_REGS_H */
