/**
 * @file mlc_ldr_core.h
 * @brief Firmware-update loader: protocol core (included by the platform loader and the tests).
 *
 * The loader runs after the application has handed over control. On the board it executes from
 * data RAM, so it must not touch anything in instruction memory, which it overwrites: no calls
 * out of this file, no tables or string constants (.rodata), no globals. All state lives on the
 * stack. fw/tools/check_loader.py verifies that from the object file.
 *
 * The includer defines, before #include:
 *   LDR_FN             function attributes (on the board: placed in the RAM-resident section)
 *   LDR_TX(b)          send one byte (blocking)
 *   LDR_MEM_WR32(o, w) store a 32-bit word at byte offset o of the image area
 *   LDR_MEM_RD8(o)     read a byte at byte offset o of the image area
 *   LDR_MEM_SIZE       size of the image area, bytes
 *
 * Wire format (both directions): HDLC-style framing, 0x7E flags and 0x7D escapes (byte ^ 0x20):
 *   [type][seq lo][seq hi][payload...][CRC-16/CCITT-FALSE lo][hi]  (CRC over type..payload)
 * Host -> loader:
 *   'P'                         ping
 *   'W' [offset u32][data]      write data (offset and length multiples of 4) into the image area
 *   'D' [size u32][crc32 u32]   verify: CRC-32 of the first `size` bytes must match
 *   'G'                         start the new image (only after a successful 'D')
 * Loader -> host: 'R' ready (repeated until the first valid frame), 'K' [seq] ok,
 *   'E' [seq][code] error (1 bad write range, 2 CRC mismatch, 3 not verified, 4 unknown type).
 * Every host frame is answered, writes are idempotent, so the host simply retries on a timeout.
 */
#ifndef MLC_LDR_CORE_H
#define MLC_LDR_CORE_H

#include <stdint.h>

#define LDR_MAX_DATA   (240U)
#define LDR_MAX_FRAME  (3U + 4U + LDR_MAX_DATA + 2U)
#define LDR_FLAG       (0x7EU)
#define LDR_ESC        (0x7DU)

typedef struct
{
    uint8_t  buf[LDR_MAX_FRAME];
    uint32_t n;
    uint8_t  esc;
    uint8_t  verified;
    uint8_t  heard;      /* a valid frame has arrived: stop announcing 'R' */
} ldr_t;

LDR_FN static uint16_t ldr_crc16(const uint8_t *p, uint32_t len)
{
    uint16_t c = 0xFFFFU;
    for (uint32_t i = 0U; i < len; i++)
    {
        c ^= (uint16_t)((uint16_t)p[i] << 8U);
        for (uint32_t b = 0U; b < 8U; b++)
        {
            c = ((c & 0x8000U) != 0U) ? (uint16_t)((uint16_t)(c << 1U) ^ 0x1021U) : (uint16_t)(c << 1U);
        }
    }
    return c;
}

LDR_FN static uint32_t ldr_crc32_image(uint32_t size)
{
    uint32_t c = 0xFFFFFFFFU;
    for (uint32_t i = 0U; i < size; i++)
    {
        c ^= (uint32_t)LDR_MEM_RD8(i);
        for (uint32_t b = 0U; b < 8U; b++)
        {
            c = ((c & 1U) != 0U) ? ((c >> 1U) ^ 0xEDB88320U) : (c >> 1U);
        }
    }
    return ~c;
}

LDR_FN static void ldr_tx_stuffed(uint8_t b)
{
    if ((b == LDR_FLAG) || (b == LDR_ESC))
    {
        LDR_TX(LDR_ESC);
        LDR_TX((uint8_t)(b ^ 0x20U));
    }
    else
    {
        LDR_TX(b);
    }
}

/* reply: type, seq, up to 2 payload bytes */
LDR_FN static void ldr_reply(uint8_t type, uint16_t seq, uint8_t p0, uint8_t p1, uint32_t plen)
{
    uint8_t f[5];
    f[0] = type;
    f[1] = (uint8_t)(seq & 0xFFU);
    f[2] = (uint8_t)(seq >> 8U);
    f[3] = p0;
    f[4] = p1;
    const uint32_t n   = 3U + plen;
    const uint16_t crc = ldr_crc16(f, n);
    LDR_TX(LDR_FLAG);
    for (uint32_t i = 0U; i < n; i++)
    {
        ldr_tx_stuffed(f[i]);
    }
    ldr_tx_stuffed((uint8_t)(crc & 0xFFU));
    ldr_tx_stuffed((uint8_t)(crc >> 8U));
    LDR_TX(LDR_FLAG);
}

LDR_FN static uint32_t ldr_get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8U) | ((uint32_t)p[2] << 16U) | ((uint32_t)p[3] << 24U);
}

/* one complete, unstuffed frame. @return 1 when the new image must be started */
LDR_FN static int ldr_handle(ldr_t *l, const uint8_t *f, uint32_t len)
{
    int go = 0;
    if (len >= 5U)
    {
        const uint32_t body = len - 2U;
        const uint16_t crc  = (uint16_t)((uint16_t)f[body] | (uint16_t)((uint16_t)f[body + 1U] << 8U));
        if (ldr_crc16(f, body) == crc)
        {
            const uint8_t  type = f[0];
            const uint16_t seq  = (uint16_t)((uint16_t)f[1] | (uint16_t)((uint16_t)f[2] << 8U));
            const uint8_t *p    = &f[3];
            const uint32_t plen = body - 3U;
            l->heard = 1U;
            if (type == (uint8_t)'P')
            {
                ldr_reply((uint8_t)'K', seq, 0U, 0U, 0U);
            }
            else if ((type == (uint8_t)'W') && (plen >= 4U))
            {
                const uint32_t off  = ldr_get32(p);
                const uint32_t dlen = plen - 4U;
                if (((off & 3U) == 0U) && ((dlen & 3U) == 0U) && (off <= LDR_MEM_SIZE) &&
                    (dlen <= (LDR_MEM_SIZE - off)))
                {
                    for (uint32_t i = 0U; i < dlen; i += 4U)
                    {
                        LDR_MEM_WR32(off + i, ldr_get32(&p[4U + i]));
                    }
                    l->verified = 0U;                  /* image changed: verify again */
                    ldr_reply((uint8_t)'K', seq, 0U, 0U, 0U);
                }
                else
                {
                    ldr_reply((uint8_t)'E', seq, 1U, 0U, 1U);
                }
            }
            else if ((type == (uint8_t)'D') && (plen == 8U))
            {
                const uint32_t size = ldr_get32(p);
                if ((size <= LDR_MEM_SIZE) && (ldr_crc32_image(size) == ldr_get32(&p[4])))
                {
                    l->verified = 1U;
                    ldr_reply((uint8_t)'K', seq, 0U, 0U, 0U);
                }
                else
                {
                    l->verified = 0U;
                    ldr_reply((uint8_t)'E', seq, 2U, 0U, 1U);
                }
            }
            else if (type == (uint8_t)'G')
            {
                if (l->verified != 0U)
                {
                    ldr_reply((uint8_t)'K', seq, 0U, 0U, 0U);
                    go = 1;
                }
                else
                {
                    ldr_reply((uint8_t)'E', seq, 3U, 0U, 1U);
                }
            }
            else
            {
                ldr_reply((uint8_t)'E', seq, 4U, 0U, 1U);
            }
        }
    }
    return go;
}

/* feed one received byte. @return 1 when the new image must be started */
LDR_FN static int ldr_feed(ldr_t *l, uint8_t b)
{
    int go = 0;
    if (b == LDR_FLAG)
    {
        if (l->n != 0U)
        {
            go = ldr_handle(l, l->buf, l->n);
        }
        l->n   = 0U;
        l->esc = 0U;
    }
    else if (b == LDR_ESC)
    {
        l->esc = 1U;
    }
    else
    {
        const uint8_t v = (l->esc != 0U) ? (uint8_t)(b ^ 0x20U) : b;
        l->esc = 0U;
        if (l->n < LDR_MAX_FRAME)
        {
            l->buf[l->n] = v;
            l->n++;
        }
        else
        {
            l->n = 0U;                                 /* overlong: drop until the next flag */
        }
    }
    return go;
}

LDR_FN static void ldr_init(ldr_t *l)
{
    l->n = 0U;
    l->esc = 0U;
    l->verified = 0U;
    l->heard = 0U;
}

#endif /* MLC_LDR_CORE_H */
