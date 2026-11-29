/* Public API (mlc_api.h) and management service (mlc_mgmt.h): two endpoints joined by an in-memory
 * wire with a fake millisecond clock. The wire can be cut or corrupted to drive the health monitor. */
#include <string.h>

#include "unity.h"
#include "mlc/mlc_api.h"
#include "mlc/mlc_mgmt.h"

void setUp(void) {}
void tearDown(void) {}

/* ---------------- harness ---------------- */
typedef struct
{
    uint8_t  buf[8192];
    size_t   n;
} pipe_t;

typedef struct
{
    pipe_t  *out;           /* bytes this end transmits */
    uint32_t locks;
    uint32_t unlocks;
    int      depth;
    int      max_depth;
} end_t;

static uint32_t g_now;
static int      g_cut;            /* 1: wire drops everything */
static uint32_t g_flip_every;     /* corrupt one byte in every N transmitted (0 = clean) */
static uint32_t g_tx_count;

static void port_tx(void *ctx, const uint8_t *w, size_t len)
{
    end_t *e = (end_t *)ctx;
    for (size_t i = 0U; i < len; i++)
    {
        uint8_t b = w[i];
        g_tx_count++;
        if ((g_flip_every != 0U) && ((g_tx_count % g_flip_every) == 0U)) { b ^= 0x10U; }
        if ((g_cut == 0) && (e->out->n < sizeof e->out->buf)) { e->out->buf[e->out->n++] = b; }
    }
}
static uint32_t port_now(void *ctx) { (void)ctx; return g_now; }
static void port_lock(void *ctx)
{
    end_t *e = (end_t *)ctx;
    e->locks++; e->depth++;
    if (e->depth > e->max_depth) { e->max_depth = e->depth; }
}
static void port_unlock(void *ctx) { end_t *e = (end_t *)ctx; e->unlocks++; e->depth--; }

static pipe_t       g_ab, g_ba;
static end_t        g_ea, g_eb;
static mlc_handle_t g_a, g_b;

static void open_pair(const mlc_config_t *cfg)
{
    (void)memset(&g_ab, 0, sizeof g_ab); (void)memset(&g_ba, 0, sizeof g_ba);
    (void)memset(&g_ea, 0, sizeof g_ea); (void)memset(&g_eb, 0, sizeof g_eb);
    (void)memset(&g_a, 0, sizeof g_a);   (void)memset(&g_b, 0, sizeof g_b);
    g_now = 1000U; g_cut = 0; g_flip_every = 0U; g_tx_count = 0U;
    g_ea.out = &g_ab; g_eb.out = &g_ba;
    const mlc_port_t pa = { port_tx, port_now, port_lock, port_unlock, &g_ea };
    const mlc_port_t pb = { port_tx, port_now, port_lock, port_unlock, &g_eb };
    TEST_ASSERT_EQUAL(MLC_OK, mlc_open(&g_a, cfg, &pa));
    TEST_ASSERT_EQUAL(MLC_OK, mlc_open(&g_b, cfg, &pb));
}

static void deliver(pipe_t *p, mlc_handle_t *to)
{
    if (p->n != 0U)
    {
        uint8_t tmp[sizeof p->buf];
        const size_t n = p->n;
        (void)memcpy(tmp, p->buf, n);
        p->n = 0U;
        mlc_rx_bytes(to, tmp, n);
    }
}

/* advance the clock by ms, 1 ms per step, moving bytes and polling both ends */
static void run(uint32_t ms, mlc_dev_t *dev_b)
{
    for (uint32_t i = 0U; i < ms; i++)
    {
        g_now++;
        deliver(&g_ab, &g_b);
        deliver(&g_ba, &g_a);
        mlc_poll(&g_a);
        mlc_poll(&g_b);
        if (dev_b != NULL) { mlc_dev_service(dev_b); }
    }
}

static uint32_t rd32(const uint8_t *p);

static mlc_config_t defaults(void)
{
    mlc_config_t c;
    TEST_ASSERT_EQUAL(MLC_OK, mlc_config_default(&c));
    return c;
}

static mlc_health_state_t state(mlc_handle_t *h)
{
    mlc_health_t hl;
    TEST_ASSERT_EQUAL(MLC_OK, mlc_get_health(h, &hl));
    return hl.state;
}

/* ---------------- configuration and lifecycle ---------------- */
static void test_version_and_strings(void)
{
    TEST_ASSERT_EQUAL_HEX32(MLC_API_VERSION, mlc_version());
    TEST_ASSERT_EQUAL_HEX32(0x00010100U, MLC_API_VERSION);
    TEST_ASSERT_EQUAL_STRING("OK", mlc_status_str(MLC_OK));
    TEST_ASSERT_EQUAL_STRING("E_VERSION", mlc_status_str(MLC_E_VERSION));
    TEST_ASSERT_EQUAL_STRING("E_UNKNOWN", mlc_status_str((mlc_status_t)-99));
    TEST_ASSERT_EQUAL_STRING("UP", mlc_health_str(MLC_HEALTH_UP));
    TEST_ASSERT_EQUAL_STRING("DEGRADED", mlc_health_str(MLC_HEALTH_DEGRADED));
    TEST_ASSERT_EQUAL_STRING("DOWN", mlc_health_str(MLC_HEALTH_DOWN));
}

static void test_config_check(void)
{
    mlc_config_t c = defaults();
    TEST_ASSERT_EQUAL(MLC_OK, mlc_config_check(&c));
    TEST_ASSERT_EQUAL(MLC_E_NULL, mlc_config_default(NULL));
    TEST_ASSERT_EQUAL(MLC_E_NULL, mlc_config_check(NULL));
    c.api_version = 0x00020000U; TEST_ASSERT_EQUAL(MLC_E_VERSION, mlc_config_check(&c));
    c.api_version = 0x00010700U; TEST_ASSERT_EQUAL(MLC_OK, mlc_config_check(&c));   /* minor differs: fine */
    c = defaults(); c.window = 0U;  TEST_ASSERT_EQUAL(MLC_E_ARG, mlc_config_check(&c));
    c = defaults(); c.window = 17U; TEST_ASSERT_EQUAL(MLC_E_ARG, mlc_config_check(&c));
    c = defaults(); c.rto_ms = 5U;  TEST_ASSERT_EQUAL(MLC_E_ARG, mlc_config_check(&c));
    c = defaults(); c.fcs = (mlc_fcs_t)7; TEST_ASSERT_EQUAL(MLC_E_ARG, mlc_config_check(&c));
    c = defaults(); c.keepalive_ms = c.down_after_ms; TEST_ASSERT_EQUAL(MLC_E_ARG, mlc_config_check(&c));
    c = defaults(); c.keepalive_ms = 0U; TEST_ASSERT_EQUAL(MLC_OK, mlc_config_check(&c));
    c = defaults(); c.degraded_retx_ppm = 1000001U; TEST_ASSERT_EQUAL(MLC_E_ARG, mlc_config_check(&c));
    c = defaults(); c.arq = MLC_ARQ_SR; TEST_ASSERT_EQUAL(MLC_OK, mlc_config_check(&c));
    TEST_ASSERT_EQUAL(MLC_ARQ_GBN, defaults().arq);
}

static void test_open_close_and_state_errors(void)
{
    mlc_handle_t h;
    uint8_t      b[4] = { 0 };
    size_t       n;
    mlc_stats_t  s;
    end_t        e = { &g_ab, 0U, 0U, 0, 0 };
    const mlc_config_t c = defaults();
    const mlc_port_t ok  = { port_tx, port_now, NULL, NULL, &e };
    const mlc_port_t bad = { NULL, port_now, NULL, NULL, &e };
    (void)memset(&h, 0, sizeof h);
    TEST_ASSERT_EQUAL(MLC_E_NULL, mlc_open(NULL, &c, &ok));
    TEST_ASSERT_EQUAL(MLC_E_NULL, mlc_open(&h, &c, NULL));
    TEST_ASSERT_EQUAL(MLC_E_NULL, mlc_open(&h, &c, &bad));
    TEST_ASSERT_EQUAL(MLC_E_STATE, mlc_send(&h, b, 1U));          /* not open yet */
    TEST_ASSERT_EQUAL(MLC_E_STATE, mlc_recv(&h, b, sizeof b, &n));
    TEST_ASSERT_EQUAL(MLC_E_STATE, mlc_get_stats(&h, &s));
    TEST_ASSERT_EQUAL(MLC_E_STATE, mlc_close(&h));
    TEST_ASSERT_EQUAL(MLC_OK, mlc_open(&h, &c, &ok));
    TEST_ASSERT_EQUAL(MLC_E_STATE, mlc_open(&h, &c, &ok));        /* already open */
    TEST_ASSERT_EQUAL(MLC_E_ARG, mlc_send(&h, b, 0U));
    TEST_ASSERT_EQUAL(MLC_E_ARG, mlc_send(&h, b, MLC_MAX_MESSAGE + 1U));
    TEST_ASSERT_EQUAL(MLC_E_NULL, mlc_send(&h, NULL, 1U));
    TEST_ASSERT_EQUAL(MLC_OK, mlc_close(&h));
    TEST_ASSERT_EQUAL(MLC_E_STATE, mlc_send(&h, b, 1U));
    TEST_ASSERT_EQUAL(MLC_OK, mlc_open(&h, &c, &ok));              /* re-open after close */
}

/* ---------------- data path ---------------- */
static void test_send_recv_in_order(void)
{
    mlc_config_t c = defaults();
    uint8_t      m[MLC_MAX_MESSAGE];
    size_t       n = 0U;
    c.window = 4U;
    open_pair(&c);
    TEST_ASSERT_EQUAL(MLC_E_TIMEOUT, mlc_recv(&g_b, m, sizeof m, &n));
    for (uint8_t i = 0U; i < 20U; i++)
    {
        uint8_t p[3] = { i, (uint8_t)(i * 3U), 0xA5U };
        while (mlc_send(&g_a, p, sizeof p) == MLC_E_NOSPACE) { run(1U, NULL); }
    }
    run(50U, NULL);
    for (uint8_t i = 0U; i < 20U; i++)
    {
        TEST_ASSERT_EQUAL(MLC_OK, mlc_recv(&g_b, m, sizeof m, &n));
        TEST_ASSERT_EQUAL(3U, n);
        TEST_ASSERT_EQUAL_UINT8(i, m[0]);
        TEST_ASSERT_EQUAL_UINT8((uint8_t)(i * 3U), m[1]);
    }
    TEST_ASSERT_EQUAL(MLC_E_TIMEOUT, mlc_recv(&g_b, m, sizeof m, &n));
    mlc_stats_t s;
    TEST_ASSERT_EQUAL(MLC_OK, mlc_get_stats(&g_a, &s));
    TEST_ASSERT_EQUAL(20U, s.msg_sent);
    TEST_ASSERT_EQUAL(MLC_OK, mlc_get_stats(&g_b, &s));
    TEST_ASSERT_EQUAL(20U, s.msg_received);
    TEST_ASSERT_EQUAL(0U, s.msg_dropped);
    TEST_ASSERT_EQUAL(4U, mlc_send_space(&g_a));
    /* every lock was released, and the API never nests its own lock */
    TEST_ASSERT_EQUAL(g_ea.locks, g_ea.unlocks);
    TEST_ASSERT_EQUAL(1, g_ea.max_depth);
}

static void test_recv_small_buffer_keeps_message(void)
{
    mlc_config_t c = defaults();
    uint8_t      m[8];
    size_t       n = 0U;
    const uint8_t p[6] = { 1, 2, 3, 4, 5, 6 };
    open_pair(&c);
    TEST_ASSERT_EQUAL(MLC_OK, mlc_send(&g_a, p, sizeof p));
    run(5U, NULL);
    TEST_ASSERT_EQUAL(MLC_E_NOSPACE, mlc_recv(&g_b, m, 4U, &n));
    TEST_ASSERT_EQUAL(6U, n);
    TEST_ASSERT_EQUAL(MLC_OK, mlc_recv(&g_b, m, sizeof m, &n));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(p, m, 6U);
}

/* ---------------- health monitor ---------------- */
static void test_idle_link_stays_up_with_keepalives(void)
{
    mlc_config_t c = defaults();
    mlc_stats_t  s;
    open_pair(&c);
    run(10000U, NULL);                     /* 10 s, no data */
    TEST_ASSERT_EQUAL(MLC_HEALTH_UP, state(&g_a));
    TEST_ASSERT_EQUAL(MLC_HEALTH_UP, state(&g_b));
    TEST_ASSERT_EQUAL(MLC_OK, mlc_get_stats(&g_a, &s));
    TEST_ASSERT_UINT32_WITHIN(2U, 20U, s.link.tx_ctrl);   /* one per 500 ms */
    TEST_ASSERT_UINT32_WITHIN(2U, 20U, s.link.rx_ctrl);
    TEST_ASSERT_EQUAL(0U, s.health_changes);
}

static void test_no_keepalive_goes_down(void)
{
    mlc_config_t c = defaults();
    c.keepalive_ms = 0U;
    open_pair(&c);
    run(1999U, NULL);
    TEST_ASSERT_EQUAL(MLC_HEALTH_UP, state(&g_a));
    run(2U, NULL);
    TEST_ASSERT_EQUAL(MLC_HEALTH_DOWN, state(&g_a));
}

static void test_cut_wire_down_then_recovers(void)
{
    mlc_config_t c = defaults();
    mlc_health_t hl;
    mlc_stats_t  s;
    open_pair(&c);
    run(1000U, NULL);
    g_cut = 1;
    run(1400U, NULL);
    TEST_ASSERT_EQUAL(MLC_HEALTH_UP, state(&g_a));        /* last keepalive < 2 s ago */
    run(1200U, NULL);
    TEST_ASSERT_EQUAL(MLC_HEALTH_DOWN, state(&g_a));
    TEST_ASSERT_EQUAL(MLC_HEALTH_DOWN, state(&g_b));
    TEST_ASSERT_EQUAL(MLC_OK, mlc_get_health(&g_a, &hl));
    TEST_ASSERT_GREATER_OR_EQUAL(2000U, hl.ms_since_rx);
    g_cut = 0;
    run(600U, NULL);                                      /* next keepalive arrives */
    TEST_ASSERT_EQUAL(MLC_HEALTH_UP, state(&g_a));
    TEST_ASSERT_EQUAL(MLC_HEALTH_UP, state(&g_b));
    TEST_ASSERT_EQUAL(MLC_OK, mlc_get_stats(&g_a, &s));
    TEST_ASSERT_EQUAL(2U, s.health_changes);              /* UP -> DOWN -> UP */
}

static void test_bit_errors_degrade_then_clear(void)
{
    mlc_config_t c = defaults();
    mlc_health_t hl;
    uint8_t      m[MLC_MAX_MESSAGE];
    size_t       n;
    uint8_t      p[32];
    (void)memset(p, 0x3C, sizeof p);
    open_pair(&c);
    g_flip_every = 997U;                                  /* ~1 corrupted byte per 25 frames */
    for (uint32_t t = 0U; t < 3000U; t++)
    {
        (void)mlc_send(&g_a, p, sizeof p);
        run(1U, NULL);
        while (mlc_recv(&g_b, m, sizeof m, &n) == MLC_OK) { }
    }
    TEST_ASSERT_EQUAL(MLC_OK, mlc_get_health(&g_b, &hl));
    TEST_ASSERT_EQUAL(MLC_HEALTH_DEGRADED, hl.state);
    TEST_ASSERT_GREATER_THAN(10000U, hl.frame_err_ppm);   /* > 1 % */
    TEST_ASSERT_GREATER_THAN(0U, hl.frames_bad);
    {
        mlc_health_t ha;                                  /* sender sees the retransmissions */
        TEST_ASSERT_EQUAL(MLC_OK, mlc_get_health(&g_a, &ha));
        TEST_ASSERT_GREATER_THAN(0U, ha.retx_ppm);
    }
    g_flip_every = 0U;
    for (uint32_t t = 0U; t < 2500U; t++)
    {
        (void)mlc_send(&g_a, p, sizeof p);
        run(1U, NULL);
        while (mlc_recv(&g_b, m, sizeof m, &n) == MLC_OK) { }
    }
    TEST_ASSERT_EQUAL(MLC_OK, mlc_get_health(&g_b, &hl));
    TEST_ASSERT_EQUAL(MLC_HEALTH_UP, hl.state);
    TEST_ASSERT_EQUAL(0U, hl.frame_err_ppm);
    TEST_ASSERT_EQUAL(0U, hl.frames_bad);
    TEST_ASSERT_EQUAL(MLC_HEALTH_UP, state(&g_a));
}

static void test_full_queue_pauses_link_without_loss(void)
{
    mlc_config_t c = defaults();
    mlc_stats_t  s;
    uint8_t      m[MLC_MAX_MESSAGE];
    size_t       n;
    uint32_t     sent = 0U;
    open_pair(&c);
    for (uint32_t t = 0U; (t < 3000U) && (sent < (MLC_RXQ_DEPTH + 20U)); t++)   /* receiver never reads */
    {
        const uint8_t p[2] = { (uint8_t)sent, 7U };
        if (mlc_send(&g_a, p, sizeof p) == MLC_OK) { sent++; }
        run(1U, NULL);
    }
    TEST_ASSERT_EQUAL(MLC_RXQ_DEPTH + c.window, sent);   /* sender stalls: 32 queued + one window held */
    TEST_ASSERT_EQUAL(0U, mlc_send_space(&g_a));
    TEST_ASSERT_EQUAL(MLC_OK, mlc_get_stats(&g_b, &s));
    TEST_ASSERT_EQUAL(MLC_RXQ_DEPTH, s.msg_received);
    TEST_ASSERT_EQUAL(0U, s.msg_dropped);
    TEST_ASSERT_GREATER_THAN(0U, s.link.rx_busy);
    TEST_ASSERT_EQUAL(MLC_HEALTH_UP, state(&g_b));       /* busy is flow control, not a fault */
    for (uint32_t i = 0U; i < sent; i++)                 /* reader catches up: every message, in order */
    {
        uint32_t guard = 0U;
        while ((mlc_recv(&g_b, m, sizeof m, &n) != MLC_OK) && (guard < 5000U)) { run(1U, NULL); guard++; }
        TEST_ASSERT_EQUAL(2U, n);
        TEST_ASSERT_EQUAL_UINT8((uint8_t)i, m[0]);
    }
    TEST_ASSERT_EQUAL(MLC_OK, mlc_get_stats(&g_b, &s));
    TEST_ASSERT_EQUAL(0U, s.msg_dropped);
    TEST_ASSERT_EQUAL(MLC_OK, mlc_reset_stats(&g_b));
    TEST_ASSERT_EQUAL(MLC_OK, mlc_get_stats(&g_b, &s));
    TEST_ASSERT_EQUAL(0U, s.link.rx_frames);
}

static void test_selective_repeat_session_chosen_by_peer(void)
{
    mlc_config_t c = defaults();
    mlc_config_t got;
    uint8_t      m[MLC_MAX_MESSAGE];
    size_t       n;
    uint32_t     got_n = 0U;
    open_pair(&c);                                         /* both start as Go-Back-N */
    g_a.link.cfg.arq = MLC_ARQ_SR;                         /* host side chooses SR ... */
    mlc_link_send_reset(&g_a.link);                        /* ... and starts a session */
    run(5U, NULL);
    TEST_ASSERT_EQUAL(1, mlc_link_reset_acked(&g_a.link));
    TEST_ASSERT_EQUAL(MLC_OK, mlc_get_config(&g_b, &got));
    TEST_ASSERT_EQUAL(MLC_ARQ_SR, got.arq);                /* device adopted it */
    g_flip_every = 499U;
    for (uint32_t t = 0U; (t < 20000U) && (got_n < 300U); t++)
    {
        uint8_t p[40];
        (void)memset(p, (int)(got_n & 0xFFU), sizeof p);
        p[0] = (uint8_t)(t & 0xFFU);
        while (mlc_send(&g_a, p, sizeof p) == MLC_OK) { }  /* keep the window full */
        run(1U, NULL);
        while (mlc_recv(&g_b, m, sizeof m, &n) == MLC_OK) { got_n++; }
    }
    TEST_ASSERT_GREATER_OR_EQUAL(300U, got_n);
    TEST_ASSERT_GREATER_THAN(0U, g_b.link.stats.rx_out_of_order);   /* held ahead of a gap */
    TEST_ASSERT_GREATER_THAN(0U, g_b.link.stats.rx_crc_err);
}

static void test_update_request_arms_the_platform(void)
{
    mlc_config_t c = defaults();
    mlc_dev_t    dev;
    uint8_t      m[MLC_MAX_MESSAGE];
    size_t       n;
    open_pair(&c);
    TEST_ASSERT_EQUAL(MLC_OK, mlc_dev_init(&dev, &g_b));
    dev.fw_id = 0xC0DE1234U;
    const uint8_t ver[3] = { MLC_CHAN_MGMT, MLC_OP_VERSION, 1U };
    TEST_ASSERT_EQUAL(MLC_OK, mlc_send(&g_a, ver, sizeof ver));
    run(10U, &dev);
    TEST_ASSERT_EQUAL(MLC_OK, mlc_recv(&g_a, m, sizeof m, &n));
    TEST_ASSERT_EQUAL(16U, n);
    TEST_ASSERT_EQUAL_HEX32(0xC0DE1234U, rd32(&m[12]));

    uint8_t up[11] = { MLC_CHAN_MGMT, MLC_OP_UPDATE, 2U, 0x00, 0xE4, 0, 0, 0x78, 0x56, 0x34, 0x12 };  /* 58368 B */
    TEST_ASSERT_EQUAL(MLC_OK, mlc_send(&g_a, up, sizeof up));
    run(10U, &dev);
    TEST_ASSERT_EQUAL(MLC_OK, mlc_recv(&g_a, m, sizeof m, &n));
    TEST_ASSERT_EQUAL_INT8(MLC_E_STATE, (int8_t)m[3]);                /* platform said: unsupported */
    TEST_ASSERT_EQUAL(0U, dev.update_pending);

    dev.update_max = 65536U;
    up[2] = 3U; up[4] = 0x01; up[5] = 0x01;                              /* 0x10100 > max */
    TEST_ASSERT_EQUAL(MLC_OK, mlc_send(&g_a, up, sizeof up));
    run(10U, &dev);
    TEST_ASSERT_EQUAL(MLC_OK, mlc_recv(&g_a, m, sizeof m, &n));
    TEST_ASSERT_EQUAL_INT8(MLC_E_ARG, (int8_t)m[3]);
    up[2] = 4U; up[4] = 0xE4; up[5] = 0x00;
    TEST_ASSERT_EQUAL(MLC_OK, mlc_send(&g_a, up, sizeof up));
    run(10U, &dev);
    TEST_ASSERT_EQUAL(MLC_OK, mlc_recv(&g_a, m, sizeof m, &n));
    TEST_ASSERT_EQUAL_INT8(MLC_OK, (int8_t)m[3]);
    TEST_ASSERT_EQUAL_UINT8(4U, m[2]);
    TEST_ASSERT_EQUAL(1U, dev.update_pending);
    TEST_ASSERT_EQUAL(58368U, dev.update_size);
    TEST_ASSERT_EQUAL_HEX32(0x12345678U, dev.update_crc);
    TEST_ASSERT_EQUAL(1, mlc_link_idle(&g_b.link));                    /* reply acknowledged */
}

/* ---------------- reconfiguration ---------------- */
static void test_set_config_window_and_fcs_rule(void)
{
    mlc_config_t c = defaults();
    mlc_config_t got;
    const uint8_t p[1] = { 1 };
    open_pair(&c);
    c.window = 2U;
    TEST_ASSERT_EQUAL(MLC_OK, mlc_set_config(&g_a, &c));
    TEST_ASSERT_EQUAL(MLC_OK, mlc_get_config(&g_a, &got));
    TEST_ASSERT_EQUAL(2U, got.window);
    TEST_ASSERT_EQUAL(MLC_OK, mlc_send(&g_a, p, 1U));
    TEST_ASSERT_EQUAL(MLC_OK, mlc_send(&g_a, p, 1U));
    TEST_ASSERT_EQUAL(MLC_E_NOSPACE, mlc_send(&g_a, p, 1U));
    c.window = 1U;                                        /* shrink below what is in flight */
    TEST_ASSERT_EQUAL(MLC_OK, mlc_set_config(&g_a, &c));
    TEST_ASSERT_EQUAL(0U, mlc_send_space(&g_a));
    run(20U, NULL);
    TEST_ASSERT_EQUAL(1U, mlc_send_space(&g_a));
    c.fcs = MLC_FCS_CRC32;
    TEST_ASSERT_EQUAL(MLC_E_STATE, mlc_set_config(&g_a, &c));
    c.fcs = MLC_FCS_CRC16; c.arq = MLC_ARQ_SR;            /* ARQ only changes with a new session */
    TEST_ASSERT_EQUAL(MLC_E_STATE, mlc_set_config(&g_a, &c));
    c.arq = 2U;
    TEST_ASSERT_EQUAL(MLC_E_ARG, mlc_set_config(&g_a, &c));
    c = defaults(); c.window = 0U;
    TEST_ASSERT_EQUAL(MLC_E_ARG, mlc_set_config(&g_a, &c));
    TEST_ASSERT_EQUAL(MLC_OK, mlc_get_config(&g_a, &got));
    TEST_ASSERT_EQUAL(1U, got.window);                    /* unchanged by the refused calls */
    TEST_ASSERT_EQUAL(MLC_FCS_CRC16, got.fcs);
}

/* ---------------- management protocol ---------------- */
static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static size_t mgmt(const uint8_t *req, size_t len, uint8_t *resp)
{
    return mlc_mgmt_handle(&g_b, req, len, resp, MLC_MAX_MESSAGE);
}

static void test_mgmt_requests(void)
{
    mlc_config_t c = defaults();
    uint8_t      r[MLC_MAX_MESSAGE];
    size_t       n;
    open_pair(&c);
    for (uint8_t i = 0U; i < 5U; i++) { const uint8_t p[1] = { i }; (void)mlc_send(&g_a, p, 1U); }
    run(20U, NULL);

    const uint8_t ver[3] = { MLC_CHAN_MGMT, MLC_OP_VERSION, 0x42U };
    n = mgmt(ver, sizeof ver, r);
    TEST_ASSERT_EQUAL(16U, n);
    TEST_ASSERT_EQUAL_UINT8(MLC_CHAN_MGMT, r[0]);
    TEST_ASSERT_EQUAL_UINT8(MLC_OP_VERSION | MLC_OP_RESPONSE, r[1]);
    TEST_ASSERT_EQUAL_UINT8(0x42U, r[2]);
    TEST_ASSERT_EQUAL_INT8(MLC_OK, (int8_t)r[3]);
    TEST_ASSERT_EQUAL_HEX32(MLC_API_VERSION, rd32(&r[4]));
    TEST_ASSERT_EQUAL(MLC_MAX_MESSAGE, rd32(&r[8]));

    const uint8_t st0[4] = { MLC_CHAN_MGMT, MLC_OP_GET_STATS, 1U, 0U };
    n = mgmt(st0, sizeof st0, r);
    TEST_ASSERT_EQUAL(4U + 3U + (14U * 4U), n);
    TEST_ASSERT_EQUAL_UINT8(0U, r[4]);
    TEST_ASSERT_EQUAL_UINT8(2U, r[5]);
    TEST_ASSERT_EQUAL_UINT8(14U, r[6]);
    TEST_ASSERT_EQUAL(5U, rd32(&r[7 + (4 * 5)]));         /* rx_delivered */
    const uint8_t st1[4] = { MLC_CHAN_MGMT, MLC_OP_GET_STATS, 2U, 1U };
    n = mgmt(st1, sizeof st1, r);
    TEST_ASSERT_EQUAL(4U + 3U + (11U * 4U), n);
    TEST_ASSERT_EQUAL(5U, rd32(&r[7 + (4 * (22 - 14))])); /* msg_received */
    const uint8_t st2[4] = { MLC_CHAN_MGMT, MLC_OP_GET_STATS, 3U, 2U };
    n = mgmt(st2, sizeof st2, r);
    TEST_ASSERT_EQUAL(4U, n);
    TEST_ASSERT_EQUAL_INT8(MLC_E_ARG, (int8_t)r[3]);

    const uint8_t hq[3] = { MLC_CHAN_MGMT, MLC_OP_GET_HEALTH, 4U };
    n = mgmt(hq, sizeof hq, r);
    TEST_ASSERT_EQUAL(4U + 33U, n);
    TEST_ASSERT_EQUAL_UINT8(MLC_HEALTH_UP, r[4]);

    const uint8_t gc[3] = { MLC_CHAN_MGMT, MLC_OP_GET_CONFIG, 5U };
    n = mgmt(gc, sizeof gc, r);
    TEST_ASSERT_EQUAL(4U + MLC_MGMT_CONFIG_LEN, n);
    TEST_ASSERT_EQUAL_UINT8(8U, r[4]);
    TEST_ASSERT_EQUAL(100U, rd32(&r[6]));

    uint8_t sc[3 + MLC_MGMT_CONFIG_LEN];
    sc[0] = MLC_CHAN_MGMT; sc[1] = MLC_OP_SET_CONFIG; sc[2] = 6U;
    (void)memcpy(&sc[3], &r[4], MLC_MGMT_CONFIG_LEN);
    sc[3] = 4U;                                           /* window 4 */
    n = mgmt(sc, sizeof sc, r);
    TEST_ASSERT_EQUAL_INT8(MLC_OK, (int8_t)r[3]);
    TEST_ASSERT_EQUAL_UINT8(4U, r[4]);
    TEST_ASSERT_EQUAL(4U, g_b.cfg.window);
    sc[3] = 17U;                                          /* refused, old value reported */
    n = mgmt(sc, sizeof sc, r);
    TEST_ASSERT_EQUAL_INT8(MLC_E_ARG, (int8_t)r[3]);
    TEST_ASSERT_EQUAL(4U + MLC_MGMT_CONFIG_LEN, n);
    TEST_ASSERT_EQUAL_UINT8(4U, r[4]);
    n = mgmt(sc, 10U, r);                                 /* truncated block */
    TEST_ASSERT_EQUAL_INT8(MLC_E_ARG, (int8_t)r[3]);

    const uint8_t rs[3] = { MLC_CHAN_MGMT, MLC_OP_RESET_STATS, 7U };
    n = mgmt(rs, sizeof rs, r);
    TEST_ASSERT_EQUAL(4U, n);
    TEST_ASSERT_EQUAL_INT8(MLC_OK, (int8_t)r[3]);
    TEST_ASSERT_EQUAL(0U, g_b.stats.msg_received);

    const uint8_t bad[3] = { MLC_CHAN_MGMT, 0x7FU, 8U };
    n = mgmt(bad, sizeof bad, r);
    TEST_ASSERT_EQUAL(4U, n);
    TEST_ASSERT_EQUAL_UINT8(0xFFU, r[1]);
    TEST_ASSERT_EQUAL_INT8(MLC_E_ARG, (int8_t)r[3]);
    TEST_ASSERT_EQUAL(0U, mgmt(bad, 2U, r));              /* too short: no reply */
    const uint8_t data[3] = { MLC_CHAN_DATA, 1U, 2U };
    TEST_ASSERT_EQUAL(0U, mgmt(data, sizeof data, r));    /* not a mgmt message */
}

static void test_device_app_echo_and_mgmt_over_the_link(void)
{
    mlc_config_t c = defaults();
    mlc_dev_t    dev;
    uint8_t      m[MLC_MAX_MESSAGE];
    size_t       n;
    uint32_t     echoed = 0U;
    uint32_t     replies = 0U;
    c.window = 2U;                                        /* small window: replies must wait */
    open_pair(&c);
    TEST_ASSERT_EQUAL(MLC_E_NULL, mlc_dev_init(NULL, &g_b));
    TEST_ASSERT_EQUAL(MLC_OK, mlc_dev_init(&dev, &g_b));
    for (uint32_t i = 0U; i < 200U; i++)
    {
        uint8_t p[16];
        (void)memset(p, (int)(i & 0xFFU), sizeof p);
        p[0] = ((i % 10U) == 9U) ? (uint8_t)MLC_CHAN_MGMT : (uint8_t)MLC_CHAN_DATA;
        p[1] = ((i % 10U) == 9U) ? (uint8_t)MLC_OP_GET_HEALTH : p[1];
        p[2] = (uint8_t)i;
        while (mlc_send(&g_a, p, ((i % 10U) == 9U) ? 3U : sizeof p) == MLC_E_NOSPACE) { run(1U, &dev); }
        run(1U, &dev);
        while (mlc_recv(&g_a, m, sizeof m, &n) == MLC_OK)
        {
            if (m[0] == MLC_CHAN_DATA) { TEST_ASSERT_EQUAL(16U, n); echoed++; }
            else { TEST_ASSERT_EQUAL_UINT8(MLC_OP_GET_HEALTH | MLC_OP_RESPONSE, m[1]); replies++; }
        }
    }
    run(200U, &dev);
    while (mlc_recv(&g_a, m, sizeof m, &n) == MLC_OK)
    {
        if (m[0] == MLC_CHAN_DATA) { echoed++; } else { replies++; }
    }
    TEST_ASSERT_EQUAL(180U, echoed);
    TEST_ASSERT_EQUAL(20U, replies);
    TEST_ASSERT_EQUAL(180U, dev.data_echoed);
    TEST_ASSERT_EQUAL(20U, dev.mgmt_requests);
    mlc_stats_t s;
    TEST_ASSERT_EQUAL(MLC_OK, mlc_get_stats(&g_b, &s));
    TEST_ASSERT_EQUAL(0U, s.msg_dropped);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_version_and_strings);
    RUN_TEST(test_config_check);
    RUN_TEST(test_open_close_and_state_errors);
    RUN_TEST(test_send_recv_in_order);
    RUN_TEST(test_recv_small_buffer_keeps_message);
    RUN_TEST(test_idle_link_stays_up_with_keepalives);
    RUN_TEST(test_no_keepalive_goes_down);
    RUN_TEST(test_cut_wire_down_then_recovers);
    RUN_TEST(test_bit_errors_degrade_then_clear);
    RUN_TEST(test_full_queue_pauses_link_without_loss);
    RUN_TEST(test_set_config_window_and_fcs_rule);
    RUN_TEST(test_selective_repeat_session_chosen_by_peer);
    RUN_TEST(test_update_request_arms_the_platform);
    RUN_TEST(test_mgmt_requests);
    RUN_TEST(test_device_app_echo_and_mgmt_over_the_link);
    return UNITY_END();
}
