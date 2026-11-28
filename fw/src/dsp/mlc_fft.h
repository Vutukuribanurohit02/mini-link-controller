/**
 * @file mlc_fft.h
 * @brief In-place radix-2 decimation-in-time FFT on Q15 complex data, 16..256 points.
 *
 * Every stage scales by 1/2 so nothing can overflow: the output is DFT(x) / N.
 *   mlc_fft_ref()  - textbook: bit reversal computed per index, twiddle multiply in every
 *                    butterfly (including W^0 = 1), stride into the twiddle table.
 *   mlc_fft_fast() - bit-reversal swaps from a precomputed 256-point table, the first stage done
 *                    without multiplies (all twiddles are 1), W^0 butterflies without multiplies
 *                    in later stages, pointer-walking inner loops.
 * The fast version skips the lossy multiply by 32767/32768 for W^0, so the two differ by a few
 * LSBs; both are checked against a floating-point reference (tests/unit/test_dsp.c).
 */
#ifndef MLC_FFT_H
#define MLC_FFT_H

#include <stdint.h>

#include "mlc/mlc_status.h"
#include "mlc_q15.h"

#define MLC_FFT_MAX_LOG2  (8U)
#define MLC_FFT_MAX_N     (256U)       /* 2^MLC_FFT_MAX_LOG2 */

/** @return MLC_OK, MLC_E_NULL, or MLC_E_ARG if log2n is outside 4..8. */
mlc_status_t mlc_fft_ref(q15_t *re, q15_t *im, uint32_t log2n);
mlc_status_t mlc_fft_fast(q15_t *re, q15_t *im, uint32_t log2n);

#endif /* MLC_FFT_H */
