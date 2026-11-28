/*
 * Q15 DSP tests: FIR and FFT, reference and optimised, against NumPy golden vectors
 * (tests/dsp/dsp_vectors.h) and against each other.
 */
#include <math.h>
#include <string.h>

#include "unity.h"
#include "mlc_fir.h"
#include "mlc_fft.h"
#include "mlc_dsp_x.h"
#include "mlc_xdsp.h"
#include "../dsp/dsp_vectors.h"

void setUp(void) {}
void tearDown(void) {}

/* 10*log10(signal power / error power) */
static double snr_db(const double *ref, const q15_t *got, size_t n, size_t skip)
{
    double s = 0.0;
    double e = 0.0;
    for (size_t i = skip; i < n; i++)
    {
        const double d = (double)got[i] - ref[i];
        s += ref[i] * ref[i];
        e += d * d;
    }
    return (e == 0.0) ? 200.0 : 10.0 * log10(s / e);
}

static double snr_cplx(const double *rr, const double *ri, const q15_t *gr, const q15_t *gi, size_t n)
{
    double s = 0.0;
    double e = 0.0;
    for (size_t i = 0U; i < n; i++)
    {
        const double dr = (double)gr[i] - rr[i];
        const double di = (double)gi[i] - ri[i];
        s += (rr[i] * rr[i]) + (ri[i] * ri[i]);
        e += (dr * dr) + (di * di);
    }
    return (e == 0.0) ? 200.0 : 10.0 * log10(s / e);
}

/* ---------------------------------------------------------------- FIR */
static q15_t y_ref[FIR_NSAMP];
static q15_t y_fast[FIR_NSAMP];

void test_fir_ref_matches_float(void)
{
    mlc_fir_t f;
    TEST_ASSERT_EQUAL_INT(MLC_OK, mlc_fir_init(&f, fir_h, FIR_NTAPS));
    mlc_fir_ref(&f, fir_x, y_ref, FIR_NSAMP);
    const double snr = snr_db(fir_y_ref, y_ref, FIR_NSAMP, 0U);
    TEST_ASSERT_TRUE_MESSAGE(snr > 80.0, "FIR SNR vs float below 80 dB");
    /* single rounding: every output within 1 LSB of the exact result */
    for (size_t i = 0U; i < FIR_NSAMP; i++)
    {
        TEST_ASSERT_TRUE(fabs((double)y_ref[i] - fir_y_ref[i]) <= 0.5001);
    }
}

void test_fir_fast_is_bit_exact(void)
{
    mlc_fir_t a;
    mlc_fir_t b;
    TEST_ASSERT_EQUAL_INT(MLC_OK, mlc_fir_init(&a, fir_h, FIR_NTAPS));
    TEST_ASSERT_EQUAL_INT(MLC_OK, mlc_fir_init(&b, fir_h, FIR_NTAPS));
    mlc_fir_ref(&a, fir_x, y_ref, FIR_NSAMP);
    mlc_fir_fast(&b, fir_x, y_fast, FIR_NSAMP);
    TEST_ASSERT_EQUAL_INT16_ARRAY(y_ref, y_fast, FIR_NSAMP);
}

void test_fir_block_size_does_not_matter(void)
{
    static const size_t blocks[] = { 1U, 7U, 64U, 3U, 100U, 31U, 1U, 305U };
    mlc_fir_t f;
    mlc_fir_t g;
    q15_t out[FIR_NSAMP];
    TEST_ASSERT_EQUAL_INT(MLC_OK, mlc_fir_init(&f, fir_h, FIR_NTAPS));
    TEST_ASSERT_EQUAL_INT(MLC_OK, mlc_fir_init(&g, fir_h, FIR_NTAPS));
    mlc_fir_fast(&f, fir_x, y_fast, FIR_NSAMP);
    size_t pos = 0U;
    for (size_t i = 0U; i < (sizeof blocks / sizeof blocks[0]); i++)
    {
        mlc_fir_fast(&g, &fir_x[pos], &out[pos], blocks[i]);
        pos += blocks[i];
    }
    TEST_ASSERT_EQUAL_size_t(FIR_NSAMP, pos);
    TEST_ASSERT_EQUAL_INT16_ARRAY(y_fast, out, FIR_NSAMP);
}

void test_fir_every_tap_count_and_extremes(void)
{
    /* full-scale -1 coefficients and inputs: the case that overflows a 32-bit pair sum */
    static q15_t h[MLC_FIR_MAX_TAPS];
    static q15_t x[200];
    static q15_t o1[200];
    static q15_t o2[200];
    for (uint32_t i = 0U; i < MLC_FIR_MAX_TAPS; i++) { h[i] = (i % 3U == 0U) ? (q15_t)-32768 : (q15_t)(i * 997U); }
    for (uint32_t i = 0U; i < 200U; i++) { x[i] = (i % 5U == 0U) ? (q15_t)-32768 : (q15_t)((int32_t)(i * 7919U) - 32000); }
    for (uint32_t n = 1U; n <= MLC_FIR_MAX_TAPS; n++)
    {
        mlc_fir_t a;
        mlc_fir_t b;
        TEST_ASSERT_EQUAL_INT(MLC_OK, mlc_fir_init(&a, h, n));
        TEST_ASSERT_EQUAL_INT(MLC_OK, mlc_fir_init(&b, h, n));
        mlc_fir_ref(&a, x, o1, 200U);
        mlc_fir_fast(&b, x, o2, 200U);
        TEST_ASSERT_EQUAL_INT16_ARRAY(o1, o2, 200U);
    }
}

void test_fir_impulse_returns_coefficients(void)
{
    q15_t x[FIR_NTAPS + 4] = { 32767 };
    q15_t y[FIR_NTAPS + 4];
    mlc_fir_t f;
    TEST_ASSERT_EQUAL_INT(MLC_OK, mlc_fir_init(&f, fir_h, FIR_NTAPS));
    mlc_fir_fast(&f, x, y, FIR_NTAPS + 4);
    for (uint32_t k = 0U; k < FIR_NTAPS; k++)
    {
        TEST_ASSERT_INT_WITHIN(1, fir_h[k], y[k]);   /* h * 32767/32768 */
    }
    TEST_ASSERT_EQUAL_INT16(0, y[FIR_NTAPS]);
}

void test_fir_args(void)
{
    mlc_fir_t f;
    TEST_ASSERT_EQUAL_INT(MLC_E_NULL, mlc_fir_init(NULL, fir_h, 4U));
    TEST_ASSERT_EQUAL_INT(MLC_E_NULL, mlc_fir_init(&f, NULL, 4U));
    TEST_ASSERT_EQUAL_INT(MLC_E_ARG, mlc_fir_init(&f, fir_h, 0U));
    TEST_ASSERT_EQUAL_INT(MLC_E_ARG, mlc_fir_init(&f, fir_h, MLC_FIR_MAX_TAPS + 1U));
}

/* ---------------------------------------------------------------- FFT */
static q15_t re[FFT_N];
static q15_t im[FFT_N];

static double fft_snr(mlc_status_t (*fn)(q15_t *, q15_t *, uint32_t))
{
    memcpy(re, fft_re, sizeof re);
    memcpy(im, fft_im, sizeof im);
    TEST_ASSERT_EQUAL_INT(MLC_OK, fn(re, im, 8U));
    return snr_cplx(fft_RE_ref, fft_IM_ref, re, im, FFT_N);
}

void test_fft256_ref_vs_numpy(void)
{
    const double snr = fft_snr(mlc_fft_ref);
    TEST_PRINTF("fft_ref  256: SNR %d dB", (int)snr);
    TEST_ASSERT_TRUE(snr > 58.0);
}

void test_fft256_fast_vs_numpy(void)
{
    const double snr = fft_snr(mlc_fft_fast);
    TEST_PRINTF("fft_fast 256: SNR %d dB", (int)snr);
    TEST_ASSERT_TRUE(snr > 58.0);
}

/* Smaller sizes against a direct DFT computed here in double precision. */
static void dft_check(uint32_t log2n)
{
    const uint32_t n = 1U << log2n;
    static double rr[FFT_N];
    static double ri[FFT_N];
    for (uint32_t k = 0U; k < n; k++)
    {
        double sr = 0.0;
        double si = 0.0;
        for (uint32_t t = 0U; t < n; t++)
        {
            const double a = -2.0 * 3.14159265358979323846 * (double)(k * t) / (double)n;
            sr += ((double)fft_re[t] * cos(a)) - ((double)fft_im[t] * sin(a));
            si += ((double)fft_re[t] * sin(a)) + ((double)fft_im[t] * cos(a));
        }
        rr[k] = sr / (double)n;
        ri[k] = si / (double)n;
    }
    for (int v = 0; v < 2; v++)
    {
        memcpy(re, fft_re, n * sizeof re[0]);
        memcpy(im, fft_im, n * sizeof im[0]);
        TEST_ASSERT_EQUAL_INT(MLC_OK, (v == 0) ? mlc_fft_ref(re, im, log2n) : mlc_fft_fast(re, im, log2n));
        const double snr = snr_cplx(rr, ri, re, im, n);
        TEST_ASSERT_TRUE(snr > 58.0);
    }
}

/* Rounded twiddle products: the error has no DC bias (truncation would pull every bin down). */
void test_fft_error_is_unbiased(void)
{
    for (int v = 0; v < 2; v++)
    {
        memcpy(re, fft_re, sizeof re);
        memcpy(im, fft_im, sizeof im);
        TEST_ASSERT_EQUAL_INT(MLC_OK, (v == 0) ? mlc_fft_ref(re, im, 8U) : mlc_fft_fast(re, im, 8U));
        double bias = 0.0;
        for (uint32_t i = 0U; i < FFT_N; i++)
        {
            bias += ((double)re[i] - fft_RE_ref[i]) + ((double)im[i] - fft_IM_ref[i]);
        }
        bias /= (2.0 * (double)FFT_N);
        TEST_PRINTF("fft %s mean error %d milli-LSB", (v == 0) ? "ref " : "fast", (int)(bias * 1000.0));
        TEST_ASSERT_TRUE(fabs(bias) < 0.1);
    }
}

void test_fft_sizes_16_32_64_128(void)
{
    for (uint32_t l = 4U; l <= 7U; l++) { dft_check(l); }
}

void test_fft_fast_close_to_ref(void)
{
    static q15_t r2[FFT_N];
    static q15_t i2[FFT_N];
    memcpy(re, fft_re, sizeof re); memcpy(im, fft_im, sizeof im);
    memcpy(r2, fft_re, sizeof r2); memcpy(i2, fft_im, sizeof i2);
    TEST_ASSERT_EQUAL_INT(MLC_OK, mlc_fft_ref(re, im, 8U));
    TEST_ASSERT_EQUAL_INT(MLC_OK, mlc_fft_fast(r2, i2, 8U));
    for (uint32_t i = 0U; i < FFT_N; i++)
    {
        TEST_ASSERT_INT_WITHIN(4, re[i], r2[i]);
        TEST_ASSERT_INT_WITHIN(4, im[i], i2[i]);
    }
}

void test_fft_single_tone_lands_in_its_bin(void)
{
    /* x = 0.5 * e^{j 2 pi 5 t / 64}  ->  X[5] = 0.5 (16384), everything else ~0 */
    const uint32_t n = 64U;
    for (uint32_t t = 0U; t < n; t++)
    {
        const double a = 2.0 * 3.14159265358979323846 * 5.0 * (double)t / (double)n;
        re[t] = (q15_t)lround(16384.0 * cos(a));
        im[t] = (q15_t)lround(16384.0 * sin(a));
    }
    TEST_ASSERT_EQUAL_INT(MLC_OK, mlc_fft_fast(re, im, 6U));
    TEST_ASSERT_INT_WITHIN(20, 16384, re[5]);
    TEST_ASSERT_INT_WITHIN(20, 0, im[5]);
    for (uint32_t k = 0U; k < n; k++)
    {
        if (k != 5U)
        {
            TEST_ASSERT_INT_WITHIN(8, 0, re[k]);
            TEST_ASSERT_INT_WITHIN(8, 0, im[k]);
        }
    }
}

void test_fft_args(void)
{
    TEST_ASSERT_EQUAL_INT(MLC_E_NULL, mlc_fft_fast(NULL, im, 6U));
    TEST_ASSERT_EQUAL_INT(MLC_E_ARG, mlc_fft_fast(re, im, 3U));
    TEST_ASSERT_EQUAL_INT(MLC_E_ARG, mlc_fft_ref(re, im, 9U));
}

/* ---------------------------------------------------------------- custom-instruction model */
void test_xdsp_model_corners(void)
{
    /* cmul: W = 1 - j0 (32767, 0) times b = (16384, -8192) */
    TEST_ASSERT_EQUAL_HEX32(xdsp_pack(16384, -8192), xdsp_m_cmul(xdsp_pack(16384, -8192), xdsp_pack(32767, 0)));
    /* W = -j (c 0, s 32767): W*b = (s*bi, -s*br) */
    TEST_ASSERT_EQUAL_HEX32(xdsp_pack(-8192, -16383), xdsp_m_cmul(xdsp_pack(16384, -8192), xdsp_pack(0, 32767)));  /* -16383.5 rounds up */
    /* saturation: (-32768)^2 * 2 / 2^15 = 65536 -> 32767 */
    TEST_ASSERT_EQUAL_HEX32(xdsp_pack(32767, 0), xdsp_m_cmul(xdsp_pack(-32768, -32768), xdsp_pack(-32768, -32768)));
    /* rounding: 1 * 16384 / 32768 = 0.5 -> 1 (round half up) */
    TEST_ASSERT_EQUAL_HEX32(xdsp_pack(1, 0), xdsp_m_cmul(xdsp_pack(1, 0), xdsp_pack(16384, 0)));
    /* hadd/hsub: ties to even, both lanes independent */
    TEST_ASSERT_EQUAL_HEX32(xdsp_pack(2, -2), xdsp_m_hadd(xdsp_pack(1, -1), xdsp_pack(2, -2)));   /* 1.5->2, -1.5->-2 */
    TEST_ASSERT_EQUAL_HEX32(xdsp_pack(2, -2), xdsp_m_hadd(xdsp_pack(2, -2), xdsp_pack(3, -3)));   /* 2.5->2, -2.5->-2 */
    TEST_ASSERT_EQUAL_HEX32(xdsp_pack(32767, -32768), xdsp_m_hadd(xdsp_pack(32767, -32768), xdsp_pack(32767, -32768)));
    TEST_ASSERT_EQUAL_HEX32(xdsp_pack(32767, -32768), xdsp_m_hsub(xdsp_pack(32767, -32768), xdsp_pack(-32768, 32767)));
    /* dmac: wraps at 32 bits */
    TEST_ASSERT_EQUAL_INT32(100 + 6 + 20, xdsp_m_dmac(100, xdsp_pack(2, 4), xdsp_pack(3, 5)));
    TEST_ASSERT_EQUAL_INT32(INT32_MIN, xdsp_m_dmac(0, xdsp_pack(-32768, -32768), xdsp_pack(-32768, -32768)));
}

/* coefficients with sum|h| <= 65535 for every tap count */
static void small_coeffs(q15_t *h, uint32_t n, uint32_t seed)
{
    uint32_t r = seed;
    for (uint32_t i = 0U; i < n; i++)
    {
        r = (r * 1103515245U) + 12345U;
        h[i] = (q15_t)((int32_t)((r >> 16) % 2001U) - 1000);   /* |h| <= 1000, 64 taps -> 64000 */
    }
}

void test_fir_x_bit_exact_every_tap_count(void)
{
    static q15_t h[MLC_FIR_MAX_TAPS];
    static q15_t x[300];
    static q15_t o1[300];
    static q15_t o2[300];
    for (uint32_t i = 0U; i < 300U; i++) { x[i] = (i % 7U == 0U) ? (q15_t)-32768 : (q15_t)((int32_t)(i * 7919U % 65536U) - 32768); }
    for (uint32_t n = 1U; n <= MLC_FIR_MAX_TAPS; n++)
    {
        static mlc_fir_t a;
        static mlc_fir_x_t b;
        small_coeffs(h, n, n);
        TEST_ASSERT_EQUAL_INT(MLC_OK, mlc_fir_init(&a, h, n));
        TEST_ASSERT_EQUAL_INT(MLC_OK, mlc_fir_x_init(&b, h, n));
        mlc_fir_ref(&a, x, o1, 300U);
        mlc_fir_x(&b, x, o2, 300U);
        TEST_ASSERT_EQUAL_INT16_ARRAY(o1, o2, 300U);
    }
}

void test_fir_x_golden_and_blocks(void)
{
    static mlc_fir_x_t f;
    static mlc_fir_x_t g;
    static q15_t out[FIR_NSAMP];
    mlc_fir_t r;
    TEST_ASSERT_EQUAL_INT(MLC_OK, mlc_fir_init(&r, fir_h, FIR_NTAPS));
    mlc_fir_ref(&r, fir_x, y_ref, FIR_NSAMP);
    TEST_ASSERT_EQUAL_INT(MLC_OK, mlc_fir_x_init(&f, fir_h, FIR_NTAPS));
    mlc_fir_x(&f, fir_x, y_fast, FIR_NSAMP);
    TEST_ASSERT_EQUAL_INT16_ARRAY(y_ref, y_fast, FIR_NSAMP);
    TEST_ASSERT_EQUAL_INT(MLC_OK, mlc_fir_x_init(&g, fir_h, FIR_NTAPS));
    static const size_t blocks[] = { 5U, 1U, 250U, 2U, 254U };
    size_t pos = 0U;
    for (size_t i = 0U; i < (sizeof blocks / sizeof blocks[0]); i++)
    {
        mlc_fir_x(&g, &fir_x[pos], &out[pos], blocks[i]);
        pos += blocks[i];
    }
    TEST_ASSERT_EQUAL_INT16_ARRAY(y_ref, out, FIR_NSAMP);
}

void test_fir_x_rejects_without_headroom(void)
{
    static mlc_fir_x_t f;
    static const q15_t big[3] = { 30000, -30000, 6000 };   /* sum |h| = 66000 */
    TEST_ASSERT_EQUAL_INT(MLC_E_ARG, mlc_fir_x_init(&f, big, 3U));
    TEST_ASSERT_EQUAL_INT(MLC_OK, mlc_fir_x_init(&f, big, 2U));
    TEST_ASSERT_EQUAL_INT(MLC_E_NULL, mlc_fir_x_init(NULL, big, 2U));
    TEST_ASSERT_EQUAL_INT(MLC_E_ARG, mlc_fir_x_init(&f, big, 0U));
}

void test_fft_x_matches_fast_all_sizes(void)
{
    static uint32_t px[FFT_N];
    for (uint32_t l = 4U; l <= 8U; l++)
    {
        const uint32_t n = 1U << l;
        memcpy(re, fft_re, n * sizeof re[0]);
        memcpy(im, fft_im, n * sizeof im[0]);
        for (uint32_t i = 0U; i < n; i++) { px[i] = xdsp_pack(fft_re[i], fft_im[i]); }
        TEST_ASSERT_EQUAL_INT(MLC_OK, mlc_fft_fast(re, im, l));
        TEST_ASSERT_EQUAL_INT(MLC_OK, mlc_fft_x(px, l));
        for (uint32_t i = 0U; i < n; i++)
        {
            TEST_ASSERT_EQUAL_INT16(re[i], xdsp_lo(px[i]));
            TEST_ASSERT_EQUAL_INT16(im[i], xdsp_hi(px[i]));
        }
    }
    TEST_ASSERT_EQUAL_INT(MLC_E_NULL, mlc_fft_x(NULL, 6U));
    TEST_ASSERT_EQUAL_INT(MLC_E_ARG, mlc_fft_x(px, 9U));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_fir_ref_matches_float);
    RUN_TEST(test_fir_fast_is_bit_exact);
    RUN_TEST(test_fir_block_size_does_not_matter);
    RUN_TEST(test_fir_every_tap_count_and_extremes);
    RUN_TEST(test_fir_impulse_returns_coefficients);
    RUN_TEST(test_fir_args);
    RUN_TEST(test_fft256_ref_vs_numpy);
    RUN_TEST(test_fft256_fast_vs_numpy);
    RUN_TEST(test_fft_error_is_unbiased);
    RUN_TEST(test_fft_sizes_16_32_64_128);
    RUN_TEST(test_fft_fast_close_to_ref);
    RUN_TEST(test_fft_single_tone_lands_in_its_bin);
    RUN_TEST(test_fft_args);
    RUN_TEST(test_xdsp_model_corners);
    RUN_TEST(test_fir_x_bit_exact_every_tap_count);
    RUN_TEST(test_fir_x_golden_and_blocks);
    RUN_TEST(test_fir_x_rejects_without_headroom);
    RUN_TEST(test_fft_x_matches_fast_all_sizes);
    return UNITY_END();
}
