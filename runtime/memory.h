// The guest's memory. An address of the guest is the same address in this process, and all of them lie below 2^39, since a
// message to a service has no more bits for one. The modules, the kernel region and the window of host functions (hostfn.h)
// have fixed places; stack, heap and alias region go where there is room when the program starts.
#pragma once
#include <stddef.h>
#include <stdint.h>

#define RT_ADDRESS_LIMIT (1ull << 39)
#define RT_KERNEL_BASE 0x7010000000ull   // thread-local storage, and objects of ours that the guest reads
#define RT_KERNEL_SIZE 0x10000000ull

typedef struct { uint64_t base, size; } RtRange;
typedef struct {
    RtRange aslr, stack, heap, alias, kernel, hostfn;
    uint64_t pool;                       // how much memory the program may use, in bytes
} RtGuestLayout;

// ---- setting up (memory.c)
void mem_init(void);                     // takes all address ranges, reads the settings on the way
const RtGuestLayout *mem_layout(void);   // pool is 0 before mem_init
// Takes a fixed range before other threads run. If something of the host lies there, the program starts itself again, since
// the next start puts it elsewhere.
void mem_reserve_fixed(uint64_t base, uint64_t size, const char *what);

// ---- the SVCs (memory.c). They return the kernel's result codes.
typedef struct { uint64_t base, size; uint32_t state, attr, perm, ipc, device, pad; } RtMemoryInfo;   // as the guest reads it
uint32_t mem_set_heap_size(uint64_t size, uint64_t *addr);
uint32_t mem_set_permission(uint64_t a, uint64_t n, uint32_t perm);
uint32_t mem_set_attribute(uint64_t a, uint64_t n, uint32_t mask, uint32_t value);
uint32_t mem_map(uint64_t to, uint64_t from, uint64_t n);
uint32_t mem_unmap(uint64_t to, uint64_t from, uint64_t n);
uint32_t mem_query(uint64_t a, RtMemoryInfo *out);
void mem_main_stack(uint64_t at, uint64_t n);                 // for the kernel: memory for it, which counts as a stack
uint32_t mem_map_physical(uint64_t a, uint64_t n);
uint32_t mem_unmap_physical(uint64_t a, uint64_t n);
int mem_info(uint32_t id, uint64_t *out);                     // GetInfo; 0 if the id is not about memory
extern void (*mem_query_hook)(uint64_t a, RtMemoryInfo *r);   // changes what QueryMemory answers, while a plugin starts
extern int mem_plugin_writes;                                 // a mod's plugin runs: see mem_set_permission

int mem_guest_readable(uint64_t a, uint64_t n);               // reading it causes no fault

// ---- the pages behind them (mem_pages.c). The stack, heap and alias regions are watched: the renderer asks which pages the
// CPU wrote, and reads those again.
// The addresses of the pages in a range that were written since the last time, and how many. No more than max: the others
// come the next time. UINT64_MAX if the range is not watched.
uint64_t mem_written_pages(uint64_t addr, uint64_t size, uint64_t *pages, uint64_t max);
uint64_t mem_written_peek(uint64_t addr, uint64_t size, uint64_t *pages, uint64_t max);   // and leaves them written
// A watched block of 2 MiB that nobody writes can be frozen, and need not be asked about any more. The first write to it thaws
// it. 1 if it is frozen now, 0 if it cannot be.
int mem_freeze(uint64_t a);
int mem_frozen(uint64_t a);
void mem_freeze_stats(uint64_t *frozen, uint64_t *freezes, uint64_t *fault_thaws, uint64_t *other_thaws);   // now; since the last call
// Before the operating system or a driver touches guest memory, which would fail where a thread of ours causes a fault that is
// dealt with: mem_thaw for writing (it also keeps the range from freezing for a while), mem_heap_commit for reading.
void mem_thaw(uint64_t a, uint64_t n);
void mem_heap_commit(uint64_t a, uint64_t n);
// TOTK_HEAP_LAZY (Windows): the heap takes memory only where the game touches it.
int mem_heap_lazy(void);
void mem_heap_lazy_stats(uint64_t *faults, uint64_t *ns, uint64_t *committed, uint64_t *size);
uint64_t mem_heap_uncommitted(void);                          // bytes of the heap that take no memory yet

// ---- the kernel region (mem_kernel.c)
void *mem_kernel_alloc(uint64_t size, uint64_t align);        // zeroed; aligned to 64 KiB at most
void mem_kernel_free(void *p, uint64_t size);                 // with the size it was asked for
