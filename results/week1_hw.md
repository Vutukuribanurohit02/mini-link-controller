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
- Firmware image: 11,732 bytes
- Loopback self-test: 51,266 cycles on hardware vs 51,254 in full-system simulation (12 cycles, 0.02%)
- Link pins idle (nothing on JA yet): all error counters 0
