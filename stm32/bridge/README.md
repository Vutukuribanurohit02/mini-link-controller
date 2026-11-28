# STM32 link bridge and fault injector (B-L4S5I-IOT01A)

Sits between the laptop and the FPGA link:

```
laptop ── ST-LINK USB (virtual COM, 921600) ── USART1 PB6/PB7 ┐
                                                              STM32L4S5 @ 80 MHz
FPGA JA ── 625000 baud ── UART4 PA0 (D1, TX) / PA1 (D0, RX) ──┘
```

Bytes are forwarded both ways through 4 KiB interrupt-filled rings. Each direction has a
seeded fault injector (bit flips and byte drops, in parts per million), so every fault run can be
reproduced from its seed. Register-level CMSIS (vendored under `stm32/cmsis`), no HAL, C11.

## Wiring (3 male-to-male wires)

| Nexys A7 JA | | B-L4S5I Arduino header |
|---|---|---|
| pin 1 (JA1, FPGA TX) | → | **D0** (PA1, UART4 RX) |
| pin 2 (JA2, FPGA RX) | ← | **D1** (PA0, UART4 TX) |
| pin 5 (GND) | — | **GND** |

Both boards are 3.3 V. Remove the JA1↔JA2 loop wire first. The two boards are powered from their
own USB cables; the GND wire gives them a common reference.

![Wired setup](../../docs/media/week2_bridge_setup.jpg)

## Build and flash

```bash
sudo apt install gcc-arm-none-eabi libnewlib-arm-none-eabi
make -C stm32/bridge                       # -> stm32/bridge/build/bridge.bin (~2.5 KB)
make -C stm32/bridge flash DRIVE=/mnt/d    # copies it onto the DIS_L4S5VI drive (WSL)
```
Copying the `.bin` onto the `DIS_L4S5VI` USB drive is all the ST-LINK needs; it flashes and
resets the board. Green LED1 blinks on laptop→FPGA traffic, LED2 on FPGA→laptop.

## Control channel

Commands are sent in-band on the virtual COM port as `7D 7D <cmd> <len> <payload>` (little
endian). In HDLC-stuffed link traffic `7D` is only ever followed by `5E` or `5D`, so the pair
`7D 7D` cannot occur in data. Replies return as `7D 7D 'R' <len> <payload>`.

| cmd | payload | reply |
|---|---|---|
| `P` ping | – | version u32 |
| `F` faults | dir u8 (1 to FPGA, 2 to laptop, 3 both), flip_ppm u32, drop_ppm u32, seed u32 | `F` |
| `S` stats | – | 12 × u32: per direction bytes, flips, drops, rx overrun, rx framing, ring full |
| `Z` zero stats | – | `Z` |
| `B` link baud | baud u32 | `B` |

The Python side is `host/mlc_host/bridge.py`; the CLI wraps it:

```bash
mlc bridge ping  --port COM4
mlc bridge echo  --port COM4 --bytes 1048576     # FPGA echo firmware on the far side
mlc bridge stats --port COM4
```

## Measured

1 MiB through laptop → bridge → FPGA echo → bridge → laptop at 625 kbaud: 0 byte errors,
0 overruns / framing errors / ring overflows on both boards. Details: [results/week2_bridge.md](../../results/week2_bridge.md).
