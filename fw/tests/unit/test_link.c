/* Go-Back-N engine: direct unit tests plus fault-injection runs of the two-endpoint simulator.
 * Every simulator run must deliver every message exactly once, in order, with identical content. */
#include <string.h>

#include "unity.h"
#include "mlc_link.h"
#include "link_sim.h"

void setUp(void) {}
void tearDown(void) {}

/* ---------------- direct tests with a capturing tx callback ---------------- */
typedef struct
{
    uint8_t wire[4096];
    size_t  n;
    uint32_t frames;
    uint8_t delivered[256];
    size_t  delivered_n;
} cap_t;

static void cap_tx(void *ctx, const uint8_t *w, size_t len)
{
    cap_t *c = (cap_t *)ctx;
    if (c->n + len <= sizeof c->wire) { (void)memcpy(&c->wire[c->n], w, len); c->n += len; }
    c->frames++;
}
static void cap_deliver(void *ctx, const uint8_t *p, size_t len)
{
    cap_t *c = (cap_t *)ctx;
    if (c->delivered_n + len <= sizeof c->delivered) { (void)memcpy(&c->delivered[c->delivered_n], p, len); c->delivered_n += len; }
}

static const mlc_link_cfg_t k_cfg = { 4U, MLC_FCS_CRC16, 10U, MLC_ARQ_GBN };

static void test_init_validates_config(void)
{
    mlc_link_t     l;
    cap_t          c;
    mlc_link_cfg_t bad = k_cfg;
    TEST_ASSERT_EQUAL(MLC_E_NULL, mlc_link_init(NULL, &k_cfg, cap_tx, cap_deliver, &c));
    bad.window = 0U;  TEST_ASSERT_EQUAL(MLC_E_ARG, mlc_link_init(&l, &bad, cap_tx, cap_deliver, &c));
    bad.window = 17U; TEST_ASSERT_EQUAL(MLC_E_ARG, mlc_link_init(&l, &bad, cap_tx, cap_deliver, &c));
    bad = k_cfg; bad.rto_ms = 0U; TEST_ASSERT_EQUAL(MLC_E_ARG, mlc_link_init(&l, &bad, cap_tx, cap_deliver, &c));
    TEST_ASSERT_EQUAL(MLC_OK, mlc_link_init(&l, &k_cfg, cap_tx, cap_deliver, &c));
}

static void test_window_limits_outstanding_frames(void)
{
    mlc_link_t l;
    cap_t      c;
    const uint8_t p[] = { 1 };
    (void)memset(&c, 0, sizeof c);
    TEST_ASSERT_EQUAL(MLC_OK, mlc_link_init(&l, &k_cfg, cap_tx, cap_deliver, &c));
    for (uint32_t i = 0U; i < 4U; i++) { TEST_ASSERT_EQUAL(MLC_OK, mlc_link_send(&l, p, 1U, 0U)); }
    TEST_ASSERT_EQUAL(0U, mlc_link_window_free(&l));
    TEST_ASSERT_EQUAL(MLC_E_NOSPACE, mlc_link_send(&l, p, 1U, 0U));
    TEST_ASSERT_EQUAL(4U, c.frames);
    TEST_ASSERT_EQUAL(MLC_E_ARG, mlc_link_send(&l, p, 0U, 0U));
    TEST_ASSERT_EQUAL(0, mlc_link_idle(&l));
}

static void test_timeout_resends_everything_with_backoff(void)
{
    mlc_link_t l;
    cap_t      c;
    const uint8_t p[] = { 1, 2 };
    (void)memset(&c, 0, sizeof c);
    TEST_ASSERT_EQUAL(MLC_OK, mlc_link_init(&l, &k_cfg, cap_tx, cap_deliver, &c));
    (void)mlc_link_send(&l, p, 2U, 0U);
    (void)mlc_link_send(&l, p, 2U, 0U);
    mlc_link_poll(&l, 9U);
    TEST_ASSERT_EQUAL(2U, c.frames);                  /* not yet */
    mlc_link_poll(&l, 10U);
    TEST_ASSERT_EQUAL(4U, c.frames);                  /* both resent at RTO */
    TEST_ASSERT_EQUAL(2U, l.stats.tx_retx);
    mlc_link_poll(&l, 29U);
    TEST_ASSERT_EQUAL(4U, c.frames);                  /* RTO doubled to 20 */
    mlc_link_poll(&l, 30U);
    TEST_ASSERT_EQUAL(6U, c.frames);
    TEST_ASSERT_EQUAL(2U, l.stats.timeouts);
}

/* Two links wired back to back through the capture buffers. */
static void test_two_links_exchange_and_ack(void)
{
    mlc_link_t a, b;
    cap_t      ca, cb;
    const uint8_t msg[] = "hello";
    (void)memset(&ca, 0, sizeof ca);
    (void)memset(&cb, 0, sizeof cb);
    TEST_ASSERT_EQUAL(MLC_OK, mlc_link_init(&a, &k_cfg, cap_tx, cap_deliver, &ca));
    TEST_ASSERT_EQUAL(MLC_OK, mlc_link_init(&b, &k_cfg, cap_tx, cap_deliver, &cb));

    TEST_ASSERT_EQUAL(MLC_OK, mlc_link_send(&a, msg, 5U, 0U));
    mlc_link_rx_bytes(&b, ca.wire, ca.n, 1U);       /* B receives DATA, sends ACK */
    TEST_ASSERT_EQUAL(5U, cb.delivered_n);
    TEST_ASSERT_EQUAL_MEMORY(msg, cb.delivered, 5U);
    TEST_ASSERT_EQUAL(1U, b.stats.tx_ack);

    mlc_link_rx_bytes(&a, cb.wire, cb.n, 3U);       /* A receives ACK */
    TEST_ASSERT_EQUAL(1, mlc_link_idle(&a));
    TEST_ASSERT_EQUAL(1U, a.stats.rtt_samples);
    TEST_ASSERT_EQUAL(3U, a.stats.rtt_max_ms);

    /* Replaying the same DATA is a duplicate: re-ACKed, not delivered again */
    mlc_link_rx_bytes(&b, ca.wire, ca.n, 4U);
    TEST_ASSERT_EQUAL(5U, cb.delivered_n);
    TEST_ASSERT_EQUAL(1U, b.stats.rx_dup);
    TEST_ASSERT_EQUAL(2U, b.stats.tx_ack);
}

static void cap_clear(cap_t *c) { c->n = 0U; c->frames = 0U; }

/* Feed one hand-built frame to a link. */
static void inject(mlc_link_t *l, uint8_t type, uint8_t seq, uint8_t ack, uint32_t now)
{
    uint8_t     wire[MLC_FRAME_MAX_WIRE];
    size_t      n = 0U;
    const uint8_t p[] = { 0x55 };
    mlc_frame_t f = { type, seq, ack, (type == (uint8_t)MLC_FT_DATA) ? 1U : 0U, p };
    TEST_ASSERT_EQUAL(MLC_OK, mlc_frame_encode(&f, k_cfg.fcs, wire, sizeof wire, &n));
    mlc_link_rx_bytes(l, wire, n, now);
}

static void test_ack_outside_window_is_ignored(void)
{
    mlc_link_t l;
    cap_t      c;
    const uint8_t p[] = { 1 };
    (void)memset(&c, 0, sizeof c);
    TEST_ASSERT_EQUAL(MLC_OK, mlc_link_init(&l, &k_cfg, cap_tx, cap_deliver, &c));
    (void)mlc_link_send(&l, p, 1U, 0U);
    (void)mlc_link_send(&l, p, 1U, 0U);            /* seq 0,1 outstanding; next = 2 */
    inject(&l, MLC_FT_ACK, 0U, 5U, 1U);           /* acks frames never sent */
    TEST_ASSERT_EQUAL(2U, k_cfg.window - mlc_link_window_free(&l));
    inject(&l, MLC_FT_ACK, 0U, 200U, 1U);         /* far outside */
    TEST_ASSERT_EQUAL(0, mlc_link_idle(&l));
    inject(&l, MLC_FT_ACK, 0U, 1U, 2U);           /* valid partial ack */
    TEST_ASSERT_EQUAL(1U, k_cfg.window - mlc_link_window_free(&l));
}

static void test_nack_triggers_immediate_go_back_n(void)
{
    mlc_link_t a, b;
    cap_t      ca, cb;
    const uint8_t p[] = { 9 };
    (void)memset(&ca, 0, sizeof ca);
    (void)memset(&cb, 0, sizeof cb);
    TEST_ASSERT_EQUAL(MLC_OK, mlc_link_init(&a, &k_cfg, cap_tx, cap_deliver, &ca));
    TEST_ASSERT_EQUAL(MLC_OK, mlc_link_init(&b, &k_cfg, cap_tx, cap_deliver, &cb));

    (void)mlc_link_send(&a, p, 1U, 0U);           /* seq 0: lost */
    cap_clear(&ca);
    (void)mlc_link_send(&a, p, 1U, 0U);           /* seq 1 */
    (void)mlc_link_send(&a, p, 1U, 0U);           /* seq 2 */
    mlc_link_rx_bytes(&b, ca.wire, ca.n, 1U);     /* B sees a gap: one NACK, not two */
    TEST_ASSERT_EQUAL(2U, b.stats.rx_out_of_order);
    TEST_ASSERT_EQUAL(1U, b.stats.tx_nack);

    cap_clear(&ca);
    mlc_link_rx_bytes(&a, cb.wire, cb.n, 2U);     /* well before the 10 ms RTO */
    TEST_ASSERT_EQUAL(1U, a.stats.rx_nack);
    TEST_ASSERT_EQUAL(3U, a.stats.tx_retx);       /* seq 0,1,2 resent immediately */
    TEST_ASSERT_EQUAL(0U, a.stats.timeouts);

    cap_clear(&cb);
    mlc_link_rx_bytes(&b, ca.wire, ca.n, 3U);
    TEST_ASSERT_EQUAL(3U, b.stats.rx_delivered);
    mlc_link_rx_bytes(&a, cb.wire, cb.n, 4U);
    TEST_ASSERT_EQUAL(1, mlc_link_idle(&a));
}

static void test_piggybacked_ack_frees_window_without_timeout(void)
{
    mlc_link_t a, b;
    cap_t      ca, cb;
    const uint8_t p[] = { 7 };
    (void)memset(&ca, 0, sizeof ca);
    (void)memset(&cb, 0, sizeof cb);
    TEST_ASSERT_EQUAL(MLC_OK, mlc_link_init(&a, &k_cfg, cap_tx, cap_deliver, &ca));
    TEST_ASSERT_EQUAL(MLC_OK, mlc_link_init(&b, &k_cfg, cap_tx, cap_deliver, &cb));

    (void)mlc_link_send(&a, p, 1U, 0U);
    mlc_link_rx_bytes(&b, ca.wire, ca.n, 1U);     /* B delivers and sends an ACK ... */
    cap_clear(&cb);                               /* ... which is lost */
    (void)mlc_link_send(&b, p, 1U, 2U);           /* B's own DATA carries ack = 1 */
    mlc_link_rx_bytes(&a, cb.wire, cb.n, 3U);
    TEST_ASSERT_EQUAL(1, mlc_link_idle(&a));
    TEST_ASSERT_EQUAL(0U, a.stats.rx_ack);        /* freed by the piggyback alone */
    mlc_link_poll(&a, 50U);
    TEST_ASSERT_EQUAL(0U, a.stats.timeouts);
}

/* ---------------- simulator runs ---------------- */
static link_sim_result_t g_r;

static void expect_clean_completion(const link_sim_cfg_t *c, const link_sim_result_t *r)
{
    TEST_ASSERT_TRUE_MESSAGE(r->completed, "did not complete");
    TEST_ASSERT_EQUAL(c->msgs_ab, r->delivered_ab);
    TEST_ASSERT_EQUAL(c->msgs_ba, r->delivered_ba);
    TEST_ASSERT_EQUAL_MESSAGE(0U, r->content_errors, "duplicate, gap, reorder or undetected corruption");
}

static void test_sim_clean_channel_no_retransmissions(void)
{
    link_sim_cfg_t c = link_sim_default();
    c.flip_ppm = 0U; c.drop_ppm = 0U; c.msgs_ab = 600U;      /* > 256: sequence numbers wrap */
    link_sim_run(&c, &g_r);
    expect_clean_completion(&c, &g_r);
    TEST_ASSERT_EQUAL(0U, g_r.a.tx_retx);
    TEST_ASSERT_EQUAL(0U, g_r.a.timeouts);
}

static void test_sim_bidirectional_traffic(void)
{
    link_sim_cfg_t c = link_sim_default();
    c.msgs_ab = 400U; c.msgs_ba = 400U;
    link_sim_run(&c, &g_r);
    expect_clean_completion(&c, &g_r);
    TEST_ASSERT_EQUAL(0U, g_r.a.tx_retx + g_r.b.tx_retx);
}

static void test_sim_bit_errors(void)
{
    link_sim_cfg_t c = link_sim_default();
    c.flip_ppm = 2000U;          /* 0.2 % of bytes get a flipped bit */
    c.msgs_ab = 400U; c.msgs_ba = 200U;
    link_sim_run(&c, &g_r);
    expect_clean_completion(&c, &g_r);
    TEST_ASSERT_GREATER_THAN(0U, g_r.bytes_flipped);
    TEST_ASSERT_GREATER_THAN(0U, g_r.a.tx_retx);
    TEST_ASSERT_GREATER_THAN(0U, g_r.b.rx_crc_err + g_r.b.rx_bad_frame + g_r.b.rx_abort);
}

static void test_sim_frame_drops(void)
{
    link_sim_cfg_t c = link_sim_default();
    c.drop_ppm = 100000U;        /* 10 % of frames (DATA, ACK, NACK) vanish */
    c.msgs_ab = 400U; c.msgs_ba = 100U;
    link_sim_run(&c, &g_r);
    expect_clean_completion(&c, &g_r);
    TEST_ASSERT_GREATER_THAN(0U, g_r.frames_dropped);
    TEST_ASSERT_GREATER_THAN(0U, g_r.a.timeouts + g_r.a.rx_nack);
}

static void test_sim_only_acks_lost_gives_duplicates_not_double_delivery(void)
{
    /* Window 1 (stop-and-wait): with a larger window a lost ACK is usually covered by the next
     * cumulative ACK, so only here does every lost ACK force a timeout and a duplicate DATA. */
    link_sim_cfg_t c = link_sim_default();
    c.window = 1U;
    c.drop_ppm = 200000U; c.lossy_ab = 0U; c.lossy_ba = 1U;   /* only the ACK path is lossy */
    c.msgs_ab = 300U;
    link_sim_run(&c, &g_r);
    expect_clean_completion(&c, &g_r);
    TEST_ASSERT_GREATER_THAN(0U, g_r.a.timeouts);
    TEST_ASSERT_GREATER_THAN(0U, g_r.b.rx_dup);
    TEST_ASSERT_EQUAL(0U, g_r.b.rx_crc_err);                  /* forward path was clean */
}

static void test_sim_every_window_size_and_fcs(void)
{
    for (uint8_t w = 1U; w <= MLC_LINK_MAX_WINDOW; w++)
    {
        for (uint32_t fcs = 0U; fcs < 2U; fcs++)
        {
            link_sim_cfg_t c = link_sim_default();
            c.window = w; c.fcs = (mlc_fcs_t)fcs;
            c.flip_ppm = 500U; c.drop_ppm = 20000U;
            c.msgs_ab = 150U; c.msgs_ba = 50U;
            c.seed = 0xC0FFEEU + w + (fcs << 8U);
            link_sim_run(&c, &g_r);
            expect_clean_completion(&c, &g_r);
        }
    }
}

static void test_sim_harsh_channel_many_seeds(void)
{
    for (uint32_t seed = 1U; seed <= 8U; seed++)
    {
        link_sim_cfg_t c = link_sim_default();
        c.flip_ppm = 5000U; c.drop_ppm = 100000U; c.latency_ms = 3U;
        c.msgs_ab = 150U; c.msgs_ba = 150U; c.seed = seed * 7919U;
        link_sim_run(&c, &g_r);
        expect_clean_completion(&c, &g_r);
    }
}

/* ---------------- selective repeat ---------------- */
static void test_sr_every_window_and_harsh_channel(void)
{
    for (uint8_t w = 1U; w <= MLC_LINK_MAX_WINDOW; w++)
    {
        link_sim_cfg_t c = link_sim_default();
        c.arq = MLC_ARQ_SR; c.window = w; c.fcs = (mlc_fcs_t)(w & 1U);
        c.flip_ppm = 500U; c.drop_ppm = 20000U;
        c.msgs_ab = 150U; c.msgs_ba = 50U; c.seed = 0x5E1EC7U + w;
        link_sim_run(&c, &g_r);
        expect_clean_completion(&c, &g_r);
    }
    for (uint32_t seed = 1U; seed <= 8U; seed++)
    {
        link_sim_cfg_t c = link_sim_default();
        c.arq = MLC_ARQ_SR;
        c.flip_ppm = 5000U; c.drop_ppm = 100000U; c.latency_ms = 3U;
        c.msgs_ab = 150U; c.msgs_ba = 150U; c.seed = seed * 104729U;
        link_sim_run(&c, &g_r);
        expect_clean_completion(&c, &g_r);
    }
}

static void test_sr_resends_fewer_frames_than_gbn(void)
{
    uint32_t retx[2];
    for (uint8_t arq = 0U; arq < 2U; arq++)
    {
        link_sim_cfg_t c = link_sim_default();
        c.arq = arq; c.flip_ppm = 1000U; c.msgs_ab = 1000U; c.payload_len = 64U; c.seed = 42U;
        link_sim_run(&c, &g_r);
        expect_clean_completion(&c, &g_r);
        retx[arq] = g_r.a.tx_retx;
    }
    TEST_ASSERT_LESS_THAN(retx[0] / 2U, retx[1]);
}

static void test_sr_nack_resends_only_the_named_frame(void)
{
    mlc_link_t     a, b;
    cap_t          ca, cb;
    mlc_link_cfg_t cfg = k_cfg;
    uint8_t        frames[4][128];
    size_t         flen[4];
    cfg.arq = MLC_ARQ_SR;
    (void)memset(&ca, 0, sizeof ca); (void)memset(&cb, 0, sizeof cb);
    TEST_ASSERT_EQUAL(MLC_OK, mlc_link_init(&a, &cfg, cap_tx, cap_deliver, &ca));
    TEST_ASSERT_EQUAL(MLC_OK, mlc_link_init(&b, &cfg, cap_tx, cap_deliver, &cb));
    for (uint8_t i = 0U; i < 4U; i++)                     /* capture each DATA frame separately */
    {
        const uint8_t p[1] = { (uint8_t)(0x40U + i) };
        ca.n = 0U;
        TEST_ASSERT_EQUAL(MLC_OK, mlc_link_send(&a, p, 1U, 0U));
        (void)memcpy(frames[i], ca.wire, ca.n); flen[i] = ca.n;
    }
    for (uint8_t i = 0U; i < 4U; i++)                     /* frame 1 is lost: B gets 0, 2, 3 */
    {
        if (i != 1U) { mlc_link_rx_bytes(&b, frames[i], flen[i], 1U); }
    }
    TEST_ASSERT_EQUAL(1U, cb.delivered_n);               /* 0 delivered, 2 and 3 held */
    TEST_ASSERT_EQUAL(1U, b.stats.tx_nack);              /* one NACK for the gap */
    ca.n = 0U; ca.frames = 0U;
    mlc_link_rx_bytes(&a, cb.wire, cb.n, 2U);            /* A gets B's ACKs/SACKs + NACK(1) */
    TEST_ASSERT_EQUAL(1U, a.stats.tx_retx);              /* only frame 1 resent */
    cb.n = 0U;
    mlc_link_rx_bytes(&b, ca.wire, ca.n, 3U);
    TEST_ASSERT_EQUAL(4U, cb.delivered_n);               /* 1, then held 2 and 3, in order */
    TEST_ASSERT_EQUAL_UINT8(0x40U, cb.delivered[0]);
    TEST_ASSERT_EQUAL_UINT8(0x41U, cb.delivered[1]);
    TEST_ASSERT_EQUAL_UINT8(0x42U, cb.delivered[2]);
    TEST_ASSERT_EQUAL_UINT8(0x43U, cb.delivered[3]);
    mlc_link_rx_bytes(&a, cb.wire, cb.n, 4U);
    TEST_ASSERT_EQUAL(1, mlc_link_idle(&a));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_init_validates_config);
    RUN_TEST(test_window_limits_outstanding_frames);
    RUN_TEST(test_timeout_resends_everything_with_backoff);
    RUN_TEST(test_two_links_exchange_and_ack);
    RUN_TEST(test_ack_outside_window_is_ignored);
    RUN_TEST(test_nack_triggers_immediate_go_back_n);
    RUN_TEST(test_piggybacked_ack_frees_window_without_timeout);
    RUN_TEST(test_sim_clean_channel_no_retransmissions);
    RUN_TEST(test_sim_bidirectional_traffic);
    RUN_TEST(test_sim_bit_errors);
    RUN_TEST(test_sim_frame_drops);
    RUN_TEST(test_sim_only_acks_lost_gives_duplicates_not_double_delivery);
    RUN_TEST(test_sim_every_window_size_and_fcs);
    RUN_TEST(test_sim_harsh_channel_many_seeds);
    RUN_TEST(test_sr_every_window_and_harsh_channel);
    RUN_TEST(test_sr_resends_fewer_frames_than_gbn);
    RUN_TEST(test_sr_nack_resends_only_the_named_frame);
    return UNITY_END();
}
