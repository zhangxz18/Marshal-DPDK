/* Compile with fpcc.c and -DFAP_FPCC_PRU_RTT_SLACK_US=4.0. */
#include "fpcc.h"
#include <assert.h>
#include <stdio.h>

static struct fap_fpcc exercise(double probe_bdp, unsigned observed_rtt)
{
    struct fap_fpcc f;
    struct fap_fpcc_config c = {
        .num_paths = 1, .base_rtt_us = {20}, .update_interval_us = {20},
        .initial_total_cwnd_packets = 8, .window_gain = 1,
        .q0_max_packets = 1, .target_queue_ratio = .04, .ack_ewma_alpha = .05,
        .per_path_bdp_packets = probe_bdp, .pru = true, .rateopt = true,
        .start_trigger = FAP_FPCC_START_FIRST_ACK,
        .pru_trigger = FAP_FPCC_PRU_TRIGGER_RTT,
    };
    uint64_t outstanding[] = {10};
    assert(fap_fpcc_init(&f, &c, 1000000) == 0);
    fap_fpcc_on_data_ack(&f, 0, 100, 10, true);
    for (uint64_t t = 120; t <= 200; t += 20) {
        fap_fpcc_on_data_ack(&f, 0, t, observed_rtt, true);
        fap_fpcc_update_due(&f, t, outstanding);
    }
    return f;
}

int main(void)
{
    /* Small software jitter should permit probing; queued RTT should not. */
    struct fap_fpcc idle = exercise(12.16545, 12);
    struct fap_fpcc queued = exercise(12.16545, 18);
    assert(idle.path[0].pru_triggers == 1);
    assert(queued.path[0].pru_triggers == 0);
    assert(fap_fpcc_probe_pending(&idle, 0, 200));
    assert(idle.path[0].probe_budget_packets == 3);
    /* Reproduce the former 32/4 budget: trigger occurs but no packet is allowed. */
    struct fap_fpcc old_budget = exercise(8, 12);
    assert(old_budget.path[0].pru_triggers == 1);
    assert(!fap_fpcc_probe_pending(&old_budget, 0, 200));
    puts("PRU jitter tolerance, queued-RTT rejection, and nonempty BDP budget: PASS");
    return 0;
}
