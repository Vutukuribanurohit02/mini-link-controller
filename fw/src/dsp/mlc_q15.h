/**
 * @file mlc_q15.h
 * @brief Q15 fixed-point helpers. A q15_t holds a value in [-1, 1 - 2^-15] as int16_t (x * 32768).
 */
#ifndef MLC_Q15_H
#define MLC_Q15_H

#include <stdint.h>

typedef int16_t q15_t;

#define MLC_Q15_MAX  ((int32_t)32767)
#define MLC_Q15_MIN  ((int32_t)-32768)

/** Saturate a 32-bit value to the Q15 range. */
static inline q15_t mlc_q15_sat(int32_t x)
{
    int32_t y = x;
    if (y > MLC_Q15_MAX) { y = MLC_Q15_MAX; }
    if (y < MLC_Q15_MIN) { y = MLC_Q15_MIN; }
    return (q15_t)y;
}

/** Saturate a Q30 accumulator (64-bit) to Q15 with round-half-up. */
static inline q15_t mlc_q30_to_q15(int64_t acc)
{
    const int64_t r = (acc + 16384) >> 15;      /* arithmetic shift: see docs/MISRA.md */
    int32_t y;
    if (r > (int64_t)MLC_Q15_MAX)      { y = MLC_Q15_MAX; }
    else if (r < (int64_t)MLC_Q15_MIN) { y = MLC_Q15_MIN; }
    else                               { y = (int32_t)r; }
    return (q15_t)y;
}

#endif /* MLC_Q15_H */
