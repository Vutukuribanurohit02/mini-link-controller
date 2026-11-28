/*
 * Test vectors for the CFU RTL (hw/tb/tb_cfu_dsp.vhd) from the C model (fw/src/dsp/mlc_xdsp.h).
 * One line per vector, hex: op rs1 rs2 rs3 expected   (op: 0 cmul, 1 hadd, 2 hsub, 3 dmac)
 *   gen_cfu_vectors [count] > cfu_vectors.txt
 */
#include <stdio.h>
#include <stdlib.h>

#include "mlc_xdsp.h"

static uint32_t s_rng = 0x2545F491U;
static uint32_t rnd(void)
{
    s_rng ^= s_rng << 13; s_rng ^= s_rng >> 17; s_rng ^= s_rng << 5;
    return s_rng;
}

static const uint16_t corner[] = { 0x0000U, 0x0001U, 0xFFFFU, 0x7FFFU, 0x8000U, 0x8001U, 0x4000U, 0xC000U, 0x3FFFU, 0x0002U };
#define NC (sizeof corner / sizeof corner[0])

static uint32_t operand(void)
{
    const uint32_t k = rnd() % 4U;            /* 1/4 corner lanes, rest random */
    const uint16_t lo = (k == 0U) ? corner[rnd() % NC] : (uint16_t)rnd();
    const uint16_t hi = (k == 1U) ? corner[rnd() % NC] : (uint16_t)(rnd() >> 16);
    return (uint32_t)lo | ((uint32_t)hi << 16);
}

static uint32_t model(uint32_t op, uint32_t a, uint32_t b, uint32_t c)
{
    switch (op)
    {
        case 0U:  return xdsp_m_cmul(a, b);
        case 1U:  return xdsp_m_hadd(a, b);
        case 2U:  return xdsp_m_hsub(a, b);
        default:  return (uint32_t)xdsp_m_dmac((int32_t)c, a, b);
    }
}

int main(int argc, char **argv)
{
    const unsigned long n = (argc > 1) ? strtoul(argv[1], NULL, 0) : 20000UL;
    /* exhaustive corner x corner first, every op */
    for (uint32_t op = 0U; op < 4U; op++)
        for (uint32_t i = 0U; i < NC * NC; i++)
            for (uint32_t j = 0U; j < NC; j++)
            {
                const uint32_t a = (uint32_t)corner[i % NC] | ((uint32_t)corner[i / NC] << 16);
                const uint32_t b = (uint32_t)corner[j] | ((uint32_t)corner[(i + j) % NC] << 16);
                const uint32_t c = (op == 3U) ? rnd() : 0U;
                printf("%u %08x %08x %08x %08x\n", op, a, b, c, model(op, a, b, c));
            }
    for (unsigned long k = 0UL; k < n; k++)
    {
        const uint32_t op = (uint32_t)(k % 4UL);
        const uint32_t a = operand();
        const uint32_t b = operand();
        const uint32_t c = (op == 3U) ? rnd() : 0U;
        printf("%u %08x %08x %08x %08x\n", op, a, b, c, model(op, a, b, c));
    }
    return 0;
}
