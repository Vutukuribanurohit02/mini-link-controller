/**
 * @file mlc_crc.c
 * @brief Bitwise reference CRC implementations (see mlc_crc.h for parameters).
 */
#include "mlc_crc.h"

#define CRC16_POLY      (0x1021U)
#define CRC32_POLY_REFL (0xEDB88320U)

uint16_t mlc_crc16_update(uint16_t crc, const uint8_t *data, size_t len)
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

uint16_t mlc_crc16(const uint8_t *data, size_t len)
{
    return mlc_crc16_update(MLC_CRC16_INIT, data, len);
}

uint32_t mlc_crc32_update(uint32_t crc, const uint8_t *data, size_t len)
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

uint32_t mlc_crc32_final(uint32_t crc)
{
    return crc ^ 0xFFFFFFFFU;
}

uint32_t mlc_crc32(const uint8_t *data, size_t len)
{
    return mlc_crc32_final(mlc_crc32_update(MLC_CRC32_INIT, data, len));
}
