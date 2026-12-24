// Synthetic Unity ring descriptors. No game code or on-device data is needed.
#include "dm.h"
#include <assert.h>

static module_t main_mod = {.name="main", .build_id="e6f75241a0b6a74f83d3e22e48e8e664"};
module_t *g_mod = &main_mod;
int g_nmod = 1;
__thread _Atomic int dm_host_work;
static void (*hook)(uint64_t *, int);
void gate_obs_set(int id, void (*fn)(uint64_t *, int)) {
    assert(id == OBS_BROFORCE_TEXTURE);
    hook = fn;
}
void dm_guest_heap_range(uint64_t *base, size_t *size) { *base = 0; *size = 0; }
#include "broforce_upload_trace.inc"

int main(void) {
    uint64_t ring[5] = {0}, regs[31] = {0};
    assert(hook);
    regs[19] = (uintptr_t)regs;
    regs[20] = regs[21] = (uintptr_t)ring;
    regs[22] = 24;
    regs[23] = 1;
    ring[2] = 8192;
    main_mod.build_id[0] = '0';
    hook(regs, 3);
    assert(!regs[0] && !bf_used);
    main_mod.build_id[0] = 'e';
    regs[0] = (uintptr_t)ring;
    hook(regs, 3);
    assert(regs[0] == (uintptr_t)ring && !bf_used);
    regs[0] = 0;
    ring[2] = 12345;
    hook(regs, 3);
    assert(!regs[0] && !bf_used);
    ring[2] = 8192;
    for (int release = 16; release <= 18; release++) {
        regs[0] = 0;
        regs[23] = 1;
        errno = ERANGE;
        hook(regs, 3);
        assert(errno == ERANGE && regs[0] && !regs[23] && bf_used == ring[2]);
        ring[0] = regs[0];
        uint8_t *bytes = (uint8_t *)(uintptr_t)ring[0];
        assert(!bytes[0] && !bytes[ring[2]-1]);
        bytes[0] = bytes[ring[2]-1] = 1;
        ring[1] = 1;
        hook(regs, release);
        assert(bf_used == ring[2]);  // Never free a ring marked as Unity-owned.
        ring[1] = 0;
        hook(regs, release);
        assert(!bf_used && !dm_host_work);
    }
    puts("PASS upload guards, ownership and all three release paths");
}
