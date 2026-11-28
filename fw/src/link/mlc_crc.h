/**
 * @file mlc_crc.h
 * @brief CRC-16/CCITT-FALSE and CRC-32 (IEEE 802.3) with a streaming interface.
 *
 * CRC-16/CCITT-FALSE: poly 0x1021, init 0xFFFF, no reflection, xorout 0x0000, check("123456789") = 0x29B1
 * CRC-32/ISO-HDLC   : poly 0x04C11DB7 (reflected 0xEDB88320), init/xorout 0xFFFFFFFF, check = 0xCBF43926
 *
 * This first version is bitwise (small, obviously correct). A table-driven version is a later
 * optimisation and must pass the same tests; measure both and keep the numbers.
 */
#ifndef MLC_CRC_H
#define MLC_CRC_H

#include <stddef.h>
#include <stdint.h>

#define MLC_CRC16_INIT (0xFFFFU)
#define MLC_CRC32_INIT (0xFFFFFFFFU)

/** Feed @p len bytes into a running CRC-16. Start with MLC_CRC16_INIT. No final XOR needed. */
uint16_t mlc_crc16_update(uint16_t crc, const uint8_t *data, size_t len);

/** Bitwise reference implementations of the two update functions (same results, ~8x slower). */
uint16_t mlc_crc16_update_bitwise(uint16_t crc, const uint8_t *data, size_t len);
uint32_t mlc_crc32_update_bitwise(uint32_t crc, const uint8_t *data, size_t len);

/** One-shot CRC-16 over a buffer. */
uint16_t mlc_crc16(const uint8_t *data, size_t len);

/** Feed @p len bytes into a running CRC-32. Start with MLC_CRC32_INIT; finish with mlc_crc32_final(). */
uint32_t mlc_crc32_update(uint32_t crc, const uint8_t *data, size_t len);

/** Apply the final XOR to a running CRC-32. */
uint32_t mlc_crc32_final(uint32_t crc);

/** One-shot CRC-32 over a buffer. */
uint32_t mlc_crc32(const uint8_t *data, size_t len);

#endif /* MLC_CRC_H */
