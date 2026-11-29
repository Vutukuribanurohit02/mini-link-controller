# Mini Link Controller

[![ci](https://github.com/Vutukuribanurohit02/mini-link-controller/actions/workflows/ci.yml/badge.svg)](https://github.com/Vutukuribanurohit02/mini-link-controller/actions/workflows/ci.yml)
![C11](https://img.shields.io/badge/firmware-C11%20%7C%20FreeRTOS-blue)
![RISC-V](https://img.shields.io/badge/CPU-NEORV32%20RISC--V%20on%20Artix--7-orange)
![MISRA](https://img.shields.io/badge/static%20analysis-cppcheck%20%2B%20MISRA-green)

**A reliable serial link controller built end to end:** RISC-V soft core on an FPGA, FreeRTOS
firmware, a data-link protocol with selective repeat, a versioned customer C API, link-health
monitoring, firmware update over the link, and a hardware-in-the-loop test bench with fault
injection. Every number below was measured on the board.

```mermaid
flowchart LR
    subgraph Laptop["Laptop (Python host tool: mlc)"]
        CLI["mlc status / config / health<br/>hil · dashboard · update"]
    end
    subgraph STM32["STM32L4S5 bridge (Cortex-M4)"]
        FI["USB ⇄ UART 625 kbaud<br/>seeded bit-flip / byte-drop injector"]
    end
    subgraph FPGA["Nexys A7 · Artix-7 @ 100 MHz"]
        CPU["NEORV32 RV32IMC<br/>+ custom Q15 DSP instructions"]
        UART["UART v2 (APB, own RTL)"]
        FW["FreeRTOS firmware:<br/>link (GBN/SR) · mlc_api · health<br/>management · update loader · DSP"]
        CPU --- UART
        CPU --- FW
    end
    CLI <-->|USB VCP| FI <-->|wires| UART
```

### Results at a glance (measured on hardware)

| What | Result |
|---|---|
| Link throughput, clean | 46.9 kB/s goodput = 94 % of the protocol ceiling at 625 kbaud (was 32.0 kB/s before profiling-driven fixes) |
| Selective repeat vs Go-Back-N | 0.1 % bit errors: 12.2 → 32.5 kB/s (×2.7); 0.3 %: 2.7 → 21.0 kB/s (×7.8); resends per bad frame 4.0 → 1.0 |
| Reliability under injected faults | HIL suite 8/8 in every mode: 22,474 messages through 3,436 injected bit flips and byte drops, 0 lost / corrupt / reordered |
| Firmware update over the link | 60,176-byte image written, CRC-32 verified and booted in 2.1 s end to end (36.8 kB/s, 0 retries); under 0.2 % injected bit flips 157 chunk retries, still PASS in 26.3 s |
| Live dashboard | SR link under 0.1 / 0.3 / 1 % injected bit flips: 37.9 → 29.1 / 17.4 / ~3 kB/s goodput, 0 messages lost, back to UP when faults stop |
| Link health | DOWN within 2 s of a pulled wire, DEGRADED under every fault case, UP again at full speed when faults stop |
| Interrupt load | 14× fewer UART interrupts (361,984 → 25,220 per 5,000 messages); ISR share of CPU 50 % → 7 % |
| CRC | table-driven CRC-16: 19,315 → 2,936 cycles per 72-byte frame (×6.5) |
| DSP on the RISC-V core | custom CFU instructions: FIR ×4.3, FFT-256 ×4.0 vs reference C, bit-exact, 100k-vector hardware/model check 0 mismatches |
| FPGA | timing met at 100 MHz: WNS +0.835 ns base SoC (3.8 % LUTs), +0.755 ns with the custom DSP instructions |
| Bugs found by testing on hardware | ACKed messages lost behind a full receive queue (76 → 0 with flow control); UART RX-tail stall (54 → 4 ms); SR deadlock and RTT inflation (found by the HIL twin) |

![Bench: laptop → STM32 bridge → Nexys A7](docs/media/week2_bridge_setup.jpg)

**Demo:** [docs/DEMO.md](docs/DEMO.md) (2-minute walkthrough: HIL run, live dashboard with fault
injection, wire pull, firmware update over the link). Details per milestone are below and in
[results/](results/).

## Repository layout

```
fw/                 firmware (C11, CMake)
  include/mlc/      public headers: mlc_api.h (customer API v1.1), mlc_mgmt.h, status codes
  src/link/         CRC-16/32, byte stuffing, frame codec, Go-Back-N / selective-repeat engine
  src/api/          API layer (handle, health monitor, flow control) and management service
  src/update/       firmware-update loader protocol core
  src/dsp/          Q15 FIR + FFT, custom-instruction kernels
  platform/         qemu_virt/ (CI), neorv32/ (UART v2 driver, RAM-resident update loader)
  app/boot/         FreeRTOS application: link task, console, stats, DSP bench
  tests/unit/       Unity tests, built for host (ASan/UBSan) and for RV32 under QEMU
  tests/sim/        deterministic two-endpoint link simulator with fault injection
  tools/            link_sweep (simulated goodput), check_loader.py (loader isolation check)
hw/                 RTL: mlc_top.sv, neorv32_mlc.vhd, xbus2apb_bridge.sv, mlc_cfu_dsp.vhd
  vivado/           build.tcl / program.tcl (non-project flow), Nexys A7 XDC
  sim/              full-system sim: GHDL-converted NEORV32 + UART v2 + firmware
  BRINGUP.md        step-by-step board procedures with pass criteria
stm32/bridge/       STM32L4 bridge + fault injector (register-level CMSIS)
host/               Python host tool (mlc_host): link engine port, mgmt client, CLI, HIL,
                    dashboard, updater; tests incl. a software twin of the bench
results/            measured results per milestone, with screenshots in docs/media/
third_party/        Unity v2.6.1, FreeRTOS-Kernel V11.3.3, NEORV32 (pinned commit)
```

## Getting started

Prerequisites (Ubuntu / WSL2): `cmake gcc git qemu-system-misc iverilog cppcheck python3`, and the
[xPack riscv-none-elf-gcc](https://github.com/xpack-dev-tools/riscv-none-elf-gcc-xpack/releases)
14.2.0-3 on your `PATH`. Vivado for the FPGA build.

```bash
git clone --recurse-submodules <this repo> && cd mini-link-controller
# (already cloned?)  git submodule update --init --depth 1
# scripts/bootstrap.sh re-pins the dependencies when you bump a version

# Unit tests on the host (with ASan/UBSan)
cmake -S fw -B build/host && cmake --build build/host -j && ctest --test-dir build/host

# Same tests cross-compiled for rv32imc and run in QEMU
cmake -S fw -B build/qemu -DMLC_TARGET=qemu \
      -DCMAKE_TOOLCHAIN_FILE=$PWD/fw/cmake/riscv32-none-elf.cmake -DCMAKE_BUILD_TYPE=MinSizeRel
cmake --build build/qemu -j && ctest --test-dir build/qemu --output-on-failure

# RTL unit simulation and Python tests
make -C hw sim
pip install -e "host[dev]" && pytest -q host/tests
```

CI (`.github/workflows/ci.yml`) runs all of the above plus `cppcheck` with the MISRA addon on every push.

## Milestone 0 — toolchain and link primitives

- **Build/test:** one CMake tree, two targets. `MLC_TARGET=host` for a fast loop with sanitizers;
  `MLC_TARGET=qemu` builds the same tests with the FPGA's ISA/ABI (`rv32imc_zicsr_zifencei`,
  `ilp32`) and runs them bare-metal on `qemu-system-riscv32 -machine virt`. Test results reach
  CTest through the SiFive test-finisher device, so a failing assertion fails CI.
- **CRC:** CRC-16/CCITT-FALSE and CRC-32 with a streaming interface; bitwise reference version
  (a table-driven version will be measured against it).
- **Byte stuffing:** RFC 1662-style encoder plus a byte-at-a-time deframer designed for an RX ISR:
  bounded buffer, abort-sequence handling, resynchronisation after garbage or oversized frames.
- **Bridge RTL:** `xbus2apb_bridge.sv` connects NEORV32's external bus (one-cycle `stb`, `cyc`
  held until `ack`/`err`) to an APB4 completer; the testbench checks wait states, byte strobes,
  `pslverr` → bus error, and APB phase rules.
- **Host mirror:** the Python package implements the same CRC and framing and asserts the same
  vectors as the C tests, so host and firmware cannot drift silently.

## Week 1 — SoC integration

```
CLK100MHZ ─► NEORV32 rv32imc (64K IMEM / 64K DMEM, CLINT, UART0, GPIO)
               │ XBUS (Wishbone-style) ─► xbus2apb_bridge ─► APB3 ─► UART v2 @ 0xF000_0000 ─► Pmod JA
               │ UART0 ◄─► USB-UART (console + bootloader 19200)       └─ irq ─► CPU mei
               └ GPIO ─► LED[7:0]
```

- **`neorv32_mlc.vhd`** fixes the processor configuration in one place with flat ports, so the
  same entity goes into Vivado (mixed VHDL/SV) and through `ghdl synth` into a Verilog netlist.
- **Interrupts:** this NEORV32 version has no XIRQ controller, so UART v2's level `irq` drives the
  CPU machine-external interrupt directly; FreeRTOS dispatches it to `uart_v2_isr()`.
- **Driver (`fw/platform/neorv32/uart_v2.c`):** ISR drains the RX FIFO in 16-byte batches into a
  FreeRTOS stream buffer and refills the TX FIFO from another; counts overrun / framing / overflow
  errors; 32-bit-only register access because the peripheral is APB3 (no PSTRB).
- **Full-system simulation (`make -C hw sim-soc`):** the real firmware boots on the
  GHDL-converted NEORV32 in Icarus, passes the probe and loopback self-test, starts FreeRTOS, and
  echoes a 12-byte message (including 0x7E/0x7D/0x00/0xFF) through the interrupt-driven path.

### Hardware bring-up (Nexys A7-100T)

```bash
cd hw/vivado && vivado -mode batch -source build.tcl     # synth/place/route, fails if WNS < 0
vivado -mode batch -source program.tcl                   # JTAG, volatile
make -C fw/app/boot exe                                  # -> neorv32_exe.bin
```
Upload through the NEORV32 bootloader at 19200 8N1 (`u`, send the `.bin` as binary, `e`); the
app keeps the console at the same rate. Step-by-step with pass criteria: [hw/BRINGUP.md](hw/BRINGUP.md).

| | |
|---|---|
| Implementation @ 100 MHz | 2,402 LUTs (3.8 %), 1,805 FFs (1.4 %), 34 BRAM tiles (25.2 %), 4 DSPs |
| Timing | WNS +0.835 ns, WHS +0.035 ns, 0 failing endpoints; DRC 0 errors |
| Firmware | 11,732 bytes (FreeRTOS V11.3.3 kernel + UART v2 driver + boot app) |
| UART v2 self-tests | probe (ID `0x55410002`), 32-byte internal loopback, 625 kbaud link setup: all pass |
| Sim vs silicon | loopback self-test 51,266 cycles on the board vs 51,254 in full-system simulation (0.02 %) |
| External wire test | JA1→JA2 jumper: 1 MiB at 625 kbaud and 256 KB at 115200, 0 byte / framing / overrun errors (2.6 MB total); 96 % and 99 % of line rate |

<img src="docs/media/week1_hw_console.png" width="560" alt="Boot console on hardware"> <img src="docs/media/week1_wire_loop.jpg" width="380" alt="Nexys A7 with the JA1-JA2 loop wire">

<img src="docs/media/week1_baud_soak.png" width="760" alt="Wire tests at 115200 and 625000 baud: PASS, 0 errors">

Details and raw numbers: [results/week1_hw.md](results/week1_hw.md).

## Week 2 — data-link layer

**Frame (v1)** — byte-stuffed between `0x7E` flags:
`ver:4|type:4 · seq · ack · len · payload[0..64] · FCS (CRC-16 or CRC-32, LE)`.
Types DATA / ACK / NACK / CTRL. Decode checks the FCS first, then version, type and the length
field against the actual frame size.

**ARQ: Go-Back-N** (`fw/src/link/mlc_link.c`, 1.3 KB on RV32IMC, no RTOS or hardware dependencies):
- 8-bit sequence numbers, window 1–8, cumulative ACKs; every frame also piggybacks the sender's ACK.
- A gap (out-of-order DATA or a CRC failure) triggers **one** NACK per gap; the peer resends from
  the gap immediately instead of waiting for the timeout.
- Retransmit timeout with exponential backoff (×2, capped at ×8), reset on progress; RTT samples
  only from frames sent once (Karn's rule).
- Duplicates (lost ACK) are re-ACKed, never delivered twice.

**Verification**
- Two-endpoint simulator (`fw/tests/sim`) models a UART line: line rate, latency, per-byte bit
  flips and whole-frame drops from a seeded PRNG. The receiver checks every message's index,
  length and content, so a duplicate, gap, reorder or undetected corruption fails the test.
- `test_link` runs clean, bidirectional, bit-error, frame-drop, ACK-loss-only, every window ×
  both FCS modes, and an 8-seed harsh channel (0.5 % byte flips + 10 % frame drops) — on the host
  with ASan/UBSan and on RV32 under QEMU.
- Mutation check: 10 deliberately planted protocol bugs (accepting out-of-order frames, skipping
  the FCS, ignoring NACKs or piggybacked ACKs, ACKs outside the window, NACK storms, no backoff,
  …) — each one makes the suite fail.

**Simulated goodput** (full table: [results/link_sim.md](results/link_sim.md)): 85.7 % of the
625 kbaud line on a clean channel with W=8, which is the frame-overhead ceiling (64/74.6 bytes);
W=1 reaches 12.9 %. With 1e-3 per-byte errors W=8 drops to 49 %, the expected weakness of
Go-Back-N that selective repeat would address.

## Week 4 — customer API, link health, host CLI

**C API** — [`fw/include/mlc/mlc_api.h`](fw/include/mlc/mlc_api.h), version 1.0.0:
- One `mlc_handle_t` per link endpoint, allocated by the caller (static storage is fine; the
  library never allocates). 3,168 bytes on RV32, including a 32-message receive queue.
- The platform plugs in through `mlc_port_t`: transmit function, millisecond clock, optional
  lock/unlock. The FreeRTOS firmware passes a static mutex, so the stats task can read counters
  while the link task runs the protocol.
- Configure: `mlc_config_default`, `mlc_config_check`, `mlc_open`, `mlc_set_config` (window,
  timeouts and thresholds change on a live link; changing the CRC type is refused with `E_STATE`
  because the peer would no longer decode the frames).
- Data: `mlc_send` (`E_NOSPACE` when the window is full), `mlc_recv` (`E_NOSPACE` keeps the message
  queued when the caller's buffer is too small), `mlc_rx_bytes`, `mlc_poll`.
- Flow control: a full receive queue pauses the link (frames are not ACKed, so the peer
  retransmits) instead of dropping messages. This was found by a board run under fault injection.
- Monitor: `mlc_get_stats` (25 counters), `mlc_get_health`, `mlc_reset_stats`.
- Every call returns an `mlc_status_t` (`fw/include/mlc/mlc_status.h`, append-only numbering).
  `mlc_open` refuses a caller built against another major version with `E_VERSION`.

**C++17 wrapper** — [`fw/include/mlc/mlc.hpp`](fw/include/mlc/mlc.hpp), header-only:
- `mlc::Link` closes the endpoint in its destructor (RAII).
- `mlc::Status` is an enum class; `std::optional` is used for receive, stats and health.
- The platform hooks are `std::function`, so lambdas with captures work.
- A builder-style `mlc::Config`.
- No exceptions or RTTI.

`tests/cpp/test_mlc_cpp.cpp` runs two wrapped endpoints over in-memory pipes (built with
`-fno-exceptions -fno-rtti -Werror` and ASan/UBSan).

**Link health** — evaluated in `mlc_poll`:
- Each end sends a keepalive (empty CTRL frame) after 500 ms without sending anything.
- **DOWN**: no valid frame received for 2 s.
- **DEGRADED**: in the last 1 s period, more than 1 % of received frames failed CRC or format
  checks, more than 5 % of DATA frames were retransmissions, or the receive queue dropped a message.
- **UP**: otherwise. Each period also reports the RTT average and frame counts.

**Sessions** — a CTRL frame with payload `RESET` restarts both sequence numbers at 0, and the
peer answers `RESET_ACK`. Each `mlc` CLI run is a new process, so it starts with this handshake.
Before this, the board had to be put back into link mode by hand before every host run.

**Management protocol** ([`mlc_mgmt.h`](fw/include/mlc/mlc_mgmt.h)) — the first byte of every
link message is the channel: 0 = data, 1 = management. Requests are `[1][op][tag][args]`, and
replies are `[1][op|0x80][tag][status][payload]`. The operations are version, stats (paged to fit
64-byte messages), health, get/set config and reset stats. The device app (`mlc_dev_service`)
echoes channel 0 and answers channel 1. Replies that do not fit the send window wait instead of
being dropped.

**Host CLI** (`host/mlc_host/mgmt.py`, `cli.py` 0.4.0):
```
py -m mlc_host.cli status  --port COM4
py -m mlc_host.cli health  --port COM4 --watch 10 --load
py -m mlc_host.cli config  --port COM4 --window 4
py -m mlc_host.cli stats   --port COM4 --reset
```

**Verification**
- `test_api` (13 Unity tests, host with ASan/UBSan and RV32 under QEMU) joins two endpoints on an
  in-memory wire with a fake clock. It covers:
  - the API's error paths
  - in-order delivery
  - keepalives holding an idle link UP for 10 s, with no keepalive DOWN at exactly 2 s
  - a cut wire going DOWN and recovering (2 health changes)
  - bit errors turning the receiver DEGRADED and clearing again
  - receive-queue overflow
  - shrinking the window below the frames in flight
  - every management op
  - the device app under a window of 2
  - balanced, never-nested locking
- The Python link stays byte-identical to the C engine: the differential fuzz (40 seeds) now
  includes keepalives, RESET and RESET_ACK. A further test reconnects a fresh host to a device
  that has already exchanged 300 messages.
- The Python client and every CLI command run against the real C device app (`mlc_api` +
  `mlc_mgmt`, built as a shared library) behind the bridge model. This includes a run with 0.2 %
  bit flips and 0.1 % byte drops.
- Full-system simulation: the testbench sends a RESET, three data messages and a VERSION request
  to the SoC in link mode. `link_vectors.py` checks the RESET_ACK, the ACKs, the three echoes and
  the API 1.0.0 reply.
- The SoC simulation also exposed a driver issue. The last bytes of a burst could wait for a
  read's full timeout, because the UART raises an RX interrupt only at 8 bytes and has no RX
  timeout. `uart_v2_read` now drains the FIFO every tick while it waits.
- cppcheck + MISRA addon: clean; one new documented deviation (11.5, callback context) in
  [docs/MISRA.md](docs/MISRA.md).

## Week 5 — hardware-in-the-loop test

`mlc hil` ([`host/mlc_host/hil.py`](host/mlc_host/hil.py)) drives the whole bench in one
command: laptop → STM32 bridge (seeded fault injector) → FPGA board.

It runs eight cases: clean, bit flips, byte drops, combined faults with a small board window,
a live window change under traffic, recovery, and a fresh session. Each case checks that:
- every message comes back exactly once, in order, byte-for-byte
- the board's receive queue dropped nothing
- the health verdict matches the fault (UP or DEGRADED)

Each case reports goodput, injected faults, retransmissions on both sides, CRC errors and
flow-control events. The run writes a markdown report and JSON, and exits non-zero on any
failure. Steps: [hw/BRINGUP.md](hw/BRINGUP.md) section 8.

**In CI** the identical runner and checks run against a software twin. The twin is the bridge
model with seeded fault injection and byte counters, wired to the real C device code
(`mlc_api` + `mlc_mgmt`). Mutation tests plant a lost, corrupted or duplicated message between
the link and the checker, and each one must turn the run into FAIL.

## Week 6 — selective repeat and a live dashboard

**Selective repeat (API 1.1).** The laptop chooses the mode per session; the CTRL RESET carries
it. In SR mode:
- the receiver holds frames that arrive after a gap
- every ACK carries a SACK bitmap
- a NACK names the missing frame
- the sender resends only what is missing, including holes revealed by SACKs
- the retransmit timeout adapts to the measured RTT (RFC 6298)
- the window can go up to 16

Two bugs were found and fixed on the way, both by the HIL twin.
- **Frames held while the receive queue was paused.** The receiver had SACKed them, so the
  sender never resent them, and the link deadlocked.
- **Inflated RTT samples.** Samples taken from cumulative ACKs after gap repair inflated the RTT
  estimate to about 1 s. SACKed frames are now sampled at their SACK.

Regression tests cover both. **On the board** (same 8 HIL cases): 0.1 % bit flips go from
12.2 to 32.5 kB/s (×2.7) and 0.3 % from 2.7 to 21.0 kB/s (×7.8), with 0 messages lost
([results/week6_sr.md](results/week6_sr.md)). Simulated goodput at 1e-3 byte errors: Go-Back-N peaks at 49 % of
the line (W=8), and SR reaches 68 % (W=16). With 5 % frame drops added it goes from 34 % to
61 %. Full tables: [results/link_sim_sr.md](results/link_sim_sr.md).

**Live dashboard** (`mlc dashboard`): a local web page that shows the following, live:
- health over time
- goodput
- bad-frame and retransmit rates
- RTT
- flow control
- injected faults

It has buttons for traffic and bridge fault injection. It is served by the Python standard
library, with no external scripts. Steps: [hw/BRINGUP.md](hw/BRINGUP.md) section 9.

**On the board** (SR, traffic on): 37.9 kB/s clean; 29.1 kB/s at 0.1 % bit flips, 17.4 kB/s at
0.3 %, about 3 kB/s at 1 % (93 % of frames resent); 0 messages lost in every case, and back to UP
when the faults stop. The board run found a dashboard bug: at 1 % flips a management reply timed
out and stopped the monitor thread, so the page froze. It now records a "no reply" period and
keeps going (twin regression test). Details and all screenshots:
[results/week6_dashboard.md](results/week6_dashboard.md).

![Dashboard on the board: traffic on, 0.3 % bit flips](docs/media/week6_dashboard_flips_0p3.png)

## Week 6 — firmware update over the link

`mlc update --image neorv32_exe.bin` installs new firmware through the same serial link, with
no USB upload or bootloader keys. The steps:

- **Host checks.** The tool checks the NEORV32 header and checksum, then sends UPDATE(size,
  CRC-32) on the management channel.
- **Handover.** Once the reply has been acknowledged, the firmware hands over to an update
  loader ([`mlc_ldr_core.h`](fw/src/update/mlc_ldr_core.h),
  [`mlc_loader.c`](fw/platform/neorv32/mlc_loader.c)). The loader runs from **data RAM**, with
  interrupts off, while it rewrites instruction memory.
- **Transfer.** The image goes over in 240-byte chunks. Each chunk is framed with a CRC-16 and
  acknowledged, and is retried and idempotent. After the transfer, the board computes the
  CRC-32 of what it wrote and starts the image only if it matches.
- **Reboot.** The new image boots with a marker in `mscratch` and switches link mode on by
  itself. The host reconnects and reads the new firmware id (the git hash of the build).
- **Recovery.** An interrupted transfer leaves the loader waiting; re-running the command finds
  it and resumes.

**Verification**
- `fw/tools/check_loader.py` runs in CI. It compiles the loader and fails if any code or data
  falls outside the RAM-resident section, or if any relocation points outside it (no calls to
  `memcpy`, no tables or string constants in instruction memory). A planted lookup table makes
  it fail.
- Host tests run the real device app and the real loader core against a 64 KB stand-in for
  instruction memory behind the bridge model. They cover:
  - a clean update
  - an update under 0.2 % bit flips
  - a corrupted image, which is refused before starting
  - an interrupted update that resumes
  - the CLI
- Full-system simulation on the RTL covers UPDATE, the handover, the loader running from data
  RAM, the CRC-32 over instruction memory, the jump and the reboot into link mode. The simulated
  instruction memory is a ROM, so the writes themselves are covered by the host tests and the
  board run below.

**On the board** ([results/week6_update.md](results/week6_update.md)):

| Line | Transfer | Retries | End to end | Firmware id |
|---|---|---|---|---|
| clean | 60,176 B in 1.6 s (36.8 kB/s) | 0 | 2.1 s | 0x24fa91aa → 0xb0b00002, PASS |
| 0.2 % injected bit flips | 60,176 B in 25.8 s (2.3 kB/s) | 157 | 26.3 s | 0xb0b00002 → 0x24fa91aa, PASS |

![Firmware update over the link: clean and under bit flips](docs/media/week6_update_cli.png)
![Board console: handover to the loader, reboot into link mode](docs/media/week6_update_console.png)

## Results

| Milestone | Measured | Where |
|---|---|---|
| Week 6 (hw) | Selective repeat on the board, same HIL cases: 0.1 % bit flips 12.2 → 32.5 kB/s (×2.7), 0.3 % flips 2.7 → 21.0 kB/s (×7.8), resends per error 4.0 → 1.0–1.3; 22,474 messages, 0 lost; live dashboard | [results/week6_sr.md](results/week6_sr.md) |
| Week 5 (hw) | `mlc hil`: 8 scripted fault cases on the board, 15,996 messages, 1,677 injected flips/drops, 0 lost/corrupt/reordered; health verdicts match; Go-Back-N cost measured (0.1 % flips: 43.3 → 13.5 kB/s) | [results/week5_results.md](results/week5_results.md) |
| Week 4 (sim) | C API v1.0.0 + health monitor (UP/DEGRADED/DOWN) + management protocol + `mlc status/health/config` CLI; 13 API tests (host + QEMU), CLI tested against the real C device code, SoC sim LINK PASS; driver RX-tail fix (sim wire test 54 → 4 ms). Board: CLI config/health over the real link, 0 bad frames in 20 s of load, DOWN after 2 s, DEGRADED under 0.3 % flips; receive-queue loss found under faults (76 lost) fixed with flow control (0 lost); link still 46.9 kB/s | [results/week4_api.md](results/week4_api.md) |
| Week 1 | 100 MHz closure (WNS +0.835 ns) at 3.8 % LUTs; FreeRTOS boots; self-test matches simulation to within 12 cycles; 2.6 MB over a real wire at 625 k and 115.2 kbaud with 0 errors | [results/week1_hw.md](results/week1_hw.md) |
| Week 2 | 85.7 % simulated goodput at W=8 (frame-overhead ceiling), 12.9 % at W=1 | [results/link_sim.md](results/link_sim.md) |
| Week 3 (hw, custom instr.) | Q15 DSP instructions added to the RISC-V core: FIR 2,686 → 619 cyc/sample (×4.3), FFT256 269k → 67k cyc (×4.0), bit-exact, 100k-vector hw/model check 0 mismatches, timing met (WNS +0.755 ns) | [results/week3_dsp.md](results/week3_dsp.md) |
| Week 3 (hw) | Q15 DSP on NEORV32: FIR 31 taps 2,716 → 1,067 cyc/sample (×2.5, bit-exact, 90.6 dB); FFT256 266k → 208k cyc (×1.28, 63.8 dB vs NumPy); board = RTL sim cycle counts | [results/week3_dsp.md](results/week3_dsp.md) |
| Week 2 (fix) | Table CRC (×6.5), RX irq threshold 8 (14× fewer interrupts), batched TX: link goodput 32.0 → 46.7 kB/s (+46 %, 94 % of the protocol ceiling), 0 errors | [results/week2_link_fix.md](results/week2_link_fix.md) |
| Week 2 (profile) | Link plateau traced to the FPGA CPU (100 % busy, 48 % in the per-byte UART ISR); laptop CPU 20 %, USB path 100 % of line | [results/week2_profile.md](results/week2_profile.md) |
| Week 2 (hw) | Go-Back-N link laptop↔STM32↔FPGA: 26,000 messages echoed, 0 errors incl. 3,618 injected byte faults; clean goodput 32 kB/s (51 %) plateau from W=3; best W under 0.1 % flips = 3 | [results/week2_link_hw.md](results/week2_link_hw.md) |
| Week 2 (hw) | STM32 bridge: 1 MiB laptop→STM32→FPGA→STM32→laptop, 0 errors on every counter, 33.3 kB/s with 1 KiB in flight | [results/week2_bridge.md](results/week2_bridge.md) |

Throughput on hardware, CPU load and DSP cycle counts are added as those milestones land.
