/** @file mlc_fft_tables.h  @brief Twiddle and bit-reversal tables (generated). */
#ifndef MLC_FFT_TABLES_H
#define MLC_FFT_TABLES_H

#include <stdint.h>

#include "mlc_q15.h"

extern const q15_t   mlc_fft_cos[128];
extern const q15_t   mlc_fft_sin[128];
extern const uint8_t mlc_fft_bitrev256[256];
extern const uint32_t mlc_fft_w32[128];

#endif /* MLC_FFT_TABLES_H */
