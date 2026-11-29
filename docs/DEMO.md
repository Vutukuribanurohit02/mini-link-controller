# Demo: 2-minute walkthrough

A recording plan for the project video (screen capture plus one short phone clip of the bench).
Each scene lists what to show, the command, and one line of narration. Total about 2:00.

**Before recording**
- Program the FPGA, flash the firmware and press `L` in Tera Term ([hw/BRINGUP.md](../hw/BRINGUP.md)).
- Lay out three windows: Tera Term (left, small), PowerShell (right), browser (full screen when needed).
- Use a large terminal font (16–18 pt) and do a clean run of every command once.
- Recording: Windows Game Bar (Win+Alt+R) or OBS. 1080p, no music needed.

| # | Time | Show | Do | Say (one line) |
|---|---|---|---|---|
| 1 | 0:00–0:12 | Phone clip of the bench | Pan across laptop → STM32 → Nexys A7, point at the jumper wires | "A RISC-V soft core on an FPGA runs my FreeRTOS link firmware; the STM32 in the middle injects faults on the wire." |
| 2 | 0:12–0:25 | PowerShell | `py -m mlc_host.cli status --port COM4` | "The board exposes a versioned C API; the laptop reads its version, configuration, health and counters over the same link." |
| 3 | 0:25–0:55 | Browser | `py -m mlc_host.cli dashboard --port COM4 --arq sr --host-window 16`, click **Traffic: on**, wait 8 s, click **0.3 % bit flips**, wait 10 s, click **no faults** | "Live health: when the bridge flips 0.3 % of the bits the link goes DEGRADED, selective repeat resends only what was lost, nothing is dropped, and it recovers to full speed." |
| 4 | 0:55–1:10 | Tera Term + phone or webcam | Pull the wire from STM32 **D0** for 4 s, push it back | "Pull a wire: the board reports DOWN within two seconds, and UP again when it's back." |
| 5 | 1:10–1:35 | PowerShell | `py -m mlc_host.cli hil --port COM4 --arq sr --host-window 16 --board-window 16` (speed up 4× in editing) | "One command runs eight fault scenarios with pass/fail: 22,000 messages, 3,400 injected faults, zero lost." |
| 6 | 1:35–1:52 | PowerShell + Tera Term | `py -m mlc_host.cli update --port COM4 --image neorv32_exe_v2.bin` | "And new firmware goes over the same link: a loader in RAM writes it, checks its CRC-32 and boots it — the firmware id changes." |
| 7 | 1:52–2:00 | README results table | Scroll to "Results at a glance" | "Selective repeat gives 2.7 to 7.8× the throughput of Go-Back-N under errors. Code and results are on GitHub." |

**Captions to put on screen** (short, bottom third):
- Scene 3: `0.3 % bit flips → DEGRADED · 0 messages lost`
- Scene 5: `HIL 8/8 PASS · 22,474 msgs · 0 lost`
- Scene 7: `SR vs GBN: ×2.7 (0.1 %) · ×7.8 (0.3 %)`

**For LinkedIn:** upload the video natively (not as a link), and in the first line of the post
state the problem and the result: "Built a reliable link controller on a RISC-V FPGA: ×7.8
throughput under bit errors with selective repeat, verified by a hardware-in-the-loop suite."
Link the repository in the first comment.
