# Selective repeat on the board

Run on 2026-11-28 with `mlc hil` (8 cases, 5 s each, seed 11) on the same firmware (API 1.1),
the same bridge faults and the same cases. Only the session mode and the windows change; the
laptop picks the mode in the CTRL RESET. Goodput counts the 59 payload bytes of each 64-byte
message.

| case | Go-Back-N, W=8 | Selective repeat, W=8 | Selective repeat, W=16 | SR W=16 vs GBN |
|---|---|---|---|---|
| clean | 43.3 kB/s | 42.2 kB/s | 43.9 kB/s | ×1.0 |
| bit flips 0.1 % | 12.2 kB/s | 33.1 kB/s | 32.5 kB/s | **×2.7** |
| bit flips 0.3 % | 2.7 kB/s | 18.9 kB/s | 21.0 kB/s | **×7.8** |
| byte drops 0.1 % | 15.3 kB/s | 29.3 kB/s | 32.8 kB/s | **×2.1** |
| flips + drops 0.2 %, board window 2 | 2.5 kB/s | 10.3 kB/s | 11.0 kB/s | **×4.4** |
| live window change under 0.05 % flips | 20.0 kB/s | 33.6 kB/s | 34.0 kB/s | ×1.7 |
| recovery after faults | 43.2 kB/s | 42.2 kB/s | 43.9 kB/s | ×1.0 |
| fresh session mid-test | 43.2 kB/s | 42.2 kB/s | 44.0 kB/s | ×1.0 |
| **all 8 cases** | PASS, 15,795 msgs | PASS, 21,509 msgs | PASS, 22,474 msgs | 0 lost / corrupt / reordered in all three runs |

Retransmissions for the same faults, 0.1 % bit flips case:

| | board resends | laptop resends | bad frames at the board | resends per bad frame |
|---|---|---|---|---|
| Go-Back-N W=8 | 638 | 738 | 160 | 4.0 |
| Selective repeat W=8 | 251 | 281 | 260 | 1.0 |
| Selective repeat W=16 | 358 | 339 | 267 | 1.3 |

- **Clean-line speed is unchanged.** It is still limited by the 625 kbaud line, and SR's extra
  SACK bytes cost nothing measurable.
- **Under errors, Go-Back-N loses most of its throughput to whole-window resends and timeouts.**
  SR resends roughly one frame per error, so it keeps 75 % (0.1 % flips) and 48 % (0.3 % flips)
  of the clean goodput, against 28 % and 6 % for Go-Back-N.
- **The board-measured gain is larger than the simulator's** (0.1 % flips: ×2.7 on the board vs
  ×1.4 in [link_sim_sr.md](link_sim_sr.md)). On the board, a Go-Back-N timeout costs the fixed
  100–150 ms RTO plus USB latency. SR's adaptive RTO follows the measured RTT and its SACK-driven
  resends avoid most timeouts.
- **Health verdicts still match the faults** in every run: UP when clean, DEGRADED under every
  fault case.

![HIL: Go-Back-N vs selective repeat](../docs/media/week6_hil_gbn_vs_sr.png)

## Live dashboard on the board

`mlc dashboard --port COM4 --arq sr --host-window 16`. The health bar turned DEGRADED during the
fault burst and returned to UP. The charts show the bit flips, the bad-frame and retransmit
spike, and the flow-control events, with 0 messages lost.

![Dashboard on the board](../docs/media/week6_dashboard_board.png)
