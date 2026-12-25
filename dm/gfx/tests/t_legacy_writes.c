// Deterministic byte-level reference for the legacy upload tracker.
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#define ALLOC_MAX 8
#include "../nvn/nvn_legacy_writes.h"

static bfw_tracker t;
static uint32_t seed = 0x1234;
static unsigned next_value(void) {
    seed=seed*1664525u+1013904223u;
    return seed>>4;
}

int main(void) {
    const uint64_t p=0x100000000ull;
    bfw_begin(&t,0,1,0);
    bfw_record(&t,p,4);
    bfw_record(&t,p+8,4);
    assert(bfw_query(&t,p+4,4,0)==BFW_CLEAR);
    assert(bfw_query(&t,p+4,5,0)==BFW_CURRENT);
    assert(bfw_query(&t,p+3,1,0)==BFW_CURRENT);
    assert(bfw_query(&t,p+(1ull<<32),4,0)==BFW_CLEAR);
    bfw_record(&t,p+4,4);
    assert(t.batch[0].count==1 && t.batch[0].range[0].hi==p+12);
    bfw_begin(&t,1,2,0);
    bfw_record(&t,p+8,8);
    assert(bfw_query(&t,p,4,0)==BFW_IN_FLIGHT);
    assert(bfw_query(&t,p,4,1)==BFW_CLEAR);
    assert(bfw_query(&t,p+8,4,1)==BFW_CURRENT);
    assert(bfw_query(&t,p+16,4,1)==BFW_CLEAR);
    bfw_begin(&t,2,3,1);
    assert(bfw_query(&t,p+8,4,1)==BFW_IN_FLIGHT);
    assert(bfw_query(&t,p+8,4,2)==BFW_CLEAR);
    bfw_record(&t,UINT64_MAX-5,5);
    assert(bfw_query(&t,UINT64_MAX-1,1,2)==BFW_CURRENT);
    assert(bfw_query(&t,UINT64_MAX-1,2,2)==BFW_UNKNOWN);
    bfw_record(&t,UINT64_MAX,2);
    assert(bfw_query(&t,p,1,2)==BFW_UNKNOWN);
    bfw_begin(&t,3,4,3);
    for (unsigned i=0;i<BFW_CAPACITY;i++) bfw_record(&t,p+4*i,2);
    assert(bfw_query(&t,p+2,1,3)==BFW_CLEAR);
    bfw_record(&t,p+4*BFW_CAPACITY,2);
    assert(bfw_query(&t,p+2,1,3)==BFW_UNKNOWN);
    bfw_begin(&t,4,5,3);
    assert(bfw_query(&t,p+2,1,3)==BFW_UNKNOWN);
    assert(bfw_query(&t,p+2,1,4)==BFW_CLEAR);
    bfw_record(&t,p+120,4);
    bfw_begin(&t,4,6,4); // premature reuse must conservatively block
    assert(bfw_query(&t,p+120,4,4)==BFW_UNKNOWN);
    assert(bfw_query(&t,p+120,4,5)==BFW_CLEAR);

    // Compare against the newest outstanding writer for every byte.
    memset(&t,0,sizeof t);
    static uint64_t owner[16384];
    unsigned checks=0;
    for (uint64_t fence=1; fence<=600; ++fence) {
        uint64_t done=fence>5 ? fence-5 : 0;
        bfw_begin(&t,(unsigned)(fence%ALLOC_MAX),fence,done);
        for (unsigned i=0;i<180;i++) {
            unsigned a=next_value()%16128, n=1+next_value()%96;
            bfw_record(&t,p+a,n);
            for (unsigned j=a;j<a+n;++j) owner[j]=fence;
            a=next_value()%16128; n=1+next_value()%80;
            uint64_t last=0;
            for (unsigned j=a;j<a+n;++j) if (owner[j]>last) last=owner[j];
            bfw_status expected=last==fence ? BFW_CURRENT : last>done ? BFW_IN_FLIGHT : BFW_CLEAR;
            assert(bfw_query(&t,p+a,n,done)==expected);
            ++checks;
        }
    }
    printf("Legacy upload writes: %u byte-range comparisons passed, including active and prior submissions\n",checks);
    return 0;
}
