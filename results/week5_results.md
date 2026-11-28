# Week 5: hardware-in-the-loop suite on the board

Run on 2026-11-28 with `py -m mlc_host.cli hil --port COM4 --out ..\results\week5_hil.md`. The
setup was laptop → STM32 bridge (seeded fault injector, seed 11) → Nexys A7 running the Week 4
firmware, at 625 kbaud. Each case ran 5 s. Goodput counts the 59 payload bytes after the channel
and index bytes (64-byte messages).

| case | flips/drops ppm | board window | messages | goodput | lost | corrupt | order | board drops | injected flips/drops | board retx | host retx | board CRC | rx busy | health | result |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| clean | 0/0 | 8 | 3673 | 43.3 kB/s | 0 | 0 | 0 | 0 | 0/0 | 0 | 0 | 0 | 0 | UP 0.00 % (exp. UP) | PASS |
| bit flips 0.1 % | 1000/0 | 8 | 1249 | 13.5 kB/s | 0 | 0 | 0 | 0 | 283/0 | 592 | 725 | 159 | 6 | DEGRADED 5.89 % | PASS |
| bit flips 0.3 % | 3000/0 | 8 | 394 | 4.5 kB/s | 0 | 0 | 0 | 0 | 477/0 | 618 | 712 | 245 | 4 | DEGRADED 15.17 % (exp. DEGRADED) | PASS |
| byte drops 0.1 % | 0/1000 | 8 | 1432 | 16.7 kB/s | 0 | 0 | 0 | 0 | 0/338 | 708 | 746 | 161 | 5 | DEGRADED 6.04 % | PASS |
| flips + drops, board window 2 | 2000/2000 | 2 | 232 | 2.5 kB/s | 0 | 0 | 0 | 0 | 181/195 | 148 | 568 | 229 | 2 | DEGRADED 28.00 % | PASS |
| live window change 8-2-8 | 500/0 | 8 | 1671 | 19.5 kB/s | 0 | 0 | 0 | 0 | 203/0 | 440 | 994 | 110 | 61 | DEGRADED 2.44 % | PASS |
| recovery after faults | 0/0 | 8 | 3673 | 43.2 kB/s | 0 | 0 | 0 | 0 | 0/0 | 0 | 0 | 0 | 0 | UP 0.00 % (exp. UP) | PASS |
| fresh session mid-test | 0/0 | 8 | 3672 | 43.3 kB/s | 0 | 0 | 0 | 0 | 0/0 | 0 | 0 | 0 | 0 | UP 0.00 % (exp. UP) | PASS |

**HIL PASS: 8/8 cases, 15,996 messages, 1,677 injected faults, 0 lost/corrupt/reordered/dropped.**

![HIL run](../docs/media/week5_hil_pass.png)
![Board console during the run](../docs/media/week5_hil_board_console.png)

## What it shows

- **Delivery holds under every fault mix:** 0 lost, corrupted or reordered messages, and 0
  receive-queue drops on the board, across 1,677 injected bit flips and byte drops.
- **Flow control works on hardware.** It held frames back (`rx busy`) in all six fault cases,
  61 times during the live window change. No message was dropped in any of them.
- **The health verdicts match the injected conditions:** UP when clean, DEGRADED under every
  fault case, and UP again as soon as faults stop. The recovery case ran at 43.2 kB/s, the same
  as the clean case.
- **Reconfiguration and reconnection are safe under traffic.** The board's window changed
  8 → 2 → 8 mid-stream, and a new session started mid-test, both with 0 loss.
- **The cost of Go-Back-N is now measured:**
  - 0.1 % bit flips cut goodput from 43.3 to 13.5 kB/s (−69 %).
  - 0.3 % flips cut it to 4.5 kB/s (−90 %).
  - Each CRC failure makes the sender resend the whole window: 592 board retransmissions for
    159 bad frames, about 3.7 per error.

  Selective repeat would resend only the damaged frame. This is the main argument for the
  optional protocol upgrade.

## Same suite in CI

`host/tests/test_hil.py` runs the identical runner and checks against a software twin: the
bridge model with seeded flips, drops and counters, wired to the real C device code. Three
mutation tests plant a lost, corrupted or duplicated message between the link and the checker;
each must make the run FAIL, which shows the checker can catch these faults.
