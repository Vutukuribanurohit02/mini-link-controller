/**
 * @file mlc_fir.c
 * @brief Q15 FIR, reference and optimised (see mlc_fir.h).
 */
#include "mlc_fir.h"

mlc_status_t mlc_fir_init(mlc_fir_t *f, const q15_t *coeffs, uint32_t ntaps)
{
    mlc_status_t st = MLC_OK;
    if ((f == NULL) || (coeffs == NULL))
    {
        st = MLC_E_NULL;
    }
    else if ((ntaps == 0U) || (ntaps > MLC_FIR_MAX_TAPS))
    {
        st = MLC_E_ARG;
    }
    else
    {
        f->coeffs = coeffs;
        f->ntaps  = ntaps;
        f->pos    = 0U;
        for (uint32_t i = 0U; i < (2U * MLC_FIR_MAX_TAPS); i++)
        {
            f->line[i] = 0;
        }
    }
    return st;
}

/* y[n] = sum_k h[k] * x[n-k];  line[0] = newest sample. */
void mlc_fir_ref(mlc_fir_t *f, const q15_t *in, q15_t *out, size_t n)
{
    if ((f != NULL) && (in != NULL) && (out != NULL))
    {
        for (size_t i = 0U; i < n; i++)
        {
            for (uint32_t k = f->ntaps - 1U; k > 0U; k--)
            {
                f->line[k] = f->line[k - 1U];
            }
            f->line[0] = in[i];

            int64_t acc = 0;
            for (uint32_t k = 0U; k < f->ntaps; k++)
            {
                const int32_t prod = (int32_t)f->coeffs[k] * (int32_t)f->line[k];
                acc += prod;
            }
            out[i] = mlc_q30_to_q15(acc);
        }
    }
}

/*
 * The delay line is a ring of ntaps samples written twice, at p and p + ntaps, so the window
 * newest..oldest is always the contiguous slice line[p .. p + ntaps - 1] (newest first, since p
 * moves downwards). No sample is ever shifted.
 * Each Q15 x Q15 product fits in int32 (|p| <= 2^30); every product is added to a 64-bit
 * accumulator on its own (two products could overflow int32 at -32768 * -32768), so the result
 * is exact and identical to the reference.
 */
void mlc_fir_fast(mlc_fir_t *f, const q15_t *in, q15_t *out, size_t n)
{
    if ((f != NULL) && (in != NULL) && (out != NULL))
    {
        const uint32_t N = f->ntaps;
        const q15_t   *h = f->coeffs;
        uint32_t       p = f->pos;

        for (size_t i = 0U; i < n; i++)
        {
            p = (p == 0U) ? (N - 1U) : (p - 1U);
            f->line[p]     = in[i];
            f->line[p + N] = in[i];

            const q15_t *x = &f->line[p];
            int64_t a0 = 0;
            int64_t a1 = 0;
            uint32_t k = 0U;
            for (; (k + 4U) <= N; k += 4U)
            {
                const int32_t p0 = (int32_t)h[k]      * (int32_t)x[k];
                const int32_t p1 = (int32_t)h[k + 1U] * (int32_t)x[k + 1U];
                const int32_t p2 = (int32_t)h[k + 2U] * (int32_t)x[k + 2U];
                const int32_t p3 = (int32_t)h[k + 3U] * (int32_t)x[k + 3U];
                a0 += p0;
                a1 += p1;
                a0 += p2;
                a1 += p3;
            }
            for (; k < N; k++)
            {
                const int32_t prod = (int32_t)h[k] * (int32_t)x[k];
                a0 += prod;
            }
            out[i] = mlc_q30_to_q15(a0 + a1);
        }
        f->pos = p;
    }
}
