/**
 * @file link_sim.c
 * @brief Deterministic two-endpoint link simulator (see link_sim.h).
 */
#include "link_sim.h"

#include <string.h>

#define CH_CAP (8192U)

typedef struct
{
    uint8_t  data[CH_CAP];
    uint32_t ready_at[CH_CAP];
    uint32_t head;
    uint32_t count;
    uint32_t busy_until_us;   /* when the line finishes serialising what is already queued */
    uint8_t  lossy;
} channel_t;

typedef struct
{
    const link_sim_cfg_t *cfg;
    link_sim_result_t    *res;
    uint32_t              rng;
    uint32_t              now;
    channel_t             ab;
    channel_t             ba;
    mlc_link_t            a;
    mlc_link_t            b;
} sim_t;

typedef struct
{
    sim_t     *sim;
    channel_t *out;
    uint32_t   rx_next;     /* index of the next message this endpoint expects to receive */
    uint32_t  *delivered;
} endpoint_ctx_t;

static uint32_t rng_next(uint32_t *s)
{
    uint32_t x = *s;     /* xorshift32 */
    x ^= x << 13U;
    x ^= x >> 17U;
    x ^= x << 5U;
    *s = x;
    return x;
}

static int chance_ppm(uint32_t *s, uint32_t ppm)
{
    return ((ppm != 0U) && ((rng_next(s) % 1000000U) < ppm)) ? 1 : 0;
}

/* Message k is fully determined by (k, direction), so the receiver can check it exactly. */
static size_t msg_len(const link_sim_cfg_t *cfg, uint32_t k)
{
    return (cfg->payload_len != 0U) ? cfg->payload_len : (size_t)(1U + ((k * 7U) % MLC_FRAME_MAX_PAYLOAD));
}

static void msg_fill(uint8_t *p, size_t n, uint32_t k, uint8_t dir)
{
    for (size_t i = 0U; i < n; i++)
    {
        p[i] = (uint8_t)((k * 31U) + (i * 13U) + dir);   /* hits 0x7E/0x7D regularly */
    }
}

static void tx_cb(void *ctx, const uint8_t *wire, size_t len)
{
    endpoint_ctx_t *e  = (endpoint_ctx_t *)ctx;
    sim_t          *s  = e->sim;
    channel_t      *ch = e->out;

    s->res->wire_bytes += (uint32_t)len;
    if ((ch->lossy != 0U) && (chance_ppm(&s->rng, s->cfg->drop_ppm) != 0))
    {
        s->res->frames_dropped++;
        return;
    }
    /* Serialisation: the frame starts when the line is free; byte i leaves at start + i/rate.
     * Latency is added once per byte on arrival (not to the line-busy time). */
    const uint32_t now_us   = s->now * 1000U;
    const uint32_t start_us = (ch->busy_until_us > now_us) ? ch->busy_until_us : now_us;
    ch->busy_until_us = start_us + (uint32_t)((len * 1000U) / s->cfg->bytes_per_ms);
    for (size_t i = 0U; (i < len) && (ch->count < CH_CAP); i++)
    {
        uint8_t b = wire[i];
        if ((ch->lossy != 0U) && (chance_ppm(&s->rng, s->cfg->flip_ppm) != 0))
        {
            b ^= (uint8_t)(1U << (rng_next(&s->rng) % 8U));
            s->res->bytes_flipped++;
        }
        const uint32_t slot = (ch->head + ch->count) % CH_CAP;
        ch->data[slot]     = b;
        const uint32_t leave_us = start_us + (uint32_t)(((i + 1U) * 1000U) / s->cfg->bytes_per_ms);
        ch->ready_at[slot] = ((leave_us + 999U) / 1000U) + s->cfg->latency_ms;   /* ms, rounded up */
        ch->count++;
    }
}

static void deliver_cb(void *ctx, const uint8_t *payload, size_t len)
{
    endpoint_ctx_t *e   = (endpoint_ctx_t *)ctx;
    const uint8_t   dir = (e->out == &e->sim->ab) ? 2U : 1U;  /* receiver of B->A traffic is A */
    uint8_t         want[MLC_FRAME_MAX_PAYLOAD];
    const size_t    n = msg_len(e->sim->cfg, e->rx_next);

    msg_fill(want, n, e->rx_next, dir);
    if ((len != n) || (memcmp(payload, want, n) != 0))
    {
        e->sim->res->content_errors++;
    }
    e->sim->res->payload_bytes += (uint32_t)len;
    e->rx_next++;
    (*e->delivered)++;
}

/* Deliver every byte whose arrival time has come (the rate is enforced on the sending side). */
static void channel_step(sim_t *s, channel_t *ch, mlc_link_t *dst)
{
    while ((ch->count > 0U) && (ch->ready_at[ch->head] <= s->now))
    {
        mlc_link_rx_bytes(dst, &ch->data[ch->head], 1U, s->now);
        ch->head = (ch->head + 1U) % CH_CAP;
        ch->count--;
    }
}

static void pump(sim_t *s, mlc_link_t *l, uint32_t *sent, uint32_t total, uint8_t dir)
{
    uint8_t p[MLC_FRAME_MAX_PAYLOAD];
    while ((*sent < total) && (mlc_link_window_free(l) > 0U))
    {
        const size_t n = msg_len(s->cfg, *sent);
        msg_fill(p, n, *sent, dir);
        if (mlc_link_send(l, p, n, s->now) != MLC_OK)
        {
            break;
        }
        (*sent)++;
    }
}

link_sim_cfg_t link_sim_default(void)
{
    link_sim_cfg_t c;
    (void)memset(&c, 0, sizeof c);
    c.window       = 8U;
    c.fcs          = MLC_FCS_CRC32;
    c.rto_ms       = 20U;
    c.bytes_per_ms = 62U;
    c.latency_ms   = 1U;
    c.msgs_ab      = 500U;
    c.seed         = 0x1234567U;
    c.max_ms       = 600000U;
    c.lossy_ab     = 1U;
    c.lossy_ba     = 1U;
    return c;
}

static sim_t g_sim;    /* large (channels): keep off the stack, especially on the QEMU target */

void link_sim_run(const link_sim_cfg_t *cfg, link_sim_result_t *res)
{
    sim_t         *s = &g_sim;
    endpoint_ctx_t ea, eb;
    uint32_t       sent_ab = 0U, sent_ba = 0U;
    mlc_link_cfg_t lc;

    (void)memset(s, 0, sizeof *s);
    (void)memset(res, 0, sizeof *res);
    s->cfg = cfg;
    s->res = res;
    s->rng = (cfg->seed != 0U) ? cfg->seed : 1U;
    s->ab.lossy = cfg->lossy_ab;
    s->ba.lossy = cfg->lossy_ba;

    ea.sim = s; ea.out = &s->ab; ea.rx_next = 0U; ea.delivered = &res->delivered_ba;
    eb.sim = s; eb.out = &s->ba; eb.rx_next = 0U; eb.delivered = &res->delivered_ab;

    lc.window = cfg->window;
    lc.fcs    = cfg->fcs;
    lc.rto_ms = cfg->rto_ms;
    lc.arq    = cfg->arq;
    (void)mlc_link_init(&s->a, &lc, tx_cb, deliver_cb, &ea);
    (void)mlc_link_init(&s->b, &lc, tx_cb, deliver_cb, &eb);

    for (s->now = 0U; s->now < cfg->max_ms; s->now++)
    {
        pump(s, &s->a, &sent_ab, cfg->msgs_ab, 1U);
        pump(s, &s->b, &sent_ba, cfg->msgs_ba, 2U);
        channel_step(s, &s->ab, &s->b);
        channel_step(s, &s->ba, &s->a);
        mlc_link_poll(&s->a, s->now);
        mlc_link_poll(&s->b, s->now);

        if ((res->delivered_ab == cfg->msgs_ab) && (res->delivered_ba == cfg->msgs_ba) &&
            (mlc_link_idle(&s->a) != 0) && (mlc_link_idle(&s->b) != 0))
        {
            res->completed = 1;
            break;
        }
    }
    res->elapsed_ms = s->now;
    res->a = s->a.stats;
    res->b = s->b.stats;
}
