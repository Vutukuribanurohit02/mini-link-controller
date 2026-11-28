/**
 * @file mlc_link.c
 * @brief Go-Back-N / Selective-Repeat data-link engine (see mlc_link.h).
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

static void resend(mlc_link_t *l, uint8_t seq, uint32_t now)
{
    slot_of(l, seq)->retx = 1U;
    send_data(l, seq, now);
    l->stats.tx_retx++;
}

/* GBN: everything outstanding. SR: everything the peer has not reported holding. */
static void retransmit_all(mlc_link_t *l, uint32_t now)
{
    for (uint8_t seq = l->base; seq != l->next; seq++)
    {
        if ((l->cfg.arq != MLC_ARQ_SR) || (slot_of(l, seq)->sacked == 0U))
        {
            resend(l, seq, now);
        }
    }
    l->timer_on    = (outstanding(l) != 0U) ? 1U : 0U;
    l->timer_start = now;
}

/* RFC 6298 in integers (Jacobson): srtt8 = 8 SRTT, rttvar4 = 4 RTTVAR. */
static void rto_update(mlc_link_t *l, uint32_t rtt)
{
    if (l->srtt8 == 0U)
    {
        l->srtt8   = rtt * 8U;
        l->rttvar4 = rtt * 2U;
    }
    else
    {
        const uint32_t srtt = l->srtt8 / 8U;
        const uint32_t err  = (rtt > srtt) ? (rtt - srtt) : (srtt - rtt);
        l->rttvar4 = l->rttvar4 - (l->rttvar4 / 4U) + err;
        l->srtt8   = l->srtt8 - (l->srtt8 / 8U) + rtt;
    }
    {
        const uint32_t var = (l->rttvar4 > 1U) ? l->rttvar4 : 1U;
        uint32_t       rto = (l->srtt8 / 8U) + var;
        const uint32_t max = l->cfg.rto_ms * MLC_LINK_RTO_MAX_MULT;
        if (rto < MLC_LINK_RTO_MIN_MS) { rto = MLC_LINK_RTO_MIN_MS; }
        if (rto > max) { rto = max; }
        l->rto_base = rto;
    }
}

static void rtt_sample(mlc_link_t *l, uint32_t rtt)
{
    if (l->cfg.arq == MLC_ARQ_SR)
    {
        rto_update(l, rtt);
    }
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
            if ((s->retx == 0U) && (s->sacked == 0U))  /* Karn; SACKed frames were sampled then */
            {
                rtt_sample(l, now - s->sent_at);
            }
            l->base++;
        }
        l->rto_cur     = l->rto_base;     /* progress: undo backoff */
        l->timer_on    = (outstanding(l) != 0U) ? 1U : 0U;
        l->timer_start = now;
    }
}

static void request_resend(mlc_link_t *l)
{
    if (l->nack_sent == 0U)
    {
        const uint8_t missing[1] = { l->rx_expected };
        l->nack_sent = 1U;
        if (l->cfg.arq == MLC_ARQ_SR)
        {
            send_frame(l, (uint8_t)MLC_FT_NACK, 0U, missing, 1U);   /* names the missing frame */
        }
        else
        {
            send_frame(l, (uint8_t)MLC_FT_NACK, 0U, NULL, 0U);
        }
        l->stats.tx_nack++;
    }
}

/* SR: ACK with the SACK bitmap of frames held ahead of rx_expected. */
static void send_sack(mlc_link_t *l)
{
    uint8_t map[MLC_LINK_SACK_BYTES];
    for (uint32_t k = 0U; k < MLC_LINK_SACK_BYTES; k++)
    {
        map[k] = 0U;
    }
    for (uint8_t i = 0U; i < (uint8_t)(MLC_LINK_MAX_WINDOW - 1U); i++)
    {
        const uint8_t seq = (uint8_t)(l->rx_expected + 1U + i);
        if (l->rx_held[(uint32_t)seq % MLC_LINK_MAX_WINDOW] != 0U)
        {
            map[i / 8U] |= (uint8_t)(1U << (i % 8U));
        }
    }
    send_frame(l, (uint8_t)MLC_FT_ACK, 0U, map, (uint8_t)MLC_LINK_SACK_BYTES);
    l->stats.tx_ack++;
}

static void deliver_in_order(mlc_link_t *l, const uint8_t *p, uint8_t len)
{
    l->rx_expected++;
    l->nack_sent = 0U;
    l->stats.rx_delivered++;
    l->deliver(l->ctx, p, len);
}

/* SR: deliver frames held right behind rx_expected, until a gap or until the receiver pauses.
 * @return number delivered */
static uint32_t deliver_held(mlc_link_t *l)
{
    uint32_t n = 0U;
    for (;;)
    {
        const uint32_t i = (uint32_t)l->rx_expected % MLC_LINK_MAX_WINDOW;
        if ((l->rx_held[i] == 0U) || (l->rx_paused != 0U))
        {
            break;
        }
        l->rx_held[i] = 0U;
        deliver_in_order(l, l->rx_held_data[i], l->rx_held_len[i]);
        n++;
    }
    return n;
}

static void handle_data_sr(mlc_link_t *l, const mlc_frame_t *f)
{
    const uint8_t ahead = seq_dist(l->rx_expected, f->seq);
    const uint8_t behind = seq_dist(f->seq, l->rx_expected);

    if ((ahead == 0U) && (l->rx_paused != 0U))
    {
        l->stats.rx_busy++;
    }
    else if (ahead == 0U)
    {
        l->rx_held[(uint32_t)f->seq % MLC_LINK_MAX_WINDOW] = 0U;   /* a held copy is now stale */
        deliver_in_order(l, f->payload, f->len);
        (void)deliver_held(l);
        send_sack(l);
    }
    else if (ahead < MLC_LINK_MAX_WINDOW)
    {
        const uint32_t i = (uint32_t)f->seq % MLC_LINK_MAX_WINDOW;
        if (l->rx_held[i] == 0U)
        {
            l->rx_held[i]     = 1U;
            l->rx_held_len[i] = f->len;
            for (uint8_t k = 0U; k < f->len; k++)
            {
                l->rx_held_data[i][k] = f->payload[k];
            }
        }
        l->stats.rx_out_of_order++;
        request_resend(l);                              /* once per gap, names rx_expected */
        send_sack(l);
    }
    else if ((behind != 0U) && (behind <= MLC_LINK_MAX_WINDOW))
    {
        l->stats.rx_dup++;
        send_sack(l);
    }
    else
    {
        l->stats.rx_out_of_order++;                     /* outside any window: ignore */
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
        deliver_in_order(l, f->payload, f->len);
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
    l->rto_base    = l->cfg.rto_ms;
    l->rto_cur     = l->cfg.rto_ms;
    l->srtt8       = 0U;
    l->rttvar4     = 0U;
    l->rx_expected = 0U;
    l->nack_sent   = 0U;
    for (uint32_t i = 0U; i < MLC_LINK_MAX_WINDOW; i++)
    {
        l->rx_held[i]        = 0U;
        l->slots[i].sacked   = 0U;
    }
}

/* SR: frames the peer reports holding (bit i = ack + 1 + i) need no retransmission. A frame
 * that is still missing below a held one was lost: resend it, unless it was (re)sent less than
 * about one RTT ago (its ACK could still be on the way). Without this, a lost retransmission
 * would only be repaired by the timeout. */
static uint32_t hole_wait_ms(const mlc_link_t *l)
{
    uint32_t w = (l->srtt8 != 0U) ? ((l->srtt8 / 8U) + (l->rttvar4 / 4U)) : (l->rto_base / 2U);
    return (w < 2U) ? 2U : w;
}

static void handle_sack(mlc_link_t *l, uint8_t ack, const uint8_t *map, uint8_t len, uint32_t now)
{
    uint8_t top = 0U;                                  /* 1 + distance of the highest held frame */
    for (uint8_t i = 0U; i < (uint8_t)(MLC_LINK_MAX_WINDOW - 1U); i++)
    {
        const uint8_t seq = (uint8_t)(ack + 1U + i);
        const uint8_t byte = (uint8_t)(i / 8U);
        if ((byte < len) && ((map[byte] & (uint8_t)(1U << (i % 8U))) != 0U) &&
            (seq_dist(l->base, seq) < outstanding(l)))
        {
            mlc_link_slot_t *s = slot_of(l, seq);
            if ((s->sacked == 0U) && (s->retx == 0U))
            {
                rtt_sample(l, now - s->sent_at);       /* held frames: RTT up to their SACK, not
                                                          up to the repair of the gap before them */
            }
            s->sacked = 1U;
            top = (uint8_t)(seq_dist(l->base, seq) + 1U);
        }
    }
    for (uint8_t d = 0U; d < top; d++)
    {
        const uint8_t          seq = (uint8_t)(l->base + d);
        const mlc_link_slot_t *s   = slot_of(l, seq);
        if ((s->sacked == 0U) && ((now - s->sent_at) >= hole_wait_ms(l)))
        {
            resend(l, seq, now);
        }
    }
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
            uint8_t ack_code[2] = { (uint8_t)MLC_CTRL_RESET_ACK, 0U };
            if ((f.len >= 2U) && (f.payload[1] <= MLC_ARQ_SR))
            {
                l->cfg.arq = f.payload[1];         /* the initiator chooses the session's ARQ */
            }
            ack_code[1] = l->cfg.arq;
            restart_session(l);                    /* its ACK field belongs to the old session */
            send_frame(l, (uint8_t)MLC_FT_CTRL, 0U, ack_code, 2U);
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
                if (l->cfg.arq == MLC_ARQ_SR)
                {
                    handle_data_sr(l, &f);
                }
                else
                {
                    handle_data(l, &f);
                }
                break;
            case MLC_FT_ACK:
                l->stats.rx_ack++;
                if ((l->cfg.arq == MLC_ARQ_SR) && (f.len >= 1U))
                {
                    handle_sack(l, f.ack, f.payload, f.len, now);
                }
                break;
            case MLC_FT_NACK:
                l->stats.rx_nack++;
                if ((l->cfg.arq == MLC_ARQ_SR) && (f.len >= 1U))
                {
                    const uint8_t seq = f.payload[0];       /* resend only the named frame */
                    if ((seq_dist(l->base, seq) < outstanding(l)) && (slot_of(l, seq)->sacked == 0U))
                    {
                        resend(l, seq, now);
                    }
                }
                else if (outstanding(l) != 0U)
                {
                    retransmit_all(l, now);
                }
                else
                {
                    /* nothing outstanding */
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
             ((cfg->fcs != MLC_FCS_CRC16) && (cfg->fcs != MLC_FCS_CRC32)) || (cfg->arq > MLC_ARQ_SR))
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
        restart_session(l);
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
        s->len    = (uint8_t)len;
        s->retx   = 0U;
        s->sacked = 0U;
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
            if (l->rto_cur > (l->cfg.rto_ms * MLC_LINK_RTO_MAX_MULT))
            {
                l->rto_cur = l->cfg.rto_ms * MLC_LINK_RTO_MAX_MULT;
            }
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
    if (l != NULL)
    {
        const uint8_t code[2] = { (uint8_t)MLC_CTRL_RESET, l->cfg.arq };
        restart_session(l);
        l->reset_acked = 0U;
        send_frame(l, (uint8_t)MLC_FT_CTRL, 0U, code, 2U);
        l->stats.tx_ctrl++;
    }
}

void mlc_link_set_rx_paused(mlc_link_t *l, int paused)
{
    if (l != NULL)
    {
        const uint8_t was = l->rx_paused;
        l->rx_paused = (paused != 0) ? 1U : 0U;
        /* SR: frames held while paused were SACKed, so the peer will not resend them: deliver
         * them now and acknowledge, or the link would wait forever */
        if ((was != 0U) && (l->rx_paused == 0U) && (l->cfg.arq == MLC_ARQ_SR) && (deliver_held(l) != 0U))
        {
            send_sack(l);
        }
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
