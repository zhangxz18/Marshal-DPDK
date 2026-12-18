/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef FAP_PACER_H
#define FAP_PACER_H
#include <stdint.h>

/* Retain serialization deadlines across software TX processing. A stall may
 * earn at most one burst; credit cannot grow into an unbounded catch-up burst. */
static inline uint16_t
fap_pacer_credit(uint64_t now, uint64_t *next, uint64_t interval,
                 uint16_t max_burst)
{
    if (!interval || !max_burst || now < *next)
        return 0;
    uint64_t overdue_slots = (now - *next) / interval;
    if (overdue_slots >= max_burst) {
        *next = now - (max_burst - 1) * interval;
        return max_burst;
    }
    return (uint16_t)(overdue_slots + 1);
}

static inline void
fap_pacer_commit(uint64_t *next, uint64_t interval, uint16_t sent)
{
    /* Consume successful TX only, including a partially accepted burst. */
    *next += interval * sent;
}
#endif
