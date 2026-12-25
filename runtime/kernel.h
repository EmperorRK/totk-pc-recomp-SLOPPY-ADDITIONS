// What svc.c, the kernel and its probe share, and the hooks for the start of mod plugins.
#pragma once
#include "host.h"

// Result codes the guest gets, as numbers for host code that calls an SVC itself
#define KERN_R_BAD_HANDLE 0xe401u
#define KERN_R_TIMEOUT 0xea01u
#define KERN_R_CANCELLED 0xec01u
#define KERN_R_BAD_STATE 0xfa01u
#define KERN_R_INVALID_ENUM 0xf001u

#define KERN_H_CURRENT_THREAD 0xffff8000u   // the handle that stands for the thread that uses it
#define KERN_WAITERS_BIT 0x40000000u        // in a mutex of the SDK: others wait for it

uint64_t kern_threads_created(void);
void kern_backtrace(const Cpu *c);          // the guest functions that called each other, to the log (svc.c)

// ---- nn::os functions the kernel replaces (kern_fiber.c)
#define KERN_SYM_INITIALIZE_FIBER "_ZN2nn2os15InitializeFiberEPNS0_9FiberTypeEPFS2_PvES3_S3_mi"
#define KERN_SYM_FINALIZE_FIBER "_ZN2nn2os13FinalizeFiberEPNS0_9FiberTypeE"
#define KERN_SYM_SWITCH_TO_FIBER "_ZN2nn2os13SwitchToFiberEPNS0_9FiberTypeE"
#define KERN_SYM_GET_CURRENT_FIBER "_ZN2nn2os15GetCurrentFiberEv"
void kern_fiber_initialize(Cpu *c);
void kern_fiber_finalize(Cpu *c);
void kern_fiber_switch(Cpu *c);
void kern_fiber_current(Cpu *c);

// ---- for probes and tests
enum { KERN_WAIT_NONE, KERN_WAIT_LOCK, KERN_WAIT_CONDVAR, KERN_WAIT_ADDRESS, KERN_WAIT_SYNC, KERN_THREAD_EXITED = 100 };
int kern_thread_state(uint32_t handle);                       // one of these, -1 for a wrong handle
void kern_core_stats(int *held_now, int *held_most);          // how many of the three cores
void kern_core_stats_reset(void);
extern void (*volatile svc_test_exit_hook)(unsigned code);    // instead of the end of the program at ExitProcess

// ---- while a mod plugin starts (plugin_init.c)
extern uint64_t rt_svc_tick_offset;                           // added to GetSystemTick
extern int (*rt_plugin_svc)(Cpu *c, uint32_t number, uint64_t pc);   // sees each SVC first, with RT_TRACE_PLUGIN. 1: refused,
                                                              // and x0 has the result
extern uint32_t (*rt_process_memory)(int unmap, uint64_t to, uint32_t process, uint64_t from, uint64_t size);   // Map- and
                                                              // UnmapProcessMemory
