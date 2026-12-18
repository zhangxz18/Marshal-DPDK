/* SPDX-License-Identifier: BSD-3-Clause */
#include "baselines.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>

int main(void)
{
    struct fap_swift swift;
    double bases[4] = {10, 10, 10, 30};
    fap_swift_init(&swift, 4, 24, bases, 100, 4096);
    fap_swift_ack(&swift, 0, 100, 9);
    assert(swift.cwnd[0] > 6 && swift.cwnd[1] == 6);
    double before = swift.cwnd[0];
    fap_swift_ack(&swift, 0, 110, 1000);
    assert(fabs(swift.cwnd[0] - before * .5) < 1e-10);
    before = swift.cwnd[0];
    fap_swift_ack(&swift, 0, 111, 1000);
    assert(swift.cwnd[0] == before); /* At most one decrease per base RTT. */
    for (int n = 0; n < 100; n++) fap_swift_ack(&swift, 0, 200 + 10*n, 1000);
    assert(swift.cwnd[0] == 1);
    for (int n = 0; n < 100000; n++) fap_swift_ack(&swift, 0, 2000+n, 1);
    assert(swift.cwnd[0] <= swift.max_cwnd);

    struct fap_path_selector selector;
    assert(fap_path_selector_init_fap(&selector, 10000, 8, 4) == 0);
    double windows[4] = {10, 20, 8, 8};
    uint64_t inflight[4] = {8, 19, 6, 8};
    uint16_t prepared[4] = {0};
    assert(fap_select_max_window(&selector, windows, inflight, prepared).physical_path == 0);
    prepared[0] = 2;
    assert(fap_select_max_window(&selector, windows, inflight, prepared).physical_path == 2);
    prepared[1] = 1; prepared[2] = 2;
    assert(!fap_select_max_window(&selector, windows, inflight, prepared).valid);

    struct fap_mprdma_lb mp;
    assert(fap_mprdma_init(&mp, 128) == 0);
    assert(mp.late_threshold == 32);
    mp.late_threshold = 4;
    assert(fap_mprdma_select(&mp, &selector, 3, 0, 0).physical_path == 3);
    fap_mprdma_ack(&mp, 10, 2);
    fap_mprdma_ack(&mp, 6, 1); /* Gap exactly 4 is not late. */
    assert(mp.count == 2 && mp.late_acks == 0);
    fap_mprdma_ack(&mp, 5, 3);
    assert(mp.count == 2 && mp.late_acks == 1);
    assert(fap_mprdma_select(&mp, &selector, 11, 0, 5).physical_path == 2);
    assert(fap_mprdma_select(&mp, &selector, 12, 1, 5).physical_path == 1);
    assert(!fap_mprdma_select(&mp, &selector, 13, 2, 5).valid);
    fap_mprdma_sent(&mp, 1); /* Partial TX preserves the unsent ACK event. */
    assert(mp.count == 1);
    assert(fap_mprdma_select(&mp, &selector, 12, 0, 5).physical_path == 1);
    fap_mprdma_sent(&mp, 1);
    assert(fap_mprdma_select(&mp, &selector, 13, 0, 0).valid);
    fap_mprdma_fini(&mp);
    puts("baseline controller/selector checks passed");
    return 0;
}
