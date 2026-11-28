/**
 * @file mlc_link.c
 * @brief Go-Back-N data-link engine (see mlc_link.h).
 */
#include "mlc_link.h"

/* Number of sequence numbers from a to b, modulo 256. */
static uint8_t seq_dist(uint8_t a, uint8_t b)
{
    return (uint8_t)(b - a);
}

static uint8_t outstanding(const mlc_link_t *l)
{
    return seq_dist(l->base, l->next);
}

static mlc_link_slot_t *slot_of(mlc_link_t *l, uint8_t seq)
{
    return &l->slots[(uint32_t)seq % MLC_LINK_MAX_WINDOW];
}

static void send_frame(mlc_link_t *l, uint8_t type, uint8_t seq, const uint8_t *p, uint8_t len)
{
    uint8_t     wire[MLC_FRAME_MAX_WIRE];
    size_t      n = 0U;
    mlc_frame_t f;

    f.type    = type;
    f.seq     = seq;
    f.ack     = l->rx_expected;          /* every frame carries our cumulative ACK */
    f.len     = len;
    f.payload = p;
    if (mlc_frame_encode(&f, l->cfg.fcs, wire, sizeof wire, &n) == MLC_OK)
    {
        l->tx(l->ctx, wire, n);
    }
}

static void send_data(mlc_link_t *l, uint8_t seq, uint32_t now)
{
    mlc_link_slot_t *s = slot_of(l, seq);
    s->sent_at = now;
    send_frame(l, (uint8_t)MLC_FT_DATA, seq, s->data, s->len);
}

static void retransmit_all(mlc_link_t *l, uint32_t now)
{
    for (uint8_t seq = l->base; seq != l->next; seq++)
    {
        slot_of(l, seq)->retx = 1U;
        send_data(l, seq, now);
        l->stats.tx_retx++;
    }
    l->timer_on    = (outstanding(l) != 0U) ? 1U : 0U;
    l->timer_start = now;
}

static void rtt_sample(mlc_link_t *l, uint32_t rtt)
{
    if ((l->stats.rtt_samples == 0U) || (rtt < l->stats.rtt_min_ms))
    {
        l->stats.rtt_min_ms = rtt;
    }
    if (rtt > l->stats.rtt_max_ms)
    {
        l->stats.rtt_max_ms = rtt;
    }
    l->stats.rtt_sum_ms += rtt;
    l->stats.rtt_samples++;
}

/* Cumulative acknowledgement: everything before 'ack' has been received by the peer. */
static void handle_ack(mlc_link_t *l, uint8_t ack, uint32_t now)
{
    const uint8_t adv = seq_dist(l->base, ack);

    if ((adv != 0U) && (adv <= outstanding(l)))
    {
        while (l->base != ack)
        {
            const mlc_link_slot_t *s = slot_of(l, l->base);
            if (s->retx == 0U)
            {
                rtt_sample(l, now - s->sent_at);
            }
            l->base++;
        }
        l->rto_cur     = l->cfg.rto_ms;   /* progress: undo backoff */
        l->timer_on    = (outstanding(l) != 0U) ? 1U : 0U;
        l->timer_start = now;
    }
}

static void request_resend(mlc_link_t *l)
{
    if (l->nack_sent == 0U)
    {
        l->nack_sent = 1U;
        send_frame(l, (uint8_t)MLC_FT_NACK, 0U, NULL, 0U);
        l->stats.tx_nack++;
    }
}

static void handle_data(mlc_link_t *l, const mlc_frame_t *f)
{
    if ((f->seq == l->rx_expected) && (l->rx_paused != 0U))
    {
        l->stats.rx_busy++;                        /* no ACK: the peer keeps it and resends */
    }
    else if (f->seq == l->rx_expected)
    {
        l->rx_expected++;
        l->nack_sent = 0U;
        l->stats.rx_delivered++;
        l->deliver(l->ctx, f->payload, f->len);
        send_frame(l, (uint8_t)MLC_FT_ACK, 0U, NULL, 0U);
        l->stats.tx_ack++;
    }
    else if ((seq_dist(f->seq, l->rx_expected) != 0U) &&
             (seq_dist(f->seq, l->rx_expected) <= MLC_LINK_MAX_WINDOW))
    {
        /* Already delivered: our ACK was lost. Re-ACK so the peer can move on. */
        l->stats.rx_dup++;
        send_frame(l, (uint8_t)MLC_FT_ACK, 0U, NULL, 0U);
        l->stats.tx_ack++;
    }
    else
    {
        l->stats.rx_out_of_order++;
        request_resend(l);
    }
}

static void restart_session(mlc_link_t *l)
{
    l->base        = 0U;
    l->next        = 0U;
    l->timer_on    = 0U;
    l->rto_cur     = l->cfg.rto_ms;
    l->rx_expected = 0U;
    l->nack_sent   = 0U;
}

static uint8_t ctrl_code(const mlc_frame_t *f)
{
    return ((f->type == (uint8_t)MLC_FT_CTRL) && (f->len >= 1U)) ? f->payload[0] : 0U;
}

static void handle_frame(mlc_link_t *l, const uint8_t *raw, size_t n, uint32_t now)
{
    mlc_frame_t        f;
    const mlc_status_t st = mlc_frame_decode(raw, n, l->cfg.fcs, &f);

    if (st == MLC_E_CRC)
    {
        l->stats.rx_crc_err++;
        request_resend(l);
    }
    else if (st != MLC_OK)
    {
        l->stats.rx_bad_frame++;
    }
    else
    {
        const uint8_t code = ctrl_code(&f);
        l->stats.rx_frames++;
        if (code == (uint8_t)MLC_CTRL_RESET)
        {
            static const uint8_t ack_code[1] = { (uint8_t)MLC_CTRL_RESET_ACK };
            restart_session(l);                    /* its ACK field belongs to the old session */
            send_frame(l, (uint8_t)MLC_FT_CTRL, 0U, ack_code, 1U);
            l->stats.tx_ctrl++;
        }
        else if (code == (uint8_t)MLC_CTRL_RESET_ACK)
        {
            restart_session(l);
            l->reset_acked = 1U;
        }
        else
        {
            handle_ack(l, f.ack, now);             /* piggybacked or explicit */
        }
        switch ((mlc_frame_type_t)f.type)
        {
            case MLC_FT_DATA:
                handle_data(l, &f);
                break;
            case MLC_FT_ACK:
                l->stats.rx_ack++;
                break;
            case MLC_FT_NACK:
                l->stats.rx_nack++;
                if (outstanding(l) != 0U)
                {
                    retransmit_all(l, now);
                }
                break;
            case MLC_FT_CTRL:
                l->stats.rx_ctrl++;                /* keepalive: its ACK was processed above */
                break;
            default:
                l->stats.rx_bad_frame++;
                break;
        }
    }
}

mlc_status_t mlc_link_init(mlc_link_t *l, const mlc_link_cfg_t *cfg,
                           mlc_link_tx_fn tx, mlc_link_deliver_fn deliver, void *ctx)
{
    mlc_status_t st = MLC_OK;

    if ((l == NULL) || (cfg == NULL) || (tx == NULL) || (deliver == NULL))
    {
        st = MLC_E_NULL;
    }
    else if ((cfg->window == 0U) || (cfg->window > MLC_LINK_MAX_WINDOW) || (cfg->rto_ms == 0U) ||
             ((cfg->fcs != MLC_FCS_CRC16) && (cfg->fcs != MLC_FCS_CRC32)))
    {
        st = MLC_E_ARG;
    }
    else
    {
        l->cfg         = *cfg;
        l->tx          = tx;
        l->deliver     = deliver;
        l->ctx         = ctx;
        l->base        = 0U;
        l->next        = 0U;
        l->timer_on    = 0U;
        l->timer_start = 0U;
        l->rto_cur     = cfg->rto_ms;
        l->rx_expected = 0U;
        l->nack_sent   = 0U;
        l->reset_acked = 0U;
        l->rx_paused   = 0U;
        l->stats       = (mlc_link_stats_t){ 0 };
        st = mlc_deframer_init(&l->deframer, l->rx_raw, sizeof l->rx_raw);
    }
    return st;
}

mlc_status_t mlc_link_send(mlc_link_t *l, const uint8_t *payload, size_t len, uint32_t now_ms)
{
    mlc_status_t st = MLC_OK;

    if ((l == NULL) || (payload == NULL))
    {
        st = MLC_E_NULL;
    }
    else if ((len == 0U) || (len > MLC_FRAME_MAX_PAYLOAD))
    {
        st = MLC_E_ARG;
    }
    else if (outstanding(l) >= l->cfg.window)
    {
        st = MLC_E_NOSPACE;
    }
    else
    {
        mlc_link_slot_t *s = slot_of(l, l->next);
        for (size_t i = 0U; i < len; i++)
        {
            s->data[i] = payload[i];
        }
        s->len  = (uint8_t)len;
        s->retx = 0U;
        send_data(l, l->next, now_ms);
        l->next++;
        l->stats.tx_data++;
        if (l->timer_on == 0U)
        {
            l->timer_on    = 1U;
            l->timer_start = now_ms;
        }
    }
    return st;
}

void mlc_link_rx_bytes(mlc_link_t *l, const uint8_t *data, size_t len, uint32_t now_ms)
{
    if ((l != NULL) && (data != NULL))
    {
        for (size_t i = 0U; i < len; i++)
        {
            mlc_status_t              err = MLC_OK;
            const mlc_deframe_event_t ev  = mlc_deframer_push(&l->deframer, data[i], &err);
            if (ev == MLC_DEFRAME_FRAME)
            {
                handle_frame(l, l->deframer.buf, l->deframer.len, now_ms);
            }
            else if (ev == MLC_DEFRAME_ERROR)
            {
                if (err == MLC_E_FRAME_ABORT)
                {
                    l->stats.rx_abort++;
                }
                else
                {
                    l->stats.rx_bad_frame++;
                }
            }
            else
            {
                /* byte consumed */
            }
        }
    }
}

void mlc_link_poll(mlc_link_t *l, uint32_t now_ms)
{
    if ((l != NULL) && (l->timer_on != 0U) && ((now_ms - l->timer_start) >= l->rto_cur))
    {
        l->stats.timeouts++;
        retransmit_all(l, now_ms);
        if (l->rto_cur < (l->cfg.rto_ms * MLC_LINK_RTO_MAX_MULT))
        {
            l->rto_cur *= 2U;
        }
    }
}

void mlc_link_send_ctrl(mlc_link_t *l)
{
    if (l != NULL)
    {
        send_frame(l, (uint8_t)MLC_FT_CTRL, 0U, NULL, 0U);
        l->stats.tx_ctrl++;
    }
}

void mlc_link_send_reset(mlc_link_t *l)
{
    static const uint8_t code[1] = { (uint8_t)MLC_CTRL_RESET };
    if (l != NULL)
    {
        restart_session(l);
        l->reset_acked = 0U;
        send_frame(l, (uint8_t)MLC_FT_CTRL, 0U, code, 1U);
        l->stats.tx_ctrl++;
    }
}

void mlc_link_set_rx_paused(mlc_link_t *l, int paused)
{
    if (l != NULL)
    {
        l->rx_paused = (paused != 0) ? 1U : 0U;
    }
}

int mlc_link_reset_acked(const mlc_link_t *l)
{
    return ((l != NULL) && (l->reset_acked != 0U)) ? 1 : 0;
}

mlc_status_t mlc_link_set_window(mlc_link_t *l, uint8_t window)
{
    mlc_status_t st = MLC_OK;
    if (l == NULL)
    {
        st = MLC_E_NULL;
    }
    else if ((window == 0U) || (window > MLC_LINK_MAX_WINDOW))
    {
        st = MLC_E_ARG;
    }
    else
    {
        l->cfg.window = window;
    }
    return st;
}

uint32_t mlc_link_window_free(const mlc_link_t *l)
{
    uint32_t n = 0U;
    if (l != NULL)
    {
        const uint32_t out = (uint32_t)outstanding(l);
        n = (out < (uint32_t)l->cfg.window) ? ((uint32_t)l->cfg.window - out) : 0U;
    }
    return n;
}

int mlc_link_idle(const mlc_link_t *l)
{
    return ((l != NULL) && (outstanding(l) == 0U)) ? 1 : 0;
}
