# Week 2 — where the link throughput goes (profiling)

The hardware sweep ([week2_link_hw.md](week2_link_hw.md)) plateaued at ~32 kB/s (51 % of the
625 kbaud line) from window 3 up, with RTT growing ~2.0 ms per extra frame in flight: a stage
that costs ~2 ms per message. Each suspect was tested separately (2026-11-28):

| Suspect | Test | Result | Verdict |
|---|---|---|---|
| Python endpoint CPU | `mlc bench` (no hardware) | 107 µs per message → 9,366 msg/s max | not it |
| Python endpoint CPU | laptop CPU during a link run | 16–22 % of one core | not it |
| ST-LINK USB serial path | raw 1 MiB bridge echo, 1 KiB / 3 KiB in flight | 62.4 / 62.5 kB/s (100 % of line), 0 errors | not it |
| One blocking serial write per frame | batch frames into one write per loop pass | 2.00 → 1.94 writes/msg, 32.0 → 32.0 kB/s | not it |
| **FPGA CPU** | mcycle profiling in the firmware (idle-hook time, cycles in the UART ISR and in link processing) | **cpu=100 %, isr=48 %, link=97 %** during a 20,000-message run | **bottleneck** |

The firmware line captured during the run (Tera Term log; `isr` cycles also fall inside the
`link` window when an interrupt lands during link processing, so the two overlap):

    [link] deliv=5558 echoed=5557 retx=0 crc=0 ooo=0 dup=0 nack=0/0 to=0 drop=0 | ferr=0 ovr=0 | cpu=100% isr=48% link=97%

Only one `[link]` line was printed during the 40 s run: the stats task (priority 2) is
starved by the link task (priority 3) when the CPU is saturated, which is itself a sign of the
saturation. Idle, the same firmware reports cpu=9 % (mostly the 19,200-baud console printf).

![profiling line](../docs/media/week2_profile.png)

## Why

- **Interrupt per received byte.** The RX FIFO threshold is 1, so almost every byte enters the
  FreeRTOS trap handler, the ISR and a stream-buffer call: ~0.7–0.8 interrupts per byte in every
  run so far. The ISR alone is ~48 % of the CPU at ~500 messages/s each way.
- **Bitwise CRC and byte-at-a-time framing on a small core.** The link engine uses the reference
  bitwise CRC-16 (8 shift/XOR steps per byte) and HDLC stuffing/deframing per byte, for the
  received DATA, the ACK it sends, the echoed DATA and the ACK it receives.

## What to change (measured "before" is above)

1. RX threshold > 1 plus the RX-timeout path in the ISR: fewer, larger interrupts.
2. Table-driven CRC-16 (256-entry table) instead of the bitwise reference.
3. Measure cycles per message with each change; the target is the protocol ceiling of
   ~49.6 kB/s (79 %: each message is one DATA and one ACK frame in each direction).
