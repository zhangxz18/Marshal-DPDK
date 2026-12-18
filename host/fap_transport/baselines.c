/* SPDX-License-Identifier: BSD-3-Clause */
#include "baselines.h"
#include <assert.h>
#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

void
fap_swift_init(struct fap_swift *s, uint8_t paths, double initial_window,
               const double *base_us, double rate_gbps, uint16_t mtu)
{
    memset(s, 0, sizeof(*s));
    s->paths = paths;
    double min_rtt = base_us[0];
    for (uint8_t p = 0; p < paths; p++)
        min_rtt = fmin(min_rtt, base_us[p]);
    /* Adapt ns-3's byte windows and 1000-B MTU to packet units/actual MTU. */
    s->max_cwnd = fmax(1.001, rate_gbps * 1e3 * min_rtt / (8.0 * mtu));
    s->scale_range_us = 5.0 * (2.0 * mtu * 8.0 / (rate_gbps * 1e3) + 4.0);
    s->scale_alpha = s->scale_range_us / (1.0 - 1.0 / sqrt(s->max_cwnd));
    s->scale_beta = -s->scale_alpha / sqrt(s->max_cwnd);
    for (uint8_t p = 0; p < paths; p++) {
        s->cwnd[p] = fmax(1.0, fmin(s->max_cwnd, initial_window / paths));
        s->base_us[p] = base_us[p];
        s->last_decrease_us[p] = -base_us[p];
    }
}

void
fap_swift_ack(struct fap_swift *s, uint8_t path, double now_us, double rtt_us)
{
    double w = s->cwnd[path];
    double offset = fmax(0.0, fmin(s->scale_range_us,
                                 s->scale_alpha / sqrt(w) + s->scale_beta));
    double target = s->base_us[path] + offset;
    if (rtt_us < target)
        w += 1.0 / w;
    else if (rtt_us > 0 && now_us - s->last_decrease_us[path] >= s->base_us[path]) {
        double next = w * fmax(0.5, 1.0 - (rtt_us - target) / rtt_us);
        if (next < w)
            s->last_decrease_us[path] = now_us;
        w = next;
    }
    s->cwnd[path] = fmax(1.0, fmin(w, s->max_cwnd));
}

struct fap_path_choice
fap_select_max_window(struct fap_path_selector *selector, const double *cwnd,
    const uint64_t *outstanding, const uint16_t *prepared)
{
    int best = -1;
    double score = 0;
    for (uint8_t p = 0; p < selector->num_physical_paths; p++) {
        double open = cwnd[p] - outstanding[p] - prepared[p];
        if (selector->path_has_entropy[p] && open > score) {
            score = open;
            best = p;
        }
    }
    if (best < 0) {
        struct fap_path_choice invalid = {0};
        return invalid;
    }
    return fap_path_select_explicit(selector, best);
}

int
fap_mprdma_init(struct fap_mprdma_lb *s, uint32_t capacity)
{
    memset(s, 0, sizeof(*s));
    s->acks = malloc(capacity);
    s->capacity = capacity;
    s->rng = 1;
    s->late_threshold = 32;
    return s->acks ? 0 : -ENOMEM;
}

void
fap_mprdma_ack(struct fap_mprdma_lb *s, uint64_t seq, uint8_t path)
{
    /* The paper ns-3 configuration uses 32 packets; CLI can override. */
    s->last_late = s->clocked && s->highest_ack > seq && s->highest_ack - seq > s->late_threshold;
    s->last_path = path;
    s->clocked = true;
    if (seq > s->highest_ack)
        s->highest_ack = seq;
    if (s->last_late) {
        s->late_acks++;
    } else {
        assert(s->count < s->capacity);
        s->acks[(s->head + s->count++) % s->capacity] = path;
    }
}

struct fap_path_choice
fap_mprdma_select(struct fap_mprdma_lb *s, struct fap_path_selector *selector,
    uint64_t seq, uint16_t prepared, uint64_t outstanding)
{
    if (!s->clocked)
        return fap_path_select(selector, seq, false);
    if (outstanding == 0)
        s->last_late = false; /* Reference implementation's ACK-clock restart. */
    if (prepared >= s->count && s->last_late) {
        struct fap_path_choice invalid = {0};
        return invalid;
    }
    uint8_t path = prepared < s->count ?
        s->acks[(s->head + prepared) % s->capacity] : s->last_path;
    s->rng ^= s->rng << 13;
    s->rng ^= s->rng >> 17;
    s->rng ^= s->rng << 5;
    if (s->rng % 100 == 0) {
        path = (s->rng / 100) % selector->num_physical_paths;
        s->probes++;
    }
    return fap_path_select_explicit(selector, path);
}

void
fap_mprdma_sent(struct fap_mprdma_lb *s, uint16_t sent)
{
    uint32_t used = sent < s->count ? sent : s->count;
    s->head = (s->head + used) % s->capacity;
    s->count -= used;
}

void fap_mprdma_fini(struct fap_mprdma_lb *s) { free(s->acks); }
