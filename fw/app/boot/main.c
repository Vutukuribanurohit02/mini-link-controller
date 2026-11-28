/**
 * @file main.c
 * @brief Week 1 boot application: bring-up of NEORV32 + UART v2 under FreeRTOS.
 *
 * Boot sequence (console on NEORV32 UART0):
 *   1. probe UART v2 (ID register)          2. internal-loopback self-test
 *   3. start the interrupt-driven driver    4. start the scheduler
 * Tasks:
 *   link_echo : echoes every byte received on the link UART (external loopback / STM32 tests)
 *   stats     : prints driver counters periodically
 *   heartbeat : toggles LED0
 */
#include <neorv32.h>

#include "FreeRTOS.h"
#include "task.h"

#include "uart_v2.h"
#include "uart_v2_regs.h"

#ifdef MLC_SIM
#define CONSOLE_BAUD     (1000000U)
#define STATS_PERIOD_MS  (2U)
#define BEAT_PERIOD_MS   (1U)
#else
#define CONSOLE_BAUD     (19200U)    /* same as the bootloader: no terminal speed change */
#define STATS_PERIOD_MS  (1000U)
#define BEAT_PERIOD_MS   (500U)
#endif
#define LINK_BAUD        (625000U)
#define LINK_DIV         UART_V2_DIV(configCPU_CLOCK_HZ, LINK_BAUD)

#define ECHO_STACK  (512U)
#define STATS_STACK (512U)
#define BEAT_STACK  (256U)

static StackType_t  s_echo_stack[ECHO_STACK];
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

static void link_echo_task(void *arg)
{
    (void)arg;
    uint8_t buf[64];
    for (;;)
    {
        const size_t n = uart_v2_read(buf, sizeof buf, portMAX_DELAY);
        if (n > 0U)
        {
            (void)uart_v2_write(buf, n, portMAX_DELAY);
        }
    }
}

static void stats_task(void *arg)
{
    (void)arg;
    TickType_t last = xTaskGetTickCount();
    for (;;)
    {
        vTaskDelayUntil(&last, pdMS_TO_TICKS(STATS_PERIOD_MS));
        uart_v2_stats_t s;
        uart_v2_get_stats(&s);
        neorv32_uart0_printf("[stats] rx=%u tx=%u ovr=%u ferr=%u txovf=%u swdrop=%u irq=%u\n",
                             s.rx_bytes, s.tx_bytes, s.rx_overrun, s.frame_err,
                             s.tx_overflow, s.rx_sw_drop, s.irq_count);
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

    (void)xTaskCreateStatic(link_echo_task, "echo",  ECHO_STACK,  NULL, 3, s_echo_stack,  &s_echo_tcb);
    (void)xTaskCreateStatic(stats_task,     "stats", STATS_STACK, NULL, 2, s_stats_stack, &s_stats_tcb);
    (void)xTaskCreateStatic(heartbeat_task, "beat",  BEAT_STACK,  NULL, 1, s_beat_stack,  &s_beat_tcb);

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
        uart_v2_isr();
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
