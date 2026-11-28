# Week 1 — hardware bring-up results (Nexys A7-100T, xc7a100tcsg324-1)

Measured 2026-11-27, Vivado 2025.2 ML Standard, non-project flow (`hw/vivado/build.tcl`).

## Implementation (100 MHz)
| Resource   | Used  | Available | %     |
|------------|-------|-----------|-------|
| Slice LUTs | 2,402 | 63,400    | 3.79  |
| Flip-flops | 1,805 | 126,800   | 1.42  |
| BRAM tiles | 34    | 135       | 25.19 |
| DSP48      | 4     | 240       | 1.67  |

Timing: WNS +0.835 ns, WHS +0.035 ns, 0 failing endpoints of 5,384. DRC: 0 errors.

## Boot (FreeRTOS app via NEORV32 UART bootloader, console 19200 8N1)

    << Mini Link Controller >> FreeRTOS V11.3.3, clk 100000000 Hz
    uart_v2 probe     : ok (ID 0x55410002)
    uart_v2 loopback  : ok (32 bytes, 51266 cycles)
    uart_v2 start     : ok (div 10 = 625000 baud)
    scheduler start
    [stats] rx=0 tx=0 ovr=0 ferr=0 txovf=0 swdrop=0 irq=0

- Firmware image: 11,732 bytes
- Loopback self-test: 51,266 cycles on hardware vs 51,254 in full-system simulation (12 cycles, 0.02%)
- Link pins: JA1 (TX) jumpered to JA2 (RX), line idle, error counters stay at 0 (no traffic sent yet; Week 2 drives this loop)
- LEDs: LED1 on (boot ok), LED0 blinking (FreeRTOS heartbeat task, toggles every 500 ms)

![Hardware boot console](../docs/media/week1_hw_console.png)

![Nexys A7 running the SoC: DONE, LED1 boot-ok, LED0 heartbeat](../docs/media/week1_board.jpg)
