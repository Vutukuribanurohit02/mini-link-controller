# Week 3 — Q15 DSP on the NEORV32 (rv32imc, 100 MHz)

Measured on the Nexys A7 2026-11-28 with console key `d` (`fw/app/boot/dsp_bench.c`): each kernel
runs with interrupts off, best of 3, cycles from `mcycle`, instructions from `minstret`.
Accuracy is checked on the board against NumPy golden vectors (`fw/tests/dsp/gen_vectors.py`).

    dsp bench: FIR 31 taps x 512 samples, FFT 64/256 (interrupts off, best of 3)
    fir     ref  1391100 cyc (2716 cyc/sample, CPI 3.6)
    fir     fast 546374 cyc (1067 cyc/sample, CPI 3.1)  speed-up x2.5
    fir     fast == ref: bit-exact, SNR vs NumPy 90.6 dB
    fft64   ref  51587 cyc (51587 cyc/fft, CPI 3.4)
    fft64   fast 39742 cyc (39742 cyc/fft, CPI 3.5)  speed-up x1.2
    fft256  ref  266197 cyc (266197 cyc/fft, CPI 3.5)
    fft256  fast 208204 cyc (208204 cyc/fft, CPI 3.6)  speed-up x1.2
    fft256  SNR vs NumPy: ref 63.4 dB, fast 63.8 dB
    dsp bench: PASS

| Kernel | Reference | Optimised | Speed-up | Accuracy (vs NumPy) |
|---|---|---|---|---|
| FIR 31 taps | 2,716 cyc/sample | 1,067 cyc/sample | ×2.5 | bit-exact between versions, 90.6 dB |
| FFT 64 (complex) | 51,587 cyc | 39,742 cyc | ×1.3 | 63+ dB |
| FFT 256 (complex) | 266,197 cyc | 208,204 cyc | ×1.28 | 63.4 / 63.8 dB |

At 100 MHz the optimised FIR sustains ~94 k samples/s and a 256-point FFT takes 2.08 ms.

**Board vs full-system simulation:** the RTL simulation of the same firmware predicted 1,070 FIR
cycles/sample (board 1,067), 39,742 cycles for FFT64 (board identical) and 208,204 for FFT256
(board identical).

## What the optimisations are

- **FIR**: the reference shifts the whole delay line every sample (31 loads + stores) before
  the MAC loop. The optimised version keeps a ring buffer written twice (at `p` and `p+N`), so the
  window is always one contiguous slice and nothing is shifted; the MAC loop is unrolled ×4 with
  two accumulators. Both accumulate exact Q30 products in 64 bits and round once, so the outputs
  are bit-identical.
- **FFT**: bit reversal from a precomputed table, a multiply-free first stage (all twiddles are 1),
  multiply-free W⁰ butterflies in later stages, and twiddles loaded once per index instead of per
  butterfly.
- **Rounding**: per-stage halving uses round-half-to-even. A plain `>> 1` biased every stage by
  −0.5 LSB (60 dB SNR); round-half-to-even gives −0.007 LSB mean error and 63 dB.

## Where the remaining cycles go (next)

CPI is 3.1–3.6: the core is a small multi-cycle RV32 and every 64-bit accumulate is two 32-bit
adds with carry. The FFT gain is small because the radix-2 butterfly itself (4 multiplies, rounding,
saturation) dominates; the remaining candidates are a 32-bit accumulator where the headroom
analysis allows it, radix-4 stages, and dropping the saturation checks that cannot trigger with
the 1/2 scaling.

![DSP benchmark on the board](../docs/media/week3_dsp_bench.png)
