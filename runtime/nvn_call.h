// How the front end's files define the procs the game calls. Only nvn_*.c include this.
//
// NVN_PROC(nvnX) { body } is a proc: the game's registers are in Cpu *c, a result goes back through ret_x or ret_s. The
// macro puts {name, function} into a section of the program that nvn_table.c walks, so a proc exists by being written.
// The one-line forms below cover the procs that only move a value into or out of an object.
#pragma once
#include "nvn_api.h"

typedef struct { const char *name; GuestFn fn; } NvnProc;
#define NVN_LIST_PROC(proc) \
    __attribute__((used, RT_HOST_SECTION(nvp))) static const NvnProc proc##_entry = {#proc, proc}
#define NVN_PROC(proc)                                                                                                \
    static void proc##_body(Cpu *c);                                                                                  \
    static void proc(Cpu *c) {                                                                                        \
        static uint8_t seen;                                                                                          \
        nvn_count_call(&seen, #proc);                                                                                 \
        proc##_body(c);                                                                                               \
    }                                                                                                                 \
    NVN_LIST_PROC(proc);                                                                                              \
    static void proc##_body(Cpu *c)
void nvn_count_call(uint8_t *seen, const char *name);   // nvn_table.c

#define NVN_LOG(...) do { if (rt_trace & RT_TRACE_GFX) rt_log("nvn: " __VA_ARGS__); } while (0)   // TOTK_TRACE=gfx
#define NVN_LOG_ONCE(...) do { static int said_; if (!__atomic_exchange_n(&said_, 1, __ATOMIC_RELAXED)) rt_log("nvn: " __VA_ARGS__); } while (0)

// ---- arguments
#define ARG_I(n) ((int32_t)arg_x(c, n))
#define ARG_U(n) ((uint32_t)arg_x(c, n))
#define ARG_BOOL(n) ((arg_x(c, n) & 0xff) != 0)   // the upper bits of an NVNboolean's register hold anything
#define ARG_OBJ(T) ((T *)arg_p(c, 0))             // the object the proc is called on

// ---- one-line procs. F is a field of the object T, or an expression of them.
#define NVN_NOP(proc) NVN_PROC(proc) { (void)c; }                       // nothing here depends on it
#define NVN_YES(proc) NVN_PROC(proc) { ret_x(c, 1); }
#define NVN_ZERO(proc) NVN_PROC(proc) { ret_x(c, 0); }
#define NVN_CLEAR(proc, T) NVN_PROC(proc) { memset(ARG_OBJ(T), 0, sizeof(T)); }
#define NVN_SET(proc, T, F) NVN_PROC(proc) { ARG_OBJ(T)->F = ARG_U(1); }           // 32 bits and fewer
#define NVN_SET64(proc, T, F) NVN_PROC(proc) { ARG_OBJ(T)->F = arg_x(c, 1); }
#define NVN_SETP(proc, T, F) NVN_PROC(proc) { ARG_OBJ(T)->F = arg_p(c, 1); }
#define NVN_SETF(proc, T, F) NVN_PROC(proc) { ARG_OBJ(T)->F = arg_s(c, 0); }
#define NVN_SETB(proc, T, F) NVN_PROC(proc) { ARG_OBJ(T)->F = ARG_BOOL(1); }
#define NVN_GET(proc, T, F) NVN_PROC(proc) { ret_x(c, (uint32_t)ARG_OBJ(const T)->F); }
#define NVN_GET64(proc, T, F) NVN_PROC(proc) { ret_x(c, (uint64_t)ARG_OBJ(const T)->F); }
#define NVN_GETP(proc, T, F) NVN_PROC(proc) { ret_x(c, (uintptr_t)ARG_OBJ(const T)->F); }
#define NVN_GETF(proc, T, F) NVN_PROC(proc) { ret_s(c, ARG_OBJ(const T)->F); }
// A query that writes its answer where argument n points.
#define OUT_I(n, v) (*(int32_t *)arg_p(c, n) = (int32_t)(v))
#define OUT_F(n, v) (*(float *)arg_p(c, n) = (v))
