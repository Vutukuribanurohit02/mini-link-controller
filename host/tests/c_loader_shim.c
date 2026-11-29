/* Test-only: the update loader's protocol core (fw/src/update/mlc_ldr_core.h) on the host, with
 * a byte buffer standing in for instruction memory and the UART. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct
{
    uint8_t  mem[64 * 1024];
    uint8_t  out[1 << 16];
    size_t   out_n;
} lsim_t;

static lsim_t *g;                                        /* the macros below have no context */

#define LDR_FN __attribute__((unused))
#define LDR_TX(b)          do { if (g->out_n < sizeof g->out) { g->out[g->out_n++] = (uint8_t)(b); } } while (0)
#define LDR_MEM_WR32(o, w) do { uint32_t v_ = (w); memcpy(&g->mem[(o)], &v_, 4); } while (0)
#define LDR_MEM_RD8(o)     (g->mem[(o)])
#define LDR_MEM_SIZE       (64U * 1024U)
#include "mlc_ldr_core.h"

typedef struct { lsim_t s; ldr_t l; } lshim_t;

lshim_t *ldr_new(void)  { lshim_t *x = calloc(1, sizeof *x); g = &x->s; ldr_init(&x->l); memset(x->s.mem, 0xA5, sizeof x->s.mem); return x; }
void     ldr_free(lshim_t *x) { free(x); }
void     ldr_announce(lshim_t *x) { g = &x->s; ldr_reply((uint8_t)'R', 0U, 0U, 0U, 0U); }
int      ldr_rx(lshim_t *x, const uint8_t *p, size_t n)
{
    int go = 0;
    g = &x->s;
    for (size_t i = 0; i < n; i++) { go |= ldr_feed(&x->l, p[i]); }
    return go;
}
size_t   ldr_take_tx(lshim_t *x, uint8_t *dst, size_t cap)
{
    size_t n = x->s.out_n < cap ? x->s.out_n : cap;
    memcpy(dst, x->s.out, n); memmove(x->s.out, &x->s.out[n], x->s.out_n - n); x->s.out_n -= n;
    return n;
}
const uint8_t *ldr_mem(lshim_t *x) { return x->s.mem; }
