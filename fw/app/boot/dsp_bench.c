/**
 * @file dsp_bench.c
 * @brief On-target DSP benchmark (console key 'd'): cycles and instructions for the reference and
 *        optimised Q15 FIR and FFT, plus an on-target accuracy check against the NumPy vectors.
 *
 * Each kernel runs with interrupts off (no tick or UART interrupts in the count), three times;
 * the minimum is reported. mcycle/minstret come from the Zicntr counters.
 */
#include <math.h>
#include <string.h>
#include <neorv32.h>

#include "FreeRTOS.h"
#include "task.h"

#include "dsp_bench.h"
#include "mlc_fir.h"
#include "mlc_fft.h"
#include "dsp_vectors.h"

typedef struct { uint32_t cyc; uint32_t ins; } cost_t;

/* The full-system simulation runs ~1000x slower than the board: there the FIR uses 64 samples
 * and every kernel runs once. Cycle counts per sample / per FFT are what is compared. */
#ifdef MLC_SIM
#define BENCH_REPS   (1)
#define BENCH_FIR_N  (64U)
#else
#define BENCH_REPS   (3)
#define BENCH_FIR_N  (FIR_NSAMP)
#endif

static q15_t     s_y_ref[FIR_NSAMP];
static q15_t     s_y_fast[FIR_NSAMP];
static q15_t     s_re[FFT_N];
static q15_t     s_im[FFT_N];
static mlc_fir_t s_fir;

static uint32_t rd_cyc(void) { return neorv32_cpu_csr_read(CSR_MCYCLE); }
static uint32_t rd_ins(void) { return neorv32_cpu_csr_read(CSR_MINSTRET); }

static cost_t run_fir(int fast)
{
    cost_t best = { 0xFFFFFFFFU, 0U };
    for (int rep = 0; rep < BENCH_REPS; rep++)
    {
        (void)mlc_fir_init(&s_fir, fir_h, FIR_NTAPS);
        taskENTER_CRITICAL();
        const uint32_t c0 = rd_cyc();
        const uint32_t i0 = rd_ins();
        if (fast != 0) { mlc_fir_fast(&s_fir, fir_x, s_y_fast, BENCH_FIR_N); }
        else           { mlc_fir_ref(&s_fir, fir_x, s_y_ref, BENCH_FIR_N); }
        const uint32_t i1 = rd_ins();
        const uint32_t c1 = rd_cyc();
        taskEXIT_CRITICAL();
        if ((c1 - c0) < best.cyc) { best.cyc = c1 - c0; best.ins = i1 - i0; }
    }
    return best;
}

static cost_t run_fft(int fast, uint32_t log2n)
{
    cost_t best = { 0xFFFFFFFFU, 0U };
    const uint32_t n = 1U << log2n;
    for (int rep = 0; rep < BENCH_REPS; rep++)
    {
        memcpy(s_re, fft_re, n * sizeof s_re[0]);
        memcpy(s_im, fft_im, n * sizeof s_im[0]);
        taskENTER_CRITICAL();
        const uint32_t c0 = rd_cyc();
        const uint32_t i0 = rd_ins();
        if (fast != 0) { (void)mlc_fft_fast(s_re, s_im, log2n); }
        else           { (void)mlc_fft_ref(s_re, s_im, log2n); }
        const uint32_t i1 = rd_ins();
        const uint32_t c1 = rd_cyc();
        taskEXIT_CRITICAL();
        if ((c1 - c0) < best.cyc) { best.cyc = c1 - c0; best.ins = i1 - i0; }
    }
    return best;
}

/* SNR in tenths of a dB (printf here has no float support) */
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

static void line(const char *what, cost_t r, cost_t f, uint32_t per, const char *unit)
{
    /* CPI x100 and speed-up x100, integer only */
    neorv32_uart0_printf("%s ref  %u cyc (%u cyc/%s, CPI %u.%u)\n", what, r.cyc, r.cyc / per, unit,
                         (r.cyc * 10U) / r.ins / 10U, ((r.cyc * 10U) / r.ins) % 10U);
    neorv32_uart0_printf("%s fast %u cyc (%u cyc/%s, CPI %u.%u)  speed-up x%u.%u\n", what, f.cyc, f.cyc / per,
                         unit, (f.cyc * 10U) / f.ins / 10U, ((f.cyc * 10U) / f.ins) % 10U,
                         (r.cyc * 10U) / f.cyc / 10U, ((r.cyc * 10U) / f.cyc) % 10U);
}

void dsp_bench_run(void)
{
    neorv32_uart0_printf("dsp bench: FIR %u taps x %u samples, FFT 64/256 (interrupts off, best of %d)\n",
                         FIR_NTAPS, BENCH_FIR_N, BENCH_REPS);

    const cost_t fr = run_fir(0);
    const cost_t ff = run_fir(1);
    const int exact = (memcmp(s_y_ref, s_y_fast, BENCH_FIR_N * sizeof s_y_ref[0]) == 0) ? 1 : 0;
    line("fir    ", fr, ff, BENCH_FIR_N, "sample");
    const int fsnr = snr10(fir_y_ref, NULL, s_y_fast, NULL, BENCH_FIR_N);
    neorv32_uart0_printf("fir     fast == ref: %s, SNR vs NumPy %d.%d dB\n", exact ? "bit-exact" : "MISMATCH",
                         fsnr / 10, fsnr % 10);

    line("fft64  ", run_fft(0, 6U), run_fft(1, 6U), 1U, "fft");
    const cost_t ar = run_fft(0, 8U);
    const int rsnr = snr10(fft_RE_ref, fft_IM_ref, s_re, s_im, FFT_N);
    const cost_t af = run_fft(1, 8U);
    const int asnr = snr10(fft_RE_ref, fft_IM_ref, s_re, s_im, FFT_N);
    line("fft256 ", ar, af, 1U, "fft");
    neorv32_uart0_printf("fft256  SNR vs NumPy: ref %d.%d dB, fast %d.%d dB\n", rsnr / 10, rsnr % 10, asnr / 10, asnr % 10);
    neorv32_uart0_printf("dsp bench: %s\n", (exact && (fsnr > 800) && (asnr > 580)) ? "PASS" : "FAIL");
}
