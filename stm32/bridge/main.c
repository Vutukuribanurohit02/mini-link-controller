/*
 * Mini Link Controller — STM32L4S5 (B-L4S5I-IOT01A) link bridge and wire-level fault injector.
 *
 *   laptop  <-- ST-LINK VCP (USART1, PB6/PB7, 921600) -->  STM32  <-- UART4 (PA0/PA1, 625000) -->  FPGA JA
 *
 * Bytes are forwarded in both directions through interrupt-filled ring buffers. Each direction
 * has its own seeded fault injector (bit flips and byte drops, rates in parts per million), so a
 * test run is reproducible from its seed.
 *
 * Control channel: the laptop sends 0x7D 0x7D <cmd> <len> <payload[len]> on the VCP. That byte
 * pair never occurs in HDLC-stuffed link traffic (after 0x7D only 0x5E / 0x5D follow), so the
 * bridge can pull commands out of the stream without touching link data. Replies go back to the
 * laptop the same way (0x7D 0x7D 'R' <len> <payload>), and the laptop's reader separates them.
 *
 * Register-level CMSIS, no HAL. C11.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "stm32l4xx.h"

#define BRIDGE_VERSION   (0x00010000U)      /* 1.0.0 */
#define SYSCLK_HZ        (80000000U)
#define VCP_BAUD         (921600U)
#define LINK_BAUD        (625000U)

#define RING_BITS        (12U)               /* 4 KiB per ring */
#define RING_SIZE        (1U << RING_BITS)
#define RING_MASK        (RING_SIZE - 1U)

#define ESC              (0x7DU)

/* ---------------------------------------------------------------- rings */
typedef struct
{
    volatile uint32_t head;                  /* written by producer */
    volatile uint32_t tail;                  /* written by consumer */
    uint8_t           buf[RING_SIZE];
} ring_t;

static ring_t s_vcp_rx;                      /* laptop -> bridge   (USART1 ISR fills)  */
static ring_t s_link_rx;                     /* FPGA   -> bridge   (UART4 ISR fills)   */

static inline bool ring_put(ring_t *r, uint8_t b)
{
    const uint32_t h = r->head;
    if (((h + 1U) & RING_MASK) == (r->tail & RING_MASK))
    {
        return false;                        /* full */
    }
    r->buf[h & RING_MASK] = b;
    r->head = (h + 1U) & RING_MASK;
    return true;
}

static inline bool ring_get(ring_t *r, uint8_t *b)
{
    const uint32_t t = r->tail;
    if (t == r->head)
    {
        return false;
    }
    *b = r->buf[t & RING_MASK];
    r->tail = (t + 1U) & RING_MASK;
    return true;
}

/* ---------------------------------------------------------------- stats */
typedef struct
{
    uint32_t bytes;      /* bytes forwarded out */
    uint32_t flips;      /* bytes with an injected bit flip */
    uint32_t drops;      /* bytes dropped on purpose */
    uint32_t rx_ovr;     /* hardware overrun on the receiving UART */
    uint32_t rx_fe;      /* framing errors on the receiving UART */
    uint32_t ring_full;  /* bytes lost because the ring was full */
} dir_stats_t;

static dir_stats_t s_to_fpga;    /* laptop -> FPGA */
static dir_stats_t s_to_pc;      /* FPGA   -> laptop */
static uint32_t    s_cmds;

/* ---------------------------------------------------------------- faults */
typedef struct
{
    uint32_t flip_ppm;
    uint32_t drop_ppm;
    uint32_t rng;        /* xorshift32 state, never 0 */
} fault_t;

static fault_t s_f_to_fpga;
static fault_t s_f_to_pc;

static uint32_t xorshift32(uint32_t *s)
{
    uint32_t x = *s;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *s = x;
    return x;
}

/* Returns false if the byte is dropped; may flip one bit of *b. */
static bool fault_apply(fault_t *f, dir_stats_t *st, uint8_t *b)
{
    bool keep = true;
    if ((f->drop_ppm != 0U) && ((xorshift32(&f->rng) % 1000000U) < f->drop_ppm))
    {
        st->drops++;
        keep = false;
    }
    else if ((f->flip_ppm != 0U) && ((xorshift32(&f->rng) % 1000000U) < f->flip_ppm))
    {
        *b ^= (uint8_t)(1U << (xorshift32(&f->rng) & 7U));
        st->flips++;
    }
    else
    {
        /* untouched */
    }
    return keep;
}

static void fault_set(fault_t *f, uint32_t flip_ppm, uint32_t drop_ppm, uint32_t seed)
{
    __disable_irq();
    f->flip_ppm = (flip_ppm > 1000000U) ? 1000000U : flip_ppm;
    f->drop_ppm = (drop_ppm > 1000000U) ? 1000000U : drop_ppm;
    f->rng      = (seed == 0U) ? 0x6D2B79F5U : seed;
    __enable_irq();
}

/* ---------------------------------------------------------------- hardware */
static void clock_80mhz(void)
{
    /* HSI16 -> PLL (M=1, N=10, R=2) -> 80 MHz. Range 1 normal mode (reset default) allows 80 MHz. */
    RCC->CR |= RCC_CR_HSION;
    while ((RCC->CR & RCC_CR_HSIRDY) == 0U) { }

    FLASH->ACR = FLASH_ACR_LATENCY_4WS | FLASH_ACR_PRFTEN | FLASH_ACR_ICEN | FLASH_ACR_DCEN;
    while ((FLASH->ACR & FLASH_ACR_LATENCY) != FLASH_ACR_LATENCY_4WS) { }

    RCC->CR &= ~RCC_CR_PLLON;
    while ((RCC->CR & RCC_CR_PLLRDY) != 0U) { }
    RCC->PLLCFGR = RCC_PLLCFGR_PLLSRC_HSI
                 | (0U  << RCC_PLLCFGR_PLLM_Pos)       /* /1  -> 16 MHz VCO input */
                 | (10U << RCC_PLLCFGR_PLLN_Pos)       /* x10 -> 160 MHz VCO      */
                 | (0U  << RCC_PLLCFGR_PLLR_Pos)       /* /2  -> 80 MHz           */
                 | RCC_PLLCFGR_PLLREN;
    RCC->CR |= RCC_CR_PLLON;
    while ((RCC->CR & RCC_CR_PLLRDY) == 0U) { }

    RCC->CFGR = (RCC->CFGR & ~RCC_CFGR_SW) | RCC_CFGR_SW_PLL;
    while ((RCC->CFGR & RCC_CFGR_SWS) != RCC_CFGR_SWS_PLL) { }
    SystemCoreClock = SYSCLK_HZ;
}

static void gpio_af(GPIO_TypeDef *g, uint32_t pin, uint32_t af)
{
    g->MODER   = (g->MODER & ~(3U << (pin * 2U))) | (2U << (pin * 2U));
    g->OSPEEDR |= (2U << (pin * 2U));
    g->PUPDR   = (g->PUPDR & ~(3U << (pin * 2U))) | (1U << (pin * 2U));   /* pull-up: idle high */
    volatile uint32_t *afr = &g->AFR[pin >> 3];
    *afr = (*afr & ~(0xFU << ((pin & 7U) * 4U))) | (af << ((pin & 7U) * 4U));
}

static void gpio_out(GPIO_TypeDef *g, uint32_t pin)
{
    g->MODER = (g->MODER & ~(3U << (pin * 2U))) | (1U << (pin * 2U));
}

static void uart_init(USART_TypeDef *u, uint32_t baud)
{
    u->CR1 = 0U;
    u->BRR = (SYSCLK_HZ + (baud / 2U)) / baud;            /* 16x oversampling, rounded */
    u->CR1 = USART_CR1_FIFOEN | USART_CR1_RXNEIE_RXFNEIE | USART_CR1_TE | USART_CR1_RE;  /* FIFOEN only while UE=0 */
    u->CR1 |= USART_CR1_UE;
}

static void uart_set_baud(USART_TypeDef *u, uint32_t baud)
{
    while ((u->ISR & USART_ISR_TC) == 0U) { }            /* let the last byte leave */
    const uint32_t cr1 = u->CR1;
    u->CR1 = cr1 & ~USART_CR1_UE;
    u->BRR = (SYSCLK_HZ + (baud / 2U)) / baud;
    u->CR1 = cr1;
}

static void hw_init(void)
{
    clock_80mhz();
    RCC->AHB2ENR  |= RCC_AHB2ENR_GPIOAEN | RCC_AHB2ENR_GPIOBEN;
    RCC->APB2ENR  |= RCC_APB2ENR_USART1EN;
    RCC->APB1ENR1 |= RCC_APB1ENR1_UART4EN;
    (void)RCC->APB1ENR1;

    gpio_af(GPIOB, 6U, 7U);     /* USART1_TX -> ST-LINK VCP */
    gpio_af(GPIOB, 7U, 7U);     /* USART1_RX <- ST-LINK VCP */
    gpio_af(GPIOA, 0U, 8U);     /* UART4_TX  -> Arduino D1 -> FPGA JA2 */
    gpio_af(GPIOA, 1U, 8U);     /* UART4_RX  <- Arduino D0 <- FPGA JA1 */
    gpio_out(GPIOA, 5U);        /* LED1: laptop -> FPGA activity */
    gpio_out(GPIOB, 14U);       /* LED2: FPGA -> laptop activity */

    uart_init(USART1, VCP_BAUD);
    uart_init(UART4, LINK_BAUD);

    NVIC_SetPriority(USART1_IRQn, 1U);
    NVIC_SetPriority(UART4_IRQn, 1U);
    NVIC_EnableIRQ(USART1_IRQn);
    NVIC_EnableIRQ(UART4_IRQn);

    SysTick_Config(SYSCLK_HZ / 1000U);                    /* 1 ms tick for the LEDs */
}

/* ---------------------------------------------------------------- ISRs */
static void uart_rx_isr(USART_TypeDef *u, ring_t *r, dir_stats_t *st)
{
    const uint32_t isr = u->ISR;
    if ((isr & USART_ISR_ORE) != 0U) { st->rx_ovr++; }
    if ((isr & USART_ISR_FE) != 0U)  { st->rx_fe++; }
    u->ICR = USART_ICR_ORECF | USART_ICR_FECF | USART_ICR_NECF;
    while ((u->ISR & USART_ISR_RXNE_RXFNE) != 0U)
    {
        if (!ring_put(r, (uint8_t)u->RDR)) { st->ring_full++; }
    }
}

void USART1_IRQHandler(void) { uart_rx_isr(USART1, &s_vcp_rx, &s_to_fpga); }
void UART4_IRQHandler(void)  { uart_rx_isr(UART4, &s_link_rx, &s_to_pc); }

static volatile uint32_t s_ms;
void SysTick_Handler(void) { s_ms++; }

/* ---------------------------------------------------------------- TX helpers (main loop) */
static inline bool tx_ready(const USART_TypeDef *u) { return (u->ISR & USART_ISR_TXE_TXFNF) != 0U; }
static inline void tx_put(USART_TypeDef *u, uint8_t b) { u->TDR = b; }

static void vcp_write_blocking(const uint8_t *p, size_t n)
{
    for (size_t i = 0U; i < n; i++)
    {
        while (!tx_ready(USART1)) { }
        tx_put(USART1, p[i]);
    }
}

static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

static uint32_t get_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void reply(const uint8_t *payload, uint8_t len)
{
    const uint8_t hdr[4] = { ESC, ESC, (uint8_t)'R', len };
    vcp_write_blocking(hdr, sizeof hdr);
    vcp_write_blocking(payload, len);
}

/* ---------------------------------------------------------------- commands */
/*
 *  'P'  ping                     -> R: version u32
 *  'F'  faults: dir u8 (1 = to FPGA, 2 = to laptop, 3 = both), flip_ppm u32, drop_ppm u32, seed u32
 *                                -> R: 'F'
 *  'S'  stats                    -> R: 12 x u32 (to_fpga: bytes flips drops ovr fe ring_full,
 *                                                then to_pc: the same six)
 *  'Z'  zero stats               -> R: 'Z'
 *  'B'  link baud u32            -> R: 'B'
 */
static void command(uint8_t cmd, const uint8_t *p, uint8_t len)
{
    uint8_t out[48];
    s_cmds++;
    switch (cmd)
    {
        case 'P':
            put_u32(out, BRIDGE_VERSION);
            reply(out, 4U);
            break;
        case 'F':
            if (len == 13U)
            {
                const uint32_t flip = get_u32(&p[1]), drop = get_u32(&p[5]), seed = get_u32(&p[9]);
                if ((p[0] & 1U) != 0U) { fault_set(&s_f_to_fpga, flip, drop, seed); }
                if ((p[0] & 2U) != 0U) { fault_set(&s_f_to_pc, flip, drop, seed ^ 0xA5A5A5A5U); }
                out[0] = (uint8_t)'F';
                reply(out, 1U);
            }
            break;
        case 'S':
        {
            const dir_stats_t *d[2] = { &s_to_fpga, &s_to_pc };
            for (uint32_t i = 0U; i < 2U; i++)
            {
                put_u32(&out[(i * 24U) + 0U],  d[i]->bytes);
                put_u32(&out[(i * 24U) + 4U],  d[i]->flips);
                put_u32(&out[(i * 24U) + 8U],  d[i]->drops);
                put_u32(&out[(i * 24U) + 12U], d[i]->rx_ovr);
                put_u32(&out[(i * 24U) + 16U], d[i]->rx_fe);
                put_u32(&out[(i * 24U) + 20U], d[i]->ring_full);
            }
            reply(out, 48U);
            break;
        }
        case 'Z':
            __disable_irq();
            (void)memset(&s_to_fpga, 0, sizeof s_to_fpga);
            (void)memset(&s_to_pc, 0, sizeof s_to_pc);
            __enable_irq();
            out[0] = (uint8_t)'Z';
            reply(out, 1U);
            break;
        case 'B':
            if (len == 4U)
            {
                uart_set_baud(UART4, get_u32(p));
                out[0] = (uint8_t)'B';
                reply(out, 1U);
            }
            break;
        default:
            break;
    }
}

/* VCP input parser: separates "7D 7D cmd len payload" from link bytes. */
typedef enum { P_DATA, P_ESC, P_CMD, P_LEN, P_PAY } pstate_t;

int main(void)
{
    hw_init();
    fault_set(&s_f_to_fpga, 0U, 0U, 1U);
    fault_set(&s_f_to_pc, 0U, 0U, 2U);

    pstate_t ps = P_DATA;
    uint8_t  cmd = 0U, clen = 0U, cpos = 0U;
    uint8_t  cbuf[32];

    bool    have_fpga = false, have_pc = false;    /* one pending byte per direction */
    uint8_t out_fpga = 0U, out_pc = 0U;
    uint32_t led1_until = 0U, led2_until = 0U;

    for (;;)
    {
        /* ---- laptop -> FPGA ---- */
        if (!have_fpga)
        {
            uint8_t b;
            if (ring_get(&s_vcp_rx, &b))
            {
                switch (ps)
                {
                    case P_DATA:
                        if (b == ESC) { ps = P_ESC; }
                        else          { out_fpga = b; have_fpga = true; }
                        break;
                    case P_ESC:
                        if (b == ESC) { ps = P_CMD; }                    /* control frame */
                        else
                        {
                            /* ordinary stuffed pair: forward both bytes */
                            uint8_t e = ESC;
                            if (fault_apply(&s_f_to_fpga, &s_to_fpga, &e))
                            {
                                while (!tx_ready(UART4)) { }
                                tx_put(UART4, e);
                                s_to_fpga.bytes++;
                            }
                            out_fpga = b; have_fpga = true; ps = P_DATA;
                        }
                        break;
                    case P_CMD:
                        cmd = b; ps = P_LEN;
                        break;
                    case P_LEN:
                        clen = b; cpos = 0U;
                        if (clen == 0U)                    { command(cmd, cbuf, 0U); ps = P_DATA; }
                        else if (clen > sizeof cbuf)       { ps = P_DATA; }      /* malformed: drop */
                        else                               { ps = P_PAY; }
                        break;
                    case P_PAY:
                    default:
                        cbuf[cpos] = b; cpos++;
                        if (cpos == clen) { command(cmd, cbuf, clen); ps = P_DATA; }
                        break;
                }
                if (have_fpga && !fault_apply(&s_f_to_fpga, &s_to_fpga, &out_fpga))
                {
                    have_fpga = false;                     /* injected drop */
                }
            }
        }
        if (have_fpga && tx_ready(UART4))
        {
            tx_put(UART4, out_fpga);
            s_to_fpga.bytes++;
            have_fpga = false;
            led1_until = s_ms + 20U;
        }

        /* ---- FPGA -> laptop ---- */
        if (!have_pc)
        {
            uint8_t b;
            if (ring_get(&s_link_rx, &b))
            {
                out_pc  = b;
                have_pc = fault_apply(&s_f_to_pc, &s_to_pc, &out_pc);
            }
        }
        if (have_pc && tx_ready(USART1))
        {
            tx_put(USART1, out_pc);
            s_to_pc.bytes++;
            have_pc = false;
            led2_until = s_ms + 20U;
        }

        /* ---- activity LEDs ---- */
        const uint32_t now = s_ms;
        if ((int32_t)(led1_until - now) > 0) { GPIOA->BSRR = (1U << 5); }  else { GPIOA->BRR = (1U << 5); }
        if ((int32_t)(led2_until - now) > 0) { GPIOB->BSRR = (1U << 14); } else { GPIOB->BRR = (1U << 14); }
    }
}
