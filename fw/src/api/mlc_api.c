/**
 * @file mlc_api.c
 * @brief Public API: link endpoint with receive queue, keepalive and health monitoring.
 */
#include <stddef.h>

#include "mlc/mlc_api.h"

#define MLC_HANDLE_MAGIC  (0x4D4C4331U)   /* "MLC1" */
#define PPM               (1000000U)

/* ------------------------------------------------------------------ helpers */
static int is_open(const mlc_handle_t *h)
{
    return ((h != NULL) && (h->magic == MLC_HANDLE_MAGIC)) ? 1 : 0;
}

static void lock(const mlc_handle_t *h)
{
    if (h->port.lock != NULL)
    {
        h->port.lock(h->port.ctx);
    }
}

static void unlock(const mlc_handle_t *h)
{
    if (h->port.unlock != NULL)
    {
        h->port.unlock(h->port.ctx);
    }
}

static uint32_t now(const mlc_handle_t *h)
{
    return h->port.now_ms(h->port.ctx);
}

/* a / b in parts per million without overflow for any 32-bit counts */
static uint32_t ppm(uint32_t a, uint32_t b)
{
    uint32_t r = 0U;
    if (b != 0U)
    {
        const uint64_t q = ((uint64_t)a * PPM) / (uint64_t)b;
        r = (q > PPM) ? PPM : (uint32_t)q;
    }
    return r;
}

/* link callbacks: ctx is the handle */
static void on_tx(void *ctx, const uint8_t *wire, size_t len)
{
    mlc_handle_t *h = (mlc_handle_t *)ctx;
    h->port.tx(h->port.ctx, wire, len);
    h->last_tx_ms = now(h);
}

static void on_deliver(void *ctx, const uint8_t *payload, size_t len)
{
    mlc_handle_t *h = (mlc_handle_t *)ctx;
    if ((h->qhead - h->qtail) < MLC_RXQ_DEPTH)
    {
        const uint32_t i = h->qhead % MLC_RXQ_DEPTH;
        for (size_t k = 0U; k < len; k++)
        {
            h->q[i][k] = payload[k];
        }
        h->qlen[i] = (uint8_t)len;
        h->qhead++;
        h->stats.msg_received++;
        if ((h->qhead - h->qtail) >= MLC_RXQ_DEPTH)
        {
            mlc_link_set_rx_paused(&h->link, 1);    /* full: refuse (don't ACK) until mlc_recv */
        }
    }
    else
    {
        h->stats.msg_dropped++;
        h->period_drops++;
    }
}

/* ------------------------------------------------------------------ info */
uint32_t mlc_version(void)
{
    return MLC_API_VERSION;
}

const char *mlc_status_str(mlc_status_t st)
{
    const char *s;
    switch (st)
    {
        case MLC_OK:              s = "OK";              break;
        case MLC_E_NULL:          s = "E_NULL";          break;
        case MLC_E_ARG:           s = "E_ARG";           break;
        case MLC_E_NOSPACE:       s = "E_NOSPACE";       break;
        case MLC_E_FRAME_ABORT:   s = "E_FRAME_ABORT";   break;
        case MLC_E_FRAME_TOOLONG: s = "E_FRAME_TOOLONG"; break;
        case MLC_E_CRC:           s = "E_CRC";           break;
        case MLC_E_TIMEOUT:       s = "E_TIMEOUT";       break;
        case MLC_E_STATE:         s = "E_STATE";         break;
        case MLC_E_VERSION:       s = "E_VERSION";       break;
        default:                  s = "E_UNKNOWN";       break;
    }
    return s;
}

const char *mlc_health_str(mlc_health_state_t s)
{
    const char *r;
    switch (s)
    {
        case MLC_HEALTH_UP:       r = "UP";       break;
        case MLC_HEALTH_DEGRADED: r = "DEGRADED"; break;
        case MLC_HEALTH_DOWN:     r = "DOWN";     break;
        default:                  r = "DOWN";     break;
    }
    return r;
}

/* ------------------------------------------------------------------ configuration */
mlc_status_t mlc_config_default(mlc_config_t *cfg)
{
    mlc_status_t st = MLC_E_NULL;
    if (cfg != NULL)
    {
        cfg->api_version            = MLC_API_VERSION;
        cfg->window                 = 8U;
        cfg->fcs                    = MLC_FCS_CRC16;
        cfg->rto_ms                 = 100U;
        cfg->keepalive_ms           = 500U;
        cfg->down_after_ms          = 2000U;
        cfg->health_period_ms       = 1000U;
        cfg->degraded_frame_err_ppm = 10000U;     /* 1 % */
        cfg->degraded_retx_ppm      = 50000U;     /* 5 % */
        cfg->arq                    = MLC_ARQ_GBN;
        st = MLC_OK;
    }
    return st;
}

mlc_status_t mlc_config_check(const mlc_config_t *cfg)
{
    mlc_status_t st = MLC_OK;
    if (cfg == NULL)
    {
        st = MLC_E_NULL;
    }
    else if ((cfg->api_version >> 16) != MLC_API_VERSION_MAJOR)
    {
        st = MLC_E_VERSION;
    }
    else if ((cfg->window == 0U) || (cfg->window > MLC_LINK_MAX_WINDOW) ||
             ((cfg->fcs != MLC_FCS_CRC16) && (cfg->fcs != MLC_FCS_CRC32)) ||
             (cfg->rto_ms < 10U) || (cfg->rto_ms > 10000U) ||
             (cfg->down_after_ms < 100U) || (cfg->health_period_ms < 100U) ||
             ((cfg->keepalive_ms != 0U) && (cfg->keepalive_ms >= cfg->down_after_ms)) ||
             (cfg->degraded_frame_err_ppm > PPM) || (cfg->degraded_retx_ppm > PPM) || (cfg->arq > MLC_ARQ_SR))
    {
        st = MLC_E_ARG;
    }
    else
    {
        /* valid */
    }
    return st;
}

/* ------------------------------------------------------------------ open / close */
mlc_status_t mlc_open(mlc_handle_t *h, const mlc_config_t *cfg, const mlc_port_t *port)
{
    mlc_status_t st = mlc_config_check(cfg);
    if ((h == NULL) || (port == NULL) || (port->tx == NULL) || (port->now_ms == NULL))
    {
        st = MLC_E_NULL;
    }
    else if (st != MLC_OK)
    {
        /* keep the configuration error */
    }
    else if (is_open(h) != 0)
    {
        st = MLC_E_STATE;
    }
    else
    {
        const mlc_link_cfg_t lc = { cfg->window, cfg->fcs, cfg->rto_ms, cfg->arq };
        h->cfg  = *cfg;
        h->port = *port;
        st = mlc_link_init(&h->link, &lc, on_tx, on_deliver, h);
        if (st == MLC_OK)
        {
            const uint32_t t = now(h);
            h->qhead          = 0U;
            h->qtail          = 0U;
            h->stats          = (mlc_stats_t){ 0 };
            h->period_base    = h->link.stats;
            h->period_drops   = 0U;
            h->period_start   = t;
            h->last_rx_ms     = t;
            h->last_tx_ms     = t;
            h->rx_frames_seen = 0U;
            h->health         = (mlc_health_t){ 0 };
            h->health.state   = MLC_HEALTH_UP;   /* optimistic until down_after_ms of silence */
            h->magic          = MLC_HANDLE_MAGIC;
        }
    }
    return st;
}

mlc_status_t mlc_close(mlc_handle_t *h)
{
    mlc_status_t st = MLC_E_STATE;
    if (h == NULL)
    {
        st = MLC_E_NULL;
    }
    else if (is_open(h) != 0)
    {
        lock(h);
        h->magic = 0U;
        unlock(h);
        st = MLC_OK;
    }
    else
    {
        /* not open */
    }
    return st;
}

mlc_status_t mlc_set_config(mlc_handle_t *h, const mlc_config_t *cfg)
{
    mlc_status_t st = mlc_config_check(cfg);
    if ((h == NULL) || (cfg == NULL))
    {
        st = MLC_E_NULL;
    }
    else if (is_open(h) == 0)
    {
        st = MLC_E_STATE;
    }
    else if (st != MLC_OK)
    {
        /* keep the configuration error */
    }
    else
    {
        lock(h);
        if ((cfg->fcs != h->cfg.fcs) || (cfg->arq != h->link.cfg.arq))
        {
            st = MLC_E_STATE;
        }
        else
        {
            (void)mlc_link_set_window(&h->link, cfg->window);
            h->link.cfg.rto_ms = cfg->rto_ms;
            if (h->link.rto_cur < cfg->rto_ms)
            {
                h->link.rto_cur = cfg->rto_ms;
            }
            h->cfg = *cfg;
        }
        unlock(h);
    }
    return st;
}

mlc_status_t mlc_get_config(const mlc_handle_t *h, mlc_config_t *cfg)
{
    mlc_status_t st = MLC_OK;
    if ((h == NULL) || (cfg == NULL))
    {
        st = MLC_E_NULL;
    }
    else if (is_open(h) == 0)
    {
        st = MLC_E_STATE;
    }
    else
    {
        lock(h);
        *cfg     = h->cfg;
        cfg->arq = h->link.cfg.arq;        /* the peer may have chosen it for this session */
        unlock(h);
    }
    return st;
}

/* ------------------------------------------------------------------ data */
mlc_status_t mlc_send(mlc_handle_t *h, const uint8_t *data, size_t len)
{
    mlc_status_t st;
    if ((h == NULL) || (data == NULL))
    {
        st = MLC_E_NULL;
    }
    else if (is_open(h) == 0)
    {
        st = MLC_E_STATE;
    }
    else if ((len == 0U) || (len > MLC_MAX_MESSAGE))
    {
        st = MLC_E_ARG;
    }
    else
    {
        lock(h);
        st = mlc_link_send(&h->link, data, len, now(h));
        if (st == MLC_OK)
        {
            h->stats.msg_sent++;
        }
        unlock(h);
    }
    return st;
}

uint32_t mlc_send_space(mlc_handle_t *h)
{
    uint32_t n = 0U;
    if (is_open(h) != 0)
    {
        lock(h);
        n = mlc_link_window_free(&h->link);
        unlock(h);
    }
    return n;
}

mlc_status_t mlc_recv(mlc_handle_t *h, uint8_t *buf, size_t cap, size_t *len)
{
    mlc_status_t st = MLC_OK;
    if ((h == NULL) || (buf == NULL) || (len == NULL))
    {
        st = MLC_E_NULL;
    }
    else if (is_open(h) == 0)
    {
        st = MLC_E_STATE;
    }
    else
    {
        lock(h);
        if (h->qtail == h->qhead)
        {
            st = MLC_E_TIMEOUT;
        }
        else
        {
            const uint32_t i = h->qtail % MLC_RXQ_DEPTH;
            const size_t   n = h->qlen[i];
            *len = n;
            if (n > cap)
            {
                st = MLC_E_NOSPACE;
            }
            else
            {
                for (size_t k = 0U; k < n; k++)
                {
                    buf[k] = h->q[i][k];
                }
                h->qtail++;
                mlc_link_set_rx_paused(&h->link, 0);
            }
        }
        unlock(h);
    }
    return st;
}

/* ------------------------------------------------------------------ driving */
void mlc_rx_bytes(mlc_handle_t *h, const uint8_t *data, size_t len)
{
    if ((is_open(h) != 0) && (data != NULL) && (len > 0U))
    {
        lock(h);
        const uint32_t t = now(h);
        mlc_link_rx_bytes(&h->link, data, len, t);
        if (h->link.stats.rx_frames != h->rx_frames_seen)
        {
            h->rx_frames_seen = h->link.stats.rx_frames;
            h->last_rx_ms     = t;
        }
        unlock(h);
    }
}

static void set_state(mlc_handle_t *h, mlc_health_state_t s)
{
    if (h->health.state != s)
    {
        h->health.state = s;
        h->stats.health_changes++;
    }
}

static void evaluate_period(mlc_handle_t *h, uint32_t t)
{
    const mlc_link_stats_t *c = &h->link.stats;
    const mlc_link_stats_t *b = &h->period_base;
    const uint32_t ok   = c->rx_frames - b->rx_frames;
    const uint32_t bad  = (c->rx_crc_err - b->rx_crc_err) + (c->rx_bad_frame - b->rx_bad_frame) +
                          (c->rx_abort - b->rx_abort);
    const uint32_t newd = c->tx_data - b->tx_data;
    const uint32_t retx = c->tx_retx - b->tx_retx;
    const uint32_t ns   = c->rtt_samples - b->rtt_samples;

    h->health.period_ms     = t - h->period_start;
    h->health.frames_ok     = ok;
    h->health.frames_bad    = bad;
    h->health.frame_err_ppm = ppm(bad, ok + bad);
    h->health.retx_ppm      = ppm(retx, newd);
    h->health.rtt_avg_ms    = (ns != 0U) ? ((c->rtt_sum_ms - b->rtt_sum_ms) / ns) : 0U;
    h->health.drops         = h->period_drops;

    h->period_base  = *c;
    h->period_drops = 0U;
    h->period_start = t;
}

void mlc_poll(mlc_handle_t *h)
{
    if (is_open(h) != 0)
    {
        lock(h);
        const uint32_t t = now(h);
        mlc_link_poll(&h->link, t);

        if ((h->cfg.keepalive_ms != 0U) && ((t - h->last_tx_ms) >= h->cfg.keepalive_ms))
        {
            mlc_link_send_ctrl(&h->link);          /* on_tx updates last_tx_ms */
        }

        if ((t - h->period_start) >= h->cfg.health_period_ms)
        {
            evaluate_period(h, t);
        }
        h->health.ms_since_rx = t - h->last_rx_ms;

        if (h->health.ms_since_rx >= h->cfg.down_after_ms)
        {
            set_state(h, MLC_HEALTH_DOWN);
        }
        else if ((h->health.frame_err_ppm > h->cfg.degraded_frame_err_ppm) ||
                 (h->health.retx_ppm > h->cfg.degraded_retx_ppm) || (h->health.drops != 0U))
        {
            set_state(h, MLC_HEALTH_DEGRADED);
        }
        else
        {
            set_state(h, MLC_HEALTH_UP);
        }
        unlock(h);
    }
}

/* ------------------------------------------------------------------ monitoring */
mlc_status_t mlc_get_stats(const mlc_handle_t *h, mlc_stats_t *out)
{
    mlc_status_t st = MLC_OK;
    if ((h == NULL) || (out == NULL))
    {
        st = MLC_E_NULL;
    }
    else if (is_open(h) == 0)
    {
        st = MLC_E_STATE;
    }
    else
    {
        lock(h);
        *out      = h->stats;
        out->link = h->link.stats;
        unlock(h);
    }
    return st;
}

mlc_status_t mlc_reset_stats(mlc_handle_t *h)
{
    mlc_status_t st = MLC_OK;
    if (h == NULL)
    {
        st = MLC_E_NULL;
    }
    else if (is_open(h) == 0)
    {
        st = MLC_E_STATE;
    }
    else
    {
        lock(h);
        h->link.stats     = (mlc_link_stats_t){ 0 };
        h->stats          = (mlc_stats_t){ 0 };
        h->period_base    = h->link.stats;
        h->period_drops   = 0U;
        h->rx_frames_seen = 0U;
        unlock(h);
    }
    return st;
}

mlc_status_t mlc_get_health(const mlc_handle_t *h, mlc_health_t *out)
{
    mlc_status_t st = MLC_OK;
    if ((h == NULL) || (out == NULL))
    {
        st = MLC_E_NULL;
    }
    else if (is_open(h) == 0)
    {
        st = MLC_E_STATE;
    }
    else
    {
        lock(h);
        *out = h->health;
        out->ms_since_rx = now(h) - h->last_rx_ms;
        unlock(h);
    }
    return st;
}
