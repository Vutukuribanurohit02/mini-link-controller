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

## 4. External loopback wire test

Jumper **JA1 ↔ JA2** with a male-to-male wire (the Pmod ports are female sockets). JA1 and JA2
are the first two holes of the upper row, at the end marked "1"; the far end of that row is
GND / 3V3, so never bridge the last two holes.

Console keys (single key, no Enter):

| Key | Action |
|-----|--------|
| `w` | wire test: 256 bytes (every byte value) out of JA1, checked back on JA2 |
| `W` | soak: 1000 rounds = 256,000 bytes |
| `M` | soak: 4096 rounds = 1 MiB (about 17 s at 625 kbaud, 91 s at 115200) |
| `b` | toggle the link between 625000 and 115200 baud (div 10 / div 54 = 115,740, +0.5 %) |
| `s` | pause / resume the `[stats]` lines |
| any other | print the key list |

Pass:
```
wire test: PASS - sent 256, received 256, byte errors 0, ferr 0, ovr 0, 4 ms
```
`FAIL - nothing came back` means the wire is not making contact (or is on the wrong holes).

![JA1-JA2 loop wire](../docs/media/week1_wire_loop.jpg)
The full-system simulation runs the same test with a simulated jumper.

## 5. Things to capture for the README and resume

- Utilization (LUTs, FFs, BRAM tiles, DSPs) and WNS at 100 MHz
- Self-test cycles (should be ≈ 32 × 1600 = 51 200 at 625 kbaud)
- Firmware size (`make exe` prints it; currently ~11.8 KB)
- A photo of the console output and the board

## 6. Link protocol over the STM32 bridge (Week 2)

Wiring and bridge flashing: [stm32/bridge/README.md](../stm32/bridge/README.md).

1. In Tera Term (COM3) press **`l`**: `link mode: ok (window 8, crc16, rto 100 ms, echo app)`.
   The board now runs the Go-Back-N link (fw/src/link) on UART v2 and echoes every delivered
   payload back as a link message. `[link]` lines replace `[stats]`. `x` returns to raw echo.
2. On the laptop:
   ```
   py -m mlc_host.cli link --port COM4 --sweep --msgs 2000 --faults 0/0 1000/0 0/1000 --out results/link_hw.md
   ```
   Every echoed payload is compared with what was sent. Press `l` again before each new run
   (both ends restart their sequence numbers at 0).

## 7. Customer API, link health and the `mlc` CLI (Week 4)

Same wiring as section 6. The bitstream does not change, only the firmware.

1. Build and upload the firmware (section 3). In Tera Term press **`L`**:
   `link mode: ok (API 1.0.0, window 8, crc16, rto 100 ms, keepalive 500 ms, echo + mgmt app)`.
   The `[link]` line now starts with the health state, `DOWN` until the laptop connects. It also
   shows `mgmt=` (requests answered) and `ka=sent/received` (keepalives).
2. On the laptop (from `C:\dev\mlc\host`):
   ```
   py -m mlc_host.cli status --port COM4
   py -m mlc_host.cli config --port COM4 --window 4
   py -m mlc_host.cli config --port COM4 --window 9      # must be refused: E_ARG, window stays 4
   py -m mlc_host.cli health --port COM4 --watch 10 --load
   ```
   Each command starts a new session (CTRL RESET), so there is no need to press `L` again between
   runs.
3. Health under faults (the bridge injects them; laptop CPU and board firmware stay unchanged):
   ```
   py -m mlc_host.cli bridge faults --port COM4 --flip-ppm 3000 --drop-ppm 0 --seed 3
   py -m mlc_host.cli health --port COM4 --watch 10 --load    # expect DEGRADED, errors > 1 %
   py -m mlc_host.cli bridge faults --port COM4 --flip-ppm 0 --drop-ppm 0
   py -m mlc_host.cli health --port COM4 --watch 5 --load     # back to UP
   ```
4. DOWN detection: run `health --watch 30`, pull the JA1 wire for about 5 s, then put it back.
   Expect DOWN on the board within about 2 s of pulling the wire and UP again after reconnecting.
   The board's own view is the first word of the Tera Term `[link]` line. While the wire is out the
   CLI prints `no reply from the board`.
5. Regression: `py -m mlc_host.cli link --port COM4 --window 8 --msgs 5000` should still give about
   the Week 2 fix goodput (46.7 kB/s). The API layer adds a mutex and the device app per pass.

## 8. Hardware-in-the-loop suite (Week 5)

One command runs eight scripted cases against the board. Each case streams 64-byte messages for
5 s while the bridge injects seeded faults, then checks every echo (exactly once, in order,
byte-for-byte), the board's receive-queue drops and its health verdict:

| case | faults | checks besides delivery |
|---|---|---|
| clean | none | health UP |
| bit flips 0.1 % | 1000 ppm flips | |
| bit flips 0.3 % | 3000 ppm flips | health DEGRADED |
| byte drops 0.1 % | 1000 ppm drops | |
| flips + drops, board window 2 | 2000 + 2000 ppm | stresses flow control |
| live window change 8-2-8 | 500 ppm flips | board window changed twice under traffic |
| recovery after faults | none | health back to UP |
| fresh session mid-test | none | new CTRL RESET session, health UP |

Board in link mode (`L` in Tera Term), then from `C:\dev\mlc\host`:
```
py -m mlc_host.cli hil --port COM4 --out ..\results\week5_hil.md
```
It takes about a minute. The exit code is 0 only if all cases pass. The report goes to
`results/week5_hil.md`, with the raw numbers in `results/week5_hil.json`. Use `--seed N` to
repeat a run with the same faults.

The same runner and checks run in CI against a software twin: the bridge model with fault
injection, wired to the real C device code. See `host/tests/test_hil.py`.

## 9. Selective repeat and the live dashboard

Firmware with API 1.1. Upload it and press `L`, as in section 3. Then from `C:\dev\mlc\host`:

1. Run the HIL suite three times, one configuration each (about a minute per run):
   ```
   py -m mlc_host.cli hil --port COM4 --arq gbn --out ..\results\hil_gbn_w8.md
   py -m mlc_host.cli hil --port COM4 --arq sr  --out ..\results\hil_sr_w8.md
   py -m mlc_host.cli hil --port COM4 --arq sr --host-window 16 --board-window 16 --out ..\results\hil_sr_w16.md
   ```
   The laptop picks the mode for each session (CTRL RESET carries it), so the board needs no
   change between runs.
2. Live dashboard:
   ```
   py -m mlc_host.cli dashboard --port COM4 --arq sr --host-window 16
   ```
   It opens http://localhost:8765. Click **Traffic: on**, then the fault buttons (0.3 % bit
   flips, then no faults), and watch the health bar, goodput and error charts. Stop it with
   Ctrl+C in PowerShell.

## 10. Firmware update over the link

Put the board in link mode (`L`). The bitstream and the USB/Tera Term upload are not needed for
an update.

```
py -m mlc_host.cli version --port COM4                     # note the firmware id
py -m mlc_host.cli update  --port COM4 --image ..\fw\app\boot\neorv32_exe.bin
py -m mlc_host.cli update  --port COM4 --image ..\fw\app\boot\neorv32_exe.bin --flip-ppm 2000
```

The tool works in four steps:
1. It checks the file's NEORV32 header and checksum.
2. It sends UPDATE(size, CRC-32) on the management channel. Once the reply is acknowledged, the
   board hands over to its update loader, which runs from data RAM.
3. It writes the image in 240-byte chunks, each one acknowledged and retried as needed. The
   board then compares the CRC-32 of what it wrote with the announced one and only starts the
   image if they match.
4. It reconnects to the new firmware, which switches link mode on by itself (Tera Term shows
   `boot : started by the update loader`), and prints the old and new firmware ids.

If a transfer is cut short, the loader keeps waiting. Run the same command again: it finds the
loader and resumes.

A power cut during an update loses the image, because instruction memory is RAM. Reprogram the
bitstream and upload over USB as in sections 1 and 3, just as after any power cycle.
