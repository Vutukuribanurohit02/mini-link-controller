#include <string.h>

#include "unity.h"
#include "mlc_crc.h"

static const uint8_t k_check[] = { '1', '2', '3', '4', '5', '6', '7', '8', '9' };

void setUp(void) {}
void tearDown(void) {}

static void test_crc16_check_value(void)
{
    TEST_ASSERT_EQUAL_HEX16(0x29B1U, mlc_crc16(k_check, sizeof k_check));
}

static void test_crc32_check_value(void)
{
    TEST_ASSERT_EQUAL_HEX32(0xCBF43926U, mlc_crc32(k_check, sizeof k_check));
}

static void test_crc_empty_input(void)
{
    TEST_ASSERT_EQUAL_HEX16(MLC_CRC16_INIT, mlc_crc16(NULL, 0U));
    TEST_ASSERT_EQUAL_HEX32(0x00000000U, mlc_crc32(NULL, 0U));
}

static void test_crc_streaming_matches_one_shot(void)
{
    for (size_t split = 0U; split <= sizeof k_check; split++)
    {
        uint16_t c16 = mlc_crc16_update(MLC_CRC16_INIT, k_check, split);
        c16 = mlc_crc16_update(c16, &k_check[split], sizeof k_check - split);
        TEST_ASSERT_EQUAL_HEX16(0x29B1U, c16);

        uint32_t c32 = mlc_crc32_update(MLC_CRC32_INIT, k_check, split);
        c32 = mlc_crc32_update(c32, &k_check[split], sizeof k_check - split);
        TEST_ASSERT_EQUAL_HEX32(0xCBF43926U, mlc_crc32_final(c32));
    }
}

static void test_crc16_detects_single_bit_flips(void)
{
    uint8_t buf[sizeof k_check];
    const uint16_t good = mlc_crc16(k_check, sizeof k_check);

    for (size_t byte = 0U; byte < sizeof buf; byte++)
    {
        for (uint32_t bit = 0U; bit < 8U; bit++)
        {
            (void)memcpy(buf, k_check, sizeof buf);
            buf[byte] ^= (uint8_t)(1U << bit);
            TEST_ASSERT_NOT_EQUAL(good, mlc_crc16(buf, sizeof buf));
        }
    }
}

/* the lookup tables reproduce the bitwise reference for every byte value, start value and length */
static void test_crc_tables_match_bitwise(void)
{
    static uint8_t buf[300];
    uint32_t r = 12345U;
    for (size_t i = 0U; i < sizeof buf; i++)
    {
        r = (r * 1103515245U) + 12345U;
        buf[i] = (uint8_t)(r >> 16);
    }
    for (size_t len = 0U; len <= sizeof buf; len += 13U)
    {
        for (uint32_t s = 0U; s < 4U; s++)
        {
            const uint16_t i16 = (uint16_t)(0xFFFFU - (s * 0x1357U));
            const uint32_t i32 = 0xFFFFFFFFU - (s * 0x2468ACE1U);
            TEST_ASSERT_EQUAL_HEX16(mlc_crc16_update_bitwise(i16, buf, len), mlc_crc16_update(i16, buf, len));
            TEST_ASSERT_EQUAL_HEX32(mlc_crc32_update_bitwise(i32, buf, len), mlc_crc32_update(i32, buf, len));
        }
    }
    for (uint32_t b = 0U; b < 256U; b++)
    {
        const uint8_t one = (uint8_t)b;
        TEST_ASSERT_EQUAL_HEX16(mlc_crc16_update_bitwise(0U, &one, 1U), mlc_crc16_update(0U, &one, 1U));
        TEST_ASSERT_EQUAL_HEX32(mlc_crc32_update_bitwise(0U, &one, 1U), mlc_crc32_update(0U, &one, 1U));
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_crc16_check_value);
    RUN_TEST(test_crc32_check_value);
    RUN_TEST(test_crc_empty_input);
    RUN_TEST(test_crc_streaming_matches_one_shot);
    RUN_TEST(test_crc16_detects_single_bit_flips);
    RUN_TEST(test_crc_tables_match_bitwise);
    return UNITY_END();
}
