// Faults on Windows: the guarded read, the memory hook and the crash report (platform.h, "virtual memory").
//
// Windows asks handlers in this order: the vectored ones, first to last; the handlers in the code on the stack; the
// unhandled-exception filter. `answer` stands at the front, for the faults this program causes on purpose. `own_fault`
// stands last among the vectored ones and reports a fault in this executable, whose code catches nothing. A fault in
// another module may be one it catches itself (drivers do), so that is only reported by `unhandled`.
#include "plat_win.h"
#include <signal.h>
#include <stdlib.h>
#include <string.h>

#include "plat_fault.h"

__asm__(PLAT_PEEK_CODE);

enum { ACCESS_READ = 0, ACCESS_WRITE = 1 };   // what Windows calls them; 8 is executing
static int (*memory_hook)(uint64_t addr);
static int hook_reads;

static LONG CALLBACK answer(EXCEPTION_POINTERS *e) {
    const EXCEPTION_RECORD *r = e->ExceptionRecord;
    if (plat_peek_faulted((uintptr_t)e->ContextRecord->Rip)) {
        e->ContextRecord->Rip = (uintptr_t)plat_peek_failed;
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    if (r->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || r->NumberParameters < 2 || !memory_hook) return EXCEPTION_CONTINUE_SEARCH;
    ULONG_PTR access = r->ExceptionInformation[0];
    if (access != ACCESS_WRITE && !(access == ACCESS_READ && hook_reads)) return EXCEPTION_CONTINUE_SEARCH;
    DWORD kept = GetLastError();   // the interrupted code may be about to ask for it
    int again = memory_hook(r->ExceptionInformation[1]);
    SetLastError(kept);
    return again ? EXCEPTION_CONTINUE_EXECUTION : EXCEPTION_CONTINUE_SEARCH;
}

static void *answering;
__attribute__((constructor)) static void answer_from_start(void) {
    answering = AddVectoredExceptionHandler(1, answer);
    plat_win_stack_guarantee();   // the main thread's
}

// Without it a full stack leaves about one page, and the report of the overflow ends the process on its first line.
void plat_win_stack_guarantee(void) {
    ULONG bytes = 64 << 10;
    SetThreadStackGuarantee(&bytes);
}

void plat_mem_fault_hook(int (*fn)(uint64_t addr)) {
    memory_hook = fn;
    // To the front again, before handlers that libraries added since; at no moment is there none.
    void *before = answering;
    answering = AddVectoredExceptionHandler(1, answer);
    if (before) RemoveVectoredExceptionHandler(before);
}

void plat_mem_fault_reads(int on) { hook_reads = on; }

int plat_mem_read(uint64_t addr, void *out, size_t n) {
    return addr >= 0x10000 && plat_peek(out, (const void *)(uintptr_t)addr, n);   // nothing is ever mapped below: no fault
}

// Counted on neither system: a read that asks the system for nothing has no slow case worth a number.
void plat_mem_read_stats(uint64_t *reads, uint64_t *slow, uint64_t *max_ns, int reset) {
    (void)reset;
    *reads = *slow = *max_ns = 0;
}

// ---- the report
#define CODE_CXX 0xe06d7363u              // what MSVC's throw raises
#define CODE_HEAP 0xc0000374u             // raised by the heap, which then ends the process without asking the filter
#define CODE_PARAMETER 0xc0000417u
static void (*crash_hook)(const PlatCrash *c);

static const char *name_of(DWORD code) {
    switch (code) {
    case EXCEPTION_ACCESS_VIOLATION: return "access violation";
    case EXCEPTION_ILLEGAL_INSTRUCTION: return "illegal instruction";
    case EXCEPTION_INT_DIVIDE_BY_ZERO: return "integer division by zero";
    case EXCEPTION_PRIV_INSTRUCTION: return "privileged instruction";
    case EXCEPTION_STACK_OVERFLOW: return "stack overflow";
    case EXCEPTION_IN_PAGE_ERROR: return "in-page error";
    }
    return NULL;
}

// The module that holds an address: *offset in it, and its name as platform.h gives it (NULL for this executable, "" for
// none). The name is the one a DLL writes into its own export table, because asking the loader takes a lock that a
// stopped thread may hold.
static const char *module_of(uintptr_t pc, uintptr_t *offset) {
    void *base = NULL;
    RtlPcToFileHeader((void *)pc, &base);
    *offset = pc - (uintptr_t)base;
    if (!base) return "";
    if (base == (void *)GetModuleHandleW(NULL)) return NULL;
    const char *image = base;
    const IMAGE_NT_HEADERS64 *head = (const void *)(image + ((const IMAGE_DOS_HEADER *)base)->e_lfanew);
    IMAGE_DATA_DIRECTORY exports = head->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (!exports.Size) return "unnamed module";
    return image + ((const IMAGE_EXPORT_DIRECTORY *)(image + exports.VirtualAddress))->Name;
}

// Adds one return address. Drivers call each other deeply, so only the first FOREIGN frames of other modules are kept and
// the rest counted: that leaves room for the calls of this executable that led there.
static void frame_add(PlatCrash *c, uintptr_t pc, int *foreign) {
    enum { FOREIGN = 12, ROOM = sizeof c->frames / sizeof *c->frames };
    uintptr_t offset;
    const char *module = module_of(pc, &offset);
    if (module && ++*foreign > FOREIGN) c->frames_left_out++;
    else if (c->nframes < ROOM) {
        c->frames[c->nframes] = pc;
        c->frame_module[c->nframes] = module;
        c->frame_offset[c->nframes++] = offset;
    }
}

// Walks a copy of the thread's registers up its stack. A function without unwind data has changed neither the stack nor a
// kept register, and so has a jump to a bad address: its return address is on top. Every step must move up inside the
// stack, which ends the walk on a damaged one.
static void frames_of(const CONTEXT *from, PlatCrash *c) {
    CONTEXT at = *from;
    ULONG_PTR low, high;
    GetCurrentThreadStackLimits(&low, &high);
    int foreign = 0;
    for (int step = 0; step < 256; step++) {
        DWORD64 image, frame, sp = at.Rsp;
        void *data;
        if (sp < low || sp > high - sizeof sp) break;
        RUNTIME_FUNCTION *f = RtlLookupFunctionEntry(at.Rip, &image, NULL);
        if (f) RtlVirtualUnwind(UNW_FLAG_NHANDLER, image, at.Rip, f, &at, &data, &frame, NULL);
        else {
            at.Rsp = sp + sizeof sp;
            if (!plat_mem_read(sp, &at.Rip, sizeof at.Rip)) break;
        }
        if (!at.Rip || at.Rsp <= sp) break;
        frame_add(c, at.Rip, &foreign);
    }
}

// What an MSVC throw carries, from the layout its compiler documents by its <ehdata.h>: parameter 1 the object, 2 its
// ThrowInfo, 3 the image that the ThrowInfo's 32-bit offsets count from. ThrowInfo: at 12 the offset of the list of types
// a catch may name, the thrown one first. The list: a count, then offsets of entries that hold at 4 the offset of a type
// descriptor, whose name begins at 16. A std::exception has its text's address at 8. The heap may be damaged: every
// read is a guarded one.
static int read32(uintptr_t at, uint32_t *v) { return plat_mem_read(at, v, sizeof *v); }

static const char *read_text(uintptr_t from, char *to, size_t room) {
    size_t n = 0;
    while (n + 1 < room && plat_mem_read(from + n, to + n, 1) && to[n]) n++;
    to[n] = 0;
    return n ? to : NULL;
}

static void cxx_thrown(const EXCEPTION_RECORD *r, PlatCrash *c) {
    static char type[128], text[256];   // read by the one report that is written
    if (r->NumberParameters < 4 || r->ExceptionInformation[0] - 0x19930520u > 2) return;   // the versions of this layout
    uintptr_t object = r->ExceptionInformation[1], info = r->ExceptionInformation[2], image = r->ExceptionInformation[3], words;
    uint32_t list, count, entry, descriptor;
    if (!read32(info + 12, &list) || !list || !read32(image + list, &count)) return;
    for (uint32_t i = 0; i < count && i < 64; i++) {
        char base[32];
        if (!read32(image + list + 4 + 4ull * i, &entry) || !read32(image + entry + 4, &descriptor)) return;
        if (!i) c->cxx_type = read_text(image + descriptor + 16, type, sizeof type);
        if (read_text(image + descriptor + 16, base, sizeof base) && !strcmp(base, ".?AVexception@std@@") &&
            plat_mem_read(object + 8, &words, sizeof words))
            c->cxx_what = read_text(words, text, sizeof text);
    }
}

static void report(const EXCEPTION_POINTERS *e, const char *what) {
    const EXCEPTION_RECORD *r = e->ExceptionRecord;
    const CONTEXT *x = e->ContextRecord;
    PlatCrash c = {.what = what, .code = r->ExceptionCode, .rip = x->Rip, .access = -1, .has_regs = 1};
    c.module = module_of(c.rip, &c.offset);
    if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r->NumberParameters >= 2) {
        c.access = (int)r->ExceptionInformation[0];
        c.addr = r->ExceptionInformation[1];
    }
    _Static_assert(offsetof(CONTEXT, R15) - offsetof(CONTEXT, Rax) == sizeof c.gpr - sizeof *c.gpr, "in the encoding's order");
    memcpy(c.gpr, &x->Rax, sizeof c.gpr);
    if (r->ExceptionCode == CODE_CXX) cxx_thrown(r, &c);
    if (r->ExceptionCode != EXCEPTION_STACK_OVERFLOW) frames_of(x, &c);   // the walk needs a stack itself
    crash_hook(&c);
}

static LONG CALLBACK own_fault(EXCEPTION_POINTERS *e) {
    DWORD code = e->ExceptionRecord->ExceptionCode;
    uintptr_t offset;
    if (code == CODE_HEAP) report(e, "heap corruption");
    else if (name_of(code) && !module_of(e->ContextRecord->Rip, &offset)) report(e, name_of(code));
    return EXCEPTION_CONTINUE_SEARCH;
}

static LONG WINAPI unhandled(EXCEPTION_POINTERS *e) {
    DWORD code = e->ExceptionRecord->ExceptionCode;
    const char *what = name_of(code);
    report(e, what ? what : code == CODE_CXX ? "C++ exception" : code == EXCEPTION_BREAKPOINT ? "breakpoint" : "unhandled exception");
    return EXCEPTION_CONTINUE_SEARCH;
}

// The C runtime ends the process by itself after abort() and after a bad argument to one of its functions, without an
// exception. Both tell us first, from inside the call; only this executable's frames say who made it.
__attribute__((noinline)) static void report_call(const char *what, uint32_t code) {
    PlatCrash all = {.access = -1}, c = {.what = what, .code = code, .access = -1};
    CONTEXT here;
    RtlCaptureContext(&here);
    frames_of(&here, &all);   // its first frame is the caller of this function, in the handler below
    for (int i = 1; i < all.nframes; i++)
        if (!all.frame_module[i]) {
            c.frames[c.nframes] = all.frames[i];
            c.frame_offset[c.nframes++] = all.frame_offset[i];
        }
    c.rip = c.frames[0];
    c.offset = c.frame_offset[0];
    crash_hook(&c);
}
static void on_abort(int signal_number) {
    report_call("abort", (uint32_t)signal_number);
    __asm__ volatile("");   // not a tail call: the frame skipped above is this one
}
static void on_parameter(const wchar_t *a, const wchar_t *b, const wchar_t *c, unsigned line, uintptr_t d) {
    (void)a, (void)b, (void)c, (void)line, (void)d;   // empty outside debug builds of the C runtime
    report_call("invalid parameter to a C runtime function", CODE_PARAMETER);
    __asm__ volatile("");
}

void plat_crash_hook(void (*fn)(const PlatCrash *c)) {
    crash_hook = fn;
    AddVectoredExceptionHandler(0, own_fault);
    SetUnhandledExceptionFilter(unhandled);
    signal(SIGABRT, on_abort);
    _set_invalid_parameter_handler(on_parameter);
}

uintptr_t plat_code_start(uintptr_t pc) {
    DWORD64 image;
    const RUNTIME_FUNCTION *f = RtlLookupFunctionEntry(pc, &image, NULL);
    return f && image == (uintptr_t)GetModuleHandleW(NULL) ? image + f->BeginAddress : 0;
}
