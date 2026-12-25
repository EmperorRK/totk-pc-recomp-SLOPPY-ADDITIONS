// Memory at fixed addresses on Linux (platform.h, "virtual memory").
#include "plat_linux.h"
#include <fcntl.h>
#include <linux/fs.h>
#include <linux/userfaultfd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

enum { PAGE = 4096 };
static const uint64_t TOP = 1ull << 39;   // reservations lie below
static void *at(uint64_t addr) { return (void *)(uintptr_t)addr; }

// ---- what each page is. Linux does not tell a reserved page from a committed one without access, so a map of one byte
// per page below TOP remembers it. The map itself is lazy memory: only what describes our ranges is ever backed.
enum { IS_FREE, IS_RESERVED, IS_COMMITTED };   // from IS_COMMITTED on: IS_COMMITTED + PLAT_PROT_*
static uint8_t *page_map;
static PlatMutex reserving = PLAT_MUTEX_INIT;

static void set_pages(uint64_t addr, uint64_t n, int is) {
    if (page_map && addr < TOP) memset(page_map + addr / PAGE, is, (addr % PAGE + n + PAGE - 1) / PAGE);
}

int plat_mem_state(uint64_t addr, uint64_t limit, uint64_t *end) {
    *end = limit;
    if (!page_map || addr >= TOP) return PLAT_MEM_FREE;
    uint64_t page = addr / PAGE, stop = ((limit < TOP ? limit : TOP) + PAGE - 1) / PAGE;
    const uint8_t is = page_map[page];
    const uint64_t eight = is * 0x0101010101010101ull;
    for (page++; page < stop;) {
        uint64_t v;
        if (page % 8 == 0 && page + 8 <= stop && (memcpy(&v, page_map + page, 8), v == eight)) page += 8;
        else if (page_map[page] == is) page++;
        else break;
    }
    if (page * PAGE < limit) *end = page * PAGE;
    return is == IS_FREE ? PLAT_MEM_FREE : is == IS_RESERVED ? PLAT_MEM_RESERVED : is - IS_COMMITTED;
}

// ---- write watch: the kernel's asynchronous write protection (Linux 6.7). A first write to a protected page only drops
// the protection, with no fault reaching us, and a scan lists the pages without it and protects them anew. The scan's
// interface is newer than the headers the release is built with, so it is spelled out here (linux/fs.h).
typedef struct { uint64_t start, end, categories; } ScanRun;
typedef struct {
    uint64_t size, flags, start, end, walk_end, vec, vec_len, max_pages;
    uint64_t inverted, all_of, any_of, returned;   // page categories
} Scan;
#define SCAN_IOCTL _IOWR('f', 16, Scan)
enum { SCAN_PROTECT = 1, SCAN_ONLY_WATCHED = 2 };                                  // flags
enum { PG_WRITTEN = 1 << 1, PG_PRESENT = 1 << 3, PG_SWAPPED = 1 << 4, PG_ZERO = 1 << 5 };   // categories
enum { WATCH_UNTOUCHED = 1 << 13, WATCH_ASYNC = 1 << 15, FAULTS_OF_USER = 1 };     // linux/userfaultfd.h
static int watch_fd = -1, scan_fd = -1;   // both or none

static void watch_open(void *unused) {
    (void)unused;
    int fd = (int)syscall(SYS_userfaultfd, O_CLOEXEC | O_NONBLOCK | FAULTS_OF_USER);
    struct uffdio_api api = {.api = UFFD_API, .features = WATCH_ASYNC | WATCH_UNTOUCHED};
    int scan = -1;
    if (fd >= 0 && !ioctl(fd, UFFDIO_API, &api)) scan = open("/proc/self/pagemap", O_RDONLY | O_CLOEXEC);
    if (scan >= 0) {
        watch_fd = fd;
        scan_fd = scan;
        return;
    }
    fprintf(stderr, "platform: no asynchronous userfaultfd write protection (%s): written memory is not tracked\n", strerror(errno));
    if (fd >= 0) close(fd);
}

static void watch(uint64_t addr, uint64_t n) {
    static PlatOnce once = PLAT_ONCE_INIT;
    plat_once(&once, watch_open, NULL);
    madvise(at(addr), n, MADV_NOHUGEPAGE);   // one write to a huge page would count as 512 pages written
    struct uffdio_register all = {.range = {addr, n}, .mode = UFFDIO_REGISTER_MODE_WP};
    if (watch_fd >= 0 && ioctl(watch_fd, UFFDIO_REGISTER, &all))
        fprintf(stderr, "platform: write watch over %#llx+%#llx failed (%s)\n", (unsigned long long)addr, (unsigned long long)n,
                strerror(errno));
}

// Written is a page that has memory of its own and no protection. A page never touched has no protection either, and one
// only read shows the shared page of zeros: neither counts. (Windows does count the first read of a page.)
uint64_t plat_mem_written(uint64_t addr, uint64_t n, uint64_t *pages, uint64_t max, int reset) {
    if (!n || !max) return 0;
    if (scan_fd < 0) return UINT64_MAX;
    uint64_t count = 0, end = addr + n;
    while (addr < end && count < max) {
        ScanRun runs[256];
        Scan scan = {.size = sizeof scan, .flags = reset ? SCAN_PROTECT | SCAN_ONLY_WATCHED : 0, .start = addr, .end = end,
                     .vec = (uint64_t)(uintptr_t)runs, .vec_len = sizeof runs / sizeof *runs, .max_pages = max - count,
                     .inverted = PG_ZERO, .all_of = PG_WRITTEN | PG_ZERO, .any_of = PG_PRESENT | PG_SWAPPED, .returned = PG_WRITTEN};
        long found = ioctl(scan_fd, SCAN_IOCTL, &scan);
        if (found < 0) return UINT64_MAX;
        for (long i = 0; i < found; i++)
            for (uint64_t page = runs[i].start; page < runs[i].end && count < max; page += PAGE) pages[count++] = page;
        if (scan.walk_end <= addr) break;
        addr = scan.walk_end;
    }
    return count;
}

// ---- ranges. Reserving maps without access and without asking for memory; committing opens the pages, which the
// kernel fills with zeros as they are first used.
static void *map(void *where, uint64_t n, int prot, int more) {
    void *p = mmap(where, n, prot, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | more, -1, 0);
    return p == MAP_FAILED ? NULL : p;
}

int plat_mem_reserve(uint64_t addr, uint64_t n, int watched) {
    if (addr >= TOP || n > TOP - addr) return 0;
    plat_mutex_lock(&reserving);
    if (!page_map) page_map = map(NULL, TOP / PAGE, PROT_READ | PROT_WRITE, 0);
    void *got = page_map ? map(at(addr), n, PROT_NONE, MAP_FIXED_NOREPLACE) : NULL;
    int ok = got && got == at(addr);
    if (got && !ok) munmap(got, n);   // before Linux 4.17 the address is a wish
    if (ok) {
        set_pages(addr, n, IS_RESERVED);
        if (watched) watch(addr, n);
    }
    plat_mutex_unlock(&reserving);
    return ok;
}

void *plat_mem_alloc(size_t n) { return map(NULL, n, PROT_READ | PROT_WRITE, 0); }

int plat_mem_protect(uint64_t addr, uint64_t n, int prot) {
    static const int of[] = {[PLAT_PROT_NONE] = PROT_NONE, [PLAT_PROT_READ] = PROT_READ, [PLAT_PROT_RW] = PROT_READ | PROT_WRITE};
    if (mprotect(at(addr), n, of[prot])) return 0;
    set_pages(addr, n, IS_COMMITTED + prot);
    return 1;
}

int plat_mem_commit(uint64_t addr, size_t n) { return plat_mem_protect(addr, n, PLAT_PROT_RW); }

// Closed before emptied: a write that still arrives faults, instead of leaving its page for the next commit to find.
int plat_mem_decommit(uint64_t addr, uint64_t n) {
    if (mprotect(at(addr), n, PROT_NONE) || madvise(at(addr), n, MADV_DONTNEED)) return 0;
    set_pages(addr, n, IS_RESERVED);
    return 1;
}

int plat_mem_readable(uint64_t addr, uint64_t n) {
    uint64_t last = addr + (n ? n - 1 : 0);
    if (last < addr) return 0;
    for (uint8_t b; addr <= last; addr = (addr | (PAGE - 1)) + 1)
        if (!plat_mem_read(addr, &b, 1) || addr > UINT64_MAX - PAGE) return 0;
    return 1;
}

void *plat_aligned_alloc(size_t size, size_t align) {
    void *p;
    return posix_memalign(&p, align > sizeof p ? align : sizeof p, size) ? NULL : p;
}

void plat_aligned_free(void *p) { free(p); }

// ---- how much there is
// The value in kB of the line "<name>:" of a /proc file, in bytes; none when there is no such line.
static uint64_t line_of(const char *file, const char *name, uint64_t none) {
    FILE *f = fopen(file, "re");
    if (!f) return none;
    char line[160];
    size_t n = strlen(name);
    uint64_t v = none;
    while (fgets(line, sizeof line, f))
        if (!strncmp(line, name, n) && line[n] == ':') {
            v = strtoull(line + n + 1, NULL, 10) << 10;
            break;
        }
    fclose(f);
    return v;
}
static uint64_t machine(const char *name, uint64_t none) { return line_of("/proc/meminfo", name, none); }
static float mb(uint64_t bytes) { return bytes ? (float)(bytes >> 20) : -1; }

void plat_process_memory(uint64_t *resident, uint64_t *private_bytes) {
    *resident = line_of("/proc/self/status", "VmRSS", 0);
    *private_bytes = line_of("/proc/self/status", "RssAnon", 0);
}

void plat_mem_info(float *used_mb, float *total_mb, float *proc_mb) {
    uint64_t total = machine("MemTotal", 0), resident, private_bytes;
    *total_mb = mb(total);
    *used_mb = total ? mb(total - machine("MemAvailable", 0)) : -1;
    plat_process_memory(&resident, &private_bytes);
    *proc_mb = mb(resident);
}

// Committed_AS is what the system has promised to all programs. CommitLimit binds only under vm.overcommit_memory = 2.
void plat_commit_info(double *proc_mb, double *used_mb, double *limit_mb) {
    uint64_t resident, private_bytes;
    *used_mb = mb(machine("Committed_AS", 0));
    *limit_mb = mb(machine("CommitLimit", 0));
    plat_process_memory(&resident, &private_bytes);
    *proc_mb = mb(private_bytes);
}

void plat_mem_room(uint64_t *commit_room, uint64_t *phys_room) {
    *commit_room = UINT64_MAX;
    *phys_room = machine("MemAvailable", UINT64_MAX);
}

void plat_mem_start_room(uint64_t *room, uint64_t *ram) {
    *ram = machine("MemTotal", UINT64_MAX);
    *room = machine("MemAvailable", UINT64_MAX);
    if (*room != UINT64_MAX) *room += machine("SwapFree", 0);
}
