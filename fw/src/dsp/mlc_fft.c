/**
 * @file mlc_fft.c
 * @brief Q15 radix-2 DIT FFT with 1/2 scaling per stage (see mlc_fft.h).
 *
 * Butterfly, W = cos(2*pi*k/M) - j*sin(2*pi*k/M):
 *   t  = W * b           (Q15 x Q15, rounded back to Q15)
 *   a' = (a + t) / 2     b' = (a - t) / 2     (rounded halving, saturated)
 * With complex input magnitude <= 1 no value saturates.
 */
#include <stddef.h>

#include "mlc_fft.h"
#include "mlc_fft_tables.h"

static inline int32_t mul_round(int32_t x)
{
    return (x + 16384) >> 15;
}

/*
 * x / 2 with round-half-to-even. A plain >> 1 floors every odd value (-0.5 LSB bias per stage),
 * (x + 1) >> 1 rounds every one up (+0.5); ties to even cancel out over many butterflies.
 */
static inline int32_t half(int32_t x)
{
    const int32_t r = x >> 1;
    return r + ((x & r) & 1);
}

static inline void butterfly(q15_t *re, q15_t *im, uint32_t a, uint32_t b, int32_t c, int32_t s)
{
    const int32_t br = re[b];
    const int32_t bi = im[b];
    const int32_t tr = mul_round((c * br) + (s * bi));
    const int32_t ti = mul_round((c * bi) - (s * br));
    const int32_t ar = re[a];
    const int32_t ai = im[a];
    re[a] = mlc_q15_sat(half(ar + tr));
    im[a] = mlc_q15_sat(half(ai + ti));
    re[b] = mlc_q15_sat(half(ar - tr));
    im[b] = mlc_q15_sat(half(ai - ti));
}

static mlc_status_t check(const q15_t *re, const q15_t *im, uint32_t log2n)
{
    mlc_status_t st = MLC_OK;
    if ((re == NULL) || (im == NULL))
    {
        st = MLC_E_NULL;
    }
    else if ((log2n < 4U) || (log2n > MLC_FFT_MAX_LOG2))
    {
        st = MLC_E_ARG;
    }
    else
    {
        /* ok */
    }
    return st;
}

static void swap(q15_t *re, q15_t *im, uint32_t i, uint32_t j)
{
    const q15_t r = re[i];
    const q15_t m = im[i];
    re[i] = re[j];
    im[i] = im[j];
    re[j] = r;
    im[j] = m;
}

/* ------------------------------------------------------------------ reference */
mlc_status_t mlc_fft_ref(q15_t *re, q15_t *im, uint32_t log2n)
{
    const mlc_status_t st = check(re, im, log2n);
    if (st == MLC_OK)
    {
        const uint32_t n = 1U << log2n;

        for (uint32_t i = 0U; i < n; i++)
        {
            uint32_t j = 0U;
            uint32_t v = i;
            for (uint32_t b = 0U; b < log2n; b++)
            {
                j = (j << 1) | (v & 1U);
                v >>= 1;
            }
            if (j > i)
            {
                swap(re, im, i, j);
            }
        }

        for (uint32_t h = 1U; h < n; h <<= 1)
        {
            const uint32_t step = MLC_FFT_MAX_N / (2U * h);
            for (uint32_t start = 0U; start < n; start += 2U * h)
            {
                for (uint32_t k = 0U; k < h; k++)
                {
                    butterfly(re, im, start + k, start + k + h,
                              mlc_fft_cos[k * step], mlc_fft_sin[k * step]);
                }
            }
        }
    }
    return st;
}

/* ------------------------------------------------------------------ optimised */
mlc_status_t mlc_fft_fast(q15_t *re, q15_t *im, uint32_t log2n)
{
    const mlc_status_t st = check(re, im, log2n);
    if (st == MLC_OK)
    {
        const uint32_t n     = 1U << log2n;
        const uint32_t shift = MLC_FFT_MAX_LOG2 - log2n;

        for (uint32_t i = 0U; i < n; i++)
        {
            const uint32_t j = (uint32_t)mlc_fft_bitrev256[i] >> shift;
            if (j > i)
            {
                swap(re, im, i, j);
            }
        }

        /* stage 1: every twiddle is W^0 = 1, no multiplies */
        for (uint32_t a = 0U; a < n; a += 2U)
        {
            const int32_t ar = re[a];
            const int32_t ai = im[a];
            const int32_t br = re[a + 1U];
            const int32_t bi = im[a + 1U];
            re[a]      = (q15_t)half(ar + br);
            im[a]      = (q15_t)half(ai + bi);
            re[a + 1U] = (q15_t)half(ar - br);
            im[a + 1U] = (q15_t)half(ai - bi);
        }

        /* later stages: twiddle loaded once per k (outer), groups inner; k = 0 without multiplies */
        for (uint32_t h = 2U; h < n; h <<= 1)
        {
            const uint32_t span = 2U * h;
            const uint32_t step = MLC_FFT_MAX_N / span;

            for (uint32_t a = 0U; a < n; a += span)
            {
                const uint32_t b  = a + h;
                const int32_t  ar = re[a];
                const int32_t  ai = im[a];
                const int32_t  br = re[b];
                const int32_t  bi = im[b];
                re[a] = mlc_q15_sat(half(ar + br));
                im[a] = mlc_q15_sat(half(ai + bi));
                re[b] = mlc_q15_sat(half(ar - br));
                im[b] = mlc_q15_sat(half(ai - bi));
            }
            for (uint32_t k = 1U; k < h; k++)
            {
                const int32_t c = mlc_fft_cos[k * step];
                const int32_t s = mlc_fft_sin[k * step];
                for (uint32_t a = k; a < n; a += span)
                {
                    butterfly(re, im, a, a + h, c, s);
                }
            }
        }
    }
    return st;
}
