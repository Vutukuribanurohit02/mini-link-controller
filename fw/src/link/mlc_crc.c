/**
 * @file mlc_crc.c
 * @brief CRC-16/CCITT-FALSE and CRC-32 (see mlc_crc.h for parameters).
 *
 * The *_update functions use 256-entry lookup tables (one table step per byte). The bitwise
 * versions are kept as the reference the tables are tested against (tests/unit/test_crc.c) and
 * for the cycle comparison in the firmware benchmark.
 */
#include "mlc_crc.h"
#include "mlc_crc_tables.h"

#define CRC16_POLY      (0x1021U)
#define CRC32_POLY_REFL (0xEDB88320U)

uint16_t mlc_crc16_update_bitwise(uint16_t crc, const uint8_t *data, size_t len)
{
    uint16_t c = crc;

    if (data != NULL)
    {
        for (size_t i = 0U; i < len; i++)
        {
            c ^= (uint16_t)((uint16_t)data[i] << 8U);
            for (uint32_t bit = 0U; bit < 8U; bit++)
            {
                if ((c & 0x8000U) != 0U)
                {
                    c = (uint16_t)((uint16_t)(c << 1U) ^ CRC16_POLY);
                }
                else
                {
                    c = (uint16_t)(c << 1U);
                }
            }
        }
    }
    return c;
}

uint16_t mlc_crc16_update(uint16_t crc, const uint8_t *data, size_t len)
{
    uint16_t c = crc;

    if (data != NULL)
    {
        for (size_t i = 0U; i < len; i++)
        {
            const uint32_t idx = ((uint32_t)c >> 8U) ^ (uint32_t)data[i];
            c = (uint16_t)((uint16_t)(c << 8U) ^ mlc_crc16_table[idx & 0xFFU]);
        }
    }
    return c;
}

uint16_t mlc_crc16(const uint8_t *data, size_t len)
{
    return mlc_crc16_update(MLC_CRC16_INIT, data, len);
}

uint32_t mlc_crc32_update_bitwise(uint32_t crc, const uint8_t *data, size_t len)
{
    uint32_t c = crc;

    if (data != NULL)
    {
        for (size_t i = 0U; i < len; i++)
        {
            c ^= (uint32_t)data[i];
            for (uint32_t bit = 0U; bit < 8U; bit++)
            {
                if ((c & 1U) != 0U)
                {
                    c = (c >> 1U) ^ CRC32_POLY_REFL;
                }
                else
                {
                    c >>= 1U;
                }
            }
        }
    }
    return c;
}

uint32_t mlc_crc32_update(uint32_t crc, const uint8_t *data, size_t len)
{
    uint32_t c = crc;

    if (data != NULL)
    {
        for (size_t i = 0U; i < len; i++)
        {
            c = (c >> 8U) ^ mlc_crc32_table[(c ^ (uint32_t)data[i]) & 0xFFU];
        }
    }
    return c;
}

uint32_t mlc_crc32_final(uint32_t crc)
{
    return crc ^ 0xFFFFFFFFU;
}

uint32_t mlc_crc32(const uint8_t *data, size_t len)
{
    return mlc_crc32_final(mlc_crc32_update(MLC_CRC32_INIT, data, len));
}
