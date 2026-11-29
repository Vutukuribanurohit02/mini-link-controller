# Week 6 — firmware update over the link (board results)

Setup: Nexys A7-100T running the Mini Link Controller firmware (link mode, API 1.1.0), laptop →
STM32 bridge (COM4) → UART at 625 kbaud. Two builds of the same firmware with different ids:
`neorv32_exe.bin` (id `0x24fa91aa`, the git hash) and `neorv32_exe_v2.bin` (id `0xb0b00002`).
Command: `py -m mlc_host.cli update --port COM4 --image <file> [--flip-ppm N]`.

| Run | Image | Line | Transfer | Retries | End to end | Result |
|---|---|---|---|---|---|---|
| 1 | 0x24fa91aa → 0xb0b00002 | clean | 60,176 B in 1.6 s (36.8 kB/s, 251 chunks) | 0 | 2.1 s | PASS |
| 2 | 0xb0b00002 → 0x24fa91aa | 2000 ppm injected bit flips (0.2 %) | 60,176 B in 25.8 s (2.3 kB/s, 251 chunks) | 157 | 26.3 s | PASS |

In both runs the board:
1. accepted UPDATE(size, CRC-32) on the management channel and acknowledged it
2. handed over to the RAM-resident loader (console: `update: 60176 bytes, crc32 0x… - handing over to the loader`)
3. wrote instruction memory, checked the CRC-32 of what it wrote, and started the new image
4. rebooted into link mode by itself (console: `boot : started by the update loader - link mode on`)

The host reconnected and read the new firmware id over the link. Under 0.2 % bit flips, every
corrupted chunk was caught by the per-chunk CRC-16 and resent (157 retries), and the final
CRC-32 check still passed. No USB upload or reset button was used for either update.

Screenshots: [CLI](../docs/media/week6_update_cli.png),
[board console](../docs/media/week6_update_console.png).
