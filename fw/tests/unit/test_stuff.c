#include <string.h>

#include "unity.h"
#include "mlc_stuff.h"

#define MAX_PAYLOAD (64U)

static uint8_t        g_rx[MAX_PAYLOAD];
static mlc_deframer_t g_d;

void setUp(void)
{
    TEST_ASSERT_EQUAL(MLC_OK, mlc_deframer_init(&g_d, g_rx, sizeof g_rx));
}
void tearDown(void) {}

/* Push a byte stream; return the number of FRAME events and copy the last frame out. */
static size_t feed(const uint8_t *s, size_t n, uint8_t *last, size_t *last_len, size_t *errors)
{
    size_t frames = 0U;
    for (size_t i = 0U; i < n; i++)
    {
        mlc_status_t        err = MLC_OK;
        mlc_deframe_event_t ev  = mlc_deframer_push(&g_d, s[i], &err);
        if (ev == MLC_DEFRAME_FRAME)
        {
            frames++;
            (void)memcpy(last, g_d.buf, g_d.len);
            *last_len = g_d.len;
        }
        else if (ev == MLC_DEFRAME_ERROR)
        {
            (*errors)++;
        }
        else
        {
            /* no event */
        }
    }
    return frames;
}

static void roundtrip(const uint8_t *p, size_t n)
{
    uint8_t enc[MLC_STUFF_MAX_ENCODED(MAX_PAYLOAD)];
    uint8_t out[MAX_PAYLOAD];
    size_t  enc_len = 0U, out_len = 0U, errors = 0U;

    TEST_ASSERT_EQUAL(MLC_OK, mlc_stuff_encode(p, n, enc, sizeof enc, &enc_len));
    TEST_ASSERT_EQUAL(1U, feed(enc, enc_len, out, &out_len, &errors));
    TEST_ASSERT_EQUAL(0U, errors);
    TEST_ASSERT_EQUAL(n, out_len);
    TEST_ASSERT_EQUAL_MEMORY(p, out, n);
}

static void test_plain_payload_roundtrip(void)
{
    const uint8_t p[] = { 0x01, 0x02, 0x03, 0x41, 0xFF };
    roundtrip(p, sizeof p);
}

static void test_special_bytes_are_escaped(void)
{
    const uint8_t p[] = { 0x7E, 0x7D, 0x5E, 0x5D };
    const uint8_t want[] = { 0x7E, 0x7D, 0x5E, 0x7D, 0x5D, 0x5E, 0x5D, 0x7E };
    uint8_t enc[16];
    size_t  n = 0U;

    TEST_ASSERT_EQUAL(MLC_OK, mlc_stuff_encode(p, sizeof p, enc, sizeof enc, &n));
    TEST_ASSERT_EQUAL(sizeof want, n);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, enc, n);
    roundtrip(p, sizeof p);
}

static void test_all_byte_values_roundtrip(void)
{
    uint8_t p[MAX_PAYLOAD];
    for (uint32_t base = 0U; base < 256U; base += MAX_PAYLOAD)
    {
        for (uint32_t i = 0U; i < MAX_PAYLOAD; i++)
        {
            p[i] = (uint8_t)(base + i);
        }
        roundtrip(p, sizeof p);
    }
}

static void test_encode_reports_nospace_without_partial_output(void)
{
    const uint8_t p[] = { 0x7E, 0x7E };      /* needs 2*2 + 2 = 6 bytes */
    uint8_t enc[5] = { 0 };
    size_t  n = 99U;

    TEST_ASSERT_EQUAL(MLC_E_NOSPACE, mlc_stuff_encode(p, sizeof p, enc, sizeof enc, &n));
    TEST_ASSERT_EQUAL(0U, n);
    TEST_ASSERT_EACH_EQUAL_HEX8(0x00, enc, sizeof enc);
}

static void test_null_arguments(void)
{
    size_t n = 0U;
    uint8_t b[4];
    TEST_ASSERT_EQUAL(MLC_E_NULL, mlc_stuff_encode(NULL, 1U, b, sizeof b, &n));
    TEST_ASSERT_EQUAL(MLC_E_NULL, mlc_stuff_encode(b, 1U, NULL, 4U, &n));
    TEST_ASSERT_EQUAL(MLC_E_NULL, mlc_deframer_init(NULL, b, sizeof b));
    TEST_ASSERT_EQUAL(MLC_E_ARG, mlc_deframer_init(&g_d, b, 0U));
}

static void test_back_to_back_frames_share_flags(void)
{
    /* FLAG A FLAG B C FLAG FLAG FLAG D FLAG -> frames "A", "BC", "D" (empty frames ignored) */
    const uint8_t s[] = { 0x7E, 'A', 0x7E, 'B', 'C', 0x7E, 0x7E, 0x7E, 'D', 0x7E };
    uint8_t last[MAX_PAYLOAD];
    size_t  len = 0U, errors = 0U;

    TEST_ASSERT_EQUAL(3U, feed(s, sizeof s, last, &len, &errors));
    TEST_ASSERT_EQUAL(0U, errors);
    TEST_ASSERT_EQUAL(1U, len);
    TEST_ASSERT_EQUAL_HEX8('D', last[0]);
}

static void test_garbage_before_first_flag_is_ignored(void)
{
    const uint8_t s[] = { 'x', 0x7D, 'y', 0x7E, 'O', 'K', 0x7E };
    uint8_t last[MAX_PAYLOAD];
    size_t  len = 0U, errors = 0U;

    TEST_ASSERT_EQUAL(1U, feed(s, sizeof s, last, &len, &errors));
    TEST_ASSERT_EQUAL(2U, len);
    TEST_ASSERT_EQUAL_MEMORY("OK", last, 2U);
}

static void test_abort_sequence_drops_frame_and_resyncs(void)
{
    const uint8_t s[] = { 0x7E, 'b', 'a', 'd', 0x7D, 0x7E, 'g', 'o', 0x7E };
    uint8_t last[MAX_PAYLOAD];
    size_t  len = 0U, errors = 0U;

    TEST_ASSERT_EQUAL(1U, feed(s, sizeof s, last, &len, &errors));
    TEST_ASSERT_EQUAL(1U, errors);
    TEST_ASSERT_EQUAL(2U, len);
    TEST_ASSERT_EQUAL_MEMORY("go", last, 2U);
}

static void test_oversized_frame_is_dropped(void)
{
    uint8_t s[MAX_PAYLOAD + 8U];
    uint8_t last[MAX_PAYLOAD];
    size_t  len = 0U, errors = 0U;

    s[0] = 0x7E;
    (void)memset(&s[1], 'z', MAX_PAYLOAD + 1U);      /* one byte too many */
    s[MAX_PAYLOAD + 2U] = 0x7E;
    s[MAX_PAYLOAD + 3U] = 'k';
    s[MAX_PAYLOAD + 4U] = 0x7E;

    TEST_ASSERT_EQUAL(1U, feed(s, MAX_PAYLOAD + 5U, last, &len, &errors));
    TEST_ASSERT_EQUAL(1U, errors);
    TEST_ASSERT_EQUAL(1U, len);
    TEST_ASSERT_EQUAL_HEX8('k', last[0]);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_plain_payload_roundtrip);
    RUN_TEST(test_special_bytes_are_escaped);
    RUN_TEST(test_all_byte_values_roundtrip);
    RUN_TEST(test_encode_reports_nospace_without_partial_output);
    RUN_TEST(test_null_arguments);
    RUN_TEST(test_back_to_back_frames_share_flags);
    RUN_TEST(test_garbage_before_first_flag_is_ignored);
    RUN_TEST(test_abort_sequence_drops_frame_and_resyncs);
    RUN_TEST(test_oversized_frame_is_dropped);
    return UNITY_END();
}
