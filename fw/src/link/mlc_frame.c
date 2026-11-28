/**
 * @file mlc_frame.c
 * @brief Link frame encoder/decoder (see mlc_frame.h for the format).
 */
#include "mlc_frame.h"

#include "mlc_crc.h"

static int type_valid(uint8_t t)
{
    return ((t >= (uint8_t)MLC_FT_DATA) && (t <= (uint8_t)MLC_FT_CTRL)) ? 1 : 0;
}

size_t mlc_frame_fcs_len(mlc_fcs_t fcs)
{
    return (fcs == MLC_FCS_CRC32) ? 4U : 2U;
}

static void put_fcs(uint8_t *p, mlc_fcs_t fcs, const uint8_t *data, size_t n)
{
    if (fcs == MLC_FCS_CRC32)
    {
        const uint32_t c = mlc_crc32(data, n);
        p[0] = (uint8_t)(c & 0xFFU);
        p[1] = (uint8_t)((c >> 8U) & 0xFFU);
        p[2] = (uint8_t)((c >> 16U) & 0xFFU);
        p[3] = (uint8_t)((c >> 24U) & 0xFFU);
    }
    else
    {
        const uint16_t c = mlc_crc16(data, n);
        p[0] = (uint8_t)(c & 0xFFU);
        p[1] = (uint8_t)((c >> 8U) & 0xFFU);
    }
}

static int fcs_ok(const uint8_t *p, mlc_fcs_t fcs, const uint8_t *data, size_t n)
{
    uint8_t want[MLC_FRAME_MAX_FCS];
    int     ok = 1;

    put_fcs(want, fcs, data, n);
    for (size_t i = 0U; i < mlc_frame_fcs_len(fcs); i++)
    {
        if (p[i] != want[i])
        {
            ok = 0;
        }
    }
    return ok;
}

mlc_status_t mlc_frame_encode(const mlc_frame_t *f, mlc_fcs_t fcs,
                              uint8_t *wire, size_t cap, size_t *wire_len)
{
    mlc_status_t st = MLC_OK;
    uint8_t      raw[MLC_FRAME_MAX_RAW];

    if ((f == NULL) || (wire == NULL) || (wire_len == NULL) ||
        ((f->payload == NULL) && (f->len != 0U)))
    {
        st = MLC_E_NULL;
    }
    else if ((type_valid(f->type) == 0) || (f->len > MLC_FRAME_MAX_PAYLOAD) ||
             ((fcs != MLC_FCS_CRC16) && (fcs != MLC_FCS_CRC32)))
    {
        st = MLC_E_ARG;
    }
    else
    {
        raw[0] = (uint8_t)((MLC_FRAME_VERSION << 4U) | ((uint32_t)f->type & 0x0FU));
        raw[1] = f->seq;
        raw[2] = f->ack;
        raw[3] = f->len;
        for (size_t i = 0U; i < f->len; i++)
        {
            raw[MLC_FRAME_HDR_LEN + i] = f->payload[i];
        }
        const size_t body = MLC_FRAME_HDR_LEN + (size_t)f->len;
        put_fcs(&raw[body], fcs, raw, body);
        st = mlc_stuff_encode(raw, body + mlc_frame_fcs_len(fcs), wire, cap, wire_len);
    }

    if ((st != MLC_OK) && (wire_len != NULL))
    {
        *wire_len = 0U;
    }
    return st;
}

mlc_status_t mlc_frame_decode(const uint8_t *raw, size_t raw_len, mlc_fcs_t fcs, mlc_frame_t *out)
{
    mlc_status_t st     = MLC_OK;
    const size_t fcslen = mlc_frame_fcs_len(fcs);

    if ((raw == NULL) || (out == NULL))
    {
        st = MLC_E_NULL;
    }
    else if (raw_len < (MLC_FRAME_HDR_LEN + fcslen))
    {
        st = MLC_E_ARG;
    }
    else if (fcs_ok(&raw[raw_len - fcslen], fcs, raw, raw_len - fcslen) == 0)
    {
        st = MLC_E_CRC;               /* checked first: a corrupted header is a CRC error */
    }
    else if ((raw[0] >> 4U) != MLC_FRAME_VERSION)
    {
        st = MLC_E_VERSION;
    }
    else if ((type_valid((uint8_t)(raw[0] & 0x0FU)) == 0) ||
             ((size_t)raw[3] != (raw_len - MLC_FRAME_HDR_LEN - fcslen)) ||
             (raw[3] > MLC_FRAME_MAX_PAYLOAD))
    {
        st = MLC_E_ARG;
    }
    else
    {
        out->type    = (uint8_t)(raw[0] & 0x0FU);
        out->seq     = raw[1];
        out->ack     = raw[2];
        out->len     = raw[3];
        out->payload = &raw[MLC_FRAME_HDR_LEN];
    }
    return st;
}
