# Selective repeat: simulation results

Produced by `fw/build-host/link_sweep`, the two-endpoint simulator running the C link engine
(`fw/tests/sim`). Each point sends 2000 × 64-byte messages over a 625 kbaud line model with 2 ms
one-way latency and CRC-32. **These are simulation numbers, not board measurements**; the board
runs are in [week6_sr.md](week6_sr.md).

Selective repeat (SR) consists of:
- a receiver that holds out-of-order frames
- SACK bitmaps in every ACK
- a NACK that names the missing frame
- a sender that resends only missing frames, including holes revealed by SACKs
- an adaptive RTO (RFC 6298, with Karn's rule applied to SACKed frames)
- a window of up to 16 frames

### Go-Back-N: goodput (% of 625 kbaud line rate), 64-byte payloads, 2 ms one-way latency, CRC-32

| Channel | W=1 | W=2 | W=4 | W=8 | W=16 | retx/frame (W=16) | errors (all) |
|---|---|---|---|---|---|---|---|
| clean | 12.9 | 25.8 | 51.6 | 85.7 | 85.7 | 0.000 | 0 |
| BER-ish 1e-4/B | 12.8 | 25.5 | 50.4 | 82.4 | 80.6 | 0.064 | 0 |
| 1e-3/B flips | 11.6 | 22.2 | 37.8 | 49.3 | 38.2 | 1.243 | 0 |
| 1% frame drop | 12.0 | 24.9 | 48.9 | 78.2 | 76.4 | 0.128 | 0 |
| 5% frame drop | 9.1 | 20.7 | 39.0 | 56.7 | 47.4 | 0.893 | 0 |
| 1e-3 + 5% drop | 8.3 | 18.4 | 29.6 | 34.4 | 24.3 | 2.428 | 0 |

### Selective repeat: goodput (% of 625 kbaud line rate), 64-byte payloads, 2 ms one-way latency, CRC-32

| Channel | W=1 | W=2 | W=4 | W=8 | W=16 | retx/frame (W=16) | errors (all) |
|---|---|---|---|---|---|---|---|
| clean | 12.9 | 25.8 | 51.6 | 85.7 | 85.7 | 0.000 | 0 |
| BER-ish 1e-4/B | 12.8 | 25.6 | 50.8 | 82.8 | 82.8 | 0.009 | 0 |
| 1e-3/B flips | 11.2 | 22.5 | 39.7 | 60.6 | 67.7 | 0.091 | 0 |
| 1% frame drop | 11.6 | 24.8 | 48.6 | 81.5 | 81.3 | 0.017 | 0 |
| 5% frame drop | 7.7 | 20.2 | 38.6 | 64.4 | 72.5 | 0.061 | 0 |
| 1e-3 + 5% drop | 7.2 | 17.6 | 29.6 | 46.5 | 60.6 | 0.152 | 0 |


### Undetected corruption on a very noisy channel (2% of bytes flipped, W=8, 20000 msgs)

| FCS | frames rejected (CRC) | wrong payloads delivered |
|---|---|---|
| CRC-16 | 129285 | 0 |
| CRC-32 | 130670 | 0 |
