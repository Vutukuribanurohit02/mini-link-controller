# Mini Link Controller

A small data-center-style link controller on an FPGA: a NEORV32 RISC-V soft core on a Digilent
Nexys A7 runs FreeRTOS firmware in C11 with a data-link-layer protocol (byte-stuffed framing, CRC,
ACK/NACK, sliding-window retransmit), a fixed-point Q15 DSP pipeline, link-health monitoring, and
a versioned customer-facing C API driven by a Python host tool over UART. An STM32L4S5
(Cortex-M4) Discovery board sits on the link as a bridge and wire-level fault injector.

> Status: **Milestone 0 — toolchain, CI and first link primitives.** See [docs/PLAN.md](docs/PLAN.md).

## Repository layout

```
fw/                 firmware (C11, CMake)
  include/mlc/      public headers: status codes, API version (mlc_api.h arrives in M4)
  src/link/         CRC-16/32, HDLC-style byte stuffing  (protocol engine in M2)
  src/dsp/          Q15 FIR + FFT (M3)
  src/health/       link statistics (M4)
  platform/         qemu_virt/ (CI), neorv32/ (FPGA, M1), host/
  tests/unit/       Unity tests, built for host and for RV32 under QEMU
hw/                 RTL: xbus2apb_bridge.sv, UART v2 testbench, Vivado project (M1)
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

## Results

Measured numbers go here as each milestone lands (throughput, CPU load, DSP cycles). None yet.
