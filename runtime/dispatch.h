// From an address of guest code to the C function that stands for it. rt_dispatch (cpu.h) does it for every jump and call
// through a register; the rest here sets up what it reads, and asks.
#pragma once
#include <stdint.h>

#include "cpu.h"

// A module whose code is linked into this program: where the guest has it, and the generator's tables for it.
typedef struct RtModule {
    const char *name;
    uint64_t base, size;
    const uint64_t *addrs;          // the guest addresses at which functions start, ascending
    const LiftedFn *fns;            // the C function of each
    uint64_t count;
    const uint64_t *plt_bound;      // pairs of a GOT slot and the function its PLT stub calls directly (pltdirect.h), or NULL
    uint64_t plt_bound_count;       // pairs
} RtModule;

// The place of a module in the guest's memory. Of a mod's module also the file and its hash; the game's are read from the
// ExeFS folder and have NULL there.
typedef struct RtLayoutEntry { const char *name; uint64_t base, size; const char *file, *sha256; } RtLayoutEntry;

// tools/build_game.py writes these for every build, into modules.c
extern const RtLayoutEntry rt_layout[];
extern const int rt_layout_count;
int rt_linked_modules(RtModule *out, int max);

// The generated code comes in several calling conventions (cpu.h RT_LIFTED_ABI). modules.c refers to a symbol named after the
// one it was compiled for and dispatch.c defines its own, so parts that do not fit together do not link.
#define RT_ABI_NAME_(n) rt_lifted_abi_##n
#define RT_ABI_NAME(n) RT_ABI_NAME_(n)
extern const char RT_ABI_NAME(RT_LIFTED_ABI);

// Makes fn the function at a guest address that belongs to no module: that is how the hooks of patches reach host code. They
// all stand on the patch page (layout.h RT_PATCH_PAGE). Until rt_dispatch_init, also from constructors.
void rt_register_host(uint64_t addr, GuestFn fn);

// Takes the modules, which must stay where they are, and builds the table. Once, before guest threads run; it is not written
// afterwards, so they need no lock. Tables that cannot be right are fatal.
void rt_dispatch_init(const RtModule *mods, int count);

// What a jump to pc would run, NULL for nothing: a LiftedFn inside the modules, else a GuestFn
const void *rt_dispatch_lookup(uint64_t pc);

// From now on fn runs in place of the function that starts at a. For a trace of plugins, before the game's code runs: a PLT
// stub that calls its function directly does not notice. 0 if no function starts there or fn is out of reach.
int rt_dispatch_reroute(uint64_t a, LiftedFn fn);

void rt_plt_check(void);   // logs how many PLT stubs find in their GOT slot what the generator expected; after the load

const char *rt_guest_name(uint64_t pc, char *buf, int size);   // "0x7000001234 (main+0x1234)", or the address alone; buf

typedef struct RtDispatchStats {
    uint64_t lo, hi;                      // the guest addresses the table covers
    uint64_t slots, table_bytes;          // a slot for each instruction there
    uint64_t functions;
} RtDispatchStats;
RtDispatchStats rt_dispatch_stats(void);

void rt_fatal(const char *fmt, ...) __attribute__((noreturn, format(printf, 1, 2)));   // to the log and the player, then exit
