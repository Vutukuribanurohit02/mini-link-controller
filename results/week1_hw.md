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
- Link pins: JA1 (TX) jumpered to JA2 (RX) with a male-to-male wire

## External-wire test (console keys `w` / `W`, JA1 -> wire -> JA2, 625 kbaud)

    wire test: PASS - sent 256, received 256, byte errors 0, ferr 0, ovr 0, 4 ms
    wire test: PASS - sent 256000, received 256000, byte errors 0, ferr 0, ovr 0, 4268 ms
    [stats] rx=256256 tx=256256 ovr=0 ferr=0 txovf=0 swdrop=0 irq=208894

- 256,000 bytes (every byte value, 1000 rounds) with 0 byte errors, 0 framing errors, 0 overruns
- 4,268 ms vs 4,096 ms of pure line time (10 bits/byte at 625 kbaud): 96 % of line rate,
  the rest is the gap while each 256-byte round is checked before the next is sent
- Interrupts: 208,894 for 256,256 bytes each way, about 0.8 per byte, because the RX FIFO
  threshold is 1 — the baseline for the interrupt-batching optimisation in a later milestone

![Soak test result on the console](../docs/media/week1_wire_test.png)

## Both link speeds, longer soak (console keys `b`, `W`, `M`)

The link baud can be switched at runtime (`b`): the driver waits for TX to drain, then rewrites
BAUDDIV. 115200 baud uses div 54 = 115,740 baud (+0.47 %).

    wire test: PASS - sent 256000, received 256000, byte errors 0, ferr 0, ovr 0, 22289 ms @ 115200 baud
    link baud: ok (div 10 = 625000 baud)
    wire test: PASS - sent 1048576, received 1048576, byte errors 0, ferr 0, ovr 0, 17476 ms @ 625000 baud

| Test | Bytes | Errors (byte / framing / overrun) | Time | Line time | Efficiency |
|---|---|---|---|---|---|
| 625 kbaud, 256 KB | 256,000 | 0 / 0 / 0 | 4,268 ms | 4,096 ms | 96.0 % |
| 115.2 kbaud, 256 KB | 256,000 | 0 / 0 / 0 | 22,289 ms | 22,119 ms | 99.2 % |
| 625 kbaud, 1 MiB | 1,048,576 | 0 / 0 / 0 | 17,476 ms | 16,777 ms | 96.0 % |

Repeat runs after that (same boot): 256 KB at 625 kbaud in 4,266 ms and a second 1 MiB in 17,476 ms,
both PASS. The driver's counters for the whole session:

    [stats] rx=2609408 tx=2609408 ovr=0 ferr=0 txovf=0 swdrop=0 irq=2152881

Total on the board over the JA1→JA2 wire: **2,609,408 bytes with zero errors** (every round
compared byte for byte; 0 framing errors, 0 overruns, 0 software drops). The 1 MiB run took
17,476 ms both times.

![Repeat runs: 256 KB and 1 MiB at 625 kbaud, session total 2,609,408 bytes, 0 errors](../docs/media/week1_soak_repeat.png) Line time = bytes × 10 bits / baud. The gap to 100 % is the pause after each
256-byte round while it is checked; it is a larger share at 625 kbaud because each round is shorter.

Interrupts: 844,717 for the 1 MiB run at 625 kbaud (0.81 per byte) and 257,000 for 256 KB at
115200 (1.00 per byte) — RX threshold 1, the baseline for interrupt batching later.

![Wire tests at 115200 and 625000 baud](../docs/media/week1_baud_soak.png)

![Test setup: male-to-male wire looped from JA1 (TX) to JA2 (RX); LED1 boot-ok, LED0 heartbeat](../docs/media/week1_wire_loop.jpg)
- LEDs: LED1 on (boot ok), LED0 blinking (FreeRTOS heartbeat task, toggles every 500 ms)

![Hardware boot console](../docs/media/week1_hw_console.png)

![Nexys A7 running the SoC: DONE, LED1 boot-ok, LED0 heartbeat](../docs/media/week1_board.jpg)
