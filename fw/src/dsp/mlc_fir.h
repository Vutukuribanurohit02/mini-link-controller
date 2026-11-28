/**
 * @file mlc_fir.h
 * @brief Q15 FIR filter (link equalizer). Two implementations with bit-identical output:
 *   mlc_fir_ref()  - textbook: shift the delay line every sample, one MAC loop.
 *   mlc_fir_fast() - circular delay line stored twice (no shifting, contiguous window), MAC loop
 *                    unrolled by 4, two independent accumulators.
 * Both accumulate exact Q30 products in 64 bits and round once (round-half-up, saturating), so
 * they produce the same bits for the same input; only the cycle count differs.
 */
#ifndef MLC_FIR_H
#define MLC_FIR_H

#include <stddef.h>
#include <stdint.h>

#include "mlc/mlc_status.h"
#include "mlc_q15.h"

#define MLC_FIR_MAX_TAPS  (64U)

typedef struct
{
    const q15_t *coeffs;                  /**< ntaps coefficients, h[0] applies to the newest sample */
    uint32_t     ntaps;
    uint32_t     pos;                     /**< fast: index of the newest sample in the window */
    q15_t        line[2U * MLC_FIR_MAX_TAPS];  /**< ref: ntaps used; fast: mirrored, 2*ntaps used */
} mlc_fir_t;

/** @return MLC_OK, MLC_E_NULL or MLC_E_ARG (ntaps 0 or > MLC_FIR_MAX_TAPS). Clears the history. */
mlc_status_t mlc_fir_init(mlc_fir_t *f, const q15_t *coeffs, uint32_t ntaps);

/** Filter n samples. A filter instance must be used with one implementation only. */
void mlc_fir_ref(mlc_fir_t *f, const q15_t *in, q15_t *out, size_t n);
void mlc_fir_fast(mlc_fir_t *f, const q15_t *in, q15_t *out, size_t n);

#endif /* MLC_FIR_H */
