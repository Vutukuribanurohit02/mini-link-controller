#include <string.h>

#include "unity.h"
#include "mlc_crc.h"
#include "mlc_frame.h"

static uint8_t        g_raw[MLC_FRAME_MAX_RAW];
static mlc_deframer_t g_d;

void setUp(void)
{
    TEST_ASSERT_EQUAL(MLC_OK, mlc_deframer_init(&g_d, g_raw, sizeof g_raw));
}
void tearDown(void) {}

/* Encode, push through the deframer, return the raw frame length (0 if no frame). */
static size_t wire_to_raw(const uint8_t *wire, size_t n)
{
    size_t got = 0U;
    for (size_t i = 0U; i < n; i++)
    {
        mlc_status_t err;
        if (mlc_deframer_push(&g_d, wire[i], &err) == MLC_DEFRAME_FRAME)
        {
            got = g_d.len;
        }
    }
    return got;
}

static void roundtrip(mlc_fcs_t fcs, uint8_t type, uint8_t seq, uint8_t ack, const uint8_t *p, uint8_t len)
{
    uint8_t     wire[MLC_FRAME_MAX_WIRE];
    size_t      n = 0U;
    mlc_frame_t f = { type, seq, ack, len, p }, out;

    TEST_ASSERT_EQUAL(MLC_OK, mlc_frame_encode(&f, fcs, wire, sizeof wire, &n));
    const size_t raw_len = wire_to_raw(wire, n);
    TEST_ASSERT_EQUAL(MLC_FRAME_HDR_LEN + len + mlc_frame_fcs_len(fcs), raw_len);
    TEST_ASSERT_EQUAL(MLC_OK, mlc_frame_decode(g_raw, raw_len, fcs, &out));
    TEST_ASSERT_EQUAL(type, out.type);
    TEST_ASSERT_EQUAL(seq, out.seq);
    TEST_ASSERT_EQUAL(ack, out.ack);
    TEST_ASSERT_EQUAL(len, out.len);
    if (len > 0U) { TEST_ASSERT_EQUAL_MEMORY(p, out.payload, len); }
}

static void test_roundtrip_all_types_both_fcs(void)
{
    uint8_t p[MLC_FRAME_MAX_PAYLOAD];
    for (uint32_t i = 0U; i < sizeof p; i++) { p[i] = (uint8_t)(0x7CU + i); }   /* includes 7D/7E */
    for (uint32_t fcs = 0U; fcs < 2U; fcs++)
    {
        roundtrip((mlc_fcs_t)fcs, MLC_FT_DATA, 0x7E, 0x7D, p, MLC_FRAME_MAX_PAYLOAD);
        roundtrip((mlc_fcs_t)fcs, MLC_FT_DATA, 255U, 0U, p, 1U);
        roundtrip((mlc_fcs_t)fcs, MLC_FT_ACK, 0U, 42U, NULL, 0U);
        roundtrip((mlc_fcs_t)fcs, MLC_FT_NACK, 0U, 7U, NULL, 0U);
        roundtrip((mlc_fcs_t)fcs, MLC_FT_CTRL, 3U, 4U, p, 10U);
    }
}

static void test_every_single_bit_error_is_rejected(void)
{
    const uint8_t p[] = { 1, 2, 3, 0x7E, 0x7D, 6, 7, 8 };
    mlc_frame_t   f = { MLC_FT_DATA, 9U, 3U, (uint8_t)sizeof p, p }, out;
    uint8_t       wire[MLC_FRAME_MAX_WIRE];
    size_t        n = 0U;

    for (uint32_t fcs = 0U; fcs < 2U; fcs++)
    {
        TEST_ASSERT_EQUAL(MLC_OK, mlc_frame_encode(&f, (mlc_fcs_t)fcs, wire, sizeof wire, &n));
        const size_t raw_len = wire_to_raw(wire, n);
        uint8_t      saved[MLC_FRAME_MAX_RAW];
        (void)memcpy(saved, g_raw, raw_len);
        for (size_t byte = 0U; byte < raw_len; byte++)
        {
            for (uint32_t bit = 0U; bit < 8U; bit++)
            {
                (void)memcpy(g_raw, saved, raw_len);
                g_raw[byte] ^= (uint8_t)(1U << bit);
                TEST_ASSERT_NOT_EQUAL(MLC_OK, mlc_frame_decode(g_raw, raw_len, (mlc_fcs_t)fcs, &out));
            }
        }
    }
}

static void test_decode_rejects_bad_format(void)
{
    uint8_t     wire[MLC_FRAME_MAX_WIRE];
    size_t      n = 0U;
    mlc_frame_t out;
    const uint8_t p[] = { 0xAA, 0xBB };
    mlc_frame_t f = { MLC_FT_DATA, 1U, 2U, 2U, p };

    TEST_ASSERT_EQUAL(MLC_E_ARG, mlc_frame_decode(g_raw, 3U, MLC_FCS_CRC16, &out));   /* too short */

    /* Wrong FCS mode: a CRC-16 frame decoded as CRC-32 fails the check */
    TEST_ASSERT_EQUAL(MLC_OK, mlc_frame_encode(&f, MLC_FCS_CRC16, wire, sizeof wire, &n));
    const size_t raw_len = wire_to_raw(wire, n);
    TEST_ASSERT_EQUAL(MLC_E_CRC, mlc_frame_decode(g_raw, raw_len, MLC_FCS_CRC32, &out));
}

static void test_decode_rejects_version_and_length_even_with_valid_crc(void)
{
    /* Hand-built raw frames with a correct CRC-16 but invalid contents */
    uint8_t raw[8] = { 0x21, 0, 0, 0, 0, 0 };    /* version 2, DATA, len 0 */
    mlc_frame_t out;
    uint16_t c = mlc_crc16(raw, 4U);
    raw[4] = (uint8_t)c; raw[5] = (uint8_t)(c >> 8U);
    TEST_ASSERT_EQUAL(MLC_E_VERSION, mlc_frame_decode(raw, 6U, MLC_FCS_CRC16, &out));

    uint8_t raw2[8] = { 0x11, 0, 0, 5, 0, 0 };   /* len says 5, carries 0 */
    c = mlc_crc16(raw2, 4U);
    raw2[4] = (uint8_t)c; raw2[5] = (uint8_t)(c >> 8U);
    TEST_ASSERT_EQUAL(MLC_E_ARG, mlc_frame_decode(raw2, 6U, MLC_FCS_CRC16, &out));

    uint8_t raw3[8] = { 0x1F, 0, 0, 0, 0, 0 };   /* unknown type 15 */
    c = mlc_crc16(raw3, 4U);
    raw3[4] = (uint8_t)c; raw3[5] = (uint8_t)(c >> 8U);
    TEST_ASSERT_EQUAL(MLC_E_ARG, mlc_frame_decode(raw3, 6U, MLC_FCS_CRC16, &out));
}

static void test_encode_argument_checks(void)
{
    uint8_t     wire[MLC_FRAME_MAX_WIRE];
    uint8_t     p[MLC_FRAME_MAX_PAYLOAD + 1U] = { 0 };
    size_t      n = 99U;
    mlc_frame_t f = { MLC_FT_DATA, 0U, 0U, (uint8_t)(MLC_FRAME_MAX_PAYLOAD + 1U), p };

    TEST_ASSERT_EQUAL(MLC_E_ARG, mlc_frame_encode(&f, MLC_FCS_CRC16, wire, sizeof wire, &n));
    TEST_ASSERT_EQUAL(0U, n);
    f.len = 1U; f.type = 0U;
    TEST_ASSERT_EQUAL(MLC_E_ARG, mlc_frame_encode(&f, MLC_FCS_CRC16, wire, sizeof wire, &n));
    f.type = MLC_FT_DATA;
    TEST_ASSERT_EQUAL(MLC_E_NOSPACE, mlc_frame_encode(&f, MLC_FCS_CRC16, wire, 5U, &n));
    f.payload = NULL;
    TEST_ASSERT_EQUAL(MLC_E_NULL, mlc_frame_encode(&f, MLC_FCS_CRC16, wire, sizeof wire, &n));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_roundtrip_all_types_both_fcs);
    RUN_TEST(test_every_single_bit_error_is_rejected);
    RUN_TEST(test_decode_rejects_bad_format);
    RUN_TEST(test_decode_rejects_version_and_length_even_with_valid_crc);
    RUN_TEST(test_encode_argument_checks);
    return UNITY_END();
}
