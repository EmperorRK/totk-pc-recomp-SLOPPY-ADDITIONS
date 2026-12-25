// Locks and condition variables on Windows (platform.h, "locks"): the system's SRW lock and condition variable, which
// have the size of a pointer, are free when zero and never touch a lock again once its next holder may free it.
#include <windows.h>

#include "platform.h"

_Static_assert(sizeof(PlatMutex) == sizeof(SRWLOCK) && sizeof(PlatCond) == sizeof(CONDITION_VARIABLE), "storage");
static SRWLOCK *srw(PlatMutex *m) { return (SRWLOCK *)m; }
static CONDITION_VARIABLE *cv(PlatCond *c) { return (CONDITION_VARIABLE *)c; }

void plat_mutex_init(PlatMutex *m) { m->p = NULL; }
void plat_mutex_lock(PlatMutex *m) { AcquireSRWLockExclusive(srw(m)); }
void plat_mutex_lock_shared(PlatMutex *m) { AcquireSRWLockShared(srw(m)); }
int plat_mutex_trylock(PlatMutex *m) { return TryAcquireSRWLockExclusive(srw(m)) != 0; }
int plat_mutex_trylock_shared(PlatMutex *m) { return TryAcquireSRWLockShared(srw(m)) != 0; }
void plat_mutex_unlock(PlatMutex *m) { ReleaseSRWLockExclusive(srw(m)); }
void plat_mutex_unlock_shared(PlatMutex *m) { ReleaseSRWLockShared(srw(m)); }

void plat_cond_init(PlatCond *c) { c->p = NULL; }
void plat_cond_wait(PlatCond *c, PlatMutex *m) { SleepConditionVariableSRW(cv(c), srw(m), INFINITE, 0); }
void plat_cond_signal(PlatCond *c) { WakeConditionVariable(cv(c)); }
void plat_cond_broadcast(PlatCond *c) { WakeAllConditionVariable(cv(c)); }

// The system counts this wait in milliseconds: rounded up. A wait longer than it can count (49 days) lasts that long.
int plat_cond_wait_ns(PlatCond *c, PlatMutex *m, uint64_t ns) {
    uint64_t ms = ns / 1000000u + (ns % 1000000u != 0);
    if (SleepConditionVariableSRW(cv(c), srw(m), ms < INFINITE ? (DWORD)ms : INFINITE - 1, 0)) return 1;
    return GetLastError() != ERROR_TIMEOUT;
}
