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

## Where the remaining cycles go (software-only versions)

CPI is 3.1–3.6: the core is a small multi-cycle RV32 and every 64-bit accumulate is two 32-bit
adds with carry. The FFT gain is small because the radix-2 butterfly itself (4 multiplies, rounding,
saturation) dominates; the remaining candidates are a 32-bit accumulator where the headroom
analysis allows it, radix-4 stages, and dropping the saturation checks that cannot trigger with
the 1/2 scaling.

## Custom instructions: Q15 DSP unit in the CPU (hardware/software co-design)

The NEORV32 CFU slot now holds `hw/rtl/mlc_cfu_dsp.vhd`: `cmul` (packed Q15 complex multiply),
`hadd`/`hsub` (packed halving add/sub, round-half-to-even) and `dmac` (two 16×16 MACs into a
32-bit accumulator, R4-type). 3-stage pipeline, products on DSP48s. Kernels: `fw/src/dsp/mlc_dsp_x.c`.
Implementation with the unit: **timing met at 100 MHz, WNS +0.755 ns** (was +0.835 ns), DRC 0 errors.

Measured on the board 2026-11-28 (same benchmark, key `d`):

    xdsp    custom instructions vs C model: 100000 vectors, 0 mismatches
    fir     ref  1375457 cyc (2686 per sample, CPI 3.6)  x1.0
    fir     fast 553774 cyc (1081 per sample, CPI 3.2)  x2.5
    fir     xdsp 317428 cyc (619 per sample, CPI 3.8)  x4.3
    fir     ref/fast/xdsp bit-exact, SNR vs NumPy 90.6 dB
    fft64   ref  52123 cyc   x1.0  |  fast 39083 cyc  x1.3  |  xdsp 13695 cyc  x3.8
    fft256  ref  269137 cyc  x1.0  |  fast 204079 cyc x1.3  |  xdsp 66733 cyc  x4.0
    fft     xdsp == fast: bit-exact; fft256 SNR vs NumPy: ref 63.4 dB, xdsp 63.8 dB
    dsp bench: PASS

| Kernel | Reference C | Optimised C | Custom instructions | Accuracy |
|---|---|---|---|---|
| FIR 31 taps | 2,686 cyc/sample | 1,081 (×2.5) | **619 (×4.3)** | all three bit-identical, 90.6 dB |
| FFT 64 | 52,123 cyc | 39,083 (×1.3) | **13,695 (×3.8)** | xdsp bit-identical to optimised C |
| FFT 256 | 269,137 cyc | 204,079 (×1.3) | **66,733 (×4.0)** | 63.8 dB vs NumPy |

At 100 MHz: FIR ~162 k samples/s (was 37 k), FFT256 0.67 ms (was 2.69 ms). Board cycle counts
match the full-system RTL simulation within 0.5 % (FIR 619 vs 622, FFT256 66,733 vs 66,732).
(The reference/fast numbers shifted by a few cycles from the first table because the code moved
in memory; the ratios are unchanged.)

### Verification of the unit

| Level | What | Result |
|---|---|---|
| C model | `fw/src/dsp/mlc_xdsp.h`, corner tests on host + RV32 QEMU | pass |
| Kernels on the model | FIR bit-exact to reference for all 1–64 taps; FFT bit-exact to optimised C for 16–256 points | pass |
| RTL (GHDL) | 24,000 vectors from the C model, exhaustive corner pairs + random | 0 mismatches; 4 of 5 planted RTL bugs caught (5th equivalent) |
| Netlist | same vectors on the GHDL→Verilog netlist (Icarus) | 0 mismatches |
| Full-system sim | firmware on the RTL SoC: 400 operands vs model, all kernels | PASS |
| Board | 100,000 random/corner operands vs model, all kernels | 0 mismatches, PASS |

The netlist level found a real problem: the first version of the unit passed its VHDL testbench
but the GHDL-synthesised netlist (what the SoC simulation runs) gave 14,903 wrong results out of
24,000 — the converter did not keep the VHDL meaning of integer compares on signed values and of
`shift_right` inside functions. The saturation and halving were rewritten as explicit sign-bit
logic; both levels now pass and CI runs both.

![Custom-instruction benchmark on the board](../docs/media/week3_xdsp_bench.png)

![DSP benchmark on the board](../docs/media/week3_dsp_bench.png)
