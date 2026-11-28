/**
 * @file mlc_dsp_x.c
 * @brief FIR and FFT on the Q15 DSP custom instructions (see mlc_dsp_x.h).
 */
#include <stddef.h>

#include "mlc_dsp_x.h"
#include "mlc_fft.h"
#include "mlc_fft_tables.h"
#include "mlc_xdsp.h"

/* ------------------------------------------------------------------ FIR */
mlc_status_t mlc_fir_x_init(mlc_fir_x_t *f, const q15_t *coeffs, uint32_t ntaps)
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
        uint32_t l1 = 0U;
        for (uint32_t k = 0U; k < ntaps; k++)
        {
            const int32_t h = coeffs[k];
            l1 += (uint32_t)((h < 0) ? -h : h);
        }
        if (l1 > 65535U)
        {
            st = MLC_E_ARG;                  /* 32-bit accumulator could overflow */
        }
        else
        {
            f->ntaps  = ntaps;
            f->npairs = (ntaps + 1U) / 2U;
            f->pos    = 0U;
            for (uint32_t j = 0U; j < (MLC_FIR_MAX_TAPS / 2U); j++)
            {
                const uint32_t k0 = 2U * j;
                const q15_t lo = (k0 < ntaps) ? coeffs[k0] : (q15_t)0;
                const q15_t hi = ((k0 + 1U) < ntaps) ? coeffs[k0 + 1U] : (q15_t)0;
                f->h2[j] = xdsp_pack(lo, hi);
            }
            for (uint32_t i = 0U; i < (MLC_FIR_MAX_TAPS + 1U); i++)
            {
                f->a.w[i] = 0U;
                f->b.w[i] = 0U;
            }
        }
    }
    return st;
}

static void put(mlc_fir_x_t *f, uint32_t j, q15_t v)
{
    f->a.s[j] = v;
    if (j > 0U)
    {
        f->b.s[j - 1U] = v;
    }
}

void mlc_fir_x(mlc_fir_x_t *f, const q15_t *in, q15_t *out, size_t n)
{
    if ((f != NULL) && (in != NULL) && (out != NULL))
    {
        const uint32_t  N  = f->ntaps;
        const uint32_t  np = f->npairs;
        const uint32_t *h2 = f->h2;
        uint32_t        p  = f->pos;

        for (size_t i = 0U; i < n; i++)
        {
            p = (p == 0U) ? (N - 1U) : (p - 1U);
            put(f, p, in[i]);
            put(f, p + N, in[i]);

            /* window newest..oldest = a.s[p ..]; as aligned pairs from a (p even) or b (p odd) */
            const uint32_t *x = ((p & 1U) == 0U) ? &f->a.w[p / 2U] : &f->b.w[(p - 1U) / 2U];
            int32_t acc = 0;
            for (uint32_t j = 0U; j < np; j++)
            {
                acc = xdsp_dmac(acc, x[j], h2[j]);
            }
            out[i] = mlc_q30_to_q15(acc);
        }
        f->pos = p;
    }
}

/* ------------------------------------------------------------------ FFT */
mlc_status_t mlc_fft_x(uint32_t *x, uint32_t log2n)
{
    mlc_status_t st = MLC_OK;
    if (x == NULL)
    {
        st = MLC_E_NULL;
    }
    else if ((log2n < 4U) || (log2n > MLC_FFT_MAX_LOG2))
    {
        st = MLC_E_ARG;
    }
    else
    {
        const uint32_t n     = (uint32_t)1U << log2n;
        const uint32_t shift = MLC_FFT_MAX_LOG2 - log2n;

        for (uint32_t i = 0U; i < n; i++)
        {
            const uint32_t j = (uint32_t)mlc_fft_bitrev256[i] >> shift;
            if (j > i)
            {
                const uint32_t t = x[i];
                x[i] = x[j];
                x[j] = t;
            }
        }

        /* W^0 butterflies need no multiply: stage 1 entirely, and k = 0 of every later stage */
        for (uint32_t h = 1U; h < n; h <<= 1)
        {
            const uint32_t span = 2U * h;
            const uint32_t step = MLC_FFT_MAX_N / span;
            for (uint32_t a = 0U; a < n; a += span)
            {
                const uint32_t u = x[a];
                const uint32_t v = x[a + h];
                x[a]     = xdsp_hadd(u, v);
                x[a + h] = xdsp_hsub(u, v);
            }
            for (uint32_t k = 1U; k < h; k++)
            {
                const uint32_t w = mlc_fft_w32[k * step];
                for (uint32_t a = k; a < n; a += span)
                {
                    const uint32_t u = x[a];
                    const uint32_t t = xdsp_cmul(x[a + h], w);
                    x[a]     = xdsp_hadd(u, t);
                    x[a + h] = xdsp_hsub(u, t);
                }
            }
        }
    }
    return st;
}
