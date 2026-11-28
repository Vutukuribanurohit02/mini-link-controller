/* Test-only wrapper so Python can drive the C link engine (fw/src/link) through ctypes. */
#include <stdlib.h>
#include <string.h>
#include "mlc_link.h"

typedef struct
{
    mlc_link_t l;
    uint8_t    out[1 << 16];   /* wire bytes produced */
    size_t     out_n;
    uint8_t    msg[1 << 16];   /* delivered payloads, each prefixed with its length */
    size_t     msg_n;
    unsigned   qcap;          /* 0 = unlimited; else pause the link after this many queued */
    unsigned   qcount;
} shim_t;

static void on_tx(void *ctx, const uint8_t *w, size_t n)
{
    shim_t *s = ctx;
    if (s->out_n + n <= sizeof s->out) { memcpy(&s->out[s->out_n], w, n); s->out_n += n; }
}

static void on_deliver(void *ctx, const uint8_t *p, size_t n)
{
    shim_t *s = ctx;
    if (s->msg_n + 1 + n <= sizeof s->msg) { s->msg[s->msg_n++] = (uint8_t)n; memcpy(&s->msg[s->msg_n], p, n); s->msg_n += n; }
    if (s->qcap && ++s->qcount >= s->qcap) { mlc_link_set_rx_paused(&s->l, 1); }   /* like the API queue */
}

shim_t *shim_new(int window, int fcs, unsigned rto, int arq)
{
    shim_t *s = calloc(1, sizeof *s);
    mlc_link_cfg_t c = { (uint8_t)window, (mlc_fcs_t)fcs, rto, (uint8_t)arq };
    if (s && mlc_link_init(&s->l, &c, on_tx, on_deliver, s) != MLC_OK) { free(s); s = NULL; }
    return s;
}
void   shim_free(shim_t *s) { free(s); }
int    shim_send(shim_t *s, const uint8_t *p, size_t n, unsigned now) { return mlc_link_send(&s->l, p, n, now); }
void   shim_rx(shim_t *s, const uint8_t *p, size_t n, unsigned now) { mlc_link_rx_bytes(&s->l, p, n, now); }
void   shim_poll(shim_t *s, unsigned now) { mlc_link_poll(&s->l, now); }
void   shim_ctrl(shim_t *s) { mlc_link_send_ctrl(&s->l); }
void   shim_pause(shim_t *s, int p) { mlc_link_set_rx_paused(&s->l, p); }
void   shim_reset(shim_t *s) { mlc_link_send_reset(&s->l); }
int    shim_reset_acked(shim_t *s) { return mlc_link_reset_acked(&s->l); }
size_t shim_take_tx(shim_t *s, uint8_t *dst, size_t cap)
{
    size_t n = s->out_n < cap ? s->out_n : cap;
    memcpy(dst, s->out, n); memmove(s->out, &s->out[n], s->out_n - n); s->out_n -= n; return n;
}
size_t shim_take_msgs(shim_t *s, uint8_t *dst, size_t cap)
{
    size_t n = s->msg_n < cap ? s->msg_n : cap;
    memcpy(dst, s->msg, n); s->msg_n -= n; memmove(s->msg, &s->msg[n], s->msg_n);
    if (s->qcap) { s->qcount = 0; mlc_link_set_rx_paused(&s->l, 0); }               /* reader drained */
    return n;
}
void shim_set_qcap(shim_t *s, unsigned cap) { s->qcap = cap; s->qcount = 0; }
const mlc_link_stats_t *shim_stats(shim_t *s) { return &s->l.stats; }
