// Memory at fixed addresses on Windows (platform.h, "virtual memory").
#include "plat_win.h"
#include <malloc.h>
#include <psapi.h>
#include <string.h>

static void *at(uint64_t addr) { return (void *)(uintptr_t)addr; }

int plat_mem_reserve(uint64_t addr, uint64_t n, int watch) {
    void *got = VirtualAlloc(at(addr), n, MEM_RESERVE | (watch ? MEM_WRITE_WATCH : 0), PAGE_NOACCESS);
    if (got == at(addr)) return got != NULL;
    if (got) VirtualFree(got, 0, MEM_RELEASE);   // the system rounded the address down
    return 0;
}

void *plat_mem_alloc(size_t n) { return VirtualAlloc(NULL, n, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE); }
int plat_mem_commit(uint64_t addr, size_t n) { return VirtualAlloc(at(addr), n, MEM_COMMIT, PAGE_READWRITE) != NULL; }
int plat_mem_decommit(uint64_t addr, uint64_t n) { return VirtualFree(at(addr), n, MEM_DECOMMIT) != 0; }

static const DWORD page_of[] = {[PLAT_PROT_NONE] = PAGE_NOACCESS, [PLAT_PROT_READ] = PAGE_READONLY, [PLAT_PROT_RW] = PAGE_READWRITE};

int plat_mem_protect(uint64_t addr, uint64_t n, int prot) {
    DWORD before;
    return VirtualProtect(at(addr), n, page_of[prot], &before) != 0;
}

int plat_mem_state(uint64_t addr, uint64_t limit, uint64_t *end) {
    MEMORY_BASIC_INFORMATION run;
    *end = limit;
    if (!VirtualQuery(at(addr), &run, sizeof run)) return PLAT_MEM_FREE;   // past the program's address space
    uint64_t stop = (uint64_t)(uintptr_t)run.BaseAddress + run.RegionSize;
    if (stop < limit) *end = stop;
    if (run.State != MEM_COMMIT) return run.State == MEM_RESERVE ? PLAT_MEM_RESERVED : PLAT_MEM_FREE;
    switch (run.Protect & 0xff) {   // the bits above are modifiers
    case PAGE_READWRITE: return PLAT_PROT_RW;
    case PAGE_READONLY: return PLAT_PROT_READ;
    default: return PLAT_PROT_NONE;
    }
}

uint64_t plat_mem_written(uint64_t addr, uint64_t n, uint64_t *pages, uint64_t max, int reset) {
    if (!n || !max) return 0;
    _Static_assert(sizeof(void *) == sizeof *pages, "the system writes addresses");
    ULONG_PTR count = max;
    DWORD page_size;
    UINT failed = GetWriteWatch(reset ? WRITE_WATCH_FLAG_RESET : 0, at(addr), n, (void **)pages, &count, &page_size);
    return failed ? UINT64_MAX : count;
}

int plat_mem_readable(uint64_t addr, uint64_t n) {
    uint64_t last = addr + (n ? n - 1 : 0);
    if (last < addr) return 0;
    for (MEMORY_BASIC_INFORMATION run; addr <= last; addr = (uint64_t)(uintptr_t)run.BaseAddress + run.RegionSize)
        if (!VirtualQuery(at(addr), &run, sizeof run) || run.State != MEM_COMMIT || (run.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
            return 0;
    return 1;
}

void *plat_aligned_alloc(size_t size, size_t align) { return _aligned_malloc(size, align); }
void plat_aligned_free(void *p) { _aligned_free(p); }

// ---- how much there is
static float mb(uint64_t bytes) { return (float)(bytes >> 20); }

static int machine(MEMORYSTATUSEX *m) {
    m->dwLength = sizeof *m;
    return GlobalMemoryStatusEx(m) != 0;
}

void plat_process_memory(uint64_t *resident, uint64_t *private_bytes) {
    PROCESS_MEMORY_COUNTERS_EX p = {.cb = sizeof p};
    int ok = K32GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS *)&p, sizeof p);
    *resident = ok ? p.WorkingSetSize : 0;
    *private_bytes = ok ? p.PrivateUsage : 0;
}

void plat_mem_info(float *used_mb, float *total_mb, float *proc_mb) {
    MEMORYSTATUSEX m;
    uint64_t resident, private_bytes;
    int ok = machine(&m);
    *used_mb = ok ? mb(m.ullTotalPhys - m.ullAvailPhys) : -1;
    *total_mb = ok ? mb(m.ullTotalPhys) : -1;
    plat_process_memory(&resident, &private_bytes);
    *proc_mb = resident ? mb(resident) : -1;
}

void plat_commit_info(double *proc_mb, double *used_mb, double *limit_mb) {
    MEMORYSTATUSEX m;   // its "page file" numbers are the commit limit and what is left of it
    uint64_t resident, private_bytes;
    int ok = machine(&m);
    *used_mb = ok ? mb(m.ullTotalPageFile - m.ullAvailPageFile) : -1;
    *limit_mb = ok ? mb(m.ullTotalPageFile) : -1;
    plat_process_memory(&resident, &private_bytes);
    *proc_mb = private_bytes ? mb(private_bytes) : -1;
}

void plat_mem_room(uint64_t *commit_room, uint64_t *phys_room) {
    MEMORYSTATUSEX m;
    int ok = machine(&m);
    *commit_room = ok ? m.ullAvailPageFile : UINT64_MAX;
    *phys_room = ok ? m.ullAvailPhys : UINT64_MAX;
}

// What the page files can still grow by. Windows lets one grow to its maximum when commit runs short, if its disk has
// the room; DISK_KEEP of the disk is not counted on. The information class exists since Windows 8.1, and where it does
// not (Wine) the page files count as fixed.
typedef struct {
    ULONG next, pages, used, peak;          // next: bytes to the following record, 0 in the last one
    USHORT name_bytes, name_room;
    WCHAR *name;                            // \??\C:\pagefile.sys
    ULONG pages_min, pages_max;
} PageFile;

static uint64_t page_files_can_grow(void) {
    enum { CLASS_PAGE_FILES = 144 };
    const uint64_t DISK_KEEP = 2ull << 30;
    LONG(NTAPI *query)(ULONG, void *, ULONG, ULONG *) = NULL;
    FARPROC found = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQuerySystemInformation");
    memcpy(&query, &found, sizeof query);
    uint64_t records[1024], sum = 0;
    ULONG size = 0;
    if (!query || query(CLASS_PAGE_FILES, records, sizeof records, &size) < 0) return 0;
    for (size_t pos = 0; pos + sizeof(PageFile) <= size;) {
        const PageFile *f = (const void *)((const char *)records + pos);
        if (f->pages_max > f->pages && f->name && f->name_bytes >= 14 && f->name[5] == L':') {
            WCHAR disk[] = {f->name[4], L':', L'\\', 0};
            uint64_t want = (uint64_t)(f->pages_max - f->pages) * 4096;
            ULARGE_INTEGER left;
            uint64_t can = GetDiskFreeSpaceExW(disk, NULL, NULL, &left) && left.QuadPart > DISK_KEEP ? left.QuadPart - DISK_KEEP : 0;
            sum += want < can ? want : can;
        }
        if (!f->next) break;
        pos += f->next;
    }
    return sum;
}

void plat_mem_start_room(uint64_t *room, uint64_t *ram) {
    MEMORYSTATUSEX m;
    int ok = machine(&m);
    *room = ok ? m.ullAvailPageFile + page_files_can_grow() : UINT64_MAX;
    *ram = ok ? m.ullTotalPhys : UINT64_MAX;
}
