# Week 2 — Go-Back-N link on hardware

Measured 2026-11-28. Laptop (Python endpoint `mlc_host.link`, RTO 150 ms) → ST-LINK virtual COM
(921600) → STM32 bridge / fault injector → 625 kbaud → FPGA (C endpoint `fw/src/link` on NEORV32 +
UART v2, window 8, RTO 100 ms, echo app) → back. 64-byte payloads, CRC-16. Every echoed payload
is compared with what was sent; "% of line" = payload goodput / 62,500 B/s. Faults are injected
by the STM32 on every byte in both directions (seeded). Command:

    mlc link --port COM4 --sweep --msgs 1000 --faults 0/0 1000/0 0/1000

| window | faults (flip/drop ppm) | messages | payload | time | goodput | % of line | errors | retx | CRC fails | timeouts | NACKs | RTT avg | injected flips/drops |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| 1 | 0/0 | 1000 | 64000 B | 3.30 s | 19.4 kB/s | 31.0 % | 0 | 0 | 0 | 0 | 0 | 3.3 ms | 0/0 |
| 2 | 0/0 | 1000 | 64000 B | 2.13 s | 30.1 kB/s | 48.1 % | 0 | 0 | 0 | 0 | 0 | 4.1 ms | 0/0 |
| 3 | 0/0 | 1000 | 64000 B | 2.01 s | 31.9 kB/s | 51.0 % | 0 | 0 | 0 | 0 | 0 | 5.9 ms | 0/0 |
| 4 | 0/0 | 1000 | 64000 B | 2.00 s | 32.1 kB/s | 51.3 % | 0 | 0 | 0 | 0 | 0 | 7.8 ms | 0/0 |
| 5 | 0/0 | 1000 | 64000 B | 2.00 s | 32.1 kB/s | 51.3 % | 0 | 0 | 0 | 0 | 0 | 9.8 ms | 0/0 |
| 6 | 0/0 | 1000 | 64000 B | 1.99 s | 32.2 kB/s | 51.5 % | 0 | 0 | 0 | 0 | 0 | 11.7 ms | 0/0 |
| 7 | 0/0 | 1000 | 64000 B | 2.00 s | 32.0 kB/s | 51.3 % | 0 | 0 | 0 | 0 | 0 | 13.8 ms | 0/0 |
| 8 | 0/0 | 1000 | 64000 B | 2.00 s | 32.0 kB/s | 51.2 % | 0 | 0 | 0 | 0 | 0 | 15.8 ms | 0/0 |
| 1 | 1000/0 | 1000 | 64000 B | 5.88 s | 10.9 kB/s | 17.4 % | 0 | 88 | 76 | 8 | 80 | 3.4 ms | 170/0 |
| 2 | 1000/0 | 1000 | 64000 B | 5.39 s | 11.9 kB/s | 19.0 % | 0 | 162 | 105 | 6 | 80 | 4.6 ms | 207/0 |
| 3 | 1000/0 | 1000 | 64000 B | 3.80 s | 16.8 kB/s | 26.9 % | 0 | 265 | 122 | 6 | 84 | 6.6 ms | 225/0 |
| 4 | 1000/0 | 1000 | 64000 B | 4.35 s | 14.7 kB/s | 23.6 % | 0 | 365 | 99 | 8 | 86 | 8.6 ms | 222/0 |
| 5 | 1000/0 | 1000 | 64000 B | 4.51 s | 14.2 kB/s | 22.7 % | 0 | 407 | 121 | 6 | 82 | 10.9 ms | 246/0 |
| 6 | 1000/0 | 1000 | 64000 B | 4.72 s | 13.5 kB/s | 21.7 % | 0 | 549 | 128 | 8 | 93 | 13.0 ms | 275/0 |
| 7 | 1000/0 | 1000 | 64000 B | 5.67 s | 11.3 kB/s | 18.1 % | 0 | 639 | 116 | 11 | 91 | 14.3 ms | 256/0 |
| 8 | 1000/0 | 1000 | 64000 B | 4.66 s | 13.7 kB/s | 22.0 % | 0 | 578 | 114 | 11 | 68 | 16.1 ms | 232/0 |
| 1 | 0/1000 | 1000 | 64000 B | 5.91 s | 10.8 kB/s | 17.3 % | 0 | 81 | 71 | 11 | 70 | 3.4 ms | 0/170 |
| 2 | 0/1000 | 1000 | 64000 B | 4.63 s | 13.8 kB/s | 22.1 % | 0 | 161 | 94 | 8 | 75 | 4.5 ms | 0/207 |
| 3 | 0/1000 | 1000 | 64000 B | 3.30 s | 19.4 kB/s | 31.0 % | 0 | 210 | 100 | 3 | 71 | 6.5 ms | 0/214 |
| 4 | 0/1000 | 1000 | 64000 B | 4.71 s | 13.6 kB/s | 21.8 % | 0 | 314 | 90 | 11 | 71 | 8.6 ms | 0/221 |
| 5 | 0/1000 | 1000 | 64000 B | 3.91 s | 16.4 kB/s | 26.2 % | 0 | 365 | 103 | 2 | 76 | 10.9 ms | 0/235 |
| 6 | 0/1000 | 1000 | 64000 B | 3.65 s | 17.6 kB/s | 28.1 % | 0 | 418 | 112 | 2 | 75 | 12.7 ms | 0/271 |
| 7 | 0/1000 | 1000 | 64000 B | 3.98 s | 16.1 kB/s | 25.7 % | 0 | 485 | 93 | 3 | 79 | 14.1 ms | 0/230 |
| 8 | 0/1000 | 1000 | 64000 B | 4.02 s | 15.9 kB/s | 25.5 % | 0 | 531 | 114 | 4 | 71 | 15.3 ms | 0/237 |

Plus a 2,000-message run at window 8, clean: 32.3 kB/s, 0 errors, 0 retransmits.
**26,000 messages (1.66 MB of payload, each echoed back) across all runs: 0 delivered errors**,
including 3,618 injected byte faults (1,833 flips, 1,785 drops).

## What the numbers show

- **Correctness under faults.** Every injected flip or drop was caught (CRC failure, sequence
  gap or timeout) and repaired by retransmission; no run delivered a wrong, missing, duplicate or
  out-of-order payload. Recovery is mostly NACK-driven (68–93 NACKs per run) with few timeouts
  (2–11), so most losses are repaired within one round trip instead of waiting for the 150 ms RTO.
- **Clean goodput plateaus at ~32 kB/s (51 % of the line) from window 3 upward, while the average
  RTT grows linearly with the window (3.3 → 15.8 ms).** Growing delay at constant throughput means
  frames are queueing behind a bottleneck, so above window 3 the limit is not the window/RTT
  product. The FPGA side runs the same line at 96 % in the Week 1 wire tests, and the plain bridge
  echo (no protocol) also stopped at ~33 kB/s, so the bottleneck is on the laptop side of the
  bridge: the pure-Python endpoint or the ST-LINK USB serial path. Which one is the next thing to
  measure.
  **Update after profiling ([week2_profile.md](week2_profile.md)): neither.** The Python endpoint
  uses 16–22 % of a core, the USB path alone runs at 100 % of the line, and the bridge-echo cap
  above came from a host reader bug (fixed). The bottleneck is the FPGA CPU: 100 % busy during a
  link run, ~48 % of it in the per-byte UART interrupt.
- **Go-Back-N's cost under errors is visible.** Retransmissions grow with the window (88 at W=1,
  578 at W=8 for the same flip rate) because one lost frame resends everything behind it. With bit
  flips the best goodput is at W=3 (26.9 %); beyond that the resends eat the gain. This is the
  measured case for selective repeat.

![Sweep output](../docs/media/week2_link_sweep.png)
