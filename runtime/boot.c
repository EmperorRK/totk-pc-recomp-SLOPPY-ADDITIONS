// The start of the game, and the end of a run that is measured. On the Switch the loader starts nn::init::Start of the SDK with three
// functions to call back; here the main thread does the same, and the functions are ours. The second runs the start-up code of the
// modules. After that Start goes on into the game's nnMain.
//
// Two places on the way tell that the game is the one we know and got there in order: where nnMain sets the focus mode, and where
// it loads its graphics interface. --boot ends at the second one, --seconds S when that much time has passed in the game's world.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "cheats.h"
#include "coop_core.h"
#include "descend.h"
#include "fs.h"
#include "gameplay_tweaks.h"
#include "gfx.h"
#include "input.h"
#include "loadwin.h"
#include "mods.h"
#include "native_cheats.h"
#include "platform/platform.h"
#include "shots.h"
#include "update.h"
#include "vk.h"

enum { MODULES = 3 };
static const struct {
    int version;
    uint32_t constructors[MODULES];          // how many functions are in the init_array of each module
    uint64_t sets_focus, loads_graphics;     // where in main the two calls return to
} games[] = {
    {110, {10668, 45, 116}, 0xeb8c14, 0xebcdec},
    {121, {10673, 45, 116}, 0xe7a954, 0xe7eb2c},
    {143, {10717, 45, 83}, 0xbdb48c, 0xbe0360},
}, *game;
static const char *const module_names[MODULES] = {"main", "subsdk0", "sdk"};

static struct {
    int started, constructed, focused;       // how far the game is
    int sdk_waits;                           // its start-up code ran before main's, see construct_modules
} is;
uint64_t rt_guest_start_ns;

static int reached(int *step) { return __atomic_load_n(step, __ATOMIC_ACQUIRE); }
static void reach(int *step) { __atomic_store_n(step, 1, __ATOMIC_RELEASE); }

static const RtLoaded *module(const char *name) {
    for (int i = 0; i < ldr_count(); i++) {
        const RtLoaded *m = ldr_module(i);
        if (!strcmp(m->name, name)) return m;
    }
    rt_fatal("boot: module %s is not loaded", name);
}

// ---------------------------------------------------------------- constructors

// The SDK keeps a flag in each module: 2 after its start-up code (DT_INIT) ran its constructors, 1 while they are put off
enum { PUT_OFF = 1, CONSTRUCTED = 2 };
static uint32_t constructed(const RtLoaded *m) { return LD32(m->ctor_flag); }
static uint32_t constructed_as(const RtLoaded *m) { return is.sdk_waits && !strcmp(m->name, "sdk") ? PUT_OFF : CONSTRUCTED; }

static void construct(Cpu *c, const RtLoaded *m, uint32_t count) {
    unsigned long long has = m->init_array_size / sizeof(uint64_t);
    if (!m->init) rt_fatal("boot: %s has no DT_INIT", m->name);
    if (has != count) rt_fatal("boot: %s has %llu init_array entries, this game version has %u", m->name, has, count);
    if (constructed_as(m) == CONSTRUCTED) {
        rt_log("boot: ENTER %s DT_INIT (%llu init_array entries)", m->name, has);
        rt_call(c, m->init, 0);
    }
    uint32_t flag = constructed(m);
    rt_logf("boot: DT_INIT %s state=%u (%llu)\n", m->name, flag, has);
    if (flag != constructed_as(m)) rt_fatal("boot: %s DT_INIT left its constructor flag at %u, not %u", m->name, flag, constructed_as(m));
}

// The order is main, subsdk0, sdk. A mod plugin changes that: it needs the SDK, and has to be ready before the game. Then the
// SDK's start-up code runs first, as on the Switch (plugins_start). Before main's it only signs the SDK in, and main's runs the
// SDK's constructors along with its own. So it is not called again: a second time it would protect memory that is protected
// already, and the SDK gives up on that.
static void construct_modules(Cpu *c) {
    if (__atomic_exchange_n(&is.started, 1, __ATOMIC_ACQ_REL)) rt_fatal("boot: module constructors requested twice");
    if (rt_config()->plugin_init) plugin_init_run(c, module("sdk"));   // that run ends in there
    is.sdk_waits = plugins_start(c, module("sdk"));
    for (int i = 0; i < MODULES; i++) construct(c, module(module_names[i]), game->constructors[i]);
    reach(&is.constructed);
}

static void modules_linked(Cpu *c) {
    (void)c;
    rt_log("boot: rtld callback: modules linked");
}

static void destroy_modules(Cpu *c) {
    char where[128];
    rt_fatal("boot: the game asked for module finalizers (from %s): the guest exited", ldr_describe(c->x[30] - 4, where, sizeof where));
}

// ---------------------------------------------------------------- places on the way

static void log_counts(void) {
    RtStats s = rt_stats();
    rt_logf("boot: passed (%llu SVCs, %llu threads", (unsigned long long)s.svcs, (unsigned long long)s.threads);
    if (rt_trace & (RT_TRACE_HOSTCALL | RT_TRACE_HOSTCOUNT)) rt_logf(", %llu host calls", (unsigned long long)s.host_calls);
    rt_logf(")\n");
}

static uint64_t expect_from(const Cpu *c, uint64_t place, const char *what, const char *detail) {
    char where[128];
    uint64_t from = c->x[30] - module("main")->base;
    if (from != place)
        rt_fatal("boot: %s %s reached from %s, expected main+%#llx", what, detail, ldr_describe(c->x[30] - 4, where, sizeof where),
                 (unsigned long long)place);
    return from;
}

static void focus_set(const Cpu *c, const char *detail) {
    unsigned long long from = expect_from(c, game->sets_focus, "checkpoint", detail);
    if (!reached(&is.constructed)) rt_fatal("boot: checkpoint %s before DT_INIT", detail);
    for (int i = 0; i < ldr_count(); i++) {
        const RtLoaded *m = ldr_module(i);
        if (m->plugin) continue;   // plugin_init.c sees to those
        uint32_t flag = constructed(m);   // by now the SDK's is 2 as well, or still 1 if it was put off
        if (flag != CONSTRUCTED && flag != constructed_as(m)) rt_fatal("boot: checkpoint %s: %s constructor flag reads %u", detail, m->name, flag);
    }
    reach(&is.focused);
    rt_logf("boot: checkpoint %s from main+%#llx\n", detail, from);
}

static void graphics_loaded(const Cpu *c, const char *detail) {
    unsigned long long from = expect_from(c, game->loads_graphics, "first NVN call", detail);
    if (!reached(&is.focused)) rt_fatal("boot: first NVN call before the SetFocusHandlingMode checkpoint");
    rt_logf("boot: first NVN call nvnBootstrapLoader(\"%s\") from main+%#llx\n", detail, from);
    if (rt_config()->seconds) return;   // on into the game
    if (rt_trace & RT_TRACE_HOSTCALL) hostfn_report();
    log_counts();
    fflush(NULL);
    plat_exit(0);   // the game's other threads just stop: they have nothing to save yet
}

void rt_boot_event(const char *what, Cpu *c, const char *detail) {
    if (!strcmp(what, "checkpoint")) focus_set(c, detail);
    else if (!strcmp(what, "nvn")) graphics_loaded(c, detail);
    else rt_fatal("boot: unknown boot event %s (%s)", what, detail ? detail : "");
}

// ---------------------------------------------------------------- the end of a run with --seconds

// The seconds are those of the world, so a run covers as much of the game however fast it is drawn
void rt_frame_presented(const tex_t *t, uint64_t n) {
    const RtConfig *run = rt_config();
    shots_presented(t, n);
    if (!run->seconds) return;
    int64_t world = frame_step_world_us();
    if (world < 0 || (double)world < run->seconds * 1e6) return;
    if (run->shot) shot_save(t, run->shot);
    GfxStats g = gfx_stats();
    rt_logf("boot: frames %llu presented (nvn calls %llu, distinct %llu, unimplemented %llu, validation errors %llu, shader failures %llu, "
            "draws skipped %llu)\n",
            (unsigned long long)g.frames, (unsigned long long)g.nvn_calls, (unsigned long long)g.nvn_distinct, (unsigned long long)g.unimplemented,
            (unsigned long long)g.validation_errors, (unsigned long long)g.shader_failures, (unsigned long long)g.draws_skipped);
    log_counts();
    fs_failed_summary();
    fs_save_flush();
    vk_pipeline_save();
    playtime_save();
    input_record_save();
    prof_write();
    fflush(NULL);
    plat_exit(0);   // no atexit functions run: the game's threads go on until the very end
}

// ---------------------------------------------------------------- the start

// The kernel makes the main thread as 1.1.0 to 1.4.3 want it. Another main.npdm may be a re-signed one, which many dump tools make;
// what it asks for has to be the same.
static void check_main_thread(void) {
    enum { PRIORITY_AT = 0x0e, CORE_AT = 0x0f, STACK_AT = 0x1c, HEADER = 0x80, PRIORITY = 44, CORE = 0, STACK = 0x100000 };
    size_t size;
    int known;
    uint8_t *npdm = ldr_read_checked(rt_config()->exefs, "main.npdm", &size, &known);
    if (!known) rt_log("boot: main.npdm differs from the reference dump (a re-signed dump); accepted, only its META values are used");
    if (size < HEADER || memcmp(npdm, "META", 4)) rt_fatal("boot: main.npdm has no META header");
    int priority = npdm[PRIORITY_AT], core = npdm[CORE_AT];
    uint32_t stack;
    memcpy(&stack, npdm + STACK_AT, sizeof stack);
    free(npdm);
    if (priority != PRIORITY || core != CORE || stack != STACK)
        rt_fatal("boot: main.npdm asks for priority %d, core %d, stack %#x; the kernel builds %d, %d, %#x", priority, core, stack, PRIORITY, CORE, STACK);
}

static void find_game(void) {
    for (size_t i = 0; i < sizeof games / sizeof *games; i++)
        if (games[i].version == rt_game_version) game = &games[i];
    if (!game) rt_fatal("boot: no table for game version %d", rt_game_version);
}

static struct { const char *name; GuestFn function; uint64_t address; } callbacks[] = {
    {"<rtld loader_ready>", modules_linked, 0},
    {"<rtld module_inits>", construct_modules, 0},
    {"<rtld module_finis>", destroy_modules, 0},
};

static void register_callbacks(void) {   // the last host functions
    for (int i = 0; i < 3; i++) callbacks[i].address = hostfn_register(callbacks[i].name, callbacks[i].function);
    hostfn_seal();
}

static void main_thread(Cpu *c) {
    static const char start_name[] = "_ZN2nn4init5StartEmmPFvvES2_S2_";
    uint32_t handle = kern_main_thread(&c);
    uint64_t start = ldr_symbol(start_name), no_arguments = 0;
    if (!start) rt_fatal("boot: %s is not exported", start_name);
    char where[128];
    rt_log("boot: ENTER nn::init::Start at %s, main thread %#x", ldr_describe(start, where, sizeof where), handle);
    rt_call(c, start, 5, (uint64_t)handle, no_arguments, callbacks[0].address, callbacks[1].address, callbacks[2].address);
    rt_fatal("boot: nn::init::Start returned");
}

static _Noreturn void run_game(void) {
    rt_guest_start_ns = kern_now_ns();
    kern_run_on_guest_main(main_thread);
    rt_fatal("boot: the guest main thread ended");
}

// Shaders and pipelines that earlier runs needed are made ready again
static void prepare_pipelines(void *unused) {
    (void)unused;
    vk_pipeline_prewarm();
    const char *test = cfg_get("TOTK_TEST_PREPARE_SHADERS");
    if (!test || strcmp(test, "1")) return;
    int processors = (int)plat_cpu_usable(), workers = processors / 2;
    gfx_shader_prepare_recorded(processors, workers < 1 ? 1 : workers > 16 ? 16 : workers);
}

void rt_boot(void) {
    find_game();
    check_main_thread();
    if (!rt_config()->shot) vk_pipeline_async_enable();   // a --shot picture may not depend on how fast pipelines are built
    // They are made on the side while the modules load, and go on when the game starts already: a draw that needs one of them
    // takes it over (vk_pipeline.c). With prewarm_wait the game starts when all are done.
    int wait = cfg_bool("TOTK_PREWARM_WAIT");
    lw_prewarm_overlap(!wait);
    PlatThread *preparing = plat_thread_new(prepare_pipelines, NULL, "prewarm");

    plugins_setup();   // before the loader binds what plugins import
    ldr_load(rt_config()->exefs);
    rt_patches_init();
    // Everything from here on may switch patch sets on or off
    mods_exefs_switch();
    frame_step_init();
    gameplay_tweaks_init();
    res_init();
    update_boot();     // an update that is ready is installed now, and the game ends for it
    cheats_init();
    coop_patches_start();
    coop_strike_start();
    native_cheats_init();
    heap_watch_init();
    descend_init();
    rt_replace_init();   // our functions for lifted ones; last, as a patch set that is on may need the lifted one
    register_callbacks();
    lw_end(LW_START);

    uint64_t from = plat_now_ms();
    if (!preparing) vk_pipeline_prewarm();
    else if (wait) plat_thread_join(preparing);
    else vk_pipeline_prewarm_guest();   // from now on the game comes first
    uint64_t waited = plat_now_ms() - from;
    lw_begin(LW_GAME);
    rt_log("boot: guest starts %llu ms after process start (%llu ms of it waiting for the prewarm)",
           (unsigned long long)(plat_process_uptime_ns() / 1000000), (unsigned long long)waited);
    run_game();
}

// --plugin-init: only as far as the start-up code of the plugins, which plugin_init.c watches. The game itself does not start
void rt_boot_plugin_init(void) {
    find_game();
    check_main_thread();
    plugin_init_setup();
    ldr_load(rt_config()->exefs);
    rt_patches_init();   // lifted code reads the patch page
    register_callbacks();
    run_game();
}
