// The start of the game's graphics, up to its first NVN call: the memory it offers the driver (nv), the console's one
// display with one layer and its window (nn::vi), and the loader that hands out NVN's functions.
//
// Our renderer needs none of that memory. The display, the layer and the window are only addresses for the game to pass
// around; what is drawn goes to the window of gfx_window_start.
#include <stdatomic.h>

#include "gfx.h"
#include "host.h"
#include "platform/platform.h"

// ---- memory for the driver, written down for whoever wants to know (ov_nv_state)
static OvNvState offered;
static PlatMutex writing = PLAT_MUTEX_INIT;
const OvNvState *ov_nv_state(void) { return &offered; }

static void write_down(OvNvAllocator *to, const Cpu *c) {
    plat_mutex_lock(&writing);
    to->alloc = arg_x(c, 0);
    to->free = arg_x(c, 1);
    to->realloc = arg_x(c, 2);
    to->user = arg_x(c, 3);
    plat_mutex_unlock(&writing);
}
// void Set...Allocator(void *(*)(size, alignment, user), void (*)(address, user), void *(*)(address, size, user), void *user)
static void graphics_allocator(Cpu *c) { write_down(&offered.graphics, c); }
static void devtools_allocator(Cpu *c) { write_down(&offered.devtools, c); }

// void InitializeGraphics(void *, size_t)
static void graphics_memory(Cpu *c) {
    const unsigned long long at = arg_x(c, 0), size = arg_x(c, 1);
    if (!at || !size) rt_fatal("nv::InitializeGraphics: %#llx bytes at %#llx are no memory for graphics", size, at);
    plat_mutex_lock(&writing);
    offered.memory = at;
    offered.memory_size = size;
    offered.initialized = 1;
    plat_mutex_unlock(&writing);
    rt_log("nv: the game offers %#llx bytes at %#llx", size, at);
}

// ---- nn::vi. Each thing is some zeroed memory of its own, in case the SDK looks into it.
typedef struct { _Alignas(16) uint8_t zero[64]; } Thing;
enum { DISPLAY, LAYER, WINDOW, THINGS, NOTHING = -1 };
enum { INVALID = 0xf601 };
static _Atomic(Thing *) things;                  // NULL before Initialize

static void make_things(void *unused) {
    (void)unused;
    atomic_store(&things, mem_kernel_alloc(THINGS * sizeof(Thing), _Alignof(Thing)));
}
static void vi_initialize(Cpu *c) {
    static PlatOnce once = PLAT_ONCE_INIT;
    (void)c;
    plat_once(&once, make_things, NULL);
}

// 1 when the call can be answered: it says where the answer goes, and its second argument is what it has to be.
static int vi_ready(Cpu *c, int second) {
    const Thing *t = atomic_load(&things);
    const int ok = t && arg_x(c, 0) && (second == NOTHING || arg_p(c, 1) == &t[second]);
    ret_x(c, ok ? 0 : INVALID);
    return ok;
}
static void vi_give(Cpu *c, int what, int second) {
    const uint64_t to = arg_x(c, 0);
    if (vi_ready(c, second)) ST64(to, (uint64_t)(uintptr_t)&atomic_load(&things)[what]);
}
static void vi_display(Cpu *c) { vi_give(c, DISPLAY, NOTHING); }   // Result OpenDefaultDisplay(Display **)
static void vi_layer(Cpu *c) { vi_give(c, LAYER, DISPLAY); }       // Result CreateLayer(Layer **, Display *)
static void vi_window(Cpu *c) { vi_give(c, WINDOW, LAYER); }       // Result GetNativeWindow(void **, Layer *)

// Result GetDisplayVsyncEvent(os::SystemEventType *, Display *): an event that fires at every refresh and clears itself
static void vi_vsync(Cpu *c) {
    const uint64_t event = arg_x(c, 0);
    if (!vi_ready(c, DISPLAY)) return;
    kern_bind_system_event(c, event, 1);
    gfx_vsync_bind(event);
    ret_x(c, 0);                                 // the binding runs code of the game
}

// ---- NVN
// void *nvnBootstrapLoader(const char *name): 0 for a function we do not have. `--boot` is over at the first call.
static void nvn_loader(Cpu *c) {
    static atomic_flag called = ATOMIC_FLAG_INIT;
    const char *name = arg_p(c, 0);
    if (rt_config()->boot && !atomic_flag_test_and_set(&called)) rt_boot_event("nvn", c, name ? name : "(null)");
    ret_x(c, nvn_proc_address(name));
}

// NVN's functions get their addresses before rt_boot, which closes the list of host functions.
__attribute__((constructor)) static void list_nvn(void) { nvn_procs_register(); }

HOST_OVERRIDE("_ZN2nv20SetGraphicsAllocatorEPFPvmmS0_EPFvS0_S0_EPFS0_S0_mS0_ES0_", graphics_allocator);
HOST_OVERRIDE("_ZN2nv28SetGraphicsDevtoolsAllocatorEPFPvmmS0_EPFvS0_S0_EPFS0_S0_mS0_ES0_", devtools_allocator);
HOST_OVERRIDE("_ZN2nv18InitializeGraphicsEPvm", graphics_memory);
HOST_OVERRIDE("_ZN2nn2vi10InitializeEv", vi_initialize);
HOST_OVERRIDE("_ZN2nn2vi18OpenDefaultDisplayEPPNS0_7DisplayE", vi_display);
HOST_OVERRIDE("_ZN2nn2vi11CreateLayerEPPNS0_5LayerEPNS0_7DisplayE", vi_layer);
HOST_OVERRIDE("_ZN2nn2vi15GetNativeWindowEPPvPNS0_5LayerE", vi_window);
HOST_OVERRIDE("_ZN2nn2vi20GetDisplayVsyncEventEPNS_2os15SystemEventTypeEPNS0_7DisplayE", vi_vsync);
HOST_OVERRIDE("nvnBootstrapLoader", nvn_loader);
