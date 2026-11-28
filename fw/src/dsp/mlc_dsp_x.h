/**
 * @file mlc_dsp_x.h
 * @brief FIR and FFT on the Q15 DSP custom instructions (mlc_xdsp.h).
 *
 * mlc_fir_x_*: same filter as mlc_fir_ref/mlc_fir_fast and bit-identical to them, using dmac
 *   (two taps per instruction, 32-bit accumulator). The 32-bit accumulator is exact only if
 *   sum|h[k]| <= 65535 (then |acc| < 2^31 for any input); init rejects other coefficient sets
 *   with MLC_E_ARG (use mlc_fir_fast for those).
 * mlc_fft_x: same algorithm and results as mlc_fft_fast on interleaved complex data
 *   (one uint32 per point: low half = real, high half = imaginary), using cmul/hadd/hsub.
 *   Input magnitude must be <= 1 (as for the other FFTs).
 */
#ifndef MLC_DSP_X_H
#define MLC_DSP_X_H

#include <stddef.h>
#include <stdint.h>

#include "mlc/mlc_status.h"
#include "mlc_fir.h"
#include "mlc_q15.h"

typedef union
{
    uint32_t w[MLC_FIR_MAX_TAPS + 1U];
    q15_t    s[2U * (MLC_FIR_MAX_TAPS + 1U)];
} mlc_fir_x_line_t;

typedef struct
{
    uint32_t         ntaps;
    uint32_t         npairs;                         /**< ceil(ntaps / 2) */
    uint32_t         pos;                            /**< ring index of the newest sample */
    uint32_t         h2[MLC_FIR_MAX_TAPS / 2U];      /**< packed coefficient pairs, zero padded */
    mlc_fir_x_line_t a;                              /**< mirrored ring, a.s[i] = sample */
    mlc_fir_x_line_t b;                              /**< b.s[i] = a.s[i + 1]: odd window starts */
} mlc_fir_x_t;

mlc_status_t mlc_fir_x_init(mlc_fir_x_t *f, const q15_t *coeffs, uint32_t ntaps);
void         mlc_fir_x(mlc_fir_x_t *f, const q15_t *in, q15_t *out, size_t n);

mlc_status_t mlc_fft_x(uint32_t *x, uint32_t log2n);

#endif /* MLC_DSP_X_H */
