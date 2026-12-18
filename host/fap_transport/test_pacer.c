#include "pacer.h"
#include <assert.h>
#include <stdio.h>
int main(void) {
    uint64_t next=1000;
    assert(fap_pacer_credit(999,&next,100,8)==0);
    assert(fap_pacer_credit(1000,&next,100,8)==1);
    fap_pacer_commit(&next,100,1);
    assert(next==1100);
    /* Software work does not accumulate as additional serialization time. */
    assert(fap_pacer_credit(1450,&next,100,8)==4);
    fap_pacer_commit(&next,100,2);
    assert(fap_pacer_credit(1450,&next,100,8)==2);
    assert(fap_pacer_credit(10000,&next,100,8)==8);
    assert(next==9300);
    fap_pacer_commit(&next,100,8);
    assert(next==10100 && fap_pacer_credit(10000,&next,100,8)==0);
    assert(fap_pacer_credit(20000,&next,0,8)==0);
    assert(fap_pacer_credit(20000,&next,100,0)==0);
    puts("Pacer drift, bounded catch-up and partial TX checks passed");
}
