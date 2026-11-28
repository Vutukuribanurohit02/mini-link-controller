/**
 * @file mlc_stuff.c
 * @brief HDLC-style byte stuffing encoder and streaming decoder.
 */
#include "mlc_stuff.h"

static int needs_escape(uint8_t b)
{
    return ((b == (uint8_t)MLC_STUFF_FLAG) || (b == (uint8_t)MLC_STUFF_ESC)) ? 1 : 0;
}

mlc_status_t mlc_stuff_encode(const uint8_t *src, size_t src_len,
                              uint8_t *dst, size_t dst_cap, size_t *out_len)
{
    mlc_status_t st = MLC_OK;
    size_t       n  = 0U;

    if ((dst == NULL) || (out_len == NULL) || ((src == NULL) && (src_len != 0U)))
    {
        st = MLC_E_NULL;
    }
    else
    {
        /* Size first, so a too-small buffer is reported before anything is written. */
        size_t need = 2U;
        for (size_t i = 0U; i < src_len; i++)
        {
            need += (needs_escape(src[i]) != 0) ? 2U : 1U;
        }

        if (need > dst_cap)
        {
            st = MLC_E_NOSPACE;
        }
        else
        {
            dst[n] = (uint8_t)MLC_STUFF_FLAG;
            n++;
            for (size_t i = 0U; i < src_len; i++)
            {
                if (needs_escape(src[i]) != 0)
                {
                    dst[n] = (uint8_t)MLC_STUFF_ESC;
                    n++;
                    dst[n] = (uint8_t)(src[i] ^ (uint8_t)MLC_STUFF_XOR);
                }
                else
                {
                    dst[n] = src[i];
                }
                n++;
            }
            dst[n] = (uint8_t)MLC_STUFF_FLAG;
            n++;
        }
    }

    if (out_len != NULL)
    {
        *out_len = (st == MLC_OK) ? n : 0U;
    }
    return st;
}

mlc_status_t mlc_deframer_init(mlc_deframer_t *d, uint8_t *buf, size_t cap)
{
    mlc_status_t st = MLC_OK;

    if ((d == NULL) || (buf == NULL))
    {
        st = MLC_E_NULL;
    }
    else if (cap == 0U)
    {
        st = MLC_E_ARG;
    }
    else
    {
        d->buf   = buf;
        d->cap   = cap;
        d->len   = 0U;
        d->state = MLC_DEFRAME_HUNT;
        d->frame_ready = 0U;
    }
    return st;
}

static mlc_deframe_event_t store(mlc_deframer_t *d, uint8_t b, mlc_status_t *err)
{
    mlc_deframe_event_t ev = MLC_DEFRAME_NONE;

    if (d->len < d->cap)
    {
        d->buf[d->len] = b;
        d->len++;
        d->state = MLC_DEFRAME_DATA;
    }
    else
    {
        /* Drop the oversized frame and resynchronise on the next flag. */
        d->len   = 0U;
        d->state = MLC_DEFRAME_HUNT;
        if (err != NULL)
        {
            *err = MLC_E_FRAME_TOOLONG;
        }
        ev = MLC_DEFRAME_ERROR;
    }
    return ev;
}

mlc_deframe_event_t mlc_deframer_push(mlc_deframer_t *d, uint8_t byte, mlc_status_t *err)
{
    mlc_deframe_event_t ev = MLC_DEFRAME_NONE;

    if (d == NULL)
    {
        if (err != NULL)
        {
            *err = MLC_E_NULL;
        }
        ev = MLC_DEFRAME_ERROR;
    }
    else
    {
        if (d->frame_ready != 0U)
        {
            d->len         = 0U;
            d->frame_ready = 0U;
        }

        switch (d->state)
        {
            case MLC_DEFRAME_HUNT:
                if (byte == (uint8_t)MLC_STUFF_FLAG)
                {
                    d->len   = 0U;
                    d->state = MLC_DEFRAME_DATA;
                }
                break;

            case MLC_DEFRAME_DATA:
                if (byte == (uint8_t)MLC_STUFF_FLAG)
                {
                    if (d->len > 0U)
                    {
                        ev             = MLC_DEFRAME_FRAME;
                        d->frame_ready = 1U;
                    }
                    /* The closing flag also opens the next frame. */
                    d->state = MLC_DEFRAME_DATA;
                }
                else if (byte == (uint8_t)MLC_STUFF_ESC)
                {
                    d->state = MLC_DEFRAME_ESCAPED;
                }
                else
                {
                    ev = store(d, byte, err);
                }
                break;

            case MLC_DEFRAME_ESCAPED:
                if (byte == (uint8_t)MLC_STUFF_FLAG)
                {
                    /* ESC FLAG = abort sequence. The flag still opens a new frame. */
                    d->len   = 0U;
                    d->state = MLC_DEFRAME_DATA;
                    if (err != NULL)
                    {
                        *err = MLC_E_FRAME_ABORT;
                    }
                    ev = MLC_DEFRAME_ERROR;
                }
                else
                {
                    ev = store(d, (uint8_t)(byte ^ (uint8_t)MLC_STUFF_XOR), err);
                }
                break;

            default:
                d->len   = 0U;
                d->state = MLC_DEFRAME_HUNT;
                break;
        }
    }
    return ev;
}
