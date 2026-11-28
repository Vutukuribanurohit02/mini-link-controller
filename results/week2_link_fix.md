# Week 2 — fixing the link bottleneck (before / after on hardware)

Profiling ([week2_profile.md](week2_profile.md)) showed the FPGA CPU at 100 % during link runs,
about half of it in the UART interrupt (one interrupt per received byte) and much of the rest in
bitwise CRC. Three changes (commit `68b5e10`), measured 2026-11-28 on the same setup
(laptop → STM32 bridge → FPGA echo app, 625 kbaud, 64-byte payloads, window 8):

1. **Table-driven CRC-16/32** (256-entry tables; bitwise kept as the tested reference).
   72-byte frame CRC-16: 19,315 → 2,936 cycles (×6.5).
2. **RX interrupt threshold 8** instead of 1; bytes left below the threshold are drained by the
   reader (`uart_v2_read`) in task context, so no hardware RX timeout is needed. Console key `r`
   selects 1/4/8/12 for A/B runs on the same firmware.
3. **Batched TX refill**: one stream-buffer call per FIFO refill instead of one per byte.

## Window 8, 5,000 messages, no faults

| Firmware | Goodput | % of line | RTT avg | FPGA interrupts | FPGA CPU (isr / link) |
|---|---|---|---|---|---|
| Before (bitwise CRC, threshold 1) | 32.0 kB/s | 51.2 % | 15.8 ms | ~0.8 per byte | 100 % (48 % / 97 %) |
| Table CRC + TX batch, threshold 1 (`r` A/B) | 40.3 kB/s | 64.5 % | 12.5 ms | 361,984 | 100 % (50–54 % / 84–92 %) |
| **All three, threshold 8** | **46.7 kB/s** | **74.7 %** | **10.7 ms** | **25,220 (14× fewer)** | 96–98 % (7 % / 33 %) |

**+46 % goodput, 0 errors.** With one DATA and one ACK frame in each direction per message the
protocol ceiling on this wire is ~49.6 kB/s (79 %); the link now runs at 94 % of it. Of the
+14.7 kB/s, CRC + TX batching gave +8.3 and the RX threshold +6.4.

The CPU still reads ~97 % busy, but only 7 % is the ISR: with data always arriving, the link task
no longer blocks between chunks and polls the stream buffer continuously, which the idle-time
measurement counts as busy. At window 1 (lower load) it reads 46–54 % with the ISR at 2–3 %.

## Full sweep after the fix (1,000 messages per row, 0 errors in all 24 runs)

| Window | Clean before → after | 0.1 % bit flips before → after | 0.1 % byte drops before → after |
|---|---|---|---|
| 1 | 19.4 → 21.9 kB/s | 10.9 → 11.9 | 10.8 → 12.4 |
| 2 | 30.1 → 41.0 | 11.9 → 13.4 | 13.8 → 14.6 |
| 3 | 31.9 → 46.2 | 16.8 → 17.4 | 19.4 → 25.7 |
| 4 | 32.1 → 46.7 | 14.7 → 20.1 | 13.6 → 18.9 |
| 5 | 32.1 → 46.6 | 14.2 → 18.4 | 16.4 → 23.3 |
| 6 | 32.2 → 46.6 | 13.5 → 15.8 | 17.6 → 18.1 |
| 7 | 32.0 → 46.6 | 11.3 → 14.2 | 16.1 → 16.9 |
| 8 | 32.0 → 46.5 | 13.7 → 17.6 | 15.9 → 16.1 |

Clean goodput now saturates at window 3 (46.2 kB/s) instead of hitting the CPU wall at 32 kB/s.
Under faults Go-Back-N still pays for every loss with a full window of retransmissions
(W=8: 530 retransmissions for 236 injected flips), so the fault rows gain less; the best window
under 0.1 % flips moved from 3 to 4. That retransmission cost is the remaining case for
selective repeat.

![Sweep after the fix](../docs/media/week2_fix_sweep.png)

![FPGA CPU lines: threshold 1 vs 8](../docs/media/week2_fix_cpu.png)
