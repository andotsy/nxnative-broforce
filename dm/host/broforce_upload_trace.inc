// Broforce 1.1.3167. Observation gates in the profile call this on the
// host stack BEFORE executing the displaced instruction. The logger reads only request metadata.
// The separately tracked fallback below handles failed upload ring allocations.
#include <mach/mach.h>
#include <stdatomic.h>
#include <inttypes.h>
#include <TargetConditionals.h>
#if TARGET_OS_IPHONE
#include <os/proc.h>
#endif

static const char *const bf_names[] = {
    "invalid","descriptor","alloc-request","alloc-result","select","assign","queue",
    "worker","read","copy","free-shutdown","free-idle","free-resize","defer","complete","other-assign"
};
static _Atomic unsigned bf_count[16], bf_seq, bf_alerts;
static atomic_flag bf_started = ATOMIC_FLAG_INIT;
static int bf_snapshot(uint64_t addr, size_t off, void *out, size_t n) {
    if (addr < UINT64_C(0x100000000) || addr > UINT64_MAX-off-n) return 0;
    vm_size_t got=0;
    return vm_read_overwrite(mach_task_self(), (vm_address_t)(addr+off), n,
        (vm_address_t)out, &got) == KERN_SUCCESS && got==n;
}
static int bf_low(uint64_t p) { return p < UINT64_C(0x100000000); }
static void bf_event(const uint64_t *r, int type) {
    if (type < 1 || type > 15 || strcmp(dm_main_build(), "e6f75241a0b6a74f83d3e22e48e8e664")) return;
    if (!atomic_flag_test_and_set_explicit(&bf_started,memory_order_relaxed))
        LOG("[upload] trace active: 18 sites, Unity upload ring and async reads, build e6f75241");
    const unsigned hit=atomic_fetch_add_explicit(&bf_count[type],1,memory_order_relaxed)+1;
    // Common fields. A request can move between threads. Correlate by req
    // and destination. 'off' is a ring offset at select and file offset at
    // queue/worker/read. On copy it is the within-block offset.
    uint64_t ring=0, req=0, ptr=0, size=0, off=0, owner=0, buf=0, extra=0;
    uint32_t cap=0;
    int hasptr=0, sampled=1, bad=0, read_ok=1;
    switch(type) {
        case 1: // x0 is the new 40-byte ring descriptor
            owner=r[19]; ring=r[0]; bad=bf_low(ring); break;
        case 2: // allocator arguments before the store and call
            owner=r[19]; ring=r[21]; size=(uint32_t)r[0]; extra=(uint32_t)r[1];
            bad=!size; break;
        case 3:
            owner=r[19]; ring=r[21]; ptr=r[0]; hasptr=1;
            read_ok=bf_snapshot(ring,0x10,&cap,sizeof cap); size=cap; break;
        case 4: // x27 = base + zero-extended offset, including base == NULL
            req=r[21]; owner=r[20]; ring=r[11]; buf=r[13]; off=(uint32_t)r[12];
            ptr=buf+off; size=(uint32_t)r[26]; extra=r[23]; hasptr=1;
            read_ok=bf_snapshot(ring,0x10,&cap,sizeof cap);
            bad=bf_low(buf) || ptr<buf || (read_ok && (off>cap || size>cap-off));
            break;
        case 5: req=r[21]; owner=r[20]; ptr=r[27]; size=r[23]; extra=(uint32_t)r[26]; hasptr=1; break;
        case 6: case 7: {
            req=type==6?r[1]:r[28];
            uint64_t fields[3]={0};
            read_ok=bf_snapshot(req,0x28,fields,sizeof fields);
            ptr=fields[0]; size=type==6?fields[1]:r[3]; off=type==6?fields[2]:r[1];
            hasptr=read_ok;
            bad=type==7 && read_ok && (fields[1]!=size || fields[2]!=off);
            break;
        }
        case 8: ptr=r[2]; off=r[1]; size=r[3]; hasptr=1; break;
        case 9: // caller of memcpy, before MOV X2,X25, not a global memcpy hook
            ptr=r[0]; size=r[25]; off=r[24]; buf=r[1]; extra=r[26]; hasptr=1;
            if (hit>8 && !bf_low(ptr) && size!=0x1af10 && off!=0x50f0 && hit%1024) return;
            break;
        case 10: case 11: case 12:
            owner=r[19]; ring=r[20]; ptr=r[0]; hasptr=1;
            read_ok=bf_snapshot(ring,0x10,&cap,sizeof cap); size=cap; break;
        case 13:
            if (hit>4 && hit%4096) return;
            owner=r[20]; req=r[21]; break;
        case 14: req=r[28]; size=r[0]; break;
        case 15: req=r[19]; ptr=r[8]; size=r[26]; hasptr=1; break;
    }
    bad |= !read_ok || (hasptr && (bf_low(ptr) || size>UINT64_MAX-ptr));
    const int focus=(size==0x40000 || off==0x2005978 || (type==4 && extra==0x40000)
        || (type==9 && (size==0x1af10 || off==0x50f0)));
    if (bad) {
        const unsigned alerts=atomic_fetch_add_explicit(&bf_alerts,1,memory_order_relaxed);
        if (alerts>=128 && !focus && alerts%256 && type!=9) return;
    } else {
        // Preserve lifecycle events, initial samples and target reads. Keep
        // routine traffic bounded on long sessions.
        sampled=hit<=10 || (hit<=256 && (focus || type<=3 || (type>=10 && type<=12)))
            || hit%512==0 || (off==0x2005978 && hit<=65536)
            || (type==9 && off==0x50f0 && size==0x1af10);
        if (!sampled) return;
    }
    uint64_t heap=0; size_t span=0;
    dm_guest_heap_range(&heap,&span);
    const int inside=hasptr && heap && ptr>=heap && size<=span && ptr-heap<=span-size;
    const unsigned seq=atomic_fetch_add_explicit(&bf_seq,1,memory_order_relaxed)+1;
    size_t available=0;
#if TARGET_OS_IPHONE
    if (bad || type==3) available=os_proc_available_memory()>>20;
#endif
    LOG("[upload] #%u %s.%u%s tid=%" PRIxPTR " owner=%#" PRIx64 " ring=%#" PRIx64
        " req=%#" PRIx64 " ptr=%#" PRIx64 " size=%#" PRIx64 " off=%#" PRIx64
        " base_or_src=%#" PRIx64 " cap=%#x extra=%#" PRIx64
        " snapshot=%d in_heap=%d heapMiB=%zu availableMiB=%zu",
        seq,bf_names[type],hit,bad?" ALERT":"",(uintptr_t)pthread_self(),owner,ring,
        req,ptr,size,off,buf,cap,extra,read_ok,inside,span>>20,available);
    if (bad) fflush(stderr);
}
// Broforce 1.1.3167 only. The observed Unity upload ring is CPU-side
// staging. A failed allocation must still supply the full requested span.
// Unity frees ring->data only when its byte at +8 is set. The three
// descriptor teardown sites are reached in either ownership mode.
#include <sys/mman.h>
struct bf_host_buffer { uint64_t owner, ring; void *base; size_t cap; };
static struct bf_host_buffer bf_slots[4];
static size_t bf_used;
static pthread_mutex_t bf_lock=PTHREAD_MUTEX_INITIALIZER;
static void bf_buffer(uint64_t *r,int param) {
    const uint64_t owner=r[19], ring=param==3?r[21]:r[20];
    if (!ring || !owner || (param==3 && r[0])) return;
    if (strcmp(dm_main_build(), "e6f75241a0b6a74f83d3e22e48e8e664")) return;
    if (param!=3 && (param<16 || param>18)) return;
    if (param==3 && (r[23]!=1 || (uint32_t)r[22]!=24)) return;
    dm_host_work++;
    pthread_mutex_lock(&bf_lock);
    struct bf_host_buffer *slot=NULL, *unused=NULL;
    for (unsigned i=0;i<sizeof bf_slots/sizeof bf_slots[0];i++) {
        if (bf_slots[i].ring==ring) slot=&bf_slots[i];
        if (!unused && !bf_slots[i].ring) unused=&bf_slots[i];
    }
    if (param==3) {
        uint32_t cap=0;
        if (slot || !unused || !bf_snapshot(ring,16,&cap,sizeof cap) ||
                cap < 4096 || (cap & (cap-1)) || cap > (32u<<20)-bf_used) {
            LOG("[upload] fallback unavailable ring=%#" PRIx64 " capacity=%u live=%zu",ring,cap,bf_used);
        } else {
            void *base=mmap(NULL,cap,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANON,-1,0);
            if (base==MAP_FAILED) {
                LOG("[upload] fallback mmap failed capacity=%u errno=%d",cap,errno);
            } else {
                *unused=(struct bf_host_buffer){owner,ring,base,cap};
                bf_used+=cap;
                // Original instructions store x0 to [x21] and w23 to [x21+8].
                // x23 is then restored from the caller's saved stack frame.
                r[0]=(uintptr_t)base;
                r[23]=0;
                LOG("[upload] fallback mapped ring=%#" PRIx64 " ptr=%p size=%#x live=%zu",ring,base,cap,bf_used);
            }
        }
    } else if (slot && slot->owner==owner) {
        struct { uint64_t data; uint8_t owns,pad[3]; uint32_t label,capacity; } current={0};
        if (!bf_snapshot(ring,0,&current,sizeof current) ||
                current.data!=(uintptr_t)slot->base || current.owns || current.capacity!=slot->cap) {
            LOG("[upload] release mismatch ring=%#" PRIx64 " live=%zu",ring,bf_used);
        } else if (munmap(slot->base,slot->cap)) {
            LOG("[upload] munmap failed ring=%#" PRIx64 " errno=%d",ring,errno);
        } else {
            bf_used-=slot->cap;
            LOG("[upload] fallback released ring=%#" PRIx64 " path=%d size=%zu live=%zu",ring,param,slot->cap,bf_used);
            *slot=(struct bf_host_buffer){0};
        }
    }
    pthread_mutex_unlock(&bf_lock);
    dm_host_work--;
}

static void bf_trace_gate(uint64_t *regs,int param) {
    int saved_errno=errno;
    bf_event(regs,param);
    if (param==3 || (param>=16 && param<=18)) bf_buffer(regs,param);
    errno=saved_errno;
}
__attribute__((constructor)) static void bf_attach(void) {
    gate_obs_set(OBS_BROFORCE_TEXTURE,bf_trace_gate);
}
