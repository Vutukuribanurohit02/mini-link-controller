/**
 * @file uart_v2.h
 * @brief Interrupt-driven FreeRTOS driver for the UART/APB v2 link UART.
 *
 * Data path:  RX FIFO --ISR--> rx stream buffer --> uart_v2_read()  (single reader task)
 *             uart_v2_write() --> tx stream buffer --ISR--> TX FIFO (single writer task)
 * The ISR runs from freertos_risc_v_application_interrupt_handler() on the machine
 * external interrupt (mcause 0x8000000B).
 */
#ifndef UART_V2_H
#define UART_V2_H

#include <stddef.h>
#include <stdint.h>

#include "FreeRTOS.h"
#include "mlc/mlc_status.h"

typedef struct
{
    uint32_t rx_bytes;      /**< Bytes moved from the RX FIFO into the stream buffer. */
    uint32_t tx_bytes;      /**< Bytes pushed into the TX FIFO. */
    uint32_t rx_overrun;    /**< RX_OVERRUN events (hardware FIFO overflowed). */
    uint32_t frame_err;     /**< FRAME_ERR events. */
    uint32_t tx_overflow;   /**< TX_OVERFLOW events (driver bug if non-zero). */
    uint32_t rx_sw_drop;    /**< Bytes dropped because the RX stream buffer was full. */
    uint32_t irq_count;     /**< ISR invocations. */
    uint32_t rx_drained;    /**< Bytes collected by the reader below the RX threshold (no irq). */
} uart_v2_stats_t;

/** Check the ID register. Safe before the scheduler starts. */
mlc_status_t uart_v2_probe(void);

/**
 * Internal-loopback self-test (polled, before the scheduler starts): sends a 32-byte
 * pattern through TX -> RX inside the peripheral and compares it.
 * @param cycles_per_byte_timeout  busy-wait budget per byte, in CPU cycles.
 */
mlc_status_t uart_v2_selftest(uint32_t bauddiv, uint32_t cycles_per_byte_timeout);

/** Create stream buffers, program the baud divisor, enable RX/error interrupts and MEI. */
mlc_status_t uart_v2_start(uint32_t bauddiv);

/**
 * Change the link baud divisor at runtime. Waits (up to @p timeout) until everything queued has
 * left the wire, then reprograms BAUDDIV. Returns MLC_E_TIMEOUT if TX did not drain.
 */
mlc_status_t uart_v2_set_baud(uint32_t bauddiv, TickType_t timeout);

/**
 * RX interrupt threshold: the RX interrupt fires once @p n bytes (1..16) wait in the hardware
 * FIFO. Bytes left below the threshold are collected by uart_v2_read() (at most one read timeout
 * later). Default 8; 1 restores one interrupt per byte.
 */
void     uart_v2_set_rx_thresh(uint32_t n);
uint32_t uart_v2_get_rx_thresh(void);

/** Queue up to @p len bytes for transmission; blocks up to @p timeout. Returns bytes queued. */
size_t uart_v2_write(const uint8_t *data, size_t len, TickType_t timeout);

/** Read up to @p len bytes; blocks up to @p timeout for the first byte. Returns bytes read. */
size_t uart_v2_read(uint8_t *data, size_t len, TickType_t timeout);

/** Snapshot of the driver counters. */
void uart_v2_get_stats(uart_v2_stats_t *out);

/** Interrupt service routine; call on TRAP_CODE_MEI. */
void uart_v2_isr(void);

#endif /* UART_V2_H */
