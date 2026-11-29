/* Test-only wrapper: the firmware's device application (mlc_api + mlc_mgmt echo/management service)
 * built as a shared library so the Python host tool can be tested against the real C code. */
#include <stdlib.h>
#include <string.h>
#include "mlc/mlc_api.h"
#include "mlc/mlc_mgmt.h"

typedef struct
{
    mlc_handle_t h;
    mlc_dev_t    dev;
    uint32_t     now;
    uint8_t      out[1 << 16];
    size_t       out_n;
} dshim_t;

static void tx(void *ctx, const uint8_t *w, size_t n)
{
    dshim_t *s = ctx;
    if (s->out_n + n <= sizeof s->out) { memcpy(&s->out[s->out_n], w, n); s->out_n += n; }
}
static uint32_t clk(void *ctx) { return ((dshim_t *)ctx)->now; }

dshim_t *dev_new(int window)
{
    dshim_t     *s = calloc(1, sizeof *s);
    mlc_config_t c;
    (void)mlc_config_default(&c);
    c.window = (uint8_t)window;
    const mlc_port_t p = { tx, clk, NULL, NULL, NULL };
    mlc_port_t       q = p;
    q.ctx = s;
    if (s && ((mlc_open(&s->h, &c, &q) != MLC_OK) || (mlc_dev_init(&s->dev, &s->h) != MLC_OK))) { free(s); s = NULL; }
    return s;
}
void   dev_free(dshim_t *s) { free(s); }
void   dev_set_now(dshim_t *s, unsigned ms) { s->now = ms; }
void   dev_rx(dshim_t *s, const uint8_t *p, size_t n) { mlc_rx_bytes(&s->h, p, n); mlc_dev_service(&s->dev); }
void   dev_step(dshim_t *s) { mlc_poll(&s->h); mlc_dev_service(&s->dev); }
int    dev_health(dshim_t *s) { mlc_health_t h; (void)mlc_get_health(&s->h, &h); return (int)h.state; }
unsigned dev_window(dshim_t *s) { return s->h.cfg.window; }
void   dev_set_fw(dshim_t *s, unsigned id, unsigned update_max) { s->dev.fw_id = id; s->dev.update_max = update_max; }
int    dev_handover(dshim_t *s) { return (s->dev.update_pending != 0U) && (mlc_link_idle(&s->h.link) != 0); }
size_t dev_take_tx(dshim_t *s, uint8_t *dst, size_t cap)
{
    size_t n = s->out_n < cap ? s->out_n : cap;
    memcpy(dst, s->out, n);
    memmove(s->out, &s->out[n], s->out_n - n);
    s->out_n -= n;
    return n;
}
