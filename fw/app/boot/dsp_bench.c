/**
 * @file dsp_bench.c
 * @brief On-target DSP benchmark (console key 'd').
 *
 * 1. Checks the Q15 DSP custom instructions (hw/rtl/mlc_cfu_dsp.vhd) against their C model
 *    (fw/src/dsp/mlc_xdsp.h) on corner-case and random operands.
 * 2. Times three versions of each kernel - reference C, optimised C, custom instructions - with
 *    interrupts off (best of BENCH_REPS), cycles from mcycle and instructions from minstret.
 * 3. Checks accuracy on the board: all FIR versions bit-identical, FFT against the NumPy vectors
 *    and the custom-instruction FFT bit-identical to the optimised C FFT.
 */
#include <math.h>
#include <string.h>
#include <neorv32.h>

#include "FreeRTOS.h"
#include "task.h"

#include "dsp_bench.h"
#include "mlc_fir.h"
#include "mlc_fft.h"
#include "mlc_dsp_x.h"
#include "mlc_xdsp.h"
#include "dsp_vectors.h"
#include "mlc_crc.h"

typedef struct { uint32_t cyc; uint32_t ins; } cost_t;

/* The full-system simulation runs ~1000x slower than the board: there the FIR uses 64 samples,
 * every kernel runs once and fewer instruction vectors are checked. */
#ifdef MLC_SIM
#define BENCH_REPS   (1)
#define BENCH_FIR_N  (64U)
#define XCHECK_N     (400U)
#else
#define BENCH_REPS   (3)
#define BENCH_FIR_N  (FIR_NSAMP)
#define XCHECK_N     (100000U)
#endif

static q15_t       s_y_ref[FIR_NSAMP];
static q15_t       s_y_fast[FIR_NSAMP];
static q15_t       s_y_x[FIR_NSAMP];
static q15_t       s_re[FFT_N];
static q15_t       s_im[FFT_N];
static uint32_t    s_px[FFT_N];
static mlc_fir_t   s_fir;
static mlc_fir_x_t s_firx;

static uint32_t rd_cyc(void) { return neorv32_cpu_csr_read(CSR_MCYCLE); }
static uint32_t rd_ins(void) { return neorv32_cpu_csr_read(CSR_MINSTRET); }

#define TIMED(best, body)                                              \
    do {                                                               \
        taskENTER_CRITICAL();                                          \
        const uint32_t c0_ = rd_cyc();                                 \
        const uint32_t i0_ = rd_ins();                                 \
        body;                                                          \
        const uint32_t i1_ = rd_ins();                                 \
        const uint32_t c1_ = rd_cyc();                                 \
        taskEXIT_CRITICAL();                                           \
        if ((c1_ - c0_) < (best).cyc) { (best).cyc = c1_ - c0_; (best).ins = i1_ - i0_; } \
    } while (0)

/* ------------------------------------------------------------------ instruction check */
static uint32_t s_rng = 0x2545F491U;
static uint32_t rnd(void)
{
    s_rng ^= s_rng << 13; s_rng ^= s_rng >> 17; s_rng ^= s_rng << 5;
    return s_rng;
}

static const uint16_t s_corner[] = { 0x0000U, 0x0001U, 0xFFFFU, 0x7FFFU, 0x8000U, 0x8001U, 0x4000U, 0xC000U };

static uint32_t operand(void)
{
    const uint32_t k  = rnd() & 3U;
    const uint16_t lo = (k == 0U) ? s_corner[rnd() & 7U] : (uint16_t)rnd();
    const uint16_t hi = (k == 1U) ? s_corner[rnd() & 7U] : (uint16_t)(rnd() >> 16);
    return (uint32_t)lo | ((uint32_t)hi << 16);
}

static uint32_t xcheck(void)
{
    uint32_t bad = 0U;
    for (uint32_t i = 0U; i < XCHECK_N; i++)
    {
        const uint32_t a = operand();
        const uint32_t b = operand();
        const int32_t  c = (int32_t)rnd();
        uint32_t hw;
        uint32_t sw;
        switch (i & 3U)
        {
            case 0U:  hw = xdsp_cmul(a, b); sw = xdsp_m_cmul(a, b); break;
            case 1U:  hw = xdsp_hadd(a, b); sw = xdsp_m_hadd(a, b); break;
            case 2U:  hw = xdsp_hsub(a, b); sw = xdsp_m_hsub(a, b); break;
            default:  hw = (uint32_t)xdsp_dmac(c, a, b); sw = (uint32_t)xdsp_m_dmac(c, a, b); break;
        }
        if (hw != sw)
        {
            if (bad < 3U)
            {
                neorv32_uart0_printf("  xdsp mismatch op %u a %x b %x: hw %x model %x\n", i & 3U, a, b, hw, sw);
            }
            bad++;
        }
    }
    return bad;
}

/* ------------------------------------------------------------------ SNR, tenths of a dB */
static int snr10(const double *rr, const double *ri, const q15_t *gr, const q15_t *gi, size_t n)
{
    double s = 0.0;
    double e = 0.0;
    for (size_t i = 0U; i < n; i++)
    {
        const double dr = (double)gr[i] - rr[i];
        s += rr[i] * rr[i];
        e += dr * dr;
        if (ri != NULL)
        {
            const double di = (double)gi[i] - ri[i];
            s += ri[i] * ri[i];
            e += di * di;
        }
    }
    return (e == 0.0) ? 2000 : (int)lround(100.0 * log10(s / e));
}

static void row(const char *what, const char *ver, cost_t c, uint32_t per, cost_t ref)
{
    const uint32_t cpi10 = (c.cyc * 10U) / c.ins;
    const uint32_t x10   = (ref.cyc * 10U + (c.cyc / 2U)) / c.cyc;     /* rounded */
    neorv32_uart0_printf("%s %s %u cyc (%u per %s, CPI %u.%u)  x%u.%u\n", what, ver, c.cyc, c.cyc / per,
                         (per == 1U) ? "fft" : "sample", cpi10 / 10U, cpi10 % 10U, x10 / 10U, x10 % 10U);
}

void dsp_bench_run(void)
{
    neorv32_uart0_printf("dsp bench: FIR %u taps x %u samples, FFT 64/256, interrupts off, best of %d\n",
                         FIR_NTAPS, BENCH_FIR_N, BENCH_REPS);

    const uint32_t bad = xcheck();
    neorv32_uart0_printf("xdsp    custom instructions vs C model: %u vectors, %u mismatches\n", XCHECK_N, bad);

    /* ---- FIR: ref / fast / custom ---- */
    cost_t fr = { 0xFFFFFFFFU, 1U };
    cost_t ff = fr;
    cost_t fx = fr;
    for (int r = 0; r < BENCH_REPS; r++)
    {
        (void)mlc_fir_init(&s_fir, fir_h, FIR_NTAPS);
        TIMED(fr, mlc_fir_ref(&s_fir, fir_x, s_y_ref, BENCH_FIR_N));
        (void)mlc_fir_init(&s_fir, fir_h, FIR_NTAPS);
        TIMED(ff, mlc_fir_fast(&s_fir, fir_x, s_y_fast, BENCH_FIR_N));
        (void)mlc_fir_x_init(&s_firx, fir_h, FIR_NTAPS);
        TIMED(fx, mlc_fir_x(&s_firx, fir_x, s_y_x, BENCH_FIR_N));
    }
    const size_t nb = BENCH_FIR_N * sizeof s_y_ref[0];
    const int fir_exact = ((memcmp(s_y_ref, s_y_fast, nb) == 0) && (memcmp(s_y_ref, s_y_x, nb) == 0)) ? 1 : 0;
    row("fir    ", "ref ", fr, BENCH_FIR_N, fr);
    row("fir    ", "fast", ff, BENCH_FIR_N, fr);
    row("fir    ", "xdsp", fx, BENCH_FIR_N, fr);
    const int fsnr = snr10(fir_y_ref, NULL, s_y_x, NULL, BENCH_FIR_N);
    neorv32_uart0_printf("fir     ref/fast/xdsp %s, SNR vs NumPy %d.%d dB\n",
                         fir_exact ? "bit-exact" : "MISMATCH", fsnr / 10, fsnr % 10);

    /* ---- FFT 64 and 256: ref / fast / custom ---- */
    int fft_exact = 1;
    int snr_r = 0;
    int snr_x = 0;
    for (uint32_t l = 6U; l <= 8U; l += 2U)
    {
        const uint32_t n = 1U << l;
        cost_t a = { 0xFFFFFFFFU, 1U };
        cost_t b = a;
        cost_t x = a;
        for (int r = 0; r < BENCH_REPS; r++)
        {
            memcpy(s_re, fft_re, n * sizeof s_re[0]);
            memcpy(s_im, fft_im, n * sizeof s_im[0]);
            TIMED(a, (void)mlc_fft_ref(s_re, s_im, l));
            if (l == 8U) { snr_r = snr10(fft_RE_ref, fft_IM_ref, s_re, s_im, FFT_N); }

            for (uint32_t i = 0U; i < n; i++) { s_px[i] = xdsp_pack(fft_re[i], fft_im[i]); }
            TIMED(x, (void)mlc_fft_x(s_px, l));

            memcpy(s_re, fft_re, n * sizeof s_re[0]);
            memcpy(s_im, fft_im, n * sizeof s_im[0]);
            TIMED(b, (void)mlc_fft_fast(s_re, s_im, l));
        }
        for (uint32_t i = 0U; i < n; i++)
        {
            if ((xdsp_lo(s_px[i]) != s_re[i]) || (xdsp_hi(s_px[i]) != s_im[i])) { fft_exact = 0; }
        }
        if (l == 8U)
        {
            for (uint32_t i = 0U; i < n; i++) { s_re[i] = xdsp_lo(s_px[i]); s_im[i] = xdsp_hi(s_px[i]); }
            snr_x = snr10(fft_RE_ref, fft_IM_ref, s_re, s_im, FFT_N);
        }
        const char *name = (l == 6U) ? "fft64  " : "fft256 ";
        row(name, "ref ", a, 1U, a);
        row(name, "fast", b, 1U, a);
        row(name, "xdsp", x, 1U, a);
    }
    neorv32_uart0_printf("fft     xdsp == fast: %s; fft256 SNR vs NumPy: ref %d.%d dB, xdsp %d.%d dB\n",
                         fft_exact ? "bit-exact" : "MISMATCH", snr_r / 10, snr_r % 10, snr_x / 10, snr_x % 10);

    /* ---- CRC-16 over a 72-byte frame: bitwise reference vs lookup table (link layer) ---- */
    {
        static uint8_t frm[72];
        for (uint32_t i = 0U; i < sizeof frm; i++) { frm[i] = (uint8_t)(i * 37U); }
        cost_t cb = { 0xFFFFFFFFU, 1U };
        cost_t ct = cb;
        volatile uint16_t sink = 0U;
        for (int r = 0; r < BENCH_REPS; r++)
        {
            TIMED(cb, sink = mlc_crc16_update_bitwise(0xFFFFU, frm, sizeof frm));
            TIMED(ct, sink = mlc_crc16_update(0xFFFFU, frm, sizeof frm));
        }
        (void)sink;
        neorv32_uart0_printf("crc16   72-byte frame: bitwise %u cyc, table %u cyc  x%u.%u\n", cb.cyc, ct.cyc,
                             (cb.cyc * 10U) / ct.cyc / 10U, ((cb.cyc * 10U) / ct.cyc) % 10U);
    }

    const int pass = (bad == 0U) && fir_exact && (fsnr > 800) && fft_exact && (snr_x > 580);
    neorv32_uart0_printf("dsp bench: %s\n", pass ? "PASS" : "FAIL");
}
