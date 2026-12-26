// Host functions: C functions of ours that the guest calls. Each has an address in a window of guest addresses where nothing
// is mapped, 16 bytes from the next, and the loader writes that address where a module refers to the function's name.
//
// A host function runs on the guest's thread and finds its arguments in the registers, as in the ARM64 calling convention. It
// may change x0-x18, v0-v7 and v16-v31, not x19-x29, sp, v8-v15 and tpidr. c->pc is its own address when it starts.
#pragma once
#include <string.h>

#include "cpu.h"

#define RT_HOSTFN_BASE 0x7020000000ull
#define RT_HOSTFN_SIZE 0x100000ull
#define RT_RET_HOST 0x70200ff000ull   // in the window: x30 of guest code that host code called (rt_call)

// Arguments 0 to 7 are in registers, the others on the stack; a real number has its own registers
static inline uint64_t arg_x(const Cpu *c, int i) { return i < 8 ? c->x[i] : LD64(c->sp + 8 * (uint64_t)(i - 8)); }
static inline void *arg_p(const Cpu *c, int i) { return (void *)(uintptr_t)arg_x(c, i); }
static inline float arg_s(const Cpu *c, int i) {
    float value;
    memcpy(&value, &c->v[i], sizeof value);
    return value;
}
static inline double arg_d(const Cpu *c, int i) {
    double value;
    memcpy(&value, &c->v[i], sizeof value);
    return value;
}
// Results: a real number clears the rest of its register
static inline void ret_x(Cpu *c, uint64_t value) { c->x[0] = value; }
static inline void ret_s(Cpu *c, float value) {
    c->v[0] = 0;
    memcpy(&c->v[0], &value, sizeof value);
}
static inline void ret_d(Cpu *c, double value) {
    c->v[0] = 0;
    memcpy(&c->v[0], &value, sizeof value);
}

// HOST_OVERRIDE(name, fn); at file scope puts fn in place of a function of the guest: every reference to the name goes to it.
// HOST_OBSERVER(name, fn); puts it before one: calls through the PLT go to fn, which calls the function by rt_original.
// The entries of all files meet in one section of the program, which hostfn.c reads. Windows linkers sort the parts of a
// section by what follows the $, so its two ends are $a and $z there; ELF linkers name the ends themselves.
typedef struct { const char *name; GuestFn fn; } RtHostEntry;
#ifdef _WIN32
#define RT_HOST_SECTION(kind) section("." #kind "$m")
#else
#define RT_HOST_SECTION(kind) section("totk_" #kind)
#endif
#define RT_CAT2(a, b) a##b
#define RT_CAT(a, b) RT_CAT2(a, b)
#define RT_HOST_ENTRY(kind, sym, fn) \
    __attribute__((used, RT_HOST_SECTION(kind))) static const RtHostEntry RT_CAT(rt_##kind##_, __COUNTER__) = {sym, fn}
#define HOST_OVERRIDE(sym, fn) RT_HOST_ENTRY(ovr, sym, fn)
#define HOST_OBSERVER(sym, fn) RT_HOST_ENTRY(obs, sym, fn)

void hostfn_add_override(const char *name, GuestFn fn);   // one more, for a probe; before ldr_load
GuestFn hostfn_override(const char *name);                // of this name, or NULL
GuestFn hostfn_observer(const char *name);
int hostfn_table_size(int observers);                     // how many overrides (0) or observers (1) are linked
const char *hostfn_table_name(int observers, int i);      // NULL past the last

// The address of a host function, the same one for the same name and function. The name must stay. Until hostfn_seal, which
// builds the dispatcher's table and is called by the first rt_call at the latest.
uint64_t hostfn_register(const char *name, GuestFn fn);
void hostfn_seal(void);
const void *hostfn_code(uint64_t addr);                   // what a jump to an address in the window runs, NULL for nothing
const char *hostfn_name(uint64_t addr);                   // the name registered at an address, or NULL
const char *hostfn_name_of_code(uintptr_t fn);            // the name of the host function whose code starts at fn, or NULL

// Calls guest code from the host with up to 8 arguments, each cast to uint64_t, and returns x0. Leaves x30 and pc as they
// were, and uses the guest's stack at sp.
uint64_t rt_call(Cpu *c, uint64_t fn, int n, ...);
// In an observer: calls the function it stands before, with the registers as they are, and returns x0. Before anything that
// changes c->pc; rt_call does not.
uint64_t rt_original(Cpu *c);

void hostfn_enter(Cpu *c);                                // runs the host function at c->pc (dispatch.c)

void hostfn_count(int on);                                // count the calls, for probes; TOTK_TRACE=host does too
uint64_t hostfn_calls(void);                              // counted so far
void hostfn_report(void);                                 // logs them by function
