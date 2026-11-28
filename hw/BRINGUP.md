# Week 1 board bring-up (Nexys A7-100T)

Do these in order; each step has a pass condition. Record numbers in `results/week1.md`.

## 0. Prerequisite: UART v2 passes its testbench

```bash
make -C hw sim-uart                # must print TB PASS
hw/sim/run_soc_sim.sh              # full system with your v2 (~3 min): must print SOC PASS
```
The SoC sim runs the real boot firmware on NEORV32 with your UART, so a pass here means the
board should behave the same way.

## 1. Bitstream

```bash
cd hw/vivado
vivado -mode batch -source build.tcl     # ~10-20 min; fails if timing is not met
```
Pass: `out/mlc_top.bit` exists, "worst negative slack" ≥ 0 in the log.
Keep: `out/utilization.rpt` (LUT/FF/BRAM/DSP), `out/timing_summary.rpt` (WNS at 100 MHz).

## 2. Program and open the console

```bash
vivado -mode batch -source program.tcl
```
Open a terminal on the Nexys USB-UART (Windows: the COM port from Device Manager; Linux:
`/dev/ttyUSB1`) at **19200 8N1** — the NEORV32 bootloader's default rate. Press the CPU_RESET
button: the bootloader banner appears. Pass: banner visible, LED activity.

## 3. Build and upload the firmware

```bash
make -C fw/app/boot exe                  # -> fw/app/boot/neorv32_exe.bin
```
Upload, either:
- **Linux/WSL** (serial port visible in WSL, e.g. with usbipd-win):
  `make -C fw/app/boot UART_TTY=/dev/ttyUSB1 upload`
- **Windows terminal (Tera Term)**: reset, press any key to stop auto-boot, type `u`, then
  *File → Send file…* with **Binary** ticked → `neorv32_exe.bin`; then type `e` to execute.

The app keeps the console at **19200 8N1** (same as the bootloader), so no terminal change is needed. Pass:
```
<< Mini Link Controller >> FreeRTOS V11.3.3, clk 100000000 Hz
uart_v2 probe     : ok (ID 0x55410002)
uart_v2 loopback  : ok (32 bytes, ~51000 cycles)
uart_v2 start     : ok (div 10 = 625000 baud)
scheduler start
[stats] ...
```
LED0 blinks (heartbeat), LED1 on (boot ok).

## 4. External loopback (no STM32 yet)

Jumper **JA1 ↔ JA2** with a wire. The echo task echoes whatever it receives, so with the
loopback wire nothing starts by itself — this step checks the line is quiet: `[stats]` shows
`ferr=0 ovr=0` with the jumper in, and no growing counters.
Week 2 adds a `link_test` mode that sends a pattern into the jumper and counts errors over N MB;
that is where the "zero errors over N MB at 625 kbaud" number comes from.

## 5. Things to capture for the README and resume

- Utilization (LUTs, FFs, BRAM tiles, DSPs) and WNS at 100 MHz
- Self-test cycles (should be ≈ 32 × 1600 = 51 200 at 625 kbaud)
- Firmware size (`make exe` prints it; currently ~11.8 KB)
- A photo of the console output and the board
