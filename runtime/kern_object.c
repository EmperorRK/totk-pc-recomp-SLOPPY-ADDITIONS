// Handles, events, and WaitSynchronization, which waits for any of up to 64 things: events and the ends of threads.
#include <stdlib.h>

#include "kern_int.h"

// ---------------------------------------------------------------- the handle table

enum { FIRST_HANDLE = 0x1001, HANDLES = 4095 };
static struct { int kind; void *object; } table[HANDLES];
static uint32_t maybe_free;   // none before it is

uint32_t handle_new(int kind, void *object) {
    while (maybe_free < HANDLES && table[maybe_free].kind) maybe_free++;
    if (maybe_free == HANDLES) rt_fatal("kernel: handle table full (%d handles)", HANDLES);
    table[maybe_free].kind = kind;
    table[maybe_free].object = object;
    return FIRST_HANDLE + maybe_free++;
}

static int kind_of(uint32_t handle) { return handle - FIRST_HANDLE < HANDLES ? table[handle - FIRST_HANDLE].kind : NO_OBJECT; }

void *handle_get(uint32_t handle, int kind) {
    return kind_of(handle) == kind ? table[handle - FIRST_HANDLE].object : NULL;
}

RtThread *thread_get(uint32_t handle) {
    RtThread *t = handle == KERN_H_CURRENT_THREAD ? kern_self : handle_get(handle, A_THREAD);
    if (!t) rt_log("kernel: invalid handle %#x (want a thread)", handle);
    return t;
}

static void event_release(Object *event) {
    if (!--event->references) free(event);
}

uint32_t handle_close(uint32_t handle) {
    kern_lock();
    int kind = kind_of(handle);
    void *object = handle_get(handle, kind);
    if (kind) {
        uint32_t i = handle - FIRST_HANDLE;
        table[i].kind = NO_OBJECT;
        if (i < maybe_free) maybe_free = i;
    }
    if (kind == A_THREAD) thread_release(object);
    else if (kind == READABLE_END || kind == WRITABLE_END) event_release(object);
    kern_unlock();
    if (kind == KERN_SESSION || kind == KERN_TMEM) ipc_handle_closed(kind, object);
    return kind ? DONE : NO_SUCH_HANDLE;
}

// For host services (ipc.c)
uint32_t kern_handle_new(int kind, void *object) {
    if (kind != KERN_SESSION && kind != KERN_TMEM) rt_fatal("kern_handle_new: kind %d", kind);
    kern_lock();
    uint32_t handle = handle_new(kind, object);
    kern_unlock();
    return handle;
}
void *kern_handle_get(uint32_t handle, int kind) {
    kern_lock();
    void *object = handle_get(handle, kind);
    kern_unlock();
    return object;
}
void kern_handle_close(uint32_t handle) {
    if (handle_close(handle)) rt_fatal("kern_handle_close(%#x): bad handle", handle);
}

int kern_thread_state(uint32_t handle) {
    kern_lock();
    RtThread *t = handle_get(handle, A_THREAD);
    int state = !t ? -1 : t->ended ? KERN_THREAD_EXITED : t->wait.kind;
    kern_unlock();
    return state;
}

// ---------------------------------------------------------------- events

// Every thread that waits for the object goes on, even if the signal is taken back before it runs
void object_signal(Object *o) {
    o->signaled = 1;
    for (RtThread *t = wait_first(KERN_WAIT_SYNC), *next; t; t = next) {
        next = t->wait.next;
        for (int i = 0; i < t->wait.count; i++)
            if (t->wait.objects[i] == o) {
                t->wait.index = i;
                wait_end(t, DONE);
                break;
            }
    }
}

uint32_t event_new(uint32_t *readable) {
    Object *event = calloc(1, sizeof *event);
    if (!event) rt_fatal("kernel: no memory for an event");
    kern_lock();
    event->references = readable ? 2 : 1;
    uint32_t writable = handle_new(WRITABLE_END, event);
    if (readable) *readable = handle_new(READABLE_END, event);
    kern_unlock();
    return writable;
}

uint32_t event_change(uint32_t handle, uint32_t number) {
    enum { SIGNAL = 0x11, CLEAR = 0x12, RESET = 0x17 };   // RESET says whether there was something to clear
    kern_lock();
    Object *event = number == RESET ? NULL : handle_get(handle, WRITABLE_END);
    if (!event && number != SIGNAL) event = handle_get(handle, READABLE_END);
    uint32_t result = DONE;
    if (!event) result = number == RESET && kind_of(handle) == A_THREAD ? NOT_IN_THIS_STATE : NO_SUCH_HANDLE;
    else if (number == SIGNAL) object_signal(event);
    else if (number == RESET && !event->signaled) result = NOT_IN_THIS_STATE;
    else event->signaled = 0;
    kern_unlock();
    if (result == NO_SUCH_HANDLE) rt_log("kernel: event svc %#x: invalid handle %#x", number, handle);
    return result;
}

static Object *writable_event(uint32_t handle, const char *caller) {
    Object *event = handle_get(handle, WRITABLE_END);
    if (!event) rt_fatal("%s: %#x is not a writable event handle", caller, handle);
    return event;
}

uint32_t kern_event_new(void) { return event_new(NULL); }

uint32_t kern_event_readable(uint32_t writable) {   // one more handle each time, as a service sends it to its client
    kern_lock();
    Object *event = writable_event(writable, "kern_event_readable");
    event->references++;
    uint32_t handle = handle_new(READABLE_END, event);
    kern_unlock();
    return handle;
}

void kern_event_signal(uint32_t writable) {
    kern_lock();
    object_signal(writable_event(writable, "kern_event_signal"));
    kern_unlock();
}

// ---------------------------------------------------------------- WaitSynchronization

enum { MOST_OBJECTS = 64 };

uint32_t synchronize(RtThread *t, const uint32_t *handles, int count, int64_t ns, int *index) {
    *index = 0;
    if (count < 0 || count > MOST_OBJECTS || (count && !handles)) return NOT_IN_THIS_STATE;
    Object *objects[MOST_OBJECTS];
    int signaled = -1;
    kern_lock();
    for (int i = 0; i < count; i++) {
        RtThread *thread = handles[i] == KERN_H_CURRENT_THREAD ? t : handle_get(handles[i], A_THREAD);
        objects[i] = thread ? &thread->object : handle_get(handles[i], READABLE_END);
        if (!objects[i]) {
            kern_unlock();
            return NO_SUCH_HANDLE;
        }
        if (signaled < 0 && objects[i]->signaled) signaled = i;
    }
    // The order is the kernel's. In particular, a wait that ends at once leaves a cancellation for the next one.
    uint32_t result = DONE;
    if (signaled >= 0) *index = signaled;
    else if (!ns) result = TIMED_OUT;
    else if (t->cancelled) {
        t->cancelled = 0;
        result = CANCELLED;
    } else {
        for (int i = 0; i < count; i++) objects[i]->references++;   // their handles may be closed meanwhile
        t->wait.objects = objects;
        t->wait.count = count;
        t->wait.index = count ? (int)handles[0] : 0;   // for the trace, until there is an index
        result = wait_begin(t, KERN_WAIT_SYNC, 0, ns);
        if (!result) *index = t->wait.index;
        for (int i = 0; i < count; i++) {
            // A thread's object is a part of the thread
            RtThread *thread = objects[i]->is_thread ? (RtThread *)((char *)objects[i] - offsetof(RtThread, object)) : NULL;
            if (thread) thread_release(thread);
            else event_release(objects[i]);
        }
    }
    if (TRACING) trace_count_sync(signaled < 0 && ns);
    kern_unlock();
    return result;
}

uint32_t synchronize_cancel(uint32_t thread) {
    kern_lock();
    RtThread *t = thread_get(thread);
    if (t && t->wait.kind == KERN_WAIT_SYNC) wait_end(t, CANCELLED);
    else if (t) t->cancelled = 1;
    kern_unlock();
    return t ? DONE : NO_SUCH_HANDLE;
}

// ---------------------------------------------------------------- the SDK's system events, signalled by host services

// The guest gives a service of ours a system event, an object in its memory. The SDK makes the kernel's event for it, and we keep
// the handle of its writable end, so that any thread can signal it later. The game may destroy such an event and attach it anew;
// the amiibo code does so before each search. Destroying clears the state byte first and closes the handles after that. So while
// that byte is set, seen with the lock, the handle is good.
enum { STATE_BYTE = 0x28, MOST_ATTACHED = 512 };
static struct { uint64_t event; uint32_t writable; } attached[MOST_ATTACHED];
static int attached_count;

static int find_attached(uint64_t event) {   // locked
    int i = 0;
    while (i < attached_count && attached[i].event != event) i++;
    return i;
}
static int exists(uint64_t event) { return __atomic_load_n((uint8_t *)(uintptr_t)(event + STATE_BYTE), __ATOMIC_ACQUIRE) != 0; }

static int is_attached(uint64_t event) {
    kern_lock();
    int is = find_attached(event) < attached_count;
    kern_unlock();
    return is;
}

void kern_bind_system_event(Cpu *c, uint64_t event, int autoclear) {
    if (is_attached(event) && exists(event)) return;
    if (!kern_self || !c) rt_fatal("kern_bind_system_event(%#llx) on a host thread", (unsigned long long)event);
    uint64_t create = ldr_symbol("_ZN2nn2os17CreateSystemEventEPNS0_15SystemEventTypeENS0_14EventClearModeEb");
    uint64_t writable_end = ldr_symbol("_ZN2nn2os30GetWritableHandleOfSystemEventEPKNS0_15SystemEventTypeE");
    if (!create || !writable_end) rt_fatal("kern_bind_system_event: the SDK's system event functions are not loaded");
    uint32_t result = (uint32_t)rt_call(c, create, 3, event, (uint64_t)!!autoclear, (uint64_t)1);
    if (result) rt_fatal("kern_bind_system_event: CreateSystemEvent(%#llx) failed %#x", (unsigned long long)event, result);
    uint32_t writable = (uint32_t)rt_call(c, writable_end, 1, event);
    kern_lock();
    int i = find_attached(event);
    if (i == MOST_ATTACHED) rt_fatal("kern_bind_system_event: more than %d system events", MOST_ATTACHED);
    if (i == attached_count) attached_count++;
    attached[i].event = event;
    attached[i].writable = writable;
    kern_unlock();
}

void kern_signal_system_event(uint64_t event) {
    if (!is_attached(event)) kern_bind_system_event(kern_cpu(), event, 0);
    kern_lock();
    if (exists(event)) object_signal(writable_event(attached[find_attached(event)].writable, "kern_signal_system_event"));
    kern_unlock();
}

int kern_signal_bound_system_event(uint64_t event) {
    kern_lock();
    int i = find_attached(event);
    Object *o = i < attached_count && exists(event) ? handle_get(attached[i].writable, WRITABLE_END) : NULL;
    if (o) object_signal(o);
    kern_unlock();
    return o != NULL;
}
