/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef FAP_BASELINES_H
#define FAP_BASELINES_H
#include <stdbool.h>
#include <stdint.h>
#include "path_selector.h"

struct fap_swift {
    double cwnd[FAP_MAX_PHYSICAL_PATHS];
    double base_us[FAP_MAX_PHYSICAL_PATHS];
    double last_decrease_us[FAP_MAX_PHYSICAL_PATHS];
    double max_cwnd, scale_range_us, scale_alpha, scale_beta;
    uint8_t paths;
};
void fap_swift_init(struct fap_swift *s, uint8_t paths, double initial_window,
                    const double *base_us, double rate_gbps, uint16_t mtu);
void fap_swift_ack(struct fap_swift *s, uint8_t path, double now_us,
                   double rtt_us);
struct fap_path_choice fap_select_max_window(struct fap_path_selector *selector,
    const double *cwnd, const uint64_t *outstanding, const uint16_t *prepared);

/* Preserve individual ACK-clock events across DPDK receive bursts. */
struct fap_mprdma_lb {
    uint8_t *acks;
    uint32_t capacity, head, count, rng, late_threshold;
    uint64_t highest_ack, late_acks, probes;
    uint8_t last_path;
    bool clocked, last_late;
};
int fap_mprdma_init(struct fap_mprdma_lb *s, uint32_t capacity);
void fap_mprdma_ack(struct fap_mprdma_lb *s, uint64_t seq, uint8_t path);
struct fap_path_choice fap_mprdma_select(struct fap_mprdma_lb *s,
    struct fap_path_selector *selector, uint64_t seq, uint16_t prepared,
    uint64_t outstanding);
void fap_mprdma_sent(struct fap_mprdma_lb *s, uint16_t sent);
void fap_mprdma_fini(struct fap_mprdma_lb *s);
#endif
