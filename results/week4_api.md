# Week 4: customer API, link health and the `mlc` CLI

## What was built

| Part | Files | Notes |
|---|---|---|
| Public C API v1.0.0 | `fw/include/mlc/mlc_api.h`, `fw/src/api/mlc_api.c` | caller-allocated handle (3,168 B on RV32), platform port (tx, ms clock, lock), configure / data / monitor calls, status codes, major-version check |
| Health monitor | `mlc_poll()` | 500 ms keepalives; DOWN after 2 s without a valid frame; DEGRADED above 1 % bad frames, 5 % retransmissions or any receive-queue drop per 1 s period |
| Session reset | `mlc_link_send_reset()` (C), `Link.send_reset()` (Python) | CTRL RESET / RESET_ACK: both sequence numbers restart at 0, so each CLI run can connect without a manual restart on the board |
| Management protocol + device app | `fw/include/mlc/mlc_mgmt.h`, `fw/src/api/mlc_mgmt.c` | channel byte (0 data, 1 management); version, paged stats, health, get/set config, reset stats |
| Firmware | `fw/app/boot/main.c` | link mode runs through the API and the device app; a static FreeRTOS mutex guards the handle |
| Host | `host/mlc_host/mgmt.py`, `cli.py` 0.4.0 | `mlc status / health [--watch --load] / config / stats [--reset] / version` |

Code size on RV32IMC (API + management, `riscv-none-elf-gcc` 14.2): 3,799 bytes at `-Os`, 4,779 bytes at `-O2`.

## Verification before the board

| Level | Test | Result |
|---|---|---|
| Host (ASan/UBSan) | `test_api`: 13 Unity tests (error paths, ordering, keepalive/DOWN/recovery, DEGRADED under bit errors, queue overflow, live window change, every management op, device app with window 2, lock balance) | 13/13 pass; all 6 suites pass |
| RV32 under QEMU | same 6 suites, cross-compiled | 6/6 pass |
| Python vs C | differential fuzz, 40 seeds: keepalives, RESET and RESET_ACK added, byte-identical wire output and identical 20 counters | pass |
| Python vs C | fresh host reconnects to a device after 300 messages | pass |
| Python vs C device app | `Endpoint` and every CLI command against `mlc_api` + `mlc_mgmt` built as a shared library, behind the bridge model; includes 0.2 % bit flips + 0.1 % drops | 74/74 host tests pass |
| Static analysis | cppcheck + MISRA addon | clean; new deviation 11.5 documented |
| Full-system sim | RESET + 3 data messages + VERSION request into the SoC in link mode | SOC PASS, LINK PASS |

### Full-system simulation

The firmware ran on the simulated NEORV32 + UART v2 SoC (GHDL netlist in Icarus), with no
board involved. The testbench sent a CTRL RESET, three data-channel messages and one VERSION
request. Console:

    link mode: ok (API 1.0.0, window 8, crc16, rto 100 ms, keepalive 500 ms, echo + mgmt app)
    [link] UP deliv=4 echoed=3 mgmt=1 retx=0 crc=0 ooo=0 dup=0 nack=0/0 to=0 drop=0 ka=1/1 | ...
    SOC PASS
    link check: 208 bytes from FPGA, 9 frames, 0 bad, reset ack 1, acked 4/4, echoed 3/3,
                mgmt VERSION reply ok, keepalives 0 -> LINK PASS

`ka=1/1` counts the RESET received and the RESET_ACK sent. The 4 ms test window is shorter than
the 500 ms keepalive interval, so no keepalive appears. The wire test passed in 4 ms, the same as
before. The DSP bench cycle counts are unchanged.

### Driver fix found by the simulation

With the Week 4 firmware, the simulated wire test took 54 ms instead of 4 ms. The bytes were
all correct, but one read waited for its full 50 ms timeout.

The cause is in the driver. The UART interrupt fires only when 8 bytes are waiting, and the
UART has no RX timeout. When the reader drained part of a burst before blocking, the last few
bytes sat in the FIFO below the threshold and raised no interrupt. They were collected only
when the read timed out.

The new firmware changed the code timing enough to expose this. The Week 2 firmware happened to
line up with the 8-byte boundaries.

`uart_v2_read` now waits in one-tick slices and drains the FIFO after each one. A tail is
therefore picked up within 1 ms, and a non-blocking read behaves as before.

## On the board (first run, 2026-11-28)

| Check | Result |
|---|---|
| `status` | API 1.0.0, window 8, health UP |
| `config --window 4` / `--window 9` | applied / refused with `E_ARG`, window stays 4 |
| `health --watch 20 --load` | about 1,470 frames/s per second-period, 0 bad frames, RTT 5 ms, UP for all 20 s; bridge 1.18 MB each way with 0 flips / drops / overruns |
| No laptop connected | board goes from UP to DOWN after about 2 s, sends 2 keepalives per second |
| 0.3 % injected bit flips | DEGRADED in every period (12 - 33 % bad frames); back to UP with 0 errors once faults are off |
| New session per CLI run | 5+ separate runs with no restart of link mode on the board |

| Wire pull (FPGA TX → STM32 D0 removed) | board: DOWN after about 2 s (keepalives sent, none heard); laptop: `no answer from the board`; wire back: UP again, 0 bad frames |
| Regression: `link --window 8 --msgs 5000` | 46.9 kB/s, 75.0 % of line, 0 errors, 0 retransmits, RTT 10.7 ms (Week 2 fix: 46.7 kB/s), twice |

![CLI config and health](../docs/media/week4_cli_config_health.png)
![Board DOWN when the wire is pulled](../docs/media/week4_wire_pull_down.png)

### Bug found on the board: messages lost behind a full receive queue

In the fault run, the board reported `drops 2` and `drops 17`. Its 32-message receive queue had
filled while its echo replies were held up behind retransmissions. The link had already ACKed
those messages, so they were lost for good.

**Fix: receive flow control.**
- When the queue is full, the API pauses the link (`mlc_link_set_rx_paused`).
- While paused, in-order DATA is neither delivered nor ACKed. The sender keeps it and retransmits.
- `mlc_recv` un-pauses the link.
- A new counter, `rx_busy`, counts the refused frames.

The C and Python engines are fuzzed against each other with pause toggled at random.

**Tests added:**
- `test_full_queue_pauses_link_without_loss` (Unity): every message arrives in order after the
  reader catches up, with 0 dropped.
- A Python test that reproduces the board scenario: 0.3 % flips, board window 2, host window 8,
  400 messages, every echo checked. Without the fix this test fails (messages lost); with it,
  all 400 messages come back in order.

### After the fix, on the board

The fault run was repeated with the same 0.3 % flips and seed:

| | before | after |
|---|---|---|
| `drops` per 1 s period | 2 and 17 | 0 in every period |
| `msg_dropped` | 76 (lost) | 0 |
| `rx_busy` (frames held back by flow control) | (not implemented) | 5 |

Health stayed DEGRADED at 12–18 % bad frames. Retransmissions were about 1.4 per new frame
(1,432 vs 1,057), which is Go-Back-N's cost under heavy errors.

![Fault run before the fix](../docs/media/week4_faults_old_drops.png)
![Fault run after the fix](../docs/media/week4_faults_fixed.png)
![Link speed after the API layer](../docs/media/week4_link_speed.png)

### Known limits

- Health is judged only by what each end receives. With only the board → laptop wire pulled,
  the board still hears the laptop and reports UP, while the laptop gets no answers.
- A 1 s period in which the link moved only a couple of frames (deep retransmit backoff) is
  reported UP, because there are too few frames to judge. A minimum frame count before UP is a
  possible refinement.
