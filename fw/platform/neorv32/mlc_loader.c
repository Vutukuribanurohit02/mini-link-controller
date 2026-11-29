/**
 * @file mlc_loader.c
 * @brief RAM-resident update loader for NEORV32 + UART v2 (see mlc_ldr_core.h for the protocol).
 *
 * Every function here is placed in ".data.mlc_ldr": crt0 copies it to data RAM at boot, and it
 * runs from there while it rewrites instruction memory. fw/tools/check_loader.py checks the
 * object file: only that section, no relocations to anything outside it.
 */
#include <stdint.h>

#include "mlc_loader.h"
#include "uart_v2_regs.h"

#define LDR_FN __attribute__((section(".data.mlc_ldr"), noinline, used, optimize("no-tree-loop-distribute-patterns")))

#define LDR_TX(b)                                                                     \
    do                                                                                \
    {                                                                                 \
        while ((UART_V2->STATUS & UART_V2_ST_TX_FULL) != 0U) { }                     \
        UART_V2->TXDATA = (uint32_t)(b);                                              \
    } while (0)
#define LDR_MEM_WR32(o, w)  (*(volatile uint32_t *)(uintptr_t)(o) = (w))   /* IMEM at 0x0 */
#define LDR_MEM_RD8(o)      (*(volatile const uint8_t *)(uintptr_t)(o))
#define LDR_MEM_SIZE        (MLC_LOADER_IMEM_SIZE)

#include "mlc_ldr_core.h"

LDR_FN void mlc_loader_enter(void)
{
    ldr_t    l;
    uint32_t idle = 0U;

    __asm__ volatile ("csrci mstatus, 8");                 /* global interrupts off */
    UART_V2->CTRL = UART_V2->CTRL & ~(UART_V2_CTRL_RX_IE | UART_V2_CTRL_TX_IE | UART_V2_CTRL_ERR_IE);
    UART_V2->STATUS = UART_V2_ST_ERRORS;                   /* W1C */
    ldr_init(&l);

    for (;;)
    {
        const uint32_t d = UART_V2->RXDATA;
        if ((d & UART_V2_RX_EMPTY) == 0U)
        {
            idle = 0U;
            if (ldr_feed(&l, (uint8_t)(d & 0xFFU)) != 0)
            {
                while ((UART_V2->STATUS & UART_V2_ST_TX_IDLE) == 0U) { }   /* 'K' is out */
                __asm__ volatile ("csrw mscratch, %0" : : "r"(MLC_LOADER_BOOT_MAGIC));
                __asm__ volatile ("fence.i");
                __asm__ volatile ("jr zero" : : : "memory");             /* start the new image */
            }
        }
        else if ((l.heard == 0U) && (++idle >= 2000000U))   /* ~0.1-0.2 s: announce ourselves */
        {
            idle = 0U;
            ldr_reply((uint8_t)'R', 0U, 0U, 0U, 0U);
        }
        else
        {
            /* poll again */
        }
    }
}
