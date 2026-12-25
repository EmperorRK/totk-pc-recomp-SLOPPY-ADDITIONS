// The door to the kernel: rt_svc gets every SVC of the guest and has it served, by its number. What needs the kernel's threads
// is in kernel.c, memory in memory.c, messages to services in ipc.c. The small rest is here.
//
// The game's code holds more SVCs than it ever reaches. One that nobody serves ends the game with its name, the registers and
// the callers, rather than with an answer that would do harm later.
#include <stdio.h>
#include <string.h>

#include "fs.h"
#include "host.h"
#include "input.h"
#include "kernel.h"
#include "platform/platform.h"
#include "vk.h"

#define PROGRAM_ID 0x0100f2c0115b6000ull
#define THIS_PROCESS 0xffff8001u   // the handle that stands for the process that uses it
#define PAGE 0x1000ull

static void *host(uint64_t a) { return (void *)(uintptr_t)a; }

// ---------------------------------------------------------------- the end

// A lazy heap (TOTK_HEAP_LAZY) has pages that the system does not call readable, though reading them is fine
static int readable(uint64_t a, uint64_t n) { return mem_heap_lazy() ? mem_guest_readable(a, n) : plat_mem_readable(a, n); }

// Each function of the guest stores the caller's x29 and its return address, and lets x29 point to the two
void kern_backtrace(const Cpu *c) {
    enum { MOST_FRAMES = 32, LARGEST_STACK = 64 << 20 };
    char where[160];
    rt_logf("  lr %s\n", ldr_describe(c->x[30], where, sizeof where));
    uint64_t frame = c->x[29], last = 0;
    for (int i = 0; i < MOST_FRAMES && frame > last && frame % 8 == 0 && (!last || frame - last <= LARGEST_STACK); i++) {
        if (!readable(frame, 16)) break;
        rt_logf("  guest frame %2d: %s\n", i, ldr_describe(LD64(frame + 8), where, sizeof where));
        last = frame;
        frame = LD64(frame);
    }
}

static const char *name_of(uint32_t number);

static __attribute__((noreturn, cold)) void give_up(const Cpu *c, uint32_t number, uint64_t pc, const char *why) {
    char where[160];
    fflush(stdout);
    rt_logf("FATAL: svc #%#x %s at %s: %s\n", number, name_of(number), ldr_describe(pc, where, sizeof where), why);
    rt_logf("  x0 %#llx x1 %#llx x2 %#llx x3 %#llx\n", (unsigned long long)c->x[0], (unsigned long long)c->x[1], (unsigned long long)c->x[2],
            (unsigned long long)c->x[3]);
    kern_backtrace(c);
    rt_fatal("svc #%#x %s: %s", number, name_of(number), why);
}

// ---------------------------------------------------------------- the SVCs served here

void (*volatile svc_test_exit_hook)(unsigned code);
uint64_t rt_svc_tick_offset;
int (*rt_plugin_svc)(Cpu *c, uint32_t imm, uint64_t pc);
uint32_t (*rt_process_memory)(int unmap, uint64_t dst, uint32_t process, uint64_t src, uint64_t size);

// Each gets its arguments from the registers and puts its results there: x0 the result code, x1 and up the values
typedef void Service(Cpu *c, uint64_t pc);

static void set_heap_size(Cpu *c, uint64_t pc) {   // x1 the size -> x1 the heap's address
    uint64_t at = 0, size = c->x[1];
    c->x[0] = mem_set_heap_size(size, &at);
    if (!c->x[0]) c->x[1] = at;
}

static void set_memory_permission(Cpu *c, uint64_t pc) { c->x[0] = mem_set_permission(c->x[0], c->x[1], (uint32_t)c->x[2]); }
static void set_memory_attribute(Cpu *c, uint64_t pc) {
    c->x[0] = mem_set_attribute(c->x[0], c->x[1], (uint32_t)c->x[2], (uint32_t)c->x[3]);
}
static void map_memory(Cpu *c, uint64_t pc) { c->x[0] = mem_map(c->x[0], c->x[1], c->x[2]); }
static void unmap_memory(Cpu *c, uint64_t pc) { c->x[0] = mem_unmap(c->x[0], c->x[1], c->x[2]); }
static void map_physical_memory(Cpu *c, uint64_t pc) { c->x[0] = mem_map_physical(c->x[0], c->x[1]); }
static void unmap_physical_memory(Cpu *c, uint64_t pc) { c->x[0] = mem_unmap_physical(c->x[0], c->x[1]); }

static void query_memory(Cpu *c, uint64_t pc) {   // x0 where the answer goes, x2 the address -> x1 about its pages, always 0
    RtMemoryInfo info;
    uint64_t to = c->x[0];
    c->x[0] = mem_query(c->x[2], &info);
    if (!c->x[0] && to) memcpy(host(to), &info, sizeof info);
    c->x[1] = 0;
}

// Only a mod's loader asks for these, and only while its plugins start (plugin_init.c)
static void process_memory(Cpu *c, uint64_t pc, int unmap) {   // x0 to, x1 the process, x2 from, x3 the size
    if (!rt_process_memory) give_up(c, unmap ? 0x75 : 0x74, pc, "process memory is mapped only in the plugin service run");
    c->x[0] = rt_process_memory(unmap, c->x[0], (uint32_t)c->x[1], c->x[2], c->x[3]);
}
static void map_process_memory(Cpu *c, uint64_t pc) { process_memory(c, pc, 0); }
static void unmap_process_memory(Cpu *c, uint64_t pc) { process_memory(c, pc, 1); }

static void get_system_tick(Cpu *c, uint64_t pc) { c->x[0] = rt_ticks() + rt_svc_tick_offset; }

static void output_debug_string(Cpu *c, uint64_t pc) {   // x0 the text, x1 its length
    if (c->x[1] > 64 * 1024) give_up(c, 0x27, pc, "a text longer than 64 KiB");
    if (c->x[1]) {
        fflush(stdout);
        rt_log_raw(host(c->x[0]), c->x[1]);
    }
    c->x[0] = 0;
}

static void break_(Cpu *c, uint64_t pc) {   // x0 the reason, x1 information about it, x2 the size of that
    uint32_t result = 0;
    if (c->x[1] && c->x[2] >= sizeof result && readable(c->x[1], sizeof result)) memcpy(&result, host(c->x[1]), sizeof result);
    char where[160];
    rt_log("guest Break reason %#llx result %#x at %s", (unsigned long long)c->x[0], result, ldr_describe(pc, where, sizeof where));
    if (!(c->x[0] >> 31 & 1)) give_up(c, 0x26, pc, "the SDK aborted");
    c->x[0] = 0;   // it only told a debugger about a module
}

static void exit_process(Cpu *c, uint64_t pc) {   // everything is saved as when the player closes the window (gfx_present.c)
    char where[160];
    rt_log("guest ExitProcess at %s; exiting", ldr_describe(pc, where, sizeof where));
    fs_failed_summary();
    fs_save_flush();
    vk_pipeline_save();
    playtime_save();
    input_record_save();
    prof_write();
    fflush(NULL);
    void (*test)(unsigned) = svc_test_exit_hook;
    if (test) test(0);
    else plat_exit(0);
}

// A page where the SDK leaves what a dying program has to say
static uint64_t exception_page(void) {
    static uint64_t page;
    uint64_t now = __atomic_load_n(&page, __ATOMIC_ACQUIRE);
    if (now) return now;
    void *mine = mem_kernel_alloc(PAGE, PAGE);
    if (__atomic_compare_exchange_n(&page, &now, (uint64_t)(uintptr_t)mine, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return page;
    mem_kernel_free(mine, PAGE);   // another thread was first
    return now;
}

static void get_info(Cpu *c, uint64_t pc) {   // x1 what, x2 of which object, x3 a detail -> x1 the value
    uint32_t what = (uint32_t)c->x[1];
    uint64_t value = 0;
    if (!mem_info(what, &value)) switch (what) {
    case 0: value = 0x7; break;                     // the cores the process may use
    case 1: value = 0x0ffffffff0000000; break;      // and the priorities, 28 to 59
    case 8: case 10: break;                         // no debugger, no time without work
    case 11:
        if (!plat_random(&value, sizeof value)) rt_fatal("GetInfo 11: the system has no random numbers");
        break;
    case 18: value = PROGRAM_ID; break;
    case 20: value = exception_page(); break;
    case 23: value = 1; break;                      // it is an application
    case 65001: value = THIS_PROCESS; break;        // of Atmosphère's kernel, for mods' loaders
    default: {
        char why[80];
        snprintf(why, sizeof why, "GetInfo id %u (handle %#x, sub id %#llx)", what, (uint32_t)c->x[2], (unsigned long long)c->x[3]);
        give_up(c, 0x29, pc, why);
    }
    }
    c->x[0] = 0;
    c->x[1] = value;
}

// ---------------------------------------------------------------- by number

// Without a function: kernel.c or ipc.c has it, or nobody. The names are for the message in the last case.
static const struct { const char *name; Service *serve; } services[0x80] = {
    [0x01] = {"SetHeapSize", set_heap_size},
    [0x02] = {"SetMemoryPermission", set_memory_permission},
    [0x03] = {"SetMemoryAttribute", set_memory_attribute},
    [0x04] = {"MapMemory", map_memory},
    [0x05] = {"UnmapMemory", unmap_memory},
    [0x06] = {"QueryMemory", query_memory},
    [0x07] = {"ExitProcess", exit_process},
    [0x13] = {"MapSharedMemory"},
    [0x14] = {"UnmapSharedMemory"},
    [0x15] = {"CreateTransferMemory"},
    [0x1e] = {"GetSystemTick", get_system_tick},
    [0x1f] = {"ConnectToNamedPort"},
    [0x21] = {"SendSyncRequest"},
    [0x22] = {"SendSyncRequestWithUserBuffer"},
    [0x23] = {"SendAsyncRequestWithUserBuffer"},
    [0x26] = {"Break", break_},
    [0x27] = {"OutputDebugString", output_debug_string},
    [0x28] = {"ReturnFromException"},
    [0x29] = {"GetInfo", get_info},
    [0x2a] = {"FlushEntireDataCache"},
    [0x2c] = {"MapPhysicalMemory", map_physical_memory},
    [0x2d] = {"UnmapPhysicalMemory", unmap_physical_memory},
    [0x2f] = {"GetLastThreadInfo"},
    [0x32] = {"SetThreadActivity"},
    [0x33] = {"GetThreadContext3"},
    [0x40] = {"CreateSession"},
    [0x41] = {"AcceptSession"},
    [0x43] = {"ReplyAndReceive"},
    [0x44] = {"ReplyAndReceiveWithUserBuffer"},
    [0x48] = {"MapPhysicalMemoryUnsafe"},
    [0x49] = {"UnmapPhysicalMemoryUnsafe"},
    [0x4b] = {"CreateCodeMemory"},
    [0x50] = {"CreateSharedMemory"},
    [0x51] = {"MapTransferMemory"},
    [0x52] = {"UnmapTransferMemory"},
    [0x70] = {"CreatePort"},
    [0x72] = {"ConnectToPort"},
    [0x74] = {"MapProcessMemory", map_process_memory},
    [0x75] = {"UnmapProcessMemory", unmap_process_memory},
};
enum { SERVICES = sizeof services / sizeof *services };

static const char *name_of(uint32_t number) {
    return number < SERVICES && services[number].name ? services[number].name : "(unknown)";
}

static uint64_t served;   // SVCs so far

RtStats rt_stats(void) {
    return (RtStats){__atomic_load_n(&served, __ATOMIC_RELAXED), kern_threads_created(), hostfn_calls()};
}

// For TOTK_TRACE=svc, and for the start of plugins, which may refuse one. 1 if it is dealt with.
static __attribute__((noinline, cold)) int watched(Cpu *c, uint32_t number, uint64_t pc) {
    if ((rt_trace & RT_TRACE_PLUGIN) && rt_plugin_svc && rt_plugin_svc(c, number, pc)) return 1;
    char where[160];
    if (rt_trace & RT_TRACE_SVC)
        rt_log("svc %#x at %s x0=%#llx x1=%#llx x2=%#llx x3=%#llx", number, ldr_describe(pc, where, sizeof where), (unsigned long long)c->x[0],
               (unsigned long long)c->x[1], (unsigned long long)c->x[2], (unsigned long long)c->x[3]);
    return 0;
}

static void serve(Cpu *c, uint32_t number, uint64_t pc) {
    __atomic_fetch_add(&served, 1, __ATOMIC_RELAXED);
    if (__builtin_expect(rt_trace & (RT_TRACE_SVC | RT_TRACE_PLUGIN), 0) && watched(c, number, pc)) return;
    Service *here = number < SERVICES ? services[number].serve : NULL;
    if (here) here(c, pc);
    else if (!kern_svc(c, number) && !ipc_svc(c, number)) give_up(c, number, pc, "not implemented");
}

void rt_svc(Cpu *c, uint32_t number, uint64_t pc) {
    kern_checkpoint();   // the kernel may give this thread's core to another one here
    void *thread = c->thread;
    if (__builtin_expect(!kern_host_track || !thread, 0)) {
        serve(c, number, pc);
        return;
    }
    // An SVC is a call into the host like that of a host function (hostfn.c call_counted). ExitThread does not come back.
    int *depth = kern_host_depth(thread);
    __atomic_store_n(depth, *depth + 1, __ATOMIC_RELAXED);
    serve(c, number, pc);
    int left = *depth - 1;
    __atomic_store_n(depth, left, __ATOMIC_RELAXED);
    if (__builtin_expect(kern_preempt_pending(thread), 0) && !left) kern_host_left(thread);
}
