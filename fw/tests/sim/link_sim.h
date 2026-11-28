/**
 * @file link_sim.h
 * @brief Deterministic two-endpoint link simulator with fault injection.
 *
 * Two mlc_link_t endpoints (A, B) exchange numbered messages over two one-way channels.
 * Each channel models a UART line: a fixed line rate (bytes per ms), a propagation/processing
 * latency, random bit flips per byte, and whole-frame drops — all from a seeded PRNG, so every
 * run is reproducible. Time advances in 1 ms steps.
 *
 * The receiver checks that message k it gets is exactly message k the sender generated
 * (content, length, order): any duplicate, gap, reordering or undetected corruption is an error.
 */
#ifndef LINK_SIM_H
#define LINK_SIM_H

#include <stdint.h>

#include "mlc_link.h"

typedef struct
{
    uint8_t   window;
    mlc_fcs_t fcs;
    uint32_t  rto_ms;
    uint32_t  bytes_per_ms;     /**< line rate; 625 kbaud 8N1 = 62.5 B/ms -> use 62 */
    uint32_t  latency_ms;       /**< one-way latency added to every byte */
    uint32_t  flip_ppm;         /**< probability per byte of one flipped bit, parts per million */
    uint32_t  drop_ppm;         /**< probability per frame of being lost entirely, ppm */
    uint32_t  msgs_ab;          /**< messages A -> B */
    uint32_t  msgs_ba;          /**< messages B -> A (0 = one-way traffic) */
    uint32_t  payload_len;      /**< 0 = varying 1..64 bytes, else fixed */
    uint32_t  seed;
    uint32_t  max_ms;           /**< give up after this much simulated time */
    uint8_t   lossy_ab;         /**< apply faults on the A->B channel */
    uint8_t   lossy_ba;         /**< apply faults on the B->A channel */
    uint8_t   arq;              /**< MLC_ARQ_GBN or MLC_ARQ_SR */
} link_sim_cfg_t;

typedef struct
{
    uint32_t         delivered_ab;
    uint32_t         delivered_ba;
    uint32_t         content_errors;  /**< wrong message delivered (dup/gap/reorder/undetected corruption) */
    uint32_t         elapsed_ms;
    uint32_t         payload_bytes;   /**< total payload bytes delivered, both directions */
    uint32_t         wire_bytes;      /**< total bytes put on both lines */
    uint32_t         bytes_flipped;
    uint32_t         frames_dropped;
    int              completed;       /**< all messages delivered and acknowledged */
    mlc_link_stats_t a;
    mlc_link_stats_t b;
} link_sim_result_t;

/** Sensible defaults: window 8, CRC-32, RTO 20 ms, 62 B/ms, 1 ms latency, no faults. */
link_sim_cfg_t link_sim_default(void);

void link_sim_run(const link_sim_cfg_t *cfg, link_sim_result_t *res);

#endif /* LINK_SIM_H */
