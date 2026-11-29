/**
 * @file main.c
 * @brief Boot application: bring-up of NEORV32 + UART v2 under FreeRTOS.
 *
 * Boot sequence (console on NEORV32 UART0):
 *   1. probe UART v2 (ID register)          2. internal-loopback self-test
 *   3. start the interrupt-driven driver    4. start the scheduler
 * Tasks:
 *   link_echo : raw mode  - echoes every byte received on the link UART (wire tests)
 *               link mode - opens the link through the public API (mlc_api.h) and runs the
 *                           device app (mlc_mgmt.h): channel 0 echoed, channel 1 = management
 *                           requests from `mlc status / health / config` (key 'l' on the console)
 *   stats     : prints driver counters periodically
 *   heartbeat : toggles LED0
 */
#include <neorv32.h>

#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"

#include "uart_v2.h"
#include "uart_v2_regs.h"
#include "mlc/mlc_api.h"
#include "mlc/mlc_mgmt.h"
#include "dsp_bench.h"
#include "mlc_loader.h"

#ifndef MLC_FW_ID
#define MLC_FW_ID (0U)          /* build id reported by VERSION; the Makefile passes the git hash */
#endif

#ifdef MLC_SIM
#define CONSOLE_BAUD     (1000000U)
#define STATS_PERIOD_MS  (2U)
#define BEAT_PERIOD_MS   (1U)
#define POLL_MS          (1U)       /* console / command poll: short to keep the simulation fast */
#else
#define CONSOLE_BAUD     (19200U)    /* same as the bootloader: no terminal speed change */
#define STATS_PERIOD_MS  (1000U)
#define BEAT_PERIOD_MS   (500U)
#define POLL_MS          (20U)
#endif
#define LINK_BAUD        (625000U)
#define LINK_DIV         UART_V2_DIV(configCPU_CLOCK_HZ, LINK_BAUD)

#define ECHO_STACK  (1024U)
#define CON_STACK   (1024U)     /* DSP bench runs here: doubles, log10, printf */
#define WIRE_LEN    (256U)      /* bytes per wire-test round */
#define STATS_STACK (512U)
#define BEAT_STACK  (256U)

static StackType_t  s_echo_stack[ECHO_STACK];
static StackType_t  s_con_stack[CON_STACK];
static StaticTask_t s_con_tcb;

/* Console -> link task: number of wire-test rounds requested (0 = none) */
static volatile uint32_t s_wire_rounds = 0U;
static volatile uint32_t s_stats_on    = 1U;
static volatile uint32_t s_baud_req    = 0U;   /* console -> link task: new link baud (0 = none) */
static uint32_t          s_link_baud   = LINK_BAUD;
/* ---- link mode: one API handle + the device app; the mutex lets the stats task read it ---- */
static mlc_handle_t      s_mlc;
static mlc_dev_t         s_dev;
static StaticSemaphore_t s_mlc_mutex_buf;
static SemaphoreHandle_t s_mlc_mutex;
static volatile uint32_t s_link_req  = 0U;      /* console -> link task: 1 start/restart, 2 stop */
static volatile uint32_t s_link_mode = 0U;

/* ---- CPU-load profiling (mcycle) ----
 * idle : cycles the idle task ran back to back (idle hook called again within 2000 cycles)
 * isr  : cycles inside uart_v2_isr() (excludes the FreeRTOS trap entry/exit around it)
 * link : cycles in link processing (deframe/CRC/ACK/send/poll), excluding the blocking read */
static volatile uint32_t s_idle_cyc, s_isr_cyc, s_link_cyc;

static inline uint32_t cyc(void) { return neorv32_cpu_csr_read(CSR_MCYCLE); }

void vApplicationIdleHook(void)
{
    static uint32_t last;
    const uint32_t t = cyc();
    const uint32_t d = t - last;
    last = t;
    if (d < 2000U) { s_idle_cyc += d; }
}

static StackType_t  s_stats_stack[STATS_STACK];
static StackType_t  s_beat_stack[BEAT_STACK];
static StaticTask_t s_echo_tcb, s_stats_tcb, s_beat_tcb;

extern void freertos_risc_v_trap_handler(void);

static const char *status_str(mlc_status_t st)
{
    const char *s;
    switch (st)
    {
        case MLC_OK:        s = "ok";        break;
        case MLC_E_TIMEOUT: s = "timeout";   break;
        case MLC_E_CRC:     s = "mismatch";  break;
        case MLC_E_STATE:   s = "bad state"; break;
        default:            s = "error";     break;
    }
    return s;
}

/*
 * External-wire test: sends WIRE_LEN bytes per round out of the link TX pin and expects the same
 * bytes back on the link RX pin (JA1 jumpered to JA2). Runs inside the link task, so it owns the
 * link RX stream while it runs.
 */
static void wire_test(uint32_t rounds)
{
    uint8_t tx[WIRE_LEN];
    uint8_t rx[WIRE_LEN];
    uint32_t sent = 0U, got = 0U, bad = 0U;
    uart_v2_stats_t s0, s1;

    while (uart_v2_read(rx, sizeof rx, 0U) > 0U) { }          /* drop stale bytes */
    uart_v2_get_stats(&s0);
    const TickType_t t0 = xTaskGetTickCount();          /* ms ticks: mcycle wraps after 43 s */

    for (uint32_t r = 0U; r < rounds; r++)
    {
        for (uint32_t i = 0U; i < WIRE_LEN; i++)
        {
            tx[i] = (uint8_t)(i ^ (r * 37U));                 /* every byte value, shifted per round */
        }
        sent += (uint32_t)uart_v2_write(tx, WIRE_LEN, pdMS_TO_TICKS(100));

        size_t n = 0U;
        while (n < WIRE_LEN)
        {
            const size_t k = uart_v2_read(&rx[n], WIRE_LEN - n, pdMS_TO_TICKS(50));
            if (k == 0U) { break; }                          /* line went quiet */
            n += k;
        }
        got += (uint32_t)n;
        for (size_t i = 0U; i < n; i++)
        {
            if (rx[i] != tx[i]) { bad++; }
        }
        if (n == 0U) { break; }                              /* nothing came back: stop early */
    }

    const uint32_t ms = (uint32_t)((xTaskGetTickCount() - t0) * portTICK_PERIOD_MS);
    uart_v2_get_stats(&s1);

    if (got == 0U)
    {
        neorv32_uart0_printf("wire test: FAIL - nothing came back. Check the wire between JA1 and JA2.\n");
    }
    else
    {
        neorv32_uart0_printf("wire test: %s - sent %u, received %u, byte errors %u, ferr %u, ovr %u, %u ms @ %u baud\n",
                             ((got == sent) && (bad == 0U)) ? "PASS" : "FAIL",
                             sent, got, bad,
                             s1.frame_err - s0.frame_err, s1.rx_overrun - s0.rx_overrun, ms, s_link_baud);
    }
}

/* platform port for mlc_api */
static void port_tx(void *ctx, const uint8_t *wire, size_t len)
{
    (void)ctx;
    (void)uart_v2_write(wire, len, portMAX_DELAY);
}
static uint32_t port_now(void *ctx)
{
    (void)ctx;
    return (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
}
static void port_lock(void *ctx)   { (void)ctx; (void)xSemaphoreTake(s_mlc_mutex, portMAX_DELAY); }
static void port_unlock(void *ctx) { (void)ctx; (void)xSemaphoreGive(s_mlc_mutex); }

static void link_start(void)
{
    static const mlc_port_t port = { port_tx, port_now, port_lock, port_unlock, NULL };
    mlc_config_t cfg;
    uint8_t      junk[64];
    while (uart_v2_read(junk, sizeof junk, 0U) > 0U) { }      /* drop stale raw bytes */
    (void)mlc_close(&s_mlc);                                   /* restart: 'l' again */
    (void)mlc_config_default(&cfg);
    mlc_status_t st = mlc_open(&s_mlc, &cfg, &port);
    if (st == MLC_OK) { st = mlc_dev_init(&s_dev, &s_mlc); }
    s_dev.fw_id      = (uint32_t)MLC_FW_ID;
    s_dev.update_max = MLC_LOADER_IMEM_SIZE;               /* firmware update over the link */
    s_link_mode = (st == MLC_OK) ? 1U : 0U;
    neorv32_uart0_printf("link mode: %s (API %u.%u.%u, window %u, crc16, rto %u ms, keepalive %u ms, echo + mgmt app)\n",
                         status_str(st), mlc_version() >> 16, (mlc_version() >> 8) & 0xFFU, mlc_version() & 0xFFU,
                         cfg.window, cfg.rto_ms, cfg.keepalive_ms);
}

static void link_step(void)
{
    uint8_t buf[64];
    const size_t n = uart_v2_read(buf, sizeof buf, 1U);       /* at most one tick */
    const uint32_t t0  = cyc();
    if (n > 0U)
    {
        mlc_rx_bytes(&s_mlc, buf, n);
    }
    mlc_dev_service(&s_dev);                                   /* echo / answer, as window allows */
    mlc_poll(&s_mlc);                                          /* retransmit, keepalive, health */
    s_link_cyc += cyc() - t0;
    if ((s_dev.update_pending != 0U) && (mlc_link_idle(&s_mlc.link) != 0))   /* reply was ACKed */
    {
        neorv32_uart0_printf("update: %u bytes, crc32 0x%x - handing over to the loader\n",
                             s_dev.update_size, s_dev.update_crc);
        mlc_loader_enter();                                    /* never returns */
    }
}

static void link_echo_task(void *arg)
{
    (void)arg;
    uint8_t buf[64];
    for (;;)
    {
        if (s_link_req == 1U)      { s_link_req = 0U; link_start(); }
        else if (s_link_req == 2U) { s_link_req = 0U; s_link_mode = 0U; neorv32_uart0_printf("link mode: off (raw echo)\n"); }
        else { /* no request */ }

        if (s_link_mode != 0U)
        {
            link_step();
            continue;
        }
        if (s_wire_rounds != 0U)
        {
            const uint32_t saved = s_stats_on;
            s_stats_on = 0U;
            wire_test(s_wire_rounds);
            s_wire_rounds = 0U;
            s_stats_on = saved;
        }
        if (s_baud_req != 0U)
        {
            const uint32_t baud = s_baud_req;
            const uint32_t div  = UART_V2_DIV(configCPU_CLOCK_HZ, baud);
            const mlc_status_t st = uart_v2_set_baud(div, pdMS_TO_TICKS(500));
            if (st == MLC_OK) { s_link_baud = baud; }
            neorv32_uart0_printf("link baud: %s (div %u = %u baud)\n", status_str(st), div,
                                 (uint32_t)(configCPU_CLOCK_HZ / (16U * div)));
            s_baud_req = 0U;
        }
        const size_t n = uart_v2_read(buf, sizeof buf, pdMS_TO_TICKS(POLL_MS));
        if (n > 0U)
        {
            (void)uart_v2_write(buf, n, portMAX_DELAY);
        }
    }
}

/* Console commands (single key, no Enter): w = wire test, W = 256 KB soak, M = 1 MiB soak,
 * b = toggle link baud 625000 / 115200, l = start/restart link mode, x = leave link mode,
 * s = stats on/off */
static void console_task(void *arg)
{
    (void)arg;
    for (;;)
    {
        vTaskDelay(pdMS_TO_TICKS(POLL_MS));
        /* Read the RX-empty flag directly: neorv32_uart_rx_avail() in the pinned NEORV32 version
         * returns ~bit instead of !bit, so it is non-zero even when the FIFO is empty. */
        if ((NEORV32_UART0->CTRL & (1U << UART_CTRL_RX_EMPTY)) == 0U)
        {
            const char c = (char)(NEORV32_UART0->DATA & 0xFFU);
            if ((c == 'l') || (c == 'L')) { s_link_req = 1U; }
            else if (c == 'x') { s_link_req = 2U; }
            else if ((s_link_mode != 0U) && (c != 'r') && (c != 's')) { neorv32_uart0_printf("link mode: keys l = restart, x = exit, r = rx thresh, s = stats on/off\n"); }
            else if (c == 'w') { neorv32_uart0_printf("wire test: 1 x %u bytes...\n", WIRE_LEN);    s_wire_rounds = 1U; }
            else if (c == 'W') { neorv32_uart0_printf("wire test: 1000 x %u bytes...\n", WIRE_LEN); s_wire_rounds = 1000U; }
            else if (c == 'M') { neorv32_uart0_printf("wire test: 4096 x %u bytes (1 MiB)...\n", WIRE_LEN); s_wire_rounds = 4096U; }
            else if (c == 'r')
            {
                const uint32_t t = uart_v2_get_rx_thresh();
                const uint32_t n = (t == 1U) ? 4U : ((t == 4U) ? 8U : ((t == 8U) ? 12U : 1U));
                uart_v2_set_rx_thresh(n);
                neorv32_uart0_printf("rx thresh: %u\n", n);
            }
            else if (c == 'b') { s_baud_req = (s_link_baud == LINK_BAUD) ? 115200U : LINK_BAUD; }
            else if (c == 's') { s_stats_on ^= 1U; }
            else if (c == 'd')
            {
                const uint32_t saved = s_stats_on;
                s_stats_on = 0U;
                dsp_bench_run();
                s_stats_on = saved;
            }
            else               { neorv32_uart0_printf("key 0x%x not used. keys: w = wire test, W = 256 KB soak, M = 1 MiB soak, b = link baud 625000/115200, l = link mode, d = DSP bench, r = rx thresh 1/4/8/12, s = stats on/off\n", (uint32_t)(uint8_t)c); }
        }
    }
}

static void stats_task(void *arg)
{
    (void)arg;
    TickType_t last = xTaskGetTickCount();
    uint32_t   i0 = s_idle_cyc, r0 = s_isr_cyc, k0 = s_link_cyc, c0 = cyc();
    for (;;)
    {
        vTaskDelayUntil(&last, pdMS_TO_TICKS(STATS_PERIOD_MS));
        const uint32_t c1 = cyc(), i1 = s_idle_cyc, r1 = s_isr_cyc, k1 = s_link_cyc;
        const uint32_t per = (c1 - c0) / 100U;                    /* cycles per percent */
        const uint32_t idle_pct = (per != 0U) ? ((i1 - i0) / per) : 0U;
        const uint32_t cpu_pct  = (idle_pct < 100U) ? (100U - idle_pct) : 0U;
        const uint32_t isr_pct  = (per != 0U) ? ((r1 - r0) / per) : 0U;
        const uint32_t link_pct = (per != 0U) ? ((k1 - k0) / per) : 0U;
        i0 = i1; r0 = r1; k0 = k1; c0 = c1;
        uart_v2_stats_t s;
        if (s_stats_on == 0U) { continue; }
        uart_v2_get_stats(&s);
        if (s_link_mode != 0U)
        {
            mlc_stats_t  m = { 0 };
            mlc_health_t h = { 0 };
            (void)mlc_get_stats(&s_mlc, &m);
            (void)mlc_get_health(&s_mlc, &h);
            const mlc_link_stats_t *k = &m.link;
            neorv32_uart0_printf("[link] %s deliv=%u echoed=%u mgmt=%u retx=%u crc=%u ooo=%u dup=%u nack=%u/%u to=%u drop=%u ka=%u/%u | ferr=%u ovr=%u irq=%u thr=%u | cpu=%u%% isr=%u%% link=%u%%\n",
                                 mlc_health_str(h.state), k->rx_delivered, s_dev.data_echoed, s_dev.mgmt_requests,
                                 k->tx_retx, k->rx_crc_err, k->rx_out_of_order,
                                 k->rx_dup, k->tx_nack, k->rx_nack, k->timeouts, m.msg_dropped, k->tx_ctrl, k->rx_ctrl,
                                 s.frame_err, s.rx_overrun, s.irq_count, uart_v2_get_rx_thresh(), cpu_pct, isr_pct, link_pct);
            continue;
        }
        neorv32_uart0_printf("[stats] rx=%u tx=%u ovr=%u ferr=%u txovf=%u swdrop=%u irq=%u | cpu=%u%% isr=%u%%\n",
                             s.rx_bytes, s.tx_bytes, s.rx_overrun, s.frame_err,
                             s.tx_overflow, s.rx_sw_drop, s.irq_count, cpu_pct, isr_pct);
    }
}

static void heartbeat_task(void *arg)
{
    (void)arg;
    for (;;)
    {
        neorv32_gpio_pin_toggle(0);
        vTaskDelay(pdMS_TO_TICKS(BEAT_PERIOD_MS));
    }
}

int main(void)
{
    neorv32_cpu_csr_write(CSR_MTVEC, (uint32_t)&freertos_risc_v_trap_handler);
    neorv32_gpio_port_set(0U);
    neorv32_uart0_setup(CONSOLE_BAUD, 0, 0);

    neorv32_uart0_printf("\n<< Mini Link Controller >> FreeRTOS %s, clk %u Hz\n",
                         tskKERNEL_VERSION_NUMBER, (uint32_t)NEORV32_SYSINFO->CLK);

    mlc_status_t st = uart_v2_probe();
    neorv32_uart0_printf("uart_v2 probe     : %s (ID 0x%x)\n", status_str(st), UART_V2->ID);

    if (st == MLC_OK)
    {
        const uint32_t t0 = neorv32_cpu_csr_read(CSR_MCYCLE);
        st = uart_v2_selftest(LINK_DIV, 20000U);
        const uint32_t dt = neorv32_cpu_csr_read(CSR_MCYCLE) - t0;
        neorv32_uart0_printf("uart_v2 loopback  : %s (32 bytes, %u cycles)\n", status_str(st), dt);
    }
    if (st == MLC_OK)
    {
        st = uart_v2_start(LINK_DIV);
        neorv32_uart0_printf("uart_v2 start     : %s (div %u = %u baud)\n", status_str(st),
                             (uint32_t)LINK_DIV, (uint32_t)(configCPU_CLOCK_HZ / (16U * LINK_DIV)));
    }
    neorv32_gpio_pin_set(1, (st == MLC_OK) ? 1 : 0);    /* LED1 = boot ok */
    neorv32_uart0_printf("firmware id       : 0x%x\n", (uint32_t)MLC_FW_ID);
    if (neorv32_cpu_csr_read(CSR_MSCRATCH) == MLC_LOADER_BOOT_MAGIC)
    {
        neorv32_cpu_csr_write(CSR_MSCRATCH, 0U);
        neorv32_uart0_printf("boot              : started by the update loader - link mode on\n");
        s_link_req = 1U;                                   /* the host expects the link back */
    }

    s_mlc_mutex = xSemaphoreCreateMutexStatic(&s_mlc_mutex_buf);
    (void)xTaskCreateStatic(link_echo_task, "echo",  ECHO_STACK,  NULL, 3, s_echo_stack,  &s_echo_tcb);
    (void)xTaskCreateStatic(stats_task,     "stats", STATS_STACK, NULL, 2, s_stats_stack, &s_stats_tcb);
    (void)xTaskCreateStatic(heartbeat_task, "beat",  BEAT_STACK,  NULL, 1, s_beat_stack,  &s_beat_tcb);
    (void)xTaskCreateStatic(console_task,   "con",   CON_STACK,   NULL, 1, s_con_stack,   &s_con_tcb);

    neorv32_uart0_printf("scheduler start\n");
    vTaskStartScheduler();
    neorv32_uart0_printf("ERROR: scheduler returned\n");
    return -1;
}

/* ---------------- FreeRTOS / trap hooks ---------------- */
void freertos_risc_v_application_interrupt_handler(void)
{
    const uint32_t mcause = neorv32_cpu_csr_read(CSR_MCAUSE);
    if (mcause == TRAP_CODE_MEI)
    {
        const uint32_t t0 = cyc();
        uart_v2_isr();
        s_isr_cyc += cyc() - t0;
    }
    else
    {
        neorv32_uart0_printf("\n[irq] unexpected mcause=0x%x\n", mcause);
    }
}

void freertos_risc_v_application_exception_handler(void)
{
    neorv32_uart0_printf("\n[exc] mcause=0x%x mepc=0x%x mtval=0x%x\n",
                         neorv32_cpu_csr_read(CSR_MCAUSE), neorv32_cpu_csr_read(CSR_MEPC),
                         neorv32_cpu_csr_read(CSR_MTVAL));
    for (;;) { }
}

void vApplicationStackOverflowHook(TaskHandle_t task, char *name)
{
    (void)task;
    neorv32_uart0_printf("\n[rtos] stack overflow in %s\n", name);
    for (;;) { }
}

void vAssertCalled(const char *file, int line)
{
    taskDISABLE_INTERRUPTS();
    neorv32_uart0_printf("\n[rtos] assert %s:%d\n", file, line);
    for (;;) { }
}
