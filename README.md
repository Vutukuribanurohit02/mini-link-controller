# Mini Link Controller

A small data-center-style link controller on an FPGA: a NEORV32 RISC-V soft core on a Digilent
Nexys A7 runs FreeRTOS firmware in C11 with a data-link-layer protocol (byte-stuffed framing, CRC,
ACK/NACK, sliding-window retransmit), a fixed-point Q15 DSP pipeline, link-health monitoring, and
a versioned customer-facing C API driven by a Python host tool over UART. An STM32L4S5
(Cortex-M4) Discovery board sits on the link as a bridge and wire-level fault injector.

> Status: **Week 1 — SoC integration in progress** (UART v2 RTL under development). See [docs/PLAN.md](docs/PLAN.md).

## Repository layout

```
fw/                 firmware (C11, CMake)
  include/mlc/      public headers: status codes, API version (mlc_api.h arrives in M4)
  src/link/         CRC-16/32, HDLC-style byte stuffing  (protocol engine in M2)
  src/dsp/          Q15 FIR + FFT (M3)
  src/health/       link statistics (M4)
  platform/         qemu_virt/ (CI), neorv32/ (UART v2 driver), host/
  app/boot/         FreeRTOS boot app: probe, loopback self-test, echo/stats/heartbeat tasks
  tests/unit/       Unity tests, built for host and for RV32 under QEMU
hw/                 RTL: mlc_top.sv, neorv32_mlc.vhd, xbus2apb_bridge.sv; testbenches
  vivado/           build.tcl / program.tcl (non-project flow), Nexys A7 XDC
  sim/              full-system sim: GHDL-converted NEORV32 + bridge + UART v2 + firmware
  BRINGUP.md        step-by-step board bring-up with pass criteria
  ext/fpga-portfolio  submodule: Project 1 UART (v1 → v2 is developed there)
host/               Python host tool (mlc_host): framing/CRC mirror, link client, CLI
docs/               architecture/plan, UART v2 register spec, MISRA notes
scripts/            bootstrap.sh (pinned submodules)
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
               │ UART0 ◄─► USB-UART (console 115200, bootloader 19200)        └─ irq ─► CPU mei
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

## Results

Measured numbers go here as each milestone lands (throughput, CPU load, DSP cycles). None yet.
