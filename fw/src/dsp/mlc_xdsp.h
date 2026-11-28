/**
 * @file mlc_xdsp.h
 * @brief Q15 DSP custom instructions (hw/rtl/mlc_cfu_dsp.vhd): intrinsics and bit-exact C model.
 *
 * Packed operands hold two Q15 values in one 32-bit word, low half first.
 *   xdsp_cmul(b, w)       complex W*b, W = c - j s:  re = rnd(c*br + s*bi), im = rnd(c*bi - s*br)
 *   xdsp_hadd(a, b)       per lane (a + b) / 2, round half to even
 *   xdsp_hsub(a, b)       per lane (a - b) / 2, round half to even
 *   xdsp_dmac(acc, x, h)  acc + lo(x)*lo(h) + hi(x)*hi(h), 32-bit wrap
 * rnd(p) = (p + 2^14) >> 15; every lane result is saturated to Q15.
 *
 * With MLC_XDSP_HW defined (NEORV32 build with the CFU) these compile to one custom instruction
 * each; otherwise to the C model below, which is the specification the RTL is checked against.
 */
#ifndef MLC_XDSP_H
#define MLC_XDSP_H

#include <stdint.h>

#include "mlc_q15.h"

static inline q15_t xdsp_lo(uint32_t w) { return (q15_t)(int32_t)(int16_t)(uint16_t)(w & 0xFFFFU); }
static inline q15_t xdsp_hi(uint32_t w) { return (q15_t)(int32_t)(int16_t)(uint16_t)(w >> 16); }

static inline uint32_t xdsp_pack(q15_t lo, q15_t hi)
{
    return (uint32_t)(uint16_t)lo | ((uint32_t)(uint16_t)hi << 16);
}

/* ------------------------------------------------------------------ C model */
static inline q15_t xdsp_m_rnd(int64_t p)
{
    return mlc_q30_to_q15(p);
}

static inline q15_t xdsp_m_half(int32_t x)
{
    const int32_t r = x >> 1;
    return mlc_q15_sat(r + ((x & r) & 1));
}

static inline uint32_t xdsp_m_cmul(uint32_t b, uint32_t w)
{
    const int64_t br = xdsp_lo(b);
    const int64_t bi = xdsp_hi(b);
    const int64_t c  = xdsp_lo(w);
    const int64_t s  = xdsp_hi(w);
    return xdsp_pack(xdsp_m_rnd((c * br) + (s * bi)), xdsp_m_rnd((c * bi) - (s * br)));
}

static inline uint32_t xdsp_m_hadd(uint32_t a, uint32_t b)
{
    return xdsp_pack(xdsp_m_half((int32_t)xdsp_lo(a) + (int32_t)xdsp_lo(b)),
                     xdsp_m_half((int32_t)xdsp_hi(a) + (int32_t)xdsp_hi(b)));
}

static inline uint32_t xdsp_m_hsub(uint32_t a, uint32_t b)
{
    return xdsp_pack(xdsp_m_half((int32_t)xdsp_lo(a) - (int32_t)xdsp_lo(b)),
                     xdsp_m_half((int32_t)xdsp_hi(a) - (int32_t)xdsp_hi(b)));
}

static inline int32_t xdsp_m_dmac(int32_t acc, uint32_t x, uint32_t h)
{
    const int32_t  q0 = (int32_t)xdsp_lo(x) * (int32_t)xdsp_lo(h);
    const int32_t  q1 = (int32_t)xdsp_hi(x) * (int32_t)xdsp_hi(h);
    const uint32_t ua = (uint32_t)acc;
    const uint32_t u0 = (uint32_t)q0;
    const uint32_t u1 = (uint32_t)q1;
    const uint32_t r  = ua + u0 + u1;                          /* wraps like the hardware */
    return (int32_t)r;
}

/* ------------------------------------------------------------------ intrinsics */
#ifdef MLC_XDSP_HW
static inline uint32_t xdsp_cmul(uint32_t b, uint32_t w)
{
    uint32_t r;
    __asm__ volatile (".insn r CUSTOM_0, 0, 0, %0, %1, %2" : "=r"(r) : "r"(b), "r"(w));
    return r;
}
static inline uint32_t xdsp_hadd(uint32_t a, uint32_t b)
{
    uint32_t r;
    __asm__ volatile (".insn r CUSTOM_0, 1, 0, %0, %1, %2" : "=r"(r) : "r"(a), "r"(b));
    return r;
}
static inline uint32_t xdsp_hsub(uint32_t a, uint32_t b)
{
    uint32_t r;
    __asm__ volatile (".insn r CUSTOM_0, 2, 0, %0, %1, %2" : "=r"(r) : "r"(a), "r"(b));
    return r;
}
static inline int32_t xdsp_dmac(int32_t acc, uint32_t x, uint32_t h)
{
    int32_t r;
    __asm__ volatile (".insn r4 CUSTOM_1, 0, 0, %0, %1, %2, %3" : "=r"(r) : "r"(x), "r"(h), "r"(acc));
    return r;
}
#else
static inline uint32_t xdsp_cmul(uint32_t b, uint32_t w) { return xdsp_m_cmul(b, w); }
static inline uint32_t xdsp_hadd(uint32_t a, uint32_t b) { return xdsp_m_hadd(a, b); }
static inline uint32_t xdsp_hsub(uint32_t a, uint32_t b) { return xdsp_m_hsub(a, b); }
static inline int32_t  xdsp_dmac(int32_t acc, uint32_t x, uint32_t h) { return xdsp_m_dmac(acc, x, h); }
#endif

#endif /* MLC_XDSP_H */
