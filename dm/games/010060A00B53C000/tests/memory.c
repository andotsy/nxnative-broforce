#include "dm.h"
#include <assert.h>
#include <sys/mman.h>
#include <unistd.h>
#define MIB (1ull<<20)
static unsigned limit, probed, files, failfile;
static void *limited_mmap(void *p,size_t len,int prot,int flags,int fd,off_t offset) {
    if (!(flags&MAP_FIXED)) {
        probed++;
        if (len>limit*MIB) {errno=ENOMEM;return MAP_FAILED;}
    }
    if (fd>=0) {
        assert((flags&MAP_SHARED) && (flags&MAP_FIXED));
        files++;
        if (failfile) {errno=ENOMEM;return MAP_FAILED;}
    }
    return mmap(p,len,prot,flags,fd,offset);
}
#define mmap limited_mmap
#include "hle_svc.c"
#undef mmap
__thread _Atomic int dm_host_work;
module_t *g_mod;
int g_nmod;
struct dm_flags g_flag;
void hlecount_svc(int num) { (void)num; }
int svc_thread(int num, uint64_t *regs) { (void)num; (void)regs; return 0; }
module_t *module_of(const void *p) { (void)p; return NULL; }
void dm_backtrace(uint64_t fp) { (void)fp; }
void guest_clock_read_wait(void) {}
uint64_t guest_ns(void) { return 0; }
uint64_t guest_ticks(void) { return 0; }
uint64_t dm_entropy64(void) { return 0; }
int thr_limit_used(void) { return 0; }
int dm_ue_heap_owns(uint64_t a, uint64_t n) { (void)a; (void)n; return 0; } // No Unreal allocator is installed in this fixture.
void dm_guest_write_prepare(void *addr, size_t size) { (void)addr; (void)size; }
// This fixture calls the SVC dispatcher directly, without rewritten guest gates.
void gate_obs_set(int id, void (*fn)(uint64_t *, int)) { (void)id; (void)fn; }
static uint64_t info(int id) {
    uint64_t regs[31]={0,id};
    svc_dispatch(0x29,regs,0);assert(!regs[0]);return regs[1];
}
static uint64_t change(uint64_t n) {
    uint64_t regs[31]={0,n};
    svc_dispatch(1,regs,0);
    if(!regs[0])assert(regs[1]==(uintptr_t)g_heap);
    return regs[0];
}
int main(int argc,char **argv){
    assert(argc>=3);
    limit=atoi(argv[1]); int mode=atoi(argv[2]);
    setenv("DM_GUEST_FILE",mode?"1":"0",1);failfile=mode==2;
    if(mode==3)unsetenv("TMPDIR");
    assert(bf_file_wanted(NULL,3285*MIB,2000*MIB,0));
    assert(!bf_file_wanted(NULL,1024*MIB,1600*MIB,0));
    // A lifted limit keeps the heap in ordinary memory; an explicit choice still wins
    assert(!bf_file_wanted(NULL,3285*MIB,2000*MIB,2997));
    assert(bf_file_wanted("1",3285*MIB,2000*MIB,2997) && !bf_file_wanted("0",3285*MIB,2000*MIB,0));
    assert(!bf_disk_ok(5*1024*MIB-1,3072*MIB));
    assert(bf_disk_ok(5*1024*MIB,3072*MIB));
    mem_init(); unsigned count=probed;
    assert(bf_layout_selected && g_reserve==limit*MIB && info(I_AslrSize)==g_reserve);
    uint64_t pool=info(I_TotalMem),used=info(I_UsedMem);
    assert(pool==APP_POOL && pool<=g_heap_cap && pool<=3285*MIB && used==90*MIB);
    assert(g_stack+g_stack_cap==g_heap && g_heap+g_heap_cap==g_as+g_reserve);
    uint64_t heap=(pool-used)&~(2*MIB-1);
    if(limit==4096)assert(heap==3194*MIB);
    if(limit==1536)assert(heap==1190*MIB);
    if(limit==1280)assert(heap==934*MIB);
    assert(change(heap)==0 && info(I_UsedMem)==heap+used && info(I_HeapAddr)==(uintptr_t)g_heap);
    assert(files==(mode==1 || mode==2));
    uint8_t *ptr=g_heap;
    ptr[0]=0x72; ptr[heap-1]=0x55;
    for(size_t i=16*MIB;i<heap;i+=16*MIB)ptr[i]=0x44;
    assert(change(g_heap_cap+2*MIB)==0xd001 && g_heap_cur==heap);
    assert(change(heap-2*MIB)==0 && change(heap)==0);
    assert(ptr[0]==0x72 && ptr[heap-1]==0 && probed==count);
    assert(change(0)==0 && info(I_UsedMem)==used && !g_heap_cur);
    printf("PASS reservation=%u heap=%llu mode=%d attempts=%u\n",limit,heap/MIB,mode,count);
    return 0;
}
