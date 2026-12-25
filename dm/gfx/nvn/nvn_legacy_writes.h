// Live buffer writes for deferred geometry. The replay thread alone owns
// these ranges. The completion callback only publishes the completed fence.
// Each allocator slot holds the union for one submission, including all
// segments committed by sub_cut(). All byte intervals are half-open.
#pragma once
#include <stdint.h>
#include <string.h>

enum { BFW_CAPACITY = 2048 };
typedef struct { uint64_t lo, hi; } bfw_interval;
typedef struct {
    uint64_t fence;
    unsigned count;
    bfw_interval range[BFW_CAPACITY];
} bfw_batch;
typedef struct {
    bfw_batch batch[ALLOC_MAX];
    unsigned slot;
    uint64_t unknown_through;
} bfw_tracker;
typedef enum { BFW_CLEAR, BFW_CURRENT, BFW_IN_FLIGHT, BFW_UNKNOWN } bfw_status;

static void bfw_unknown(bfw_tracker *t, uint64_t fence) {
    if (fence > t->unknown_through) t->unknown_through = fence;
}

static void bfw_begin(bfw_tracker *t, unsigned slot, uint64_t fence, uint64_t done) {
    bfw_batch *b = &t->batch[slot];
    // Slot reuse normally follows completion. If an allocator is ever
    // recycled early, never discard its writes without a fallback.
    if (b->fence > done) bfw_unknown(t,b->fence);
    t->slot = slot;
    b->fence = fence;
    b->count = 0;
}

// First interval whose end reaches the given address. Endpoints equal
// to the start merge on insertion, but do not conflict on a read.
static unsigned bfw_lower(const bfw_batch *b, uint64_t addr) {
    unsigned l=0, h=b->count;
    while (l<h) {
        unsigned mid = l+(h-l)/2;
        if (b->range[mid].hi < addr) l=mid+1;
        else h=mid;
    }
    return l;
}

static void bfw_record(bfw_tracker *t, uint64_t addr, uint64_t n) {
    bfw_batch *b = &t->batch[t->slot];
    if (!n) return;
    if (!addr || n > UINT64_MAX-addr) { bfw_unknown(t,b->fence); return; }
    uint64_t hi=addr+n;
    unsigned i=bfw_lower(b,addr), j=i;
    if (i<b->count && b->range[i].lo<=hi) {
        if (b->range[i].lo<addr) addr=b->range[i].lo;
        do {
            if (b->range[j].hi>hi) hi=b->range[j].hi;
            ++j;
        } while (j<b->count && b->range[j].lo<=hi);
    } else if (b->count==BFW_CAPACITY) {
        bfw_unknown(t,b->fence);
        return;
    }
    if (i+1!=j && j<b->count)
        memmove(&b->range[i+1],&b->range[j],(b->count-j)*sizeof(bfw_interval));
    b->range[i]=(bfw_interval){addr,hi};
    b->count=b->count-(j-i)+1;
}

static int bfw_hit(const bfw_batch *b, uint64_t lo, uint64_t hi) {
    if (!b->count || b->range[0].lo>=hi || b->range[b->count-1].hi<=lo) return 0;
    unsigned i=bfw_lower(b,lo+1);
    return i<b->count && b->range[i].lo<hi;
}

static bfw_status bfw_query(const bfw_tracker *t, uint64_t addr, uint64_t n, uint64_t done) {
    const bfw_batch *cur=&t->batch[t->slot];
    if (!addr || !n || n>UINT64_MAX-addr || !cur->fence || t->unknown_through>done)
        return BFW_UNKNOWN;
    if (cur->fence>done && bfw_hit(cur,addr,addr+n)) return BFW_CURRENT;
    for (unsigned i=0;i<ALLOC_MAX;i++) {
        const bfw_batch *b=&t->batch[i];
        if (i!=t->slot && b->fence>done && bfw_hit(b,addr,addr+n)) return BFW_IN_FLIGHT;
    }
    return BFW_CLEAR;
}
