/**
 * @file mlc_mgmt.c
 * @brief Management protocol (device side) and the reference echo + management application.
 */
#include <stddef.h>

#include "mlc/mlc_mgmt.h"

#define HDR_LEN  (4U)   /* chan, op|0x80, tag, status */

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static size_t put_config(uint8_t *p, const mlc_config_t *c)
{
    p[0] = c->window;
    p[1] = (uint8_t)c->fcs;
    put32(&p[2],  c->rto_ms);
    put32(&p[6],  c->keepalive_ms);
    put32(&p[10], c->down_after_ms);
    put32(&p[14], c->health_period_ms);
    put32(&p[18], c->degraded_frame_err_ppm);
    put32(&p[22], c->degraded_retx_ppm);
    p[26] = c->arq;
    return MLC_MGMT_CONFIG_LEN;
}

static void get_config(const uint8_t *p, mlc_config_t *c)
{
    c->window                 = p[0];
    c->fcs                    = (p[1] == (uint8_t)MLC_FCS_CRC32) ? MLC_FCS_CRC32 : MLC_FCS_CRC16;
    c->rto_ms                 = get32(&p[2]);
    c->keepalive_ms           = get32(&p[6]);
    c->down_after_ms          = get32(&p[10]);
    c->health_period_ms       = get32(&p[14]);
    c->degraded_frame_err_ppm = get32(&p[18]);
    c->degraded_retx_ppm      = get32(&p[22]);
    c->arq                    = p[26];
}

/* Stats in protocol order (MLC_STAT_* = mlc_link_stats_t field order, then the API counters). */
static void stats_array(const mlc_stats_t *s, uint32_t v[MLC_MGMT_STATS_COUNT])
{
    const mlc_link_stats_t *k = &s->link;
    v[0]  = k->tx_data;      v[1]  = k->tx_retx;         v[2]  = k->tx_ack;      v[3]  = k->tx_nack;
    v[4]  = k->rx_frames;    v[5]  = k->rx_delivered;    v[6]  = k->rx_dup;      v[7]  = k->rx_out_of_order;
    v[8]  = k->rx_crc_err;   v[9]  = k->rx_bad_frame;    v[10] = k->rx_abort;    v[11] = k->rx_ack;
    v[12] = k->rx_nack;      v[13] = k->timeouts;        v[14] = k->rtt_min_ms;  v[15] = k->rtt_max_ms;
    v[16] = k->rtt_sum_ms;   v[17] = k->rtt_samples;     v[18] = k->tx_ctrl;     v[19] = k->rx_ctrl;
    v[20] = k->rx_busy;
    v[21] = s->msg_sent;     v[22] = s->msg_received;    v[23] = s->msg_dropped; v[24] = s->health_changes;
}

size_t mlc_mgmt_handle(mlc_handle_t *h, const uint8_t *req, size_t len, uint8_t *resp, size_t cap)
{
    size_t n = 0U;
    if ((h != NULL) && (req != NULL) && (resp != NULL) && (len >= 3U) && (cap >= MLC_MAX_MESSAGE) &&
        (req[0] == (uint8_t)MLC_CHAN_MGMT))
    {
        const uint8_t op   = req[1];
        const size_t  argn = len - 3U;
        const uint8_t *arg = &req[3];
        mlc_status_t  st   = MLC_OK;
        size_t        pl   = 0U;
        uint8_t      *out  = &resp[HDR_LEN];

        switch (op)
        {
            case MLC_OP_VERSION:
                put32(&out[0], mlc_version());
                put32(&out[4], MLC_MAX_MESSAGE);
                put32(&out[8], 0U);                    /* firmware id: filled by mlc_dev_service */
                pl = 12U;
                break;

            case MLC_OP_GET_STATS:
            {
                mlc_stats_t s;
                const uint32_t pages = (MLC_MGMT_STATS_COUNT + MLC_MGMT_STATS_PER_PAGE - 1U) / MLC_MGMT_STATS_PER_PAGE;
                const uint32_t page  = (argn >= 1U) ? arg[0] : 0U;
                if (page >= pages)
                {
                    st = MLC_E_ARG;
                }
                else
                {
                    st = mlc_get_stats(h, &s);
                }
                if (st == MLC_OK)
                {
                    uint32_t       v[MLC_MGMT_STATS_COUNT];
                    const uint32_t first = page * MLC_MGMT_STATS_PER_PAGE;
                    uint32_t       cnt   = MLC_MGMT_STATS_COUNT - first;
                    if (cnt > MLC_MGMT_STATS_PER_PAGE)
                    {
                        cnt = MLC_MGMT_STATS_PER_PAGE;
                    }
                    stats_array(&s, v);
                    out[0] = (uint8_t)page;
                    out[1] = (uint8_t)pages;
                    out[2] = (uint8_t)cnt;
                    for (uint32_t i = 0U; i < cnt; i++)
                    {
                        put32(&out[3U + (4U * i)], v[first + i]);
                    }
                    pl = 3U + (4U * (size_t)cnt);
                }
                break;
            }

            case MLC_OP_GET_HEALTH:
            {
                mlc_health_t hl;
                st = mlc_get_health(h, &hl);
                if (st == MLC_OK)
                {
                    out[0] = (uint8_t)hl.state;
                    put32(&out[1],  hl.period_ms);
                    put32(&out[5],  hl.frames_ok);
                    put32(&out[9],  hl.frames_bad);
                    put32(&out[13], hl.frame_err_ppm);
                    put32(&out[17], hl.retx_ppm);
                    put32(&out[21], hl.rtt_avg_ms);
                    put32(&out[25], hl.ms_since_rx);
                    put32(&out[29], hl.drops);
                    pl = 33U;
                }
                break;
            }

            case MLC_OP_GET_CONFIG:
            {
                mlc_config_t c;
                st = mlc_get_config(h, &c);
                if (st == MLC_OK)
                {
                    pl = put_config(out, &c);
                }
                break;
            }

            case MLC_OP_SET_CONFIG:
            {
                mlc_config_t c;
                st = mlc_get_config(h, &c);          /* keeps api_version */
                if ((st == MLC_OK) && (argn != MLC_MGMT_CONFIG_LEN))
                {
                    st = MLC_E_ARG;
                }
                if (st == MLC_OK)
                {
                    get_config(arg, &c);
                    st = mlc_set_config(h, &c);
                }
                if (mlc_get_config(h, &c) == MLC_OK)
                {
                    pl = put_config(out, &c);       /* report what is in force either way */
                }
                break;
            }

            case MLC_OP_RESET_STATS:
                st = mlc_reset_stats(h);
                break;

            default:
                st = MLC_E_ARG;
                break;
        }

        resp[0] = (uint8_t)MLC_CHAN_MGMT;
        resp[1] = (uint8_t)(op | MLC_OP_RESPONSE);
        resp[2] = req[2];
        resp[3] = (uint8_t)(int8_t)st;
        n = HDR_LEN + pl;
    }
    return n;
}

/* ------------------------------------------------------------------ device app */
mlc_status_t mlc_dev_init(mlc_dev_t *d, mlc_handle_t *h)
{
    mlc_status_t st = MLC_E_NULL;
    if ((d != NULL) && (h != NULL))
    {
        d->h             = h;
        d->pend_len      = 0U;
        d->data_echoed    = 0U;
        d->mgmt_requests  = 0U;
        d->fw_id          = 0U;
        d->update_max     = 0U;
        d->update_pending = 0U;
        d->update_size    = 0U;
        d->update_crc     = 0U;
        st = MLC_OK;
    }
    return st;
}

/* @return 1 if the pending reply went out (or there was none) */
static int flush_pending(mlc_dev_t *d)
{
    int ok = 1;
    if (d->pend_len != 0U)
    {
        if (mlc_send(d->h, d->pend, d->pend_len) == MLC_OK)
        {
            d->pend_len = 0U;
        }
        else
        {
            ok = 0;
        }
    }
    return ok;
}

void mlc_dev_service(mlc_dev_t *d)
{
    if (d != NULL)
    {
        uint8_t msg[MLC_MAX_MESSAGE];
        size_t  len = 0U;
        while ((flush_pending(d) != 0) && (mlc_recv(d->h, msg, sizeof msg, &len) == MLC_OK))
        {
            if ((len >= 1U) && (msg[0] == (uint8_t)MLC_CHAN_DATA))
            {
                for (size_t i = 0U; i < len; i++)
                {
                    d->pend[i] = msg[i];
                }
                d->pend_len = len;
                d->data_echoed++;
            }
            else if ((len >= 3U) && (msg[0] == (uint8_t)MLC_CHAN_MGMT) && (msg[1] == (uint8_t)MLC_OP_UPDATE))
            {
                mlc_status_t st = MLC_OK;
                const uint32_t size = (len >= 11U) ? get32(&msg[3]) : 0U;
                if (d->update_max == 0U)
                {
                    st = MLC_E_STATE;                  /* this platform cannot update itself */
                }
                else if ((len != 11U) || (size == 0U) || (size > d->update_max) || ((size & 3U) != 0U))
                {
                    st = MLC_E_ARG;
                }
                else
                {
                    d->update_pending = 1U;
                    d->update_size    = size;
                    d->update_crc     = get32(&msg[7]);
                }
                d->pend[0]  = (uint8_t)MLC_CHAN_MGMT;
                d->pend[1]  = (uint8_t)(MLC_OP_UPDATE | MLC_OP_RESPONSE);
                d->pend[2]  = msg[2];
                d->pend[3]  = (uint8_t)(int8_t)st;
                d->pend_len = 4U;
                d->mgmt_requests++;
            }
            else if ((len >= 1U) && (msg[0] == (uint8_t)MLC_CHAN_MGMT))
            {
                d->pend_len = mlc_mgmt_handle(d->h, msg, len, d->pend, sizeof d->pend);
                if ((d->pend_len >= 16U) && (msg[1] == (uint8_t)MLC_OP_VERSION))
                {
                    put32(&d->pend[12], d->fw_id);
                }
                d->mgmt_requests++;
            }
            else
            {
                /* unknown channel: dropped */
            }
        }
    }
}
