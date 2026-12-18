#include "ooo_send.h"
#include <assert.h>
#include <stdio.h>
int main(void) {
    struct fap_ooo_send o;
    struct fap_tx_window w;
    struct fap_ooo_config c={.num_paths=3,.delay_mode=FAP_OOO_DELAY_STATIC,
        .rtt_ewma_alpha=.2,.threshold_us=1,.stable_samples=1,
        .max_skip_packets=100,.enabled=true};
    double cwnd[]={2.9,2.9,2};
    assert(fap_ooo_init(&o,&c)==0);
    assert(fap_tx_window_init(&w,32,128)==0);
    fap_ooo_set_static_delay(&o,0,10);
    fap_ooo_set_static_delay(&o,1,10);
    fap_ooo_set_static_delay(&o,2,20);
    /* floor(sum 2.9+2.9) = 5, not sum(floor) = 4. */
    assert(fap_ooo_select_seq(&o,2,&w,cwnd,NULL,0)==5);
    assert(fap_tx_window_on_send(&w,2,1,10002,2,false)==0);
    uint64_t prepared[]={4,5};
    /* Unsent PSNs: 0,1,3,6,7,8: rank 5 is PSN 8. */
    assert(fap_ooo_select_seq(&o,2,&w,cwnd,prepared,2)==8);
    assert(fap_ooo_select_seq(&o,0,&w,cwnd,prepared,2)==0);
    o.config.max_skip_packets=6;
    assert(fap_ooo_select_seq(&o,2,&w,cwnd,prepared,2)==6);
    o.config.max_skip_packets=100;
    fap_ooo_on_data_sent(&o,2,10);
    assert(fap_ooo_select_seq(&o,2,&w,cwnd,prepared,2)==11);
    o.config.max_skip_packets=6;
    assert(fap_ooo_select_seq(&o,2,&w,cwnd,prepared,2)==UINT64_MAX);
    fap_tx_window_fini(&w);
    puts("OOO unsent rank, floor-of-sum and bounded lookahead passed");
}
