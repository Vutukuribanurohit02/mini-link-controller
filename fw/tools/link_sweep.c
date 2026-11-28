/**
 * @file link_sweep.c
 * @brief Host tool: simulated goodput of the link (Go-Back-N and selective repeat) vs. window and channel.
 *
 * Every point: 2000 x 64-byte messages A -> B over a 625 kbaud line model (62 B/ms), 2 ms one-way
 * latency, RTO 25 ms, CRC-32. Goodput = delivered payload bytes / (elapsed ms x 62 B/ms).
 * Output is Markdown, ready for results/. These are SIMULATION numbers, not hardware measurements.
 */
#include <stdio.h>

#include "link_sim.h"

typedef struct
{
    const char *name;
    uint32_t    flip_ppm;
    uint32_t    drop_ppm;
} channel_case_t;

static const channel_case_t k_cases[] = {
    { "clean",           0U,      0U },
    { "BER-ish 1e-4/B",  100U,    0U },
    { "1e-3/B flips",    1000U,   0U },
    { "1% frame drop",   0U,      10000U },
    { "5% frame drop",   0U,      50000U },
    { "1e-3 + 5% drop",  1000U,   50000U },
};

static link_sim_cfg_t base_cfg(void)
{
    link_sim_cfg_t c = link_sim_default();
    c.rto_ms       = 25U;
    c.latency_ms   = 2U;
    c.bytes_per_ms = 62U;
    c.msgs_ab      = 2000U;
    c.msgs_ba      = 0U;
    c.payload_len  = 64U;
    c.max_ms       = 2000000U;
    return c;
}

int main(void)
{
    static const uint8_t windows[] = { 1U, 2U, 4U, 8U, 16U };
    link_sim_result_t    r;

    for (uint8_t arq = 0U; arq < 2U; arq++)
    {
    printf("### %s: goodput (%% of 625 kbaud line rate), 64-byte payloads, 2 ms one-way latency, CRC-32\n\n",
           (arq == 0U) ? "Go-Back-N" : "Selective repeat");
    printf("| Channel | W=1 | W=2 | W=4 | W=8 | W=16 | retx/frame (W=16) | errors (all) |\n");
    printf("|---|---|---|---|---|---|---|---|\n");
    for (size_t ci = 0U; ci < (sizeof k_cases / sizeof k_cases[0]); ci++)
    {
        uint32_t errors = 0U;
        double   retx_w8 = 0.0;
        printf("| %s |", k_cases[ci].name);
        for (size_t wi = 0U; wi < sizeof windows; wi++)
        {
            link_sim_cfg_t c = base_cfg();
            c.window   = windows[wi];
            c.arq      = arq;
            c.flip_ppm = k_cases[ci].flip_ppm;
            c.drop_ppm = k_cases[ci].drop_ppm;
            link_sim_run(&c, &r);
            const double gp = (100.0 * (double)r.payload_bytes) / ((double)r.elapsed_ms * (double)c.bytes_per_ms);
            printf(" %.1f%s |", gp, (r.completed != 0) ? "" : " (incomplete)");
            errors += r.content_errors + ((r.completed != 0) ? 0U : 1U);
            if (windows[wi] == 16U)
            {
                retx_w8 = (double)r.a.tx_retx / (double)r.a.tx_data;
            }
        }
        printf(" %.3f | %u |\n", retx_w8, errors);
    }
    printf("\n");
    }

    /* Why CRC-32: count corrupted frames that slip through each FCS on a very noisy channel. */
    printf("\n### Undetected corruption on a very noisy channel (2%% of bytes flipped, W=8, 20000 msgs)\n\n");
    printf("| FCS | frames rejected (CRC) | wrong payloads delivered |\n|---|---|---|\n");
    for (uint32_t f = 0U; f < 2U; f++)
    {
        link_sim_cfg_t c = base_cfg();
        c.window   = 8U;
        c.fcs      = (mlc_fcs_t)f;
        c.flip_ppm = 20000U;
        c.msgs_ab  = 20000U;
        c.payload_len = 0U;   /* varying lengths */
        c.seed     = 99U;
        link_sim_run(&c, &r);
        printf("| %s | %u | %u |\n", (f == 0U) ? "CRC-16" : "CRC-32", r.b.rx_crc_err, r.content_errors);
    }
    return 0;
}
