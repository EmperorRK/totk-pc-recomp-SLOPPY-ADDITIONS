// Our own C functions in place of lifted ones: the tables recomp/replace.py generates and their run-time side
// (replace.c, replace_check.c). The guide is docs/native-functions.md.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "cpu.h"
#include "native.h"

typedef struct RtReplace {
    const char *name, *module;       // our C function; the module of the guest function
    uint64_t addr, offset;           // the guest function: absolute, and in its module
    int set;                         // its patch set (patches.h)
    LiftedFn lifted;                 // fr_<addr>, the whole lifted function
    GuestFn ours;                    // rc_<addr>, the call of our function
    const int16_t *conflicts;        // the sets that patch the function or one it calls: while one is on, ours steps aside
    int nconflicts;
    const char *unchecked;           // why TOTK_REPLACE_CHECK leaves it alone, or NULL
    struct { uint8_t nx, xbytes, nv, vbytes; uint16_t stack; } shape;   // the result registers the caller reads, and
                                                                        // the bytes of arguments on its stack
} RtReplace;
typedef struct { uint64_t addr; LiftedFn fn; } RtReplaceCopy;         // a lifted function's checked copy, by address
typedef struct { uint64_t addr; const char *why; } RtReplaceMissing;  // a function reached that has none, by address

// The generated replace.c, on: its rt_replace_on. Without one, no replacements (replace.c)
const RtReplace *rt_replace_table(int *n, uint8_t **on);
const RtReplaceCopy *rt_replace_copies(int *n);       // with gen.py --replace-check only
const RtReplaceMissing *rt_replace_missing(int *n);
const char *rt_replace_unseen(int i);                 // build_game.py: why the writes of replacement i cannot be seen, or NULL

// What f_<addr> tests before every call: 0 lifted, 1 ours, 2 both (the check)
enum { RT_REPLACE_LIFTED, RT_REPLACE_OURS, RT_REPLACE_BOTH };
extern uint8_t rt_replace_on[];

// More than 0 while everything the thread calls runs lifted (rt_replace_lifted).
#define RT_REPLACE_DEPTH(c) ((c)->replace_depth)

// In a bridge: anything but a plain call of our function
#define RT_REPLACE_OTHER(c, n) ((rt_replace_on[n] != RT_REPLACE_OURS) | (RT_REPLACE_DEPTH(c) != 0))
void rt_replace_other(Cpu *c, int n);

// The lifted function at the guest address fn, and lifted versions of all it calls, with the registers as they stand: what
// a replacement calls when it wants the original's answer. fn need not be replaced. rt_replace_lifted_x is rt_call so.
void rt_replace_lifted(Cpu *c, uint64_t fn);
uint64_t rt_replace_lifted_x(Cpu *c, uint64_t fn, int n, ...);

// replace_check.c, in builds with gen.py --replace-check
typedef struct { uint64_t calls, compared, different, unstable, skipped; } RtReplaceStats;
extern void (*rt_replace_check)(Cpu *c, int n);       // runs both; NULL without the checker
extern LiftedFn rt_replace_call;                      // rt_dispatch, or the checker's for calls back into the game
extern void (*rt_replace_check_start)(void);
RtReplaceStats rt_replace_stats(int n);

// ---- argument and result registers of a bridge
static inline float ra_f32(const Cpu *c, int n) { float f; memcpy(&f, &c->v[n], sizeof f); return f; }
static inline double ra_f64(const Cpu *c, int n) { double f; memcpy(&f, &c->v[n], sizeof f); return f; }
static inline nv128 ra_v128(const Cpu *c, int n) { nv128 v; memcpy(&v, &c->v[n], sizeof v); return v; }
#define RA_STACK(c, off, type) (*(const type *)memcpy(&(type){0}, (const void *)(uintptr_t)((c)->sp + (off)), sizeof(type)))
// A write of an S or D register clears the rest of its V register
static inline void rr_f32(Cpu *c, int n, float f) { __uint128_t v = 0; memcpy(&v, &f, sizeof f); c->v[n] = v; }
static inline void rr_f64(Cpu *c, int n, double f) { __uint128_t v = 0; memcpy(&v, &f, sizeof f); c->v[n] = v; }
static inline void rr_v128(Cpu *c, int n, nv128 f) { memcpy(&c->v[n], &f, sizeof f); }
