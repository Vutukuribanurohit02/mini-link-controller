/**
 * @file uart_v2.c
 * @brief Interrupt-driven FreeRTOS driver for the UART/APB v2 link UART.
 */
#include "uart_v2.h"

#include <neorv32.h>

#include "stream_buffer.h"
#include "task.h"
#include "uart_v2_regs.h"

#define RX_SB_BYTES   (1024U)
#define TX_SB_BYTES   (1024U)
#define ISR_BATCH     (16U)
#define RX_SLICE_TICKS ((TickType_t)1)   /* uart_v2_read: drain at least this often while waiting */
#define RX_THRESH_DEF (8U)        /* RX interrupt once 8 bytes wait; the task drains the rest */
#define HW_FIFO_DEPTH (16U)

static uint8_t              s_rx_storage[RX_SB_BYTES + 1U];
static uint8_t              s_tx_storage[TX_SB_BYTES + 1U];
static StaticStreamBuffer_t s_rx_sb_obj;
static StaticStreamBuffer_t s_tx_sb_obj;
static StreamBufferHandle_t s_rx_sb = NULL;
static StreamBufferHandle_t s_tx_sb = NULL;
static uint32_t             s_ctrl  = 0U;       /* shadow of CTRL; written by task (critical) and ISR */
static uart_v2_stats_t      s_stats;

static uint32_t cycles_now(void)
{
    return neorv32_cpu_csr_read(CSR_MCYCLE);
}

mlc_status_t uart_v2_probe(void)
{
    return (UART_V2->ID == UART_V2_ID_VALUE) ? MLC_OK : MLC_E_STATE;
}

mlc_status_t uart_v2_selftest(uint32_t bauddiv, uint32_t cycles_per_byte_timeout)
{
    mlc_status_t st = MLC_OK;

    UART_V2->CTRL    = UART_V2_CTRL_LOOPBACK;
    UART_V2->BAUDDIV = bauddiv;
    UART_V2->STATUS  = UART_V2_ST_ERRORS;                     /* clear stale flags */
    while ((UART_V2->RXDATA & UART_V2_RX_EMPTY) == 0U)
    {
        /* flush */
    }

    for (uint32_t i = 0U; (i < 32U) && (st == MLC_OK); i++)
    {
        const uint8_t tx = (uint8_t)((i * 37U) ^ 0xA5U);       /* covers 0x00..0xFF spread */
        UART_V2->TXDATA = tx;

        const uint32_t t0 = cycles_now();
        uint32_t rx = UART_V2_RX_EMPTY;
        while (((rx & UART_V2_RX_EMPTY) != 0U) && ((cycles_now() - t0) < cycles_per_byte_timeout))
        {
            rx = UART_V2->RXDATA;
        }
        if ((rx & UART_V2_RX_EMPTY) != 0U)
        {
            st = MLC_E_TIMEOUT;
        }
        else if ((uint8_t)(rx & 0xFFU) != tx)
        {
            st = MLC_E_CRC;      /* data mismatch */
        }
        else
        {
            /* byte ok */
        }
    }

    if ((st == MLC_OK) && ((UART_V2->STATUS & UART_V2_ST_ERRORS) != 0U))
    {
        st = MLC_E_STATE;
    }
    UART_V2->CTRL = 0U;
    return st;
}

mlc_status_t uart_v2_start(uint32_t bauddiv)
{
    mlc_status_t st = MLC_OK;

    s_rx_sb = xStreamBufferCreateStatic(RX_SB_BYTES, 1U, s_rx_storage, &s_rx_sb_obj);
    s_tx_sb = xStreamBufferCreateStatic(TX_SB_BYTES, 1U, s_tx_storage, &s_tx_sb_obj);
    if ((s_rx_sb == NULL) || (s_tx_sb == NULL))
    {
        st = MLC_E_STATE;
    }
    else
    {
        UART_V2->CTRL    = 0U;
        UART_V2->BAUDDIV = bauddiv;
        UART_V2->STATUS  = UART_V2_ST_ERRORS;
        while ((UART_V2->RXDATA & UART_V2_RX_EMPTY) == 0U)
        {
            /* drop anything received before start */
        }
        s_ctrl = UART_V2_CTRL_RX_IE | UART_V2_CTRL_ERR_IE | UART_V2_CTRL_RX_THRESH(RX_THRESH_DEF);
        UART_V2->CTRL = s_ctrl;
        neorv32_cpu_csr_set(CSR_MIE, 1U << CSR_MIE_MEIE);
    }
    return st;
}

mlc_status_t uart_v2_set_baud(uint32_t bauddiv, TickType_t timeout)
{
    mlc_status_t st = MLC_E_TIMEOUT;
    const TickType_t t0 = xTaskGetTickCount();

    do
    {
        if ((xStreamBufferIsEmpty(s_tx_sb) != pdFALSE) &&
            ((UART_V2->STATUS & UART_V2_ST_TX_IDLE) != 0U))
        {
            UART_V2->BAUDDIV = bauddiv;      /* baud_gen compares with >=, safe mid-count */
            st = MLC_OK;
            break;
        }
        vTaskDelay(1U);
    } while ((xTaskGetTickCount() - t0) < timeout);

    return st;
}

size_t uart_v2_write(const uint8_t *data, size_t len, TickType_t timeout)
{
    size_t n = 0U;

    if ((data != NULL) && (s_tx_sb != NULL))
    {
        n = xStreamBufferSend(s_tx_sb, data, len, timeout);
        if (n > 0U)
        {
            taskENTER_CRITICAL();
            s_ctrl |= UART_V2_CTRL_TX_IE;                     /* ISR refills the FIFO */
            UART_V2->CTRL = s_ctrl;
            taskEXIT_CRITICAL();
        }
    }
    return n;
}

/* Move whatever sits in the hardware RX FIFO into the stream buffer (task context). With an RX
 * threshold > 1 the last bytes of a burst stay below the threshold and raise no interrupt; the
 * reader collects them here. Runs with interrupts off, so it cannot interleave with the ISR. */
static void rx_drain(void)
{
    uint8_t batch[HW_FIFO_DEPTH];
    size_t  nb = 0U;

    taskENTER_CRITICAL();
    while (nb < HW_FIFO_DEPTH)
    {
        const uint32_t rx = UART_V2->RXDATA;
        if ((rx & UART_V2_RX_EMPTY) != 0U)
        {
            break;
        }
        batch[nb] = (uint8_t)(rx & 0xFFU);
        nb++;
    }
    if (nb > 0U)
    {
        const size_t put = xStreamBufferSend(s_rx_sb, batch, nb, 0U);
        s_stats.rx_bytes   += (uint32_t)put;
        s_stats.rx_sw_drop += (uint32_t)(nb - put);
        s_stats.rx_drained += (uint32_t)nb;
    }
    taskEXIT_CRITICAL();
}

size_t uart_v2_read(uint8_t *data, size_t len, TickType_t timeout)
{
    size_t n = 0U;

    if ((data != NULL) && (s_rx_sb != NULL))
    {
        /* The RX interrupt fires only at the FIFO threshold and the UART has no RX timeout, so the
         * last few bytes of a burst may sit in the FIFO without an interrupt. Wait in one-tick
         * slices and drain the FIFO after each, so such a tail is picked up within 1 ms instead of
         * at the end of the caller's whole timeout. */
        TimeOut_t  to;
        TickType_t left = timeout;
        vTaskSetTimeOutState(&to);
        rx_drain();
        n = xStreamBufferReceive(s_rx_sb, data, len, 0U);
        while ((n == 0U) && (xTaskCheckForTimeOut(&to, &left) == pdFALSE))
        {
            n = xStreamBufferReceive(s_rx_sb, data, len, (left < RX_SLICE_TICKS) ? left : RX_SLICE_TICKS);
            if (n == 0U)
            {
                rx_drain();                                   /* bytes below the threshold */
                n = xStreamBufferReceive(s_rx_sb, data, len, 0U);
            }
        }
    }
    return n;
}

void uart_v2_set_rx_thresh(uint32_t n)
{
    const uint32_t t = ((n == 0U) || (n > HW_FIFO_DEPTH)) ? 1U : n;

    taskENTER_CRITICAL();
    s_ctrl = (s_ctrl & ~UART_V2_CTRL_RX_THRESH(0x1FU)) | UART_V2_CTRL_RX_THRESH(t);
    UART_V2->CTRL = s_ctrl;
    taskEXIT_CRITICAL();
}

uint32_t uart_v2_get_rx_thresh(void)
{
    return (s_ctrl >> 8) & 0x1FU;
}

void uart_v2_get_stats(uart_v2_stats_t *out)
{
    if (out != NULL)
    {
        taskENTER_CRITICAL();
        *out = s_stats;
        taskEXIT_CRITICAL();
    }
}

void uart_v2_isr(void)
{
    BaseType_t woken = pdFALSE;
    uint8_t    batch[ISR_BATCH];
    size_t     nb = 0U;

    s_stats.irq_count++;

    /* ---- errors: count, then clear with W1C ---- */
    const uint32_t status = UART_V2->STATUS;
    const uint32_t errs   = status & UART_V2_ST_ERRORS;
    if (errs != 0U)
    {
        if ((errs & UART_V2_ST_RX_OVERRUN) != 0U)  { s_stats.rx_overrun++; }
        if ((errs & UART_V2_ST_FRAME_ERR) != 0U)   { s_stats.frame_err++; }
        if ((errs & UART_V2_ST_TX_OVERFLOW) != 0U) { s_stats.tx_overflow++; }
        UART_V2->STATUS = errs;
    }

    /* ---- RX: drain the hardware FIFO in batches ---- */
    for (;;)
    {
        const uint32_t rx = UART_V2->RXDATA;
        if ((rx & UART_V2_RX_EMPTY) != 0U)
        {
            break;
        }
        batch[nb] = (uint8_t)(rx & 0xFFU);
        nb++;
        if (nb == ISR_BATCH)
        {
            const size_t put = xStreamBufferSendFromISR(s_rx_sb, batch, nb, &woken);
            s_stats.rx_bytes   += (uint32_t)put;
            s_stats.rx_sw_drop += (uint32_t)(nb - put);
            nb = 0U;
        }
    }
    if (nb > 0U)
    {
        const size_t put = xStreamBufferSendFromISR(s_rx_sb, batch, nb, &woken);
        s_stats.rx_bytes   += (uint32_t)put;
        s_stats.rx_sw_drop += (uint32_t)(nb - put);
    }

    /* ---- TX: refill the FIFO when the TX-idle interrupt is enabled ---- */
    if ((s_ctrl & UART_V2_CTRL_TX_IE) != 0U)
    {
        /* one stream-buffer call for all free FIFO slots instead of one call per byte */
        const uint32_t used = UART_V2_ST_TX_COUNT(UART_V2->STATUS);
        const size_t   room = (used < HW_FIFO_DEPTH) ? (size_t)(HW_FIFO_DEPTH - used) : 0U;
        uint8_t        tx[HW_FIFO_DEPTH];
        const size_t   got = (room > 0U) ? xStreamBufferReceiveFromISR(s_tx_sb, tx, room, &woken) : 0U;
        for (size_t i = 0U; i < got; i++)
        {
            UART_V2->TXDATA = tx[i];
        }
        s_stats.tx_bytes += (uint32_t)got;
        if (xStreamBufferIsEmpty(s_tx_sb) != pdFALSE)
        {
            s_ctrl &= ~UART_V2_CTRL_TX_IE;                    /* nothing left: stop TX irq */
            UART_V2->CTRL = s_ctrl;
        }
    }

    portYIELD_FROM_ISR(woken);
}
