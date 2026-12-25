// The thread calls that are the same on every system (platform.h, "threads").
#include "platform.h"

PlatThread *plat_thread_new(PlatThreadFn fn, void *arg, const char *name) { return plat_thread_new_ex(fn, arg, name, 0); }

int plat_thread_spawn(PlatThreadFn fn, void *arg, const char *name, size_t stack) {
    PlatThread *t = plat_thread_new_ex(fn, arg, name, stack);
    if (!t) return 0;
    plat_thread_detach(t);
    return 1;
}
