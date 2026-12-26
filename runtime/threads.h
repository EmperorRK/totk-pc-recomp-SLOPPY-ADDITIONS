// Guest threads and what they wait for, as the rest of the runtime uses them. The kernel behind it: kern_int.h.
//
// A guest thread is a thread of the host that runs guest code while it holds one of three cores. "Any thread" below includes
// threads of the host that the guest knows nothing of.
#pragma once
#include <stdint.h>

#include "cpu.h"

typedef struct RtThread RtThread;
Cpu *kern_cpu(void);                                       // the registers of the calling guest thread, NULL on others
uint64_t kern_now_ns(void);                                // a clock that only goes forward
extern uint64_t rt_guest_start_ns;                         // when the guest began (boot.c), 0 before

// ---- the main thread
void kern_run_on_guest_main(void (*fn)(Cpu *c));           // starts it, runs fn on it, and returns when it has ended
uint32_t kern_main_thread(Cpu **cpu);                      // its handle, called on it; the first call makes the caller into it

// ---- cores. Around a wait in the host that others should not suffer from (kern_core.c):
//     int away = kern_core_away();  ...  kern_core_back(&away);
int kern_core_away(void);
void kern_core_back(int *away);
void kern_checkpoint(void);                                // at every SVC and indirect call: gives way if another wants the core

// For hostfn.c, svc.c and dispatch.c, which are called too often to ask the kernel. An RtThread begins with two ints: whether
// another thread wants its core, and how many host calls and SVCs it is in, which is counted if kern_host_track is set.
extern int kern_host_track;
static inline int kern_preempt_pending(const void *thread) { return __atomic_load_n((const int *)thread, __ATOMIC_RELAXED); }
static inline int *kern_host_depth(void *thread) { return (int *)thread + 1; }
void kern_host_left(void *thread);                         // it is out of the last one, and another thread wants its core

// ---- handles and events for host services
enum { KERN_SESSION = 4, KERN_TMEM = 5 };                  // the kinds of handles that belong to ipc.c
uint32_t kern_handle_new(int kind, void *object);
void *kern_handle_get(uint32_t handle, int kind);          // NULL if it is not one of that kind
void kern_handle_close(uint32_t handle);                   // fatal if there is no such handle
uint32_t kern_event_new(void);                             // its writable end
uint32_t kern_event_readable(uint32_t writable);           // a new handle for the other end
void kern_event_signal(uint32_t writable);                 // any thread
// nn::os::SystemEventType objects of the guest, by their address
void kern_bind_system_event(Cpu *c, uint64_t event, int autoclear);   // makes it one, on a guest thread
void kern_signal_system_event(uint64_t event);             // any thread, or a guest thread if it is not bound yet
int kern_signal_bound_system_event(uint64_t event);        // any thread; 0 if it is not bound, or the guest destroyed it

int kern_svc(Cpu *c, uint32_t number);                     // 1 if it is one of the kernel's (kernel.c)

// ---- for developers and crash reports
void kern_present(uint64_t frame);                         // at every present, on the thread that does it: writes what is due to the log
void kern_free_cores_note(void);                           // says so if TOTK_FREE_CORES is on
int kern_guest_tids(uint32_t *ids, int most);              // the host's numbers of the guest threads
void kern_chain_cpu(uint64_t *main_ns, uint64_t *workers_ns);   // processor time since the last call: the main thread; all others
                                                           // that do not draw
