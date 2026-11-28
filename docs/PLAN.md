# Mini Link Controller — Architecture and Milestone Plan

## 1. Soft-core choice: NEORV32

| | NEORV32 | VexRiscv (Briey/Murax) |
|---|---|---|
| HDL / flow | Plain VHDL, drops into Vivado (also packaged as a Vivado IP block) | SpinalHDL (Scala + sbt) generates Verilog; extra toolchain to learn and maintain |
| FreeRTOS | Maintained port, now in the main repo (`sw/example/freeRTOS`), uses the standard FreeRTOS GCC/RISC-V port + MTIME | Community ports (Briey), older and less maintained |
| GCC | Any `riscv-none-elf-gcc` (xPack recommended) | Same |
| Peripheral bus | XBUS (Wishbone-b4 style) → needs a small XBUS→APB bridge (done: `hw/rtl/xbus2apb_bridge.sv`) | Native APB3 in Briey/Murax |
| Cycle counters | `mcycle`/`minstret` (Zicntr) + optional HPM counters | Yes |
| Extensibility | CFU: custom instructions in RTL — good stretch for a Q15 MAC instruction | Plugins in Scala |

NEORV32 wins on FreeRTOS support, Vivado integration and documentation. The only cost is the
bridge, which is itself a nice RTL piece for the portfolio. Note: the FreeRTOS example is on
NEORV32 `main` after v1.13.8, so `scripts/bootstrap.sh` pins a commit SHA until the next release.

## 2. System architecture

```
 Laptop (Linux/WSL)          B-L4S5I-IOT01A (STM32L4S5, Cortex-M4F)        Nexys A7 (XC7A100T)
 ┌──────────────────┐  ST-LINK  ┌──────────────────────────────┐ 3 wires ┌───────────────────────────────┐
 │ mlc host tool    │◄─────────►│ USART1 (VCP)      UART4      │◄──────►│ Pmod JA ─ UART v2  @0xF0000000 │
 │  (Python)        │  USB CN7  │  bridge + wire-level fault   │ TX/RX/ │   ▲ xbus2apb ▲ XBUS             │
 │                  │           │  injector  (Wk 2)            │  GND   │ NEORV32 rv32imc, FreeRTOS      │
 │                  │           │  link endpoint, CMSIS-DSP    │ PA0/PA1│ IMEM/DMEM 64K, CLINT, GPIO,XIRQ│
 │                  │           │  comparison  (Wk 5 stretch)  │ (D1/D0)│                                │
 │ console/bootldr  │◄──────────────────── on-board USB-UART ─────────►│ NEORV32 UART0                  │
 └──────────────────┘                                                  └───────────────────────────────┘
```

- **NEORV32 UART0** stays on the Nexys A7's own USB-UART for the console and bootloader uploads.
- **The link** runs on your APB UART, routed to Pmod JA, wired to the STM32's Arduino D0/D1
  (UART4, PA0/PA1): NEORV32 TX → STM32 RX, NEORV32 RX ← STM32 TX, common GND. Both sides are 3.3 V.
- **STM32 role, Weeks 2–4:** a byte bridge between USART1 (laptop, through ST-LINK) and UART4 (FPGA),
  with programmable fault injection on the wire (drop/corrupt bytes at a set rate, seeded). The
  Python tool is the protocol peer, so all link logic is tested from the laptop.
- **STM32 role, Week 5 stretch:** run the same `link/` and `dsp/` C code on Cortex-M4 as a second
  embedded endpoint (RISC-V ↔ ARM link) and compare Q15 cycle counts: NEORV32 (RV32IMC) vs
  Cortex-M4 with and without its DSP/SIMD instructions (CMSIS-DSP as the reference).
- STM32 toolchain: xPack `arm-none-eabi-gcc` + CMake + STM32CubeL4 LL drivers; flash with
  OpenOCD or STM32CubeProgrammer over the on-board ST-LINK.

### Firmware layering

```
 app/          FreeRTOS tasks + glue (only layer that includes FreeRTOS headers)
 api/          mlc_api.h — public configure / manage / monitor API, versioned
 link/ dsp/ health/   pure C11, no RTOS, no hardware → unit-tested on host and QEMU
 platform/     HAL: uart, cycle counter, time, critical section
               ├─ neorv32/   (FPGA)
               ├─ qemu_virt/ (CI)
               └─ host/      (unit tests, link simulation)
```

### FreeRTOS tasks

| Task | Priority | Role |
|---|---|---|
| `link_rx` | high | Drain RX stream buffer (filled by UART ISR) → deframer → CRC → dispatch DATA/ACK/NACK/CTRL |
| `link_tx` | high-1 | Sliding window, per-frame retransmit timers, TX from a queue |
| `dsp` | medium | Q15 sample blocks from DATA frames → FIR equalizer → FFT → result frames |
| `health` | low, 1 s period | Frame error rate, retransmits, RTT min/avg/max, queue high-water marks, CPU load |
| `idle` hook | lowest | CPU-load measurement via `mcycle` run-time stats |

### Frame format (v1, every byte between the flags is stuffed)

```
 0x7E | ver:4 type:4 | seq | ack | len | payload[0..len) | FCS (CRC-16 or CRC-32, configurable) | 0x7E
```
Types: DATA, ACK, NACK, CTRL (API command), STATUS. 8-bit sequence numbers, window size 1–8,
Go-Back-N first (simple and testable), selective repeat as an optional upgrade.

## 3. Milestones (5 weeks; 3-week path in brackets)

| Week | Deliverable | Measured "done" criteria |
|---|---|---|
| **0 (now)** | Repo, toolchain, CI, CRC + byte stuffing, XBUS→APB bridge RTL | Unit tests pass on host + QEMU; bridge TB passes |
| **1** ✅ hw | UART v2 RTL (FIFOs, IRQ, sticky errors, loopback — `docs/uart_v2_spec.md`) passing `make -C hw sim-uart`; NEORV32 + bridge + UART v2 on the Nexys A7; FreeRTOS blinky; interrupt-driven UART driver via XIRQ | v2 TB green; utilization + timing report at 100 MHz; internal-loopback self-test at boot; external loopback (JA1↔JA2) at 115200 and 625000 baud with zero errors over N MB |
| **2** ✅ sim | Data-link layer: header, ACK/NACK, timeout retransmit, Go-Back-N window; two-endpoint simulation with fault injection in CI; Python peer; STM32 bridge + fault injector (interrupt/DMA ring buffers) | Recovery tests pass for drop/corrupt/duplicate/reorder; goodput vs. window size in simulation; bridge passes N MB with 0 errors when injection is off |
| **3** | DSP: Q15 FIR equalizer + radix-2 FFT, reference then optimised; golden vectors from NumPy | SNR vs. float reference; cycles/sample and cycles/FFT before vs. after on hardware (`mcycle`) |
| **4** [merge into 2–3] | `mlc_api.h` v1 (configure/manage/monitor, error codes, version check), health task, Python CLI | API unit tests; `mlc stats` shows live counters from the board |
| **5** [trim] | HIL suite: pytest drives the board through the STM32 injector, 0–10 % corruption/drops, checks recovery; results tables; stretch: STM32 as link endpoint + Cortex-M4 vs RISC-V DSP comparison, C++17 wrapper | Throughput vs. error rate, CPU load per task, DSP cycle tables in README |

Each milestone ends with: README section, measurements committed under `results/`, and resume
bullets drafted only from what was built and measured that week.

## 4. Verification strategy

1. **Host unit tests** (Unity, ASan/UBSan) — fastest loop, every module.
2. **Target unit tests** — same tests cross-compiled for rv32imc and run in `qemu-system-riscv32`
   (catches ABI/alignment/integer-width issues the host hides). Exit code via the SiFive test device.
3. **Link simulation** — two protocol endpoints wired through an in-memory channel with a seeded
   fault injector (drop, bit-flip, duplicate, delay). Deterministic, runs in CI.
4. **RTL unit sim** — Icarus, self-checking, with APB protocol assertions.
5. **HIL** — Python host tool against the board, with faults injected on the wire by the STM32
   (rate and seed set from Python). Optional RTL line-fault injector (APB-controlled LFSR bit flips
   on the link RX line) for a hardware angle.

Cycle counts are measured on the FPGA only: QEMU does not model timing.
