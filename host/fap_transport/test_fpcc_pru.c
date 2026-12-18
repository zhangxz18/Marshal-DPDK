#include "fpcc.h"
#include <assert.h>
#include <stdio.h>
int main(void) {
    struct fap_fpcc f;
    struct fap_fpcc_config c={.num_paths=1,.base_rtt_us={20},.update_interval_us={20},
        .initial_total_cwnd_packets=8,.window_gain=.5,.q0_max_packets=2,
        .target_queue_ratio=.04,.ack_ewma_alpha=.2,.per_path_bdp_packets=8,
        .pru=true,.rateopt=true,.start_trigger=FAP_FPCC_START_FIRST_ACK,
        .pru_trigger=FAP_FPCC_PRU_TRIGGER_RTT};
    uint64_t outstanding[]={4};
    assert(fap_fpcc_init(&f,&c,1000000)==0);
    fap_fpcc_on_data_ack(&f,0,100,10,true);
    assert(f.path[0].min_data_rtt_tsc==10);
    fap_fpcc_on_data_ack(&f,0,101,1,false);
    assert(f.path[0].min_data_rtt_tsc==10);
    for (uint64_t t=120;t<=240;t+=20) {
        fap_fpcc_on_data_ack(&f,0,t,15,true);
        fap_fpcc_update_due(&f,t,outstanding);
    }
    /* RTT 15 < window reference 20, but above observed idle RTT 10. */
    assert(f.path[0].pru_triggers==0);
    for (uint64_t t=260;t<=340;t+=20) {
        fap_fpcc_on_data_ack(&f,0,t,10,true);
        fap_fpcc_update_due(&f,t,outstanding);
    }
    assert(f.path[0].pru_triggers==1);
    puts("PRU ignores software window slack and still triggers at idle RTT");
}
