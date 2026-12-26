// runtime/ov_gfx.c: the calls of the game before its first NVN call.
#include "gfx.h"
#include "system_host.h"
#include MODULE

static uint64_t vsync;
void gfx_vsync_bind(uint64_t e) { vsync = e; HAPPENED("vsync "); }
static int listed;
void nvn_procs_register(void) { listed++; }
uint64_t nvn_proc_address(const char *name) { return name && !strcmp(name, "nvnDeviceInitialize") ? 0x1230 : 0; }

int main(void) {
    SAME(listed, 1);
#define ALLOCATOR(kind) "_ZN2nv" kind "EPFPvmmS0_EPFvS0_S0_EPFS0_S0_mS0_ES0_"
    CALL(ALLOCATOR("20SetGraphicsAllocator"), 1, 2, 3, 4);
    CALL(ALLOCATOR("28SetGraphicsDevtoolsAllocator"), 5, 6, 7, 8);
    const OvNvState *s = ov_nv_state();
    CHECK(s->graphics.alloc == 1 && s->graphics.free == 2 && s->graphics.realloc == 3 && s->graphics.user == 4, "the graphics allocator");
    CHECK(s->devtools.alloc == 5 && s->devtools.free == 6 && s->devtools.realloc == 7 && s->devtools.user == 8, "the devtools allocator");
#define MEMORY "_ZN2nv18InitializeGraphicsEPvm"
    CHECK(FATAL(CALL(MEMORY, 0, 5)) && FATAL(CALL(MEMORY, 5, 0)) && !s->initialized, "no memory");
    CALL(MEMORY, 0x10000, 0x800000);
    CHECK(s->memory == 0x10000 && s->memory_size == 0x800000 && s->initialized && !locked && log_has("0x800000 bytes at 0x10000"), "the memory");

#define DISPLAY_CALL "_ZN2nn2vi18OpenDefaultDisplayEPPNS0_7DisplayE"
#define LAYER_CALL "_ZN2nn2vi11CreateLayerEPPNS0_5LayerEPNS0_7DisplayE"
#define WINDOW_CALL "_ZN2nn2vi15GetNativeWindowEPPvPNS0_5LayerE"
#define VSYNC_CALL "_ZN2nn2vi20GetDisplayVsyncEventEPNS_2os15SystemEventTypeEPNS0_7DisplayE"
    uint64_t d = 7, l = 7, w = 7, again = 7;
    SAME(CALL(DISPLAY_CALL, AT(&d)), 0xf601);    // before Initialize
    SAME(CALL(LAYER_CALL, AT(&l), 0), 0xf601);
    SAME(CALL(WINDOW_CALL, AT(&w), 0), 0xf601);
    SAME(CALL(VSYNC_CALL, 9, 0), 0xf601);
    CHECK(d == 7 && l == 7 && w == 7 && !vsync, "nothing written");
    CALL("_ZN2nn2vi10InitializeEv");
    SAME(CALL(DISPLAY_CALL, 0), 0xf601);
    SAME(CALL(DISPLAY_CALL, AT(&d)), 0);
    CALL("_ZN2nn2vi10InitializeEv");
    SAME(CALL(DISPLAY_CALL, AT(&again)), 0);
    CHECK(d == again && d > 7, "the same display");
    SAME(CALL(LAYER_CALL, 0, d), 0xf601);
    SAME(CALL(LAYER_CALL, AT(&l), d + 64), 0xf601);
    SAME(CALL(LAYER_CALL, AT(&l), 0), 0xf601);
    SAME(l, 7);
    SAME(CALL(LAYER_CALL, AT(&l), d), 0);
    SAME(CALL(WINDOW_CALL, 0, l), 0xf601);
    SAME(CALL(WINDOW_CALL, AT(&w), d), 0xf601);
    SAME(CALL(WINDOW_CALL, AT(&w), l), 0);
    static const uint8_t zero[64];
    CHECK(l != d && w != d && w != l && llabs((long long)(l - d)) >= 64 && llabs((long long)(w - l)) >= 64, "three things");
    for (int i = 0; i < 3; i++) CHECK(!memcmp((void *)(uintptr_t)(uint64_t[]){d, l, w}[i], zero, 64), "zeroed");
    happened[0] = 0;
    SAME(CALL(VSYNC_CALL, 0, d), 0xf601);
    SAME(CALL(VSYNC_CALL, 9, l), 0xf601);
    CHECK(did(""), "no event");
    SAME(CALL(VSYNC_CALL, 9, d), 0);
    CHECK(did("bind9,1 vsync ") && vsync == 9, "the event");

#define LOADER "nvnBootstrapLoader"
    SAME(CALL(LOADER, AT("nvnDeviceInitialize")), 0x1230);
    CHECK(did(""), "no --boot");
    config.boot = 1;
    SAME(CALL(LOADER, 0), 0);
    CHECK(did("nvn,(null) "), "the end of --boot");
    SAME(CALL(LOADER, AT("nvnDeviceInitialize")), 0x1230);
    SAME(CALL(LOADER, AT("other")), 0);
    CHECK(did(""), "only once");
    DONE("graphics_start");
}
