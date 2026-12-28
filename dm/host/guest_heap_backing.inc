// Backport of seedds/nxnative 865cc35f, fb26adfc and 1dbb4c4a.
// Broforce uses a single SetHeapSize heap, no virtual pool allocations.
// Keep the alias, stack and guard ranges anonymous. Use one local, sparse,
// unlinked file per growth, so a no-copy buffer in the initial heap does
// not cross file boundaries. The mapping owns the file until unmap/exit.
// Shrink uses guest_release as usual. Regrowth starts with fresh pages.
#include <sys/mount.h>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

// A file-backed heap is not charged to the process, which is why low headroom selects it. Its cost: the system writes a mapped file's
// dirty pages to storage at every periodic sync. Measured on the iPad 7: 1.6 GiB written in 165 s of menus and one level, and frames of
// 0.3 to 0.6 s while a burst ran. One played session had a 25 s frame where the first burst after a level load was due; that one was
// not caught under a sampler, so it is attributed by timing (the game's note has the figures).
// Where the signature carries com.apple.private.memorystatus (a TrollStore install) the process may lift its own limit instead; the heap
// then stays ordinary memory, which the compressor holds without touching storage (level 16: footprint 1.73 GiB, 0.85 GiB of it resident).
static int bf_file_wanted(const char *e, uint64_t pool, uint64_t room, int lifted) {
    return e && *e ? atoi(e) > 0 : !lifted && room && pool + pool/2 > room;
}
#if TARGET_OS_IPHONE
#include <sys/sysctl.h>
int memorystatus_control(uint32_t command, int32_t pid, uint32_t flags, void *buffer, size_t buffersize);
enum { BF_MEMORYSTATUS_CMD_SET_JETSAM_TASK_LIMIT = 6 };
static _Atomic int bf_limit_mib;   // the lifted limit, 0 while the stock one stands
// The limit becomes the device's memory, so only the system-wide checks remain. Refused (EPERM) without the entitlement: nothing changes.
// DM_MEM_LIMIT_LIFT=0 leaves the stock limit.
static int bf_limit_lift(void) {
    const char *e = getenv("DM_MEM_LIMIT_LIFT");
    if (e && *e && !atoi(e)) return 0;
    uint64_t phys = 0; size_t n = sizeof phys;
    if (sysctlbyname("hw.memsize", &phys, &n, NULL, 0) || phys < (UINT64_C(1) << 30)) return 0;
    int mib = (int)(phys >> 20);
    if (memorystatus_control(BF_MEMORYSTATUS_CMD_SET_JETSAM_TASK_LIMIT, getpid(), (uint32_t)mib, NULL, 0)) {
        LOG("[mem] limit lift refused errno=%d: the stock limit stands", errno);
        return 0;
    }
    atomic_store(&bf_limit_mib, mib);
    return mib;
}
// The system may set the limit again when the app returns to the foreground: the front end calls this then.
void dm_broforce_limit_reapply(void) {
    int mib = atomic_load(&bf_limit_mib);
    if (!mib) return;
    int rc = memorystatus_control(BF_MEMORYSTATUS_CMD_SET_JETSAM_TASK_LIMIT, getpid(), (uint32_t)mib, NULL, 0);
    LOG("[mem] limit %d MiB set again rc=%d errno=%d headroom=%llu MiB", mib, rc, rc ? errno : 0,
        (unsigned long long)(os_proc_available_memory() >> 20));
}
#else
static int bf_limit_lift(void) { return 0; }
void dm_broforce_limit_reapply(void) {}
#endif
static int bf_disk_ok(uint64_t available, size_t n) {
    return available >= n && available - n >= (UINT64_C(2) << 30);
}
static _Atomic int bf_heap_lift_tried, bf_heap_lifted;
static int bf_heap_open(uint8_t *start, size_t n, uint64_t pool, uint64_t room) {
    const uint64_t mib = 1u<<20;
    const char *override = getenv("DM_GUEST_FILE");
    // A forced file keeps the stock limit; otherwise try the lift, once per process
    int forced_file = override && *override && atoi(override) > 0;
    if (!forced_file && !atomic_exchange(&bf_heap_lift_tried, 1)) atomic_store(&bf_heap_lifted, bf_limit_lift());
    int lifted = forced_file ? 0 : atomic_load(&bf_heap_lifted);
    int use = bf_file_wanted(override, pool, room, lifted);
    LOG("[mem] heap request=%llu MiB pool=%llu MiB headroom=%llu MiB mode=%s limitLift=%d MiB preferFile=%d",
        (unsigned long long)(n/mib), (unsigned long long)(pool/mib), (unsigned long long)(room/mib),
        override && *override ? "override" : "auto", lifted, use);
    if (!use) {
        LOG("[mem] backing=anonymous");
        return mprotect(start,n,PROT_READ | PROT_WRITE);
    }
    char path[PATH_MAX];
    const char *dir=getenv("TMPDIR");
    const char *stage="tempdir";
    int fd=-1, replacement=0, error=0;
    struct statfs fs;
    if (!dir || dir[0]!='/') { error=ENOENT; goto fallback; }
    int len=snprintf(path,sizeof path,"%s%sbroforce-heap-XXXXXX",dir,dir[strlen(dir)-1]=='/' ? "" : "/");
    if (len<0 || (size_t)len>=sizeof path) { error=ENAMETOOLONG; goto fallback; }
    stage="create";
    fd=mkstemp(path);
    if (fd<0) goto fallback;
    stage="unlink";
    if (unlink(path)) goto fallback;
    stage="statfs";
    if (fstatfs(fd,&fs)) goto fallback;
    if (strcmp(fs.f_fstypename,"apfs") || !(fs.f_flags & MNT_LOCAL)) {
        stage="volume"; error=ENOTSUP; goto fallback;
    }
    // Keep two GiB free even if every page is dirtied. Count only available
    // blocks, not purgeable space. Never resize or touch the user's files.
    uint64_t available=(uint64_t)fs.f_bavail * fs.f_bsize;
    if (!bf_disk_ok(available,n)) { LOG("[mem] file skipped free=%llu MiB need=%llu MiB with reserve",
        (unsigned long long)(available/mib),(unsigned long long)(n/mib+2048));
        stage="disk-space"; error=ENOSPC; goto fallback; }
#if TARGET_OS_IPHONE
    // Only use the normal post-unlock protection class or an already
    // accessible file. Do not change data protection if the class differs.
    int cls=fcntl(fd,F_GETPROTECTIONCLASS);
    if (cls!=3 && cls!=4) { stage="protection-class"; error=EACCES; goto fallback; }
#endif
    stage="size";
    if (ftruncate(fd,(off_t)n)) goto fallback;
    stage="map";
    // The SVC caller holds g_map_lock, has validated the heap size, and
    // has not published a single byte of this new range to the guest yet.
    replacement=1;
    if (mmap(start,n,PROT_READ | PROT_WRITE,MAP_SHARED | MAP_FIXED,fd,0)!=start) goto fallback;
    close(fd);
    LOG("[mem] backing=file sparse unlinked heap=%llu MiB diskFree=%llu MiB",
        (unsigned long long)(n/mib),(unsigned long long)(available/mib));
    return 0;
fallback:
    if (!error) error=errno;
    if (fd>=0) close(fd);
    LOG("[mem] backing=anonymous file fallback stage=%s errno=%d",stage,error);
    if (replacement)
        return mmap(start,n,PROT_READ|PROT_WRITE,MAP_ANON|MAP_PRIVATE|MAP_FIXED,-1,0)==start ? 0 : -1;
    return mprotect(start,n,PROT_READ | PROT_WRITE);
}
