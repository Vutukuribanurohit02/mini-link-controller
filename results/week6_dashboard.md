# Week 6 — live dashboard on the board

Setup: `py -m mlc_host.cli dashboard --port COM4 --arq sr --host-window 16` (selective repeat,
board window 8, laptop window 16), page at `http://localhost:8765`. The bridge injects bit flips
on both directions; "Traffic on" streams echo messages through the link.

Readings are the dashboard's 1-second samples at the moment of each screenshot.

| Traffic | Injected bit flips | Health | Goodput | Bad frames / retransmitted | RTT | Messages lost |
|---|---|---|---|---|---|---|
| on | none | UP | 37.9 kB/s | 0 % / 0 % | 12 ms | 0 |
| on | 0.1 % | DEGRADED | 29.1 kB/s | 4.2 % / 10.6 % | 10 ms | 0 |
| on | 0.3 % | DEGRADED | 17.4 kB/s | 12.3 % / 28.1 % | 9 ms | 0 |
| on | 1 % | DEGRADED, short "no reply" periods | ~3 kB/s | 41 % / 93 % | 9 ms | 0 |
| off | none (after 1 %) | back to UP | — | 0 % / 0 % | 2 ms | 0 |

Idle link (traffic off, keepalives only): UP with no faults; DEGRADED with short UP periods at
0.1–1 % flips; 0 lost.

## Bug found on the board and fixed

At 1 % bit flips a management reply (GET_HEALTH, op 0x03) timed out. The monitor thread ended on
that exception, so the page froze and its buttons did nothing. Now a timed-out period is drawn as
a grey "no reply" block, button commands keep being applied, and sampling resumes when the line
clears (the 1 % → no faults run above). A twin test reproduces it (2 % flips, then recovery) and
fails on the old code. A second fix makes a new dashboard refuse to start while an old one still
holds the port: on Windows, `SO_REUSEADDR` had let the browser keep talking to the stale one.

Screenshots: [clean](../docs/media/week6_dashboard_clean.png),
[0.1 %](../docs/media/week6_dashboard_flips_0p1.png),
[0.3 %](../docs/media/week6_dashboard_flips_0p3.png),
[1 %](../docs/media/week6_dashboard_flips_1pct.png),
[recovery](../docs/media/week6_dashboard_recovery.png),
idle at [0.1 %](../docs/media/week6_dashboard_idle_0p1.png) /
[0.3 %](../docs/media/week6_dashboard_idle_0p3.png) /
[1 %](../docs/media/week6_dashboard_idle_1pct.png).
