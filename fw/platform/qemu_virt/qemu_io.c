/**
 * @file qemu_io.c
 * @brief Console output and exit codes for QEMU 'virt'.
 *
 * UART: NS16550A at 0x10000000 (QEMU forwards it to -serial / stdio).
 * Exit: SiFive test finisher at 0x00100000. 0x5555 = pass, (code << 16) | 0x3333 = fail,
 *       which makes qemu-system-riscv32 exit with 'code', so CTest sees pass/fail directly.
 */
#include <stdint.h>

#include "qemu_io.h"

#define UART0_THR   ((volatile uint8_t *)0x10000000UL)
#define UART0_LSR   ((volatile uint8_t *)0x10000005UL)
#define LSR_THRE    (0x20U)
#define TEST_FINISH ((volatile uint32_t *)0x00100000UL)

void qemu_putc(char c)
{
    while ((*UART0_LSR & LSR_THRE) == 0U)
    {
        /* wait for transmit holding register empty */
    }
    *UART0_THR = (uint8_t)c;
}

void qemu_exit(int code)
{
    if (code == 0)
    {
        *TEST_FINISH = 0x5555UL;
    }
    else
    {
        *TEST_FINISH = (((uint32_t)code & 0xFFFFUL) << 16U) | 0x3333UL;
    }
    for (;;)
    {
        /* unreachable */
    }
}
