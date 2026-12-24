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

static int bf_file_wanted(const char *e, uint64_t pool, uint64_t room) {
    return e && *e ? atoi(e) > 0 : room && pool + pool/2 > room;
}
static int bf_disk_ok(uint64_t available, size_t n) {
    return available >= n && available - n >= (UINT64_C(2) << 30);
}
static int bf_heap_open(uint8_t *start, size_t n, uint64_t pool, uint64_t room) {
    const uint64_t mib = 1u<<20;
    const char *override = getenv("DM_GUEST_FILE");
    int use = bf_file_wanted(override, pool, room);
    LOG("[mem] heap request=%llu MiB pool=%llu MiB headroom=%llu MiB mode=%s preferFile=%d",
        (unsigned long long)(n/mib), (unsigned long long)(pool/mib), (unsigned long long)(room/mib),
        override && *override ? "override" : "auto", use);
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
