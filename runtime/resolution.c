// Game resolution: the size the game composes its frame in (its output: canvas, UI and swapchain) and the size of its
// 3D scene, above the shipped 1920x1080 and 1600x900. The game does the rendering itself, as with the community
// resolution mods (UltraCam, Visual Fixes): the patch sets output and scene (recomp/patches-v121.txt,
// patches-v143.txt; MacNativeGames games/totk/runtime/game_patches.c and game_patches_v143.c, MIT, Copyright (c) 2026
// MacNativeGames contributors) make the game read both sizes from the patch page, and the texture heap that holds the
// output- and scene-sized render targets grows with them.
//
// Settings, read at start: TOTK_OUTPUT_RES = <w>x<h> (default 1920x1080, the game's own), TOTK_RENDER_SCALE = the
// scene's size relative to the output: "game" (default, 5/6, the game's 1600x900 at 1080p) or a percentage; above 100
// the game supersamples its scene, which smooths edges (anti-aliasing) at the cost of GPU time. The game's own final
// pass (FSR 1 EASU) scales the scene to the output; the present scales the output to the window (vk_fsr.c).
//
// Patch page: +16 the scene size {w, h} as floats, +32 the output size and +48 the swapchain size as {w, h} in one
// 64-bit word, +40 the renderer (1.2.1) or display configuration (1.4.3) the patched code stores there.
// +56 the camera's aspect ratio as a float when the output is not 16:9 (set aspect), +60 the field-of-view factor
// (set fov, res_fov_live).
// 1.4.3 scales the scene it reads by canvas width / the console mode's base width, 1920 docked and 1280 handheld (a
// 2560x1440 output renders its 1600x900 scene at 2128x1200 docked; MacNativeGames measured the same), so its page holds
// the wanted size divided by that factor (scene_scale) and the game's 5/6 needs no scene patch. 1.2.1 renders the size
// it reads (1600x900 on a 2560x1440 output): its page holds the wanted size, and the scene set is on whenever the
// output differs from 1920x1080.
//
// Heap: agl's DynamicTextureAllocator is one fixed heap, "DynamicTextureAllocatorMem" in
// System/HeapSize/Product.Nin_NX_NVN.HeapDef.byml.zs (113664 KiB, carved from "Graphics", 201728 KiB). At 2560x1440
// the shipped size runs out at the title screen. Both heaps grow by the same amount: the shipped size times the output's
// pixel ratio above 1920x1080 plus the scene's above 1600x900 (MacNativeGames' measurement: a 3440x1440 canvas with a
// 4620x1935 scene crashed at +258 MiB and loaded at +400 MiB; this formula gives +750 MiB there). rom_made.c serves the
// rewritten table (res_heapdef_build) in place of the original; memory.c adds the amount to the application pool, so
// no other heap shrinks. Without the rewritten table (a RomFS that lacks it, a format this code does not know) the
// patch sets stay off and the game keeps its own sizes.
#ifndef _WIN32
#include <dirent.h>
#endif
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zstd.h>

#include "cfg.h"
#include "heap_guard.h"
#include "host.h"
#include "ui_text.h"
#include "host.h"
#include "ui_text.h"
#include "mods.h"
#include "ov.h"
#include "platform/platform.h"
#include "coop_core.h"

static void vert_plus_init(double ratio_over_16x9);

#define BASE_W 1920
#define BASE_H 1080
#define SCENE_W 1600
#define SCENE_H 900
#define DTA_KIB 113664u      // DynamicTextureAllocatorMem, shipped
#define TEX_HEAP_KIB 506880u // TextureHeap, shipped (1.2.1 and 1.4.3): what a mod's own HeapDef is measured against
#define SCENE_MAX 8192       // per side
#define SCENE_KEEP 4096      // per side: the heap bound shrinks no scene below this (scene_for)
#define DTA_MAX_KIB 2031616u // DynamicTextureAllocatorMem grown at most to 1984 MiB, under 2 GiB (decide)
#define SHADOW_BASE 960      // the sun shadow map's base size (its cascades: a D16 array of 4 layers)

static struct {
    int decided;
    unsigned ow, oh, sw, sh;   // output and scene
    unsigned aw, ah;           // the output TOTK_OUTPUT_RES asks for, before shape_fallback
    int scene_set;             // the scene differs from the game's 5/6 of the output
    int heapdef_ok;            // rom_made.c serves the grown HeapDef
    int on;                    // res_init switched the patch sets on
    unsigned shadow;           // fixed sun shadow map size (TOTK_SHADOW_RES), 0: the game's own
    double dlss_k;             // TOTK_DLSS quality/balanced/performance/ultra_performance: the scene's share of the output, else 0
    double base_k;             // the scene's share without a DLSS mode (render_scale, or the game's 5/6)
    unsigned hw, hh;           // the largest scene a DLSS mode change can ask for: the heap is sized for it
    int live;                  // 1.4.3 with DLSS able to run: the DLSS mode can change while the game runs
} R;

// The scene size is decided before the device exists, so NGX cannot be asked yet. NGX loads DLSS from nvngx_dlss.dll
// next to totk.exe on Windows, libnvidia-ngx-dlss.so.<version> next to totk on Linux (vk_dlaa.c vk_dlaa_init):
// without that file DLSS never runs, and a DLSS mode would leave the game's plain scaling at 50..67 % of the output.
static int dlss_dll(void) {
#ifdef _WIN32
    char exe[1024], path[1024 + 32];
    if (!plat_exe_path(exe, sizeof exe)) return 1;
    char *last = plat_last_sep(exe);
    if (!last) return 1;
    snprintf(path, sizeof path, "%.*s/nvngx_dlss.dll", (int)(last - exe), exe);
    return plat_file_exists(path);
#else
    char exe[1024];
    if (!plat_exe_path(exe, sizeof exe)) return 1;
    char *last = plat_last_sep(exe);
    if (!last) return 1;
    *last = 0;
    DIR *d = opendir(exe);
    if (!d) return 1;
    int found = 0;
    for (struct dirent *e; !found && (e = readdir(d));)
        found = !strncmp(e->d_name, "libnvidia-ngx-dlss.so.", 22);
    closedir(d);
    return found;
#endif
}

int res_dlss_dll(void) {
    static int dll = -1;
    if (dll < 0) dll = dlss_dll();
    return dll;
}

// AMD's FSR 4 (vk_ffx.c) loads amd_fidelityfx_loader_vk.dll from the folder of totk.exe, which finds
// amd_fidelityfx_upscaler_vk.dll next to itself; both come from the setup's FSR step. Windows only: AMD ships no Linux
// libraries.
static int ffx_dlls(void) {
#ifdef _WIN32
    char exe[1024], path[1024 + 48];
    if (!plat_exe_path(exe, sizeof exe)) return 1;
    char *last = plat_last_sep(exe);
    if (!last) return 1;
    snprintf(path, sizeof path, "%.*s/amd_fidelityfx_loader_vk.dll", (int)(last - exe), exe);
    if (!plat_file_exists(path)) return 0;
    snprintf(path, sizeof path, "%.*s/amd_fidelityfx_upscaler_vk.dll", (int)(last - exe), exe);
    return plat_file_exists(path);
#else
    return 0;
#endif
}

int res_ffx_dlls(void) {
    static int dlls = -1;
    if (dlls < 0) dlls = ffx_dlls();
    return dlls;
}

// The engine picked at start can run, as far as is known before the device exists: DLSS needs its DLL (dlss_dll), FSR
// 4 AMD's two libraries (ffx_dlls); FSR 3.1 (vk_fsr3.cpp) and TAA (vk_taa.c) are built in. Off: nothing to run.
static int upscaler_ready(void) {
    int e = vk_upscaler_engine();
    return e == UPSCALER_DLSS ? res_dlss_dll() : e == UPSCALER_FSR4 ? res_ffx_dlls()
                              : e == UPSCALER_FSR3 || e == UPSCALER_TAA;
}

static uint64_t shadow_kib(void);
uint64_t res_grass_heap_extra_kib(void);

// The grass range the budget below leaves room for, as a percentage: decide() lowers it from the requested
// TOTK_GRASS_RANGE before anything reads the heap sizes. 400 = no cap.
static int grass_allowed = 400;

// What the port may add to the game's heaps before it stops booting. The growth for the output size, the scene, the
// sun shadow map and the grass range all land in "Graphics" (201728 KiB shipped) and the grass heap 草 (9318 KiB
// shipped), and past a certain total the game fails an allocation while it loads and dies on a null read with no
// message of its own. Measured on 1.2.1 at 3840x2160, scene = output:
//     201728 + 916480 growth + grass 0        -> boots (143.8 fps)
//     201728 + 885760 growth + grass 27954    -> boots (176.1 fps)
//     201728 + 916480 growth + grass 27954    -> FATAL access violation at main+0x110c094, before present exists
//     201728 + 959488 growth + grass 27954    -> same
//     201728 + 916480 growth + grass 139770   -> same
// That wall was the game's whole heap, not the growth: the pool grew with the growth, the game sized its heap from the
// pool, and a heap past 0xBC000000 dies at the same place at any growth (memory.c GAME_HEAP_CEILING). memory.c now holds
// the pool there, so growth past about 913714 KiB comes out of the heap's unnamed rest instead. Measured on 1.2.1 at
// 3840x2160 with that cap, by how much of the rest the growth takes:
//     64 MiB (texture extra 64 MB), 72 MiB (shadow map 2048), 110 MiB (grass range 400 %)  -> boot
//     128 MiB (texture extra 128 MB) -> FATAL at main+0x1188650; 192 MiB (shadow map 3072)  -> FATAL at main+0xd2fb54
// The game also allocates from that rest while it plays, so the budget stops at the 72 MiB that ran 15 minutes
// (shadow map 2048, growth 987442 KiB), not at the 110 MiB that only booted. The shadow map, the grass range and the
// texture extra are all held under it.
#define HEAP_GROWTH_MAX_KIB 990208u
// 1.1.0 and 1.4.3 keep the pool growing with the heaps (memory.c cap_pool), so their wall is still the 916480 above.
#define HEAP_GROWTH_MAX_KIB_UNCAPPED 916480u
// Every wall above was measured with ZGW 1.0.8 on, and was ZGW's: past about 3000 MiB of heap it switches the game to
// its larger heap layout, which does not fit beside the port's growth (plugin_init.c zgw_heap_tab). With ZGW held at
// its first layout, or without it, the pool grows with the heaps and they ran on 1.2.1 at 3840x2160 (2026-12-11):
// shadow map 4096 and grass range 400 % (growth 1394170 KiB + grass 139770 KiB, heap 3478 MiB) with ZGW and without,
// and texture heap extras up to the size below (each MB counted twice, since it grows two heaps of the table).
// So a 1.2.1 build without a plugin the port does not hold (plugins_heap_known) takes this budget: 4K at the largest
// shadow map and grass range plus the largest TOTK_TEX_HEAP_EXTRA_MB. Measured to 9922560 KiB (texture extra 4096
// MB). Keep the same non-texture allowance. Reserve up to another GiB for mod patches
// beyond the slider, so a full slider still leaves room for the ZGW patch.
#define TEX_HEAP_EXTRA_MAX_MB 16384u
#define TEX_HEAP_TOTAL_MB (TEX_HEAP_EXTRA_MAX_MB + 1024u)
#define TEX_HEAP_PLAIN_MAX_MB 6400u   // the growth that needs neither texplace nor texclass (1.4.3)
#define HEAP_GROWTH_MAX_KIB_HELD (9922560u + 2048u * (TEX_HEAP_TOTAL_MB - 4096u))

// TOTK_HEAP_BUDGET=<KiB> replaces the measured ceiling, so the wall can be probed without a rebuild (a value below
// the default clamps sooner, above it lets a pair through that would otherwise be cut). Diagnostic only.
static uint64_t tex_cap_kib;   // 0: no cap. Set by decide(); TOTK_TEX_HEAP_EXTRA_MB is held under the budget.

static uint64_t heap_budget_kib(void) {
    static uint64_t v;
    static int done;
    if (!done) {
        done = 1;
        const char *e = getenv("TOTK_HEAP_BUDGET");
        double d = e ? strtod(e, NULL) : 0.0;
        uint64_t dflt = rt_game_version != 121 ? HEAP_GROWTH_MAX_KIB_UNCAPPED
                      : plugins_heap_known() ? HEAP_GROWTH_MAX_KIB_HELD : HEAP_GROWTH_MAX_KIB;
        v = d > 0 ? (uint64_t)d : dflt;
        if (v != dflt)
            rt_log("resolution: heap budget %llu KiB (TOTK_HEAP_BUDGET), the measured default is %u KiB",
                   (unsigned long long)v, (unsigned)dflt);
    }
    return v;
}

#define GRASS_HEAP_KIB 9318u

// The scene size for a share k of the output, within SCENE_MAX a side and within what a texture heap of DTA_MAX_KIB
// holds next to the output and the shadow map (res_heap_extra_kib's growth). 1.2.1 already misplaced textures in a
// pool past 2 GiB, where a signed 32-bit offset turns negative (recomp/patches-v121.txt, set pooloff); larger heaps
// have not been run. The heap bound never takes the scene below 4096 a side, the size earlier builds gave: an output
// near 8K grows the heap past 2 GiB for its own targets, and its scene stays what it was. Needs R.shadow. 1 when the
// scene was made smaller than k asks.
static int scene_for(double k, unsigned *w, unsigned *h) {
    double sw = R.ow * k, sh = R.oh * k;
    double fit = fmin(1.0, fmin(SCENE_MAX / sw, SCENE_MAX / sh));
    double keep = fmin(1.0, fmin(SCENE_KEEP / sw, SCENE_KEEP / sh));
    double room = (double)(DTA_MAX_KIB - shadow_kib()) / DTA_KIB - 1.0 -
                  fmax(0.0, (double)R.ow * R.oh / (BASE_W * BASE_H) - 1.0);
    double most = (1.0 + fmax(0.0, room)) * SCENE_W * SCENE_H;   // scene pixels that fit
    if (sw * sh * fit * fit > most) fit = fmax(keep, sqrt(most / (sw * sh)));
    *w = (unsigned)(sw * fit + 0.5);
    *h = (unsigned)(sh * fit + 0.5);
    return fit < 1.0;
}

// The scene's share of the output for a TOTK_DLSS mode; 0 for dlaa (the scene keeps base_k), while DLSS/DLAA is off
// (the mode the menu still holds would shrink the scene for the plain upscaler) and where the engine picked at start
// cannot run (upscaler_ready).
static double dlss_share(const char *m) {
    static const struct { const char *name; double k; } dlss[] = {
        {"quality", 2.0 / 3.0}, {"balanced", 0.58}, {"performance", 0.5}, {"ultra_performance", 1.0 / 3.0}};
    static int told;
    if (!vk_upscaler_on()) return 0;
    for (int i = 0; i < (int)(sizeof dlss / sizeof dlss[0]); i++)
        if (!strcmp(m, dlss[i].name)) {
            int ready = upscaler_ready();
            if (!ready && !told++) {
#ifdef _WIN32
                if (vk_upscaler_engine() == UPSCALER_FSR4)
                    rt_log("resolution: FSR 4 %s needs amd_fidelityfx_loader_vk.dll and amd_fidelityfx_upscaler_vk.dll "
                           "next to totk.exe, which are missing: the scene follows render_scale", m);
                else
                    rt_log("resolution: DLSS %s needs nvngx_dlss.dll next to totk.exe, which is missing: the scene "
                           "follows render_scale", m);
#else
                rt_log("resolution: DLSS %s needs libnvidia-ngx-dlss.so.<version> next to totk, which is missing: the "
                       "scene follows render_scale", m);
#endif
            }
            return ready ? dlss[i].k : 0;
        }
    return 0;
}

// A game resolution that is not 16:9 needs the HUD's layout for its shape (romfs-patches-<w>x<h>, rom_patches.c
// rom_patches_load), which the installer makes but a developer build only has after tools/make_romfs_patches.py --aspect.
// Without it the camera would widen while the 16:9 HUD stretched across the picture, so the game draws the largest
// 16:9 size that fits inside the asked one and the camera aspect patch stays off (res_init); gfx_present.c shows the
// picture with bars (present setting aspect). Not when TOTK_ROMFS_PATCHES names the overlay itself or the game version
// has no camera aspect patch. TOTK_OUTPUT_RES is restart-only (cfg.c, RESTART), so this one decision holds all run.
static void shape_fallback(void) {
    const char *own = cfg_get("TOTK_ROMFS_PATCHES");
    unsigned out[2] = {R.ow, R.oh};
    if (own || !res_wants_wide_overlay(out) || romfs_shaped_ready(R.ow, R.oh)) return;
    unsigned h = R.oh, w = R.ow;
    if ((uint64_t)w * 9 <= (uint64_t)h * 16) h = (unsigned)((uint64_t)w * 9 / 16) & ~1u;
    w = (unsigned)((uint64_t)h * 16 / 9) & ~1u;
    rt_log("resolution: no romfs-patches-%ux%u for the HUD at this shape; the game draws %ux%u (16:9) and the present "
           "adds bars. Make the layout with: tools/make_romfs_patches.py --version <v121|v143> --aspect %ux%u --out "
           "build/<version>/romfs-patches-%ux%u", R.ow, R.oh, w, h, R.ow, R.oh, R.ow, R.oh);
    R.ow = w, R.oh = h;
    menu_toast(UI_RES_FALLBACK, 4000);   // U12: the shape fallback, once per start/changed shape
}

static void decide(void) {
    if (R.decided) return;
    R.decided = 1;
    R.ow = R.aw = BASE_W;
    R.oh = R.ah = BASE_H;
    const char *o = cfg_value("TOTK_OUTPUT_RES");
    unsigned w = 0, h = 0;
    char tail;
    if (sscanf(o, "%ux%u%c", &w, &h, &tail) == 2 && w >= 1280 && h >= 720 && w <= 7680 && h <= 4320) {
        R.ow = R.aw = w & ~1u;
        R.oh = R.ah = h & ~1u;
        shape_fallback();
    } else {
        rt_log("resolution: TOTK_OUTPUT_RES=%s is not <width>x<height> in 1280x720..7680x4320; 1920x1080", o);
    }
    const char *s = cfg_value("TOTK_RENDER_SCALE");
    double k = 5.0 / 6.0;
    if (strcmp(s, "game")) {
        char *end;
        double pct = strtod(s, &end);
        if (end != s && !*end && pct >= 25 && pct <= 400) {
            k = pct / 100.0;
            R.scene_set = 1;
        } else {
            rt_log("resolution: TOTK_RENDER_SCALE=%s is not game or a percentage 25..400; game", s);
        }
    }
    const char *sr = cfg_value("TOTK_SHADOW_RES");
    if (strcmp(sr, "game")) {
        unsigned n = (unsigned)atoi(sr);
        if (n >= 256 && n <= 4096 && !(n & 7)) R.shadow = n;
        else rt_log("resolution: TOTK_SHADOW_RES=%s is not game or a size 256..4096 (a multiple of 8); game", sr);
    }
    // A DLSS mode other than dlaa sets the scene size instead. On 1.4.3 with the scene upscaler able to run (DLSS with
    // its DLL there, FSR 4 with AMD's libraries there, or FSR 3.1 in the build)
    // the mode can change while the game runs (res_dlss_mode): the scene patch is then always on and the heap is sized
    // for the largest scene the modes ask for. Everyone else keeps the game's own scene size and its dynamic resolution
    // unless render_scale or a DLSS mode asks for another, and a heap sized for that scene alone.
    R.base_k = k;
    R.live = RT_V143 && vk_upscaler_on() && upscaler_ready();
    const char *m = cfg_value("TOTK_DLSS");
    R.dlss_k = dlss_share(m);
    if (R.dlss_k) rt_log("resolution: DLSS %s: the scene at %.0f %% of the output (render_scale ignored)", m, R.dlss_k * 100);
    double sk = R.dlss_k ? R.dlss_k : k;
    if (R.live || R.dlss_k) R.scene_set = 1;
    if (scene_for(sk, &R.sw, &R.sh)) {
        R.scene_set = 1;
        rt_log("resolution: a %.0fx%.0f scene is larger than the port allows (8192 a side, a texture heap under 2 GiB "
               "past 4096 a side); %ux%u", R.ow * sk, R.oh * sk, R.sw, R.sh);
    }
    if (R.live) scene_for(fmax(k, 2.0 / 3.0), &R.hw, &R.hh);
    else R.hw = R.sw, R.hh = R.sh;

    // A larger sun shadow map grows "Graphics" alongside the output and the scene, and the grass range grows the grass
    // heap out of the same budget (see HEAP_GROWTH_MAX_KIB). A pair that does not fit kills the game while it loads and
    // says nothing. The shadow map sharpens silhouettes, which is the more visible of the two, so it is fitted first on
    // its own; the grass range then takes whatever is left beside it. 草 declares no Parent in the HeapDef (30 of the
    // table's 86 heaps declare one; 草 does not), so the range itself is the only lever there is.
    if (R.shadow > SHADOW_BASE) {
        static const unsigned fit[] = {3072, 2048, 1536, 1024, SHADOW_BASE};
        unsigned asked = R.shadow;
        uint64_t asked_total = res_heap_extra_kib();
        if (asked_total > heap_budget_kib()) {
            for (size_t i = 0; i < sizeof fit / sizeof fit[0]; i++) {
                if (fit[i] > asked) continue;
                R.shadow = fit[i];
                if (res_heap_extra_kib() <= heap_budget_kib()) break;
                R.shadow = 0;   // the game's own size, which the budget always holds
            }
            rt_log("resolution: TOTK_SHADOW_RES=%u would take %llu KiB of heap growth on its own, past the %u KiB that "
                   "boots; the sun shadow map is %s", asked, (unsigned long long)asked_total, (unsigned)heap_budget_kib(),
                   R.shadow ? "smaller" : "the game's own");
        }
    }
    {
        int asked_pct = cfg_int("TOTK_GRASS_RANGE");
        // the shadow map as fitted above, and the draw distance's actor heaps (draw_distance.c), which take a fixed
        // amount out of the same rest of the game heap
        uint64_t base = res_heap_extra_kib() + res_actor_heap_extra_kib() + mod_heaps_extra_kib();
        uint64_t asked_grass = asked_pct > 100
            ? (uint64_t)GRASS_HEAP_KIB * (uint64_t)(asked_pct * asked_pct - 10000) / 10000 : 0;
        uint64_t room = heap_budget_kib() > base ? heap_budget_kib() - base : 0;
        int cap = room ? (int)sqrt((double)room * 10000.0 / (double)GRASS_HEAP_KIB + 10000.0) : 100;
        grass_allowed = cap > 400 ? 400 : cap < 100 ? 100 : cap;
        if (asked_grass && grass_allowed < asked_pct)
            rt_log("resolution: TOTK_GRASS_RANGE=%d asks for %llu KiB of grass heap beside that shadow map, past the "
                   "%u KiB of heap growth that boots; the grass range is %d %%", asked_pct,
                   (unsigned long long)asked_grass, (unsigned)heap_budget_kib(), grass_allowed);
    }

    // TextureHeap and its parent ゲームグラフィックス both grow by TOTK_TEX_HEAP_EXTRA_MB, so every megabyte costs two,
    // and at 4K the boot has almost no room left for it: measured, 4 MB extra boots (texture 501248, parent 562432 KiB)
    // and 16 MB does not (523264 / 587776). Held under the same budget as the rest, at two megabytes per megabyte.
    {
        unsigned asked_mb = (unsigned)cfg_int("TOTK_TEX_HEAP_EXTRA_MB");
        uint64_t asked_kib = (uint64_t)asked_mb * 1024 + mods_patch_tex_kib();   // the mod patches' room on top
        uint64_t base = res_heap_extra_kib() + res_grass_heap_extra_kib() + res_actor_heap_extra_kib() +
                        mod_heaps_extra_kib();
        // The memory pool grows with the texture heap (res_tex_heap_pool_bytes) for known layouts, including builds
        // without plugins. Leave the separate 1.4.3 shadow and grass limits alone.
        uint64_t budget = heap_budget_kib();
        if (RT_V143 && plugins_heap_known() && !getenv("TOTK_HEAP_BUDGET"))
            budget = HEAP_GROWTH_MAX_KIB_HELD;
        uint64_t room = budget > base ? budget - base : 0;
        uint64_t fit_kib = room / 2;
        tex_cap_kib = 0;
        if (asked_kib && fit_kib < asked_kib) {
            tex_cap_kib = fit_kib > 1024 ? (fit_kib / 1024) * 1024 : 0;   // whole MiB, as the setting is
            if (tex_cap_kib > asked_kib) tex_cap_kib = 0;
        }
        if (tex_cap_kib)
            rt_log("resolution: TOTK_TEX_HEAP_EXTRA_MB=%u and the mod patches' %llu KiB would grow TextureHeap and its "
                   "parent by %llu KiB together, past the %u KiB of heap growth that boots; the texture heap grows by "
                   "%llu KiB instead (about %llu MB)",
                   asked_mb, (unsigned long long)mods_patch_tex_kib(), (unsigned long long)(asked_kib * 2),
                   (unsigned)budget,
                   (unsigned long long)tex_cap_kib, (unsigned long long)(tex_cap_kib / 1024));
    }
}

// Texture heap for a sun shadow map above the base size: the four layers of 2 bytes, three maps in flight (the engine
// makes the array anew each frame).
static uint64_t shadow_kib(void) {
    return R.shadow > SHADOW_BASE ? ((uint64_t)R.shadow * R.shadow - SHADOW_BASE * SHADOW_BASE) * 8 * 3 / 1024 : 0;
}

static int bigger(void) {
    decide();
    return R.ow != BASE_W || R.oh != BASE_H || R.scene_set || shadow_kib();
}

uint64_t res_heap_extra_kib(void) {
    if (!bigger()) return 0;
    double grow = fmax(0.0, (double)R.ow * R.oh / (BASE_W * BASE_H) - 1.0) +
                  fmax(0.0, (double)R.hw * R.hh / (SCENE_W * SCENE_H) - 1.0);
    uint64_t kib = grow > 0 ? (uint64_t)ceil(DTA_KIB * (1.0 + grow) / 1024.0) * 1024 - DTA_KIB : 0;
    return kib + ((shadow_kib() + 1023) & ~1023ull);   // whole MiB
}

// 1.4.3's factor between the scene size it reads from the page and the one it renders. The game's scene setter
// (main+0x585e48 and the code before it) multiplies the page's size by the canvas width (display configuration +0x10)
// over the current console mode's base width (+0xf4 of the mode's entry, mode 1 handheld: main+0x2dac1c stores
// GetOperationMode != 1 at +0x546). The base is 1280 handheld and 1920 docked. The canvas is the output whenever the
// scene patch is on: docked the game's own canvas is 1920, handheld res_init switches the output patch on (a 1280 base
// with the game's 1280x720 handheld canvas would render R.ow / 1280 times the scene). 1.2.1 renders the size it reads.
static double scene_scale(void) {
    if (!RT_V143) return 1.0;
    return (double)R.ow / (ov_handheld() ? 1280 : BASE_W);
}

uint64_t res_heap_extra_bytes(void) { return ((res_heap_extra_kib() << 10) + 0x1fffff) & ~0x1fffffull; }

// TOTK_GRASS_RANGE (percent, 50 to 400; 100 = the game's): how far around the camera grass blades grow. The near grass
// map (the grass patch set, recomp/patches-v110.txt, patches-v121.txt and patches-v143.txt) covers 62.5 m and draws
// into 256x256 and 128x128 textures; other values scale the extent, its step and both textures together, so the grass
// keeps its detail per metre. The larger textures come from the grass heap "草" of the HeapDef, which has no room for
// them (at 200 % without growth the game stops at start on a failed allocation), so it grows by 9318 KiB, its size in
// 1.4.3, times the textures' growth in area (k^2 - 1). The map already covers more than the blades reach, so on 1.2.1
// and 1.4.3 the set also moves the blade patches and the far grass fade rings out by sqrt(pct / 100) (res_grass_range).
static int grass_pct(void) {
    int pct = cfg_int("TOTK_GRASS_RANGE");
    if (pct < 50) pct = 50;
    if (pct > 400) pct = 400;
    if (pct > grass_allowed) pct = grass_allowed;   // decide() bounds it by the heap budget
    return pct;
}
uint64_t res_grass_heap_extra_kib(void) {
    int pct = grass_pct();
    return pct > 100 ? (uint64_t)GRASS_HEAP_KIB * (uint64_t)(pct * pct - 10000) / 10000 : 0;
}
uint64_t res_grass_heap_extra_bytes(void) { return ((res_grass_heap_extra_kib() << 10) + 0x1fffff) & ~0x1fffffull; }

// TOTK_TEX_HEAP_EXTRA_MB (0 to TEX_HEAP_EXTRA_MAX_MB): more room in "TextureHeap" and its parent "ゲームグラフィックス", the heap the
// world's textures stream into. HD texture packs made for emulators with 8 GB of DRAM grow it by about 3.3 GiB in their
// own HeapDef; without the room the game runs out and starts its panic Blood Moon over and over. The pool and the heap
// cap grow by the same amount (memory.c mem_init).
static uint64_t mod_tex_heap_kib(void);
static uint64_t cfg_tex_heap_kib(void) {
    const char *v = cfg_get("TOTK_TEX_HEAP_EXTRA_MB");
    if (!v || !*v) return 0;
    char *end;
    long mb = strtol(v, &end, 10);
    if (end == v || *end || mb < 0 || mb > TEX_HEAP_EXTRA_MAX_MB) {
        static int logged;
        if (!logged++) rt_log("resolution: TOTK_TEX_HEAP_EXTRA_MB=%s is not 0..%u; 0", v, TEX_HEAP_EXTRA_MAX_MB);
        return 0;
    }
    return (uint64_t)mb << 10;
}

// Whether 1.2.1's graphics pools take 64-bit offsets (set pool64 in recomp/patches-v121.txt). mem_init sizes the pool
// before rt_patches_init reads the patch switches, so this reads the set's switch the same way: on unless
// TOTK_POOL64_PATCH is 0. A build generated without the set keeps the 32-bit limit.
static int pool64_on(void) {
    if (rt_game_version != 121 || rt_patch_set("pool64") < 0) return 0;
    const char *e = cfg_get("TOTK_POOL64_PATCH");
    return !e || !*e || strcmp(e, "0") != 0;
}

// The same for the sets that let the texture heap grow past TEX_HEAP_PLAIN_MAX_MB.
static int tex_set_on(const char *set, const char *env) {
    const char *e = cfg_get(env);
    return rt_patch_set(set) >= 0 && (!e || strcmp(e, "0"));
}

// What this start asked of the texture heap and what it got (res_tex_heap_status), kept by tex_heap_extra_kib.
static struct { uint64_t asked, given; int why, low; } TS;

static unsigned zgw_heap_share(void);

// The larger of TOTK_TEX_HEAP_EXTRA_MB and what an enabled mod's own HeapDef adds to the texture heap (mod_tex_heap_kib),
// plus the room the mod patches' larger textures take (mods_patches.c mods_patch_tex_kib: ZGW's Zelda with cel shading off,
// issue #318). That room comes on top: a texture pack's heap is sized for the pack, the setting for what the player
// adds, and neither knows the patch.
static uint64_t tex_heap_extra_kib(void) {
    uint64_t c = cfg_tex_heap_kib(), m = mod_tex_heap_kib();
    uint64_t kib = (c > m ? c : m) + mods_patch_tex_kib();
    kib += coop_tex_heap_kib(kib, TEX_HEAP_KIB);
    int why = RES_TEX_FULL;
    TS.asked = kib;
    if (tex_cap_kib && kib > tex_cap_kib) {   // see decide()
        kib = tex_cap_kib;
        why = m > c ? RES_TEX_SLIDER : RES_TEX_BUDGET;
    }
    // On 1.1.0 and 1.2.1 the texture loader stores byte offsets in a word (pooloff in recomp/patches-v121.txt).
    // Keep the entire pool below 4 GiB. The shipped 495 MiB plus 3584 MiB leaves room for pool overhead.
    // ZGW scales the resulting heap by 1.13 even in layout mode 0. With 3072 MiB extra that leaves about
    // 65 MiB before the boundary. Size for that scale even before the enabled patch sets are known.
    // On 1.2.1 the pool64 set widens every one of those offsets to 64 bits, as 1.4.3 has them (pool64_on).
    if (!RT_V143 && !pool64_on() && kib > 3072u * 1024) {
        uint64_t limit = (plugins_has_zgw_heap() ? 3072u : 3584u) * 1024;
        if (kib > limit) {
            static int logged;
            if (!logged++) rt_log("resolution: texture heap growth limited from %llu to %llu KiB for 32-bit pool offsets",
                                  (unsigned long long)kib, (unsigned long long)limit);
            kib = limit;
            why = RES_TEX_POOL32;
        }
    } else if (RT_V143 || pool64_on()) {
        // 1.2.1 links 72-byte descriptors from a separate arena (main+0x816498),
        // not the payloads. The TexToGo streaming manager links texture objects by
        // signed 32-bit offsets (+-8 GiB on 1.2.1, +-16 GiB on 1.4.3), so more needs
        // texplace, which puts the NVN pool at the top of TextureHeap. 1.4.3 also
        // needs the final-bin fix of its allocator (texclass). Older builds lack them.
        int wide = tex_set_on("texplace", "TOTK_TEXPLACE_PATCH") &&
                   (!RT_V143 || tex_set_on("texclass", "TOTK_TEXCLASS_PATCH"));
        uint64_t limit = (wide ? TEX_HEAP_TOTAL_MB : TEX_HEAP_PLAIN_MAX_MB) * 1024ull;
        if (kib > limit) {
            kib = limit;
            why = RES_TEX_LIMIT;
        }
    }
    // Last, what this PC can spare: the player's own extra is held to it, a pack's and the patches' room is not.
    uint64_t need = m + mods_patch_tex_kib();
    uint64_t fit = heap_guard_tex_kib(kib, need, zgw_heap_share(), &TS.low);
    if (fit < kib) kib = fit, why = RES_TEX_MEMORY;
    TS.given = kib;
    TS.why = why;
    if (kib < TS.asked) {
        static int logged;
        if (!logged++)
            rt_log("resolution: the texture heap gets %llu of the %llu KiB asked (%llu KiB short, reason %d); textures "
                   "that do not fit make the game start its panic Blood Moon over and over",
                   (unsigned long long)kib, (unsigned long long)TS.asked, (unsigned long long)(TS.asked - kib), why);
    }
    return kib;
}

// Whether this start needs the texplace set: only growth past TEX_HEAP_PLAIN_MAX_MB puts the texture objects out of
// the streaming manager's reach. Below that the game keeps its own pool placement. tex_heap_extra_kib grants more than
// that only when the set is built in and its switch is not 0.
static int texplace_on(void) { return tex_heap_extra_kib() > TEX_HEAP_PLAIN_MAX_MB * 1024ull; }
#define TEXPLACE_PAD_KIB (24 << 10)   // its room in the parent heap (res_heapdef_build)

// For the menu's Texture packs tab: the texture heap growth this start asked for (the larger of the setting and an
// enabled pack's HeapDef) and what it got, in KiB, and why it got less (RES_TEX_*, host.h). The values are the ones
// the game started with: a switch or setting changed since applies at the next start.
int res_tex_heap_status(uint64_t *asked_kib, uint64_t *given_kib) {
    tex_heap_extra_kib();
    if (asked_kib) *asked_kib = TS.asked;
    if (given_kib) *given_kib = TS.given;
    return TS.why;
}

// 1: even the room packs and mod patches need is more than this PC could spare at this start (heap_guard.c).
int res_tex_heap_low_memory(void) {
    tex_heap_extra_kib();
    return TS.low;
}

uint64_t res_tex_heap_extra_bytes(void) { return ((tex_heap_extra_kib() << 10) + 0x1fffff) & ~0x1fffffull; }

// Actor heap growth: the draw distance preset's, plus co-op's room for the other players' areas (coop_limits.c; a
// 3-player session ran out of ActorInstanceHeap, which the game answers with its panic Blood Moon).
#define ACTOR_HEAP_KIB 385024u   // ActorInstanceHeap, shipped (1.4.3)
uint64_t res_actor_heap_extra_kib(void) { return draw_distance_actor_heap_extra_kib() + coop_actor_heap_kib(ACTOR_HEAP_KIB); }
uint64_t res_actor_heap_extra_bytes(void) { return ((res_actor_heap_extra_kib() << 10) + 0x1fffff) & ~0x1fffffull; }
// The memory the grown texture heap takes from the game's pool. The HeapDef grows TextureHeap inside its parent
// ゲームグラフィックス, and only the parent is cut from the game's main heap ("ModuleSystem"), so the growth counts once. ZGW
// then raises TextureHeap, and the parent with it, by 13 % (its HeapScale, also in layout mode 0): on 1.2.1 with the 4K
// pack the parent's table size was 3990392 KiB and the game asked for 4500756, 13 % of TextureHeap's 3925880 more. The
// port once reserved the growth without that share, and the main heap ran out (lifted main+0x1188650 wrote through
// a null block), then twice the growth, which left up to 87 % of it unused. A plugin the port does not know that
// writes the HeapDef may be another ZGW, so it gets the share too.
static unsigned zgw_heap_share(void) { return plugins_has_zgw_heap() || !plugins_heap_known() ? 13 : 0; }   // percent
uint64_t res_tex_heap_pool_bytes(void) {
    uint64_t kib = tex_heap_extra_kib();
    if (!kib) return 0;
    if (zgw_heap_share()) kib += kib * zgw_heap_share() / 100 + 1;
    if (texplace_on()) kib += TEXPLACE_PAD_KIB;
    return ((kib << 10) + 0x1fffff) & ~0x1fffffull;
}

// ---- the HeapDef table. BYML version 2..7, little endian ("YB"): a hash node is {u8 0xC1, u24 count} and count
// entries {u24 key index, u8 type, u32 value}; an int (type 0xD1) is stored in the entry, so a size changes in place.
typedef struct { uint8_t *p; size_t n; uint32_t keys; } Byml;

static int u32_at(const Byml *b, size_t off, uint32_t *v) {
    if (off + 4 > b->n) return 0;
    memcpy(v, b->p + off, 4);
    return 1;
}

static const char *key_name(const Byml *b, uint32_t k) {
    uint32_t head, at;
    if (!u32_at(b, b->keys, &head) || (head & 0xff) != 0xc2 || k >= head >> 8 || !u32_at(b, b->keys + 4 + 4 * k, &at) ||
        b->keys + at >= b->n || !memchr(b->p + b->keys + at, 0, b->n - b->keys - at))
        return NULL;
    return (const char *)b->p + b->keys + at;
}

// The offset of the value of hash node `node`'s entry `name`, which must have type `type`; 0 when there is none.
static size_t field(const Byml *b, uint32_t node, const char *name, uint8_t type) {
    uint32_t head;
    if (!u32_at(b, node, &head) || (head & 0xff) != 0xc1) return 0;
    for (uint32_t i = 0; i < head >> 8; i++) {
        uint32_t e;
        if (!u32_at(b, node + 4 + 8 * (size_t)i, &e)) return 0;
        const char *k = key_name(b, e & 0xffffff);
        if (k && !strcmp(k, name)) return e >> 24 == type ? node + 8 + 8 * (size_t)i : 0;
    }
    return 0;
}

static size_t heap_size_field(const Byml *b, uint32_t heaps, const char *heap) {
    size_t at = field(b, heaps, heap, 0xc1);
    uint32_t node;
    return at && u32_at(b, at, &node) ? field(b, node, "Size", 0xd1) : 0;
}

// A HeapDef in b's place (zstd frame in[0..n) with its content size, no dictionary): b.p malloc'd and *heaps its
// "Heaps" node; 0 when it is not one (b.p freed). why: what the log line says the caller keeps then.
static int heapdef_open(const void *in, size_t n, Byml *b, uint32_t *heaps, const char *why) {
    b->p = NULL;
    if (ZSTD_getDictID_fromFrame(in, n)) {
        rt_log("resolution: the HeapDef table needs a zstd dictionary; %s", why);
        return 0;
    }
    unsigned long long raw = ZSTD_getFrameContentSize(in, n);
    if (raw == ZSTD_CONTENTSIZE_UNKNOWN || raw == ZSTD_CONTENTSIZE_ERROR || raw > (64u << 20)) {
        rt_log("resolution: the HeapDef table is not a zstd frame with a size; %s", why);
        return 0;
    }
    *b = (Byml){malloc((size_t)raw), (size_t)raw, 0};
    if (!b->p) return 0;
    size_t got = ZSTD_decompress(b->p, b->n, in, n);
    uint32_t root;
    uint16_t ver = 0;
    if (!ZSTD_isError(got) && got == b->n && b->n >= 16) memcpy(&ver, b->p + 2, 2);
    size_t heaps_at = 0;
    if (ver >= 2 && ver <= 7 && !memcmp(b->p, "YB", 2) && u32_at(b, 4, &b->keys) && u32_at(b, 12, &root) &&
        (heaps_at = field(b, root, "Heaps", 0xc1)) && u32_at(b, heaps_at, heaps))
        return 1;
    free(b->p);
    b->p = NULL;
    return 0;
}

// HD texture packs made for the emulators ship their own HeapDef with "TextureHeap" and its parent grown (HDPacks.com's
// 4K pack for TotK: by 3,419,000 KiB, 3.3 GiB, for the emulators' 8 GB memory option). Served as it is, the game asks
// for that room and the application pool has none: it crashed at start (issue #673). So before mem_init sizes the pool,
// every switched-on mod's HeapDef is read (mods.c mods_peek_romfs: mods_scan needs paths main sets later) and the
// largest TextureHeap growth over the shipped size counts as TOTK_TEX_HEAP_EXTRA_MB (the larger of the two, at most
// 4 GiB). rom_made.c heap_sizes then serves another table grown by that amount in the pack's place: the table of the
// highest switched-on mod below it whose texture heap is not grown, else the game's own, so the other heaps keep the
// sizes the content that runs needs.
#define HEAPDEF_REL "System/HeapSize/Product.Nin_NX_NVN.HeapDef.byml.zs"
static struct { int done; uint64_t kib; } MT;

// "TextureHeap" of the HeapDef table in[0..n) in KiB; 0 when the table cannot be read or has no such size (the failure
// is logged with why).
static int32_t heapdef_tex_kib(const void *in, size_t n, const char *why) {
    Byml b;
    uint32_t heaps;
    size_t th_at = 0;
    int32_t th = 0;
    if (!heapdef_open(in, n, &b, &heaps, why)) return 0;
    if ((th_at = heap_size_field(&b, heaps, "TextureHeap"))) memcpy(&th, b.p + th_at, 4);
    else rt_log("resolution: the HeapDef table has no TextureHeap size; %s", why);
    free(b.p);
    return th;
}

static void mod_heapdef(const char *name, const char *romfs, void *ctx) {
    (void)ctx;
    char path[2300], why[400];
    if (snprintf(path, sizeof path, "%s/%s", romfs, HEAPDEF_REL) >= (int)sizeof path) return;
    uint64_t n = 0;
    uint8_t *in = plat_file_read(path, &n);
    if (!in) return;
    snprintf(why, sizeof why, "mod %s: its texture heap growth is left out", name);
    int32_t th = heapdef_tex_kib(in, (size_t)n, why);
    free(in);
    if (!th) return;
    int64_t grow = (int64_t)th - (int64_t)TEX_HEAP_KIB;
    if (grow > (int64_t)(TEX_HEAP_EXTRA_MAX_MB << 10)) grow = TEX_HEAP_EXTRA_MAX_MB << 10;
    if (grow > 0 && (uint64_t)grow > MT.kib) MT.kib = (uint64_t)grow;
    rt_log("resolution: mod %s ships a HeapDef with TextureHeap %d KiB (the game's %u KiB)%s", name, th, TEX_HEAP_KIB,
           grow > 0 ? ": the port grows the texture heap by the difference (res_tex_heap_pool_bytes)" : "");
}

// How much the HeapDef table under the RomFS root romfs grows TextureHeap over the game's own, in KiB; 0 when it has
// none, cannot be read or does not grow it. For the menu's Texture packs tab (texpacks.c), which lists every mod, the
// switched-off ones too.
uint64_t res_heapdef_file_tex_grow_kib(const char *romfs) {
    char path[2300], why[300];
    if (snprintf(path, sizeof path, "%s/%s", romfs, HEAPDEF_REL) >= (int)sizeof path) return 0;
    uint64_t n = 0;
    uint8_t *in = plat_file_read(path, &n);
    if (!in) return 0;
    snprintf(why, sizeof why, "the Texture packs tab does not count it");
    int32_t th = heapdef_tex_kib(in, (size_t)n, why);
    free(in);
    return th > (int32_t)TEX_HEAP_KIB ? (uint64_t)(th - (int32_t)TEX_HEAP_KIB) : 0;
}

static uint64_t mod_tex_heap_kib(void) {
    if (!MT.done) MT.done = 1, mods_peek_romfs(mod_heapdef, NULL);
    return MT.kib;
}

// Only such a table is swapped for the game's own (rom_made.c heap_sizes): a mod table that changes other heaps
// keeps them. A table it cannot read stays the base (logged).
int res_heapdef_tex_grown(const void *in, size_t n) {
    return heapdef_tex_kib(in, n, "the mod's table stays the base") > (int32_t)TEX_HEAP_KIB;
}

// A table that can stand in for an HD pack's (rom_made.c heap_sizes): readable, with TextureHeap at most the shipped
// size. A content mod's table (The Second Quest grows RSDB and UI for its own files) is one.
int res_heapdef_plain(const void *in, size_t n) {
    int32_t th = heapdef_tex_kib(in, n, "it does not stand in for the texture pack's table");
    return th > 0 && th <= (int32_t)TEX_HEAP_KIB;
}

int res_heapdef_build(const void *in, size_t n, void **out, size_t *out_n, int *actor_grown) {
    *actor_grown = 0;
    uint64_t extra = res_heap_extra_kib(), tex = tex_heap_extra_kib(), grass = res_grass_heap_extra_kib();
    uint64_t actor_extra = res_actor_heap_extra_kib(), mods_extra = mod_heaps_extra_kib();
    *out = NULL;
    if (!extra && !tex && !grass && !actor_extra && !mods_extra) return 0;
    Byml b;
    uint32_t heaps = 0;
    size_t dta_at = 0, gfx_at = 0;
    if (heapdef_open(in, n, &b, &heaps, "the game keeps its own resolution")) {
        dta_at = heap_size_field(&b, heaps, "DynamicTextureAllocatorMem");
        gfx_at = heap_size_field(&b, heaps, "Graphics");
    }
    if (!dta_at || !gfx_at) {
        rt_log("resolution: the HeapDef table has no DynamicTextureAllocatorMem / Graphics sizes; the game keeps its own "
               "resolution");
        free(b.p);
        return 0;
    }
    int32_t dta, gfx;
    memcpy(&dta, b.p + dta_at, 4);
    memcpy(&gfx, b.p + gfx_at, 4);
    int32_t dta2 = dta + (int32_t)extra, gfx2 = gfx + (int32_t)extra;
    memcpy(b.p + dta_at, &dta2, 4);
    memcpy(b.p + gfx_at, &gfx2, 4);
    int32_t th = 0, th2 = 0, gg = 0, gg2 = 0;
    if (tex) {   // TOTK_TEX_HEAP_EXTRA_MB: the world texture heap and its parent grow by the same amount
        static const char parent[] = "\xe3\x82\xb2\xe3\x83\xbc\xe3\x83\xa0\xe3\x82\xb0\xe3\x83\xa9\xe3\x83\x95"
                                     "\xe3\x82\xa3\xe3\x83\x83\xe3\x82\xaf\xe3\x82\xb9";   // ゲームグラフィックス
        size_t th_at = heap_size_field(&b, heaps, "TextureHeap"), gg_at = heap_size_field(&b, heaps, parent);
        if (th_at && gg_at) {
            memcpy(&th, b.p + th_at, 4);
            memcpy(&gg, b.p + gg_at, 4);
            // texplace sizes the TextureHeap sub-heap to pool + 24 MiB so the NVN pool can sit at its top
            // without adjust() reclaiming the gap; give its parent ゲームグラフィックス that 24 MiB so sibling
            // heaps (CreateModelScene) keep their full room.
            int32_t gg_pad = texplace_on() ? TEXPLACE_PAD_KIB : 0;
            th2 = th + (int32_t)tex, gg2 = gg + (int32_t)tex + gg_pad;
            memcpy(b.p + th_at, &th2, 4);
            memcpy(b.p + gg_at, &gg2, 4);
        } else {
            rt_log("resolution: the HeapDef table has no TextureHeap sizes; TOTK_TEX_HEAP_EXTRA_MB left out");
            tex = 0;
            if (!extra && !grass && !actor_extra && !mods_extra) {
                free(b.p);
                return 0;
            }
        }
    }
    if (grass) {
        size_t at = heap_size_field(&b, heaps, "\xe8\x8d\x89");   // 草, the grass heap
        if (at) {
            int32_t g, g2;
            memcpy(&g, b.p + at, 4);
            g2 = g + (int32_t)grass;
            memcpy(b.p + at, &g2, 4);
            rt_log("resolution: HeapDef grass heap %d -> %d KiB (TOTK_GRASS_RANGE)", g, g2);
        } else
            rt_log("resolution: the HeapDef table has no grass heap; grass_range may run out of grass memory");
    }
    if (actor_extra) {
        // ActorInstanceHeap and its parent Actor
        size_t ai_at = heap_size_field(&b, heaps, "ActorInstanceHeap");
        size_t a_at = heap_size_field(&b, heaps, "Actor");
        int32_t ai = 0, a = 0;
        if (ai_at && a_at) {
            memcpy(&ai, b.p + ai_at, 4);
            memcpy(&a, b.p + a_at, 4);
        }
        if (ai > 0 && a >= ai && a <= INT32_MAX - (int32_t)actor_extra) {
            int32_t ai2 = ai + (int32_t)actor_extra, a2 = a + (int32_t)actor_extra;
            memcpy(b.p + ai_at, &ai2, 4);
            memcpy(b.p + a_at, &a2, 4);
            *actor_grown = 1;
            rt_log("resolution: HeapDef ActorInstanceHeap %d -> %d KiB, Actor %d -> %d KiB (TOTK_DRAW_DISTANCE)",
                   ai, ai2, a, a2);
        } else
            rt_log("resolution: cannot grow ActorInstanceHeap and Actor for draw_distance");
    }
    if (mods_extra) {   // mod_heaps.c: room on top of the served sizes, a mod's own raise included
        int n;
        const ModHeapRoom *r = mod_heaps_rooms(&n);
        char line[512];
        size_t at = 0;
        line[0] = 0;
        for (int i = 0; i < n; i++) {
            size_t f = heap_size_field(&b, heaps, r[i].heap);
            int32_t v = 0, v2;
            if (f) memcpy(&v, b.p + f, 4);
            if (!f || v <= 0 || v > INT32_MAX - (int32_t)r[i].kib) {
                rt_log("resolution: the HeapDef table has no usable %s size; that heap keeps its own", r[i].heap);
                continue;
            }
            v2 = v + (int32_t)r[i].kib;
            memcpy(b.p + f, &v2, 4);
            if (at < sizeof line)
                at += (size_t)snprintf(line + at, sizeof line - at, "%s%s %d -> %d", at ? ", " : "", r[i].heap, v, v2);
        }
        rt_log("resolution: HeapDef room for content mods (mod_heap_room): %s KiB", line);
    }
    {   // What the game is handed and what this process has committed: the pair that decides whether the boot survives
        // (HEAP_GROWTH_MAX_KIB above). One line, so a working run and a failing one can be compared directly.
        double proc = 0, used = 0, limit = 0;
        plat_commit_info(&proc, &used, &limit);
        int32_t gfx_now = 0, grass_now = 0;
        if (gfx_at) memcpy(&gfx_now, b.p + gfx_at, 4);
        size_t gr_at = heap_size_field(&b, heaps, "\xe8\x8d\x89");
        if (gr_at) memcpy(&grass_now, b.p + gr_at, 4);
        rt_log("resolution: heaps grown: Graphics %d KiB, grass %d KiB, texture %d/%d KiB, growth %llu KiB; commit %.0f "
               "MB of %.0f MB", gfx_now, grass_now, th2, gg2,
               (unsigned long long)(res_heap_extra_kib() + res_grass_heap_extra_kib()), proc, limit);
    }
    size_t cap = ZSTD_compressBound(b.n);
    void *z = malloc(cap);
    size_t zn = z ? ZSTD_compress(z, cap, b.p, b.n, 1) : 0;
    free(b.p);
    if (!z || ZSTD_isError(zn)) {
        free(z);
        return 0;
    }
    *out = z;
    *out_n = zn;
    if (extra)
        rt_log("resolution: HeapDef DynamicTextureAllocatorMem %d -> %d KiB, Graphics %d -> %d KiB", dta, dta2, gfx,
               gfx2);
    if (tex)
        rt_log("resolution: HeapDef TextureHeap %d -> %d KiB and its parent %d -> %d KiB (TOTK_TEX_HEAP_EXTRA_MB or a "
               "mod's HeapDef)", th, th2, gg, gg2);
    return 1;
}

void res_heapdef_served(void) { R.heapdef_ok = 1; }

// ---- sun shadow map size: each frame the engine sizes its shadow cascades to the area they cover, down to about 400 near
// the ground, which draws foliage shadows blocky, and each change of size moves the shadow texels, so leaf shadows jump.
// A fixed size (the shadow set, recomp/patches-v121.txt) keeps them still and sharper. Page +92.
static void shadow_init(uint8_t *page) {
    if (!R.shadow) {
        rt_log("resolution: sun shadow map sized by the game (TOTK_SHADOW_RES=game)");
        return;
    }
    int set = rt_patch_set("shadow");
    if (set < 0) {
        rt_log("resolution: the generated C has no shadow patch set: the game sizes its shadow map");
        return;
    }
    int32_t n = (int32_t)R.shadow;
    memcpy(page + 92, &n, 4);
    rt_patch_switch(set, 1);
    rt_log("resolution: sun shadow map %ux%u (TOTK_SHADOW_RES)", R.shadow, R.shadow);
}

// ---- start: the patch page and the sets
static uint64_t pack(unsigned w, unsigned h) { return (uint64_t)h << 32 | w; }

// TOTK_SHADOW_RANGE (percent, 50 to 400; 100 = the game's): the sun's shadow cascades end at 20, 40, 80 and 160 m by
// the depth shadow parameters' defaults; in the field the shadow controller computes the boundaries from the camera
// each frame instead. Other values multiply the boundaries through the cascade patch set (recomp/patches-v143.txt and
// patches-v121.txt; the controller's sites take page +64 over 20 as the factor), so the sharp first cascade reaches further and the visible steps between cascades move away from the player, at the cost of shadow
// texels per metre (TOTK_SHADOW_SCALE pays that back).
static void res_shadow_range(void) {
    int pct = cfg_int("TOTK_SHADOW_RANGE"), set = rt_patch_set("cascade");
    if (pct == 100) return;
    if (set < 0) {
        rt_log("resolution: the generated C has no cascade patch set; shadow_range stays 100");
        return;
    }
    float k = (float)(pct < 50 ? 50 : pct > 400 ? 400 : pct) / 100.0f, d[4] = {20 * k, 40 * k, 80 * k, 160 * k};
    memcpy((uint8_t *)rt_patch_page() + 64, d, sizeof d);
    rt_patch_switch(set, 1);
    rt_log("resolution: shadow cascades end at %g, %g, %g and %g m", d[0], d[1], d[2], d[3]);
}

// The grass map's values on page +128..+144 (the grass patch set): extent, step, the two texture sizes, and the
// half extent main+0x206340c picks instead of the extent. On 1.1.0, +148 holds the reciprocal distance scale for
// blade and cross-grass selection. Texture sizes stay multiples of 32.
// grass_cut_px: the side of the smaller texture, the cut map the game's CPU code reads (res_grass_cut_px): the game's
// 128, or what the set made of it, larger or smaller.
static uint32_t grass_cut_px = 128;
uint32_t res_grass_cut_px(void) { return grass_cut_px; }
static void res_grass_range(void) {
    int pct = grass_pct(), set = rt_patch_set("grass");
    if (pct == 100) return;
    if (set < 0) {
        rt_log("resolution: this game version has no grass patch set; grass_range stays 100");
        return;
    }
    float k = pct / 100.0f, f[2] = {62.5f * k, 3.90625f * k}, half = 31.25f * k;
    uint32_t t[2] = {(uint32_t)(256 * pct / 100 + 16) / 32 * 32, (uint32_t)(128 * pct / 100 + 16) / 32 * 32};
    uint8_t *page = rt_patch_page();
    memcpy(page + 128, f, sizeof f);
    memcpy(page + 136, t, sizeof t);
    memcpy(page + 144, &half, sizeof half);
    if (RT_V110) {
        float inverse = 100.0f / (float)pct;
        memcpy(page + 148, &inverse, sizeof inverse);
    }
    // Not on 1.1.0: blade patch selection and the far grass fade rings divide their distances by the view's LOD
    // factor; the set multiplies that factor by page +168, so the blades reach sqrt(pct / 100) times as far (2x at
    // 400 %). The first far ring's fade-out distances are multiplied by page +172 (page +176.. for the other rings,
    // left at 1), so that ring moves out pct / 100 times (4x at 400 %), as far as the far grass map reaches.
    // On 1.2.1 the blades stop at 1.35x: the game places none further out than about 1.4x whatever the factor and the
    // map size (measured at 200 and 400 %), and a larger factor ends them there in a hard stepped edge, before they
    // have faded. The ring keeps its pct / 100.
    float lod = sqrtf(100.0f / (float)pct);
    if (!RT_V110 && !RT_V143 && lod < 0.74f) lod = 0.74f;
    float ring = 100.0f / (float)pct / lod, lodv[5] = {lod, ring, 1.0f, 1.0f, 1.0f};
    if (!RT_V110) memcpy(page + 168, lodv, sizeof lodv);
    rt_patch_switch(set, 1);
    grass_cut_px = t[1];
    rt_log("resolution: grass map %g m, textures %ux%u and %ux%u, blade distance x%.2f, first far ring x%.2f "
           "(TOTK_GRASS_RANGE=%d)",
           f[0], t[0], t[0], t[1], t[1], RT_V110 ? k : 1.0f / lod, RT_V110 ? 1.0f : 1.0f / (lod * ring), pct);
}

void res_init(void) {
    // texplace takes 24 MiB more of ゲームグラフィックス (gg_pad in res_heapdef_build), so both follow texplace_on.
    int texplace = rt_patch_set("texplace");
    if (texplace >= 0 && !texplace_on()) rt_patch_disable(texplace);
    res_shadow_range();
    res_grass_range();
    if (!bigger()) {
        rt_log("resolution: the game's own (output 1920x1080, scene 1600x900)");
        shadow_init(rt_patch_page());
        return;
    }
    int output = rt_patch_set("output"), scene = rt_patch_set("scene");
    if (output < 0 || scene < 0) {
        rt_log("resolution: the generated C has no output and scene patch sets; the game keeps its own resolution");
        return;
    }
    fs_init();   // rom_made.c serves the grown HeapDef from here on (res_heapdef_served)
    if (res_heap_extra_kib() && !R.heapdef_ok) {   // sizes at or below the shipped ones fit the shipped heaps
        rt_log("resolution: no grown HeapDef table; the game keeps its own resolution");
        return;
    }
    uint8_t *page = rt_patch_page();
    double k = scene_scale();
    int scene_on = R.scene_set || (!RT_V143 && (R.ow != BASE_W || R.oh != BASE_H));
    // Handheld, 1.4.3 draws a 1280x720 canvas unless the output patch is on, whatever the output setting (measured: a
    // 1920x1080 output with the patch off composed the frame at 1280x720 and only the swapchain was 1920x1080). With
    // the scene patch on the output patch is switched on too, so the canvas is the output size that scene_scale and
    // the heap size (res_heap_extra_kib) assume.
    int output_on = R.ow != BASE_W || R.oh != BASE_H || (RT_V143 && scene_on && ov_handheld());
    float sc[2] = {(float)(R.sw / k), (float)(R.sh / k)};
    uint64_t out = pack(R.ow, R.oh), none = 0;
    memcpy(page + 16, sc, sizeof sc);
    memcpy(page + 32, &out, 8);
    memcpy(page + 40, &none, 8);
    memcpy(page + 48, &out, 8);
    rt_patch_switch(output, output_on);
    rt_patch_switch(scene, scene_on);
    R.on = 1;
    if (R.live) g_fnprof = 1;   // until the game sets its render size: res_fn_hit, or res_present gives up
    // Another shape than 16:9 (more than 1% off): the camera takes the output's ratio (recomp/patches-v121.txt and
    // patches-v143.txt, set aspect), so a 21:9 output shows more of the world at the sides instead of a stretched 16:9 view. The HUD's layouts
    // for that shape come from romfs-patches-<w>x<h> (rom_patches.c rom_patches_load, tools/make_romfs_patches.py --aspect).
    double ratio = (double)R.ow / R.oh, game = (double)BASE_W / BASE_H;
    int aspect = rt_patch_set("aspect");
    if (!res_is_16x9(R.ow, R.oh)) {
        if (aspect < 0) {
            rt_log("resolution: output %ux%u is not 16:9 and this game version has no camera aspect patch; the view "
                   "is stretched", R.ow, R.oh);
        } else {
            float r = (float)ratio;
            memcpy(page + 56, &r, sizeof r);
            rt_patch_switch(aspect, 1);
            rt_log("resolution: camera aspect ratio %.4f (16:9 is %.4f)", ratio, game);
            if (ratio < game) vert_plus_init(ratio / game);
        }
    } else {
        rt_patch_switch(aspect, 0);   // the page holds no ratio
    }
    // The full map draws its names and icon groups only within +-960 x +-540 of its centre, the 1920x1080 layout's half
    // size (recomp/patches-v143.txt, set mapview). The screen's layout (tools/ultrawide_layout.py) makes the map as wide
    // or as tall as the screen, which is 960 / k by 540 in those units on a wider screen and 960 by 540 / k on a narrower
    // one (k: the layout's root scale), so the bounds take that size and the names fill the map (#1560).
    int mapview = rt_patch_set("mapview");
    if (mapview >= 0) {
        int other = !res_is_16x9(R.ow, R.oh);
        if (other) {
            float w = (float)(960.0 * fmax(1.0, ratio / game)), h = (float)(540.0 * fmax(1.0, game / ratio));
            float b[4] = {-w, w, -h, h};
            memcpy(page + 152, b, sizeof b);   // before the switch: a site that sees it on reads the bounds
            rt_log("resolution: the map's names and icons within %.0f x %.0f of its centre", w, h);
        }
        rt_patch_switch(mapview, other);
    }
    shadow_init(page);
    rt_log("resolution: output %ux%u, scene %ux%u%s; texture heap +%llu KiB", R.ow, R.oh, R.sw, R.sh,
           scene_on ? "" : " (the game's own 5/6 of the output)", (unsigned long long)res_heap_extra_kib());
}

// DLSS upscaling: textures are sampled for the output's resolution, not the scene's, so their detail survives the
// scaling: log2(scene / output) of the sizes in effect, 0 for a scene as large as the output or larger. That counts
// dlaa with render_scale = game too, whose scene is the game's 5/6 of the output (issue 317; it took 0 there before).
// vk_dlaa.c dlss_mode subtracts 1 more, as NVIDIA's DLSS guide (section 3.5) and AMD's FSR docs ask.
float res_dlss_lod_bias(void) {
    unsigned o[2], s[2];
    res_sizes(o, s);
    return s[0] < o[0] ? (float)log2((double)s[0] / o[0]) : 0.0f;
}

// 16:9 within 1% (1366x768 counts): the shape the game's own layouts and camera are made for.
int res_is_16x9(unsigned w, unsigned h) {
    double rel = ((double)w / h) / ((double)BASE_W / BASE_H);
    return rel >= 0.99 && rel <= 1.01;
}

// The game resolution asks for a romfs-patches-<w>x<h> overlay: it is not 16:9 and the game version has the camera
// aspect patch (set aspect); the UI layouts of another shape only fit a camera that follows the same shape.
int res_wants_wide_overlay(const unsigned out[2]) {
    return !res_is_16x9(out[0], out[1]) && rt_patch_set("aspect") >= 0;
}

// Field of view (TOTK_FOV, percent of the game's own, 70..140, live): the camera's vertical view angle times the factor
// on page +60 (recomp/patches-v110.txt, patches-v121.txt and patches-v143.txt, set fov). The horizontal angle follows
// through the aspect ratio. A factor of 1 switches the set off, so the camera code is the game's own. Runs on a settings
// change (gfx_present.c window_settings_live), the first time at the first present.
//
// Vert+ (TOTK_VERT_PLUS, off by default; the Display tab's row under the field of view): the camera keeps the game's vertical view angle at every shape, so a shape
// narrower than 16:9 (16:10, 3:2, 4:3) showed less of the world at the sides than 16:9 does. The factor is then also
// multiplied by the one that gives the game's default view the horizontal angle it has at 16:9: tan(v'/2) = tan(v/2)
// * (16/9) / aspect, so v' / v = 2 atan(tan(v/2) k) / v with k = 16:9 over the aspect. v is the game's default
// vertical angle, 51.2 degrees, measured on 1.4.3 at Lookout Landing: a 4:3 frame at TOTK_FOV=130 is a 16:9 frame of
// the same moment scaled by 0.730 about its middle (tan(v/2) / tan(1.3 v/2) = 0.730 gives v = 51.2). The patch scales
// the angle linearly, so a zoomed view (the bow, the scope) gets the same factor, a few percent short of the exact one.
#define FOV_MIN 70
#define FOV_MAX 140
#define VERT_PLUS_V (51.2 * 3.14159265358979 / 180)
static float vert_plus_k = 1;   // set by res_init (vert_plus_init) for a camera narrower than 16:9

static void vert_plus_init(double ratio_over_16x9) {
    double k = 1 / ratio_over_16x9, v = VERT_PLUS_V;
    vert_plus_k = (float)(2 * atan(tan(v / 2) * k) / v);
}

void res_fov_live(void) {
    static int set = -2, shown = 100, shown_vp = 0;   // the game's own view: nothing to write until one changes
    if (set == -2) set = rt_patch_set("fov");
    int pct = cfg_int("TOTK_FOV");
    pct = pct < FOV_MIN ? FOV_MIN : pct > FOV_MAX ? FOV_MAX : pct;
    int vp = vert_plus_k != 1 && cfg_bool("TOTK_VERT_PLUS");
    if (pct == shown && vp == shown_vp) return;
    // Graphics probes can present without loading the game. Leave the change pending until the patch page exists.
    uint8_t *page = rt_patch_page();
    if (set >= 0 && !page) return;
    shown = pct, shown_vp = vp;
    if (set < 0) {
        if (pct != 100 || vp)
            rt_log("resolution: this game version has no field-of-view patch; TOTK_FOV=%d and Vert+ do nothing", pct);
        return;
    }
    float k = pct / 100.0f * (vp ? vert_plus_k : 1);
    memcpy(page + 60, &k, sizeof k);   // before the switch: a site that sees it on reads k
    rt_patch_switch(set, k != 1);
    if (vp)
        rt_log("resolution: field of view %d%% of the game's, times %.4f for Vert+ (the 16:9 width at this narrower "
               "shape)", pct, vert_plus_k);
    else
        rt_log("resolution: field of view %d%% of the game's", pct);
}

// TOTK_DYNAMIC_RES = 0 holds the game's dynamic resolution at 100 % (patches-v110.txt, patches-v121.txt and patches-v143.txt,
// set fixres), so the scene renders at the size render_scale chose. The game picks its tier (100, 90 or 80 %) mostly
// from a fixed cost model made for the Switch: one term grows with the object counts, one with (scene width / 1600)
// squared. The GPU time it also measures (two NVN report timestamps, a frame apart) only lowers that prediction when the
// GPU is slower than the model says, which a PC GPU never is, so the model alone decides. Measured on 1.2.1: a
// 2867-wide scene stays at 100 %, one wider than about 2970 does not, and a 4267-wide one (5120x1440 at render_scale
// 83) fits no tier and falls back to 80 % every frame, whatever the GPU's load. 1 (the default) leaves the game's own
// stepping and the set off. Runs on a settings change (gfx_present.c window_settings_live), like res_fov_live.
// Any scene upscaler (DLSS, FSR 3.1 or FSR 4) holds it at 100 % whatever dynamic_res says, as codexx-dev's pull request
// #1245 does for its FSR: each tier is a scene of another size, so every step starts the upscaler's history again, and
// below 100 % the game ends its frame another way (a frame log on 1.4.3: its copy shader scales the scene straight into
// the output-sized target instead of the scaling FXAA draw), which #1245 measured as a picture that went soft and sharp
// in turns at a 2560x1440 scene. DLSS lacked the hold until a player reported the whole picture shaking with a
// 3840x2160 scene at DLSS Native and dynamic resolution on, a scene too wide for the 100 % tier, that stopped with the
// upscaler off. A 1280x720 scene (1080p, quality) stayed at 100 % through a 70 s town run, so it gains nothing there;
// the hold matters for the wide scenes the cost model steps down.
void res_dynres_live(void) {
    static int set = -2, shown = -1;
    if (set == -2) set = rt_patch_set("fixres");
    int up = vk_upscaler_on();
    int dyn = cfg_bool("TOTK_DYNAMIC_RES") && !up;
    int state = dyn | up << 1;
    if (state == shown) return;
    shown = state;
    if (set < 0) {
        if (!dyn) rt_log("resolution: this game version has no fixed-resolution patch; the game keeps its dynamic resolution");
        return;
    }
    rt_patch_switch(set, !dyn);
    rt_log("resolution: dynamic resolution %s",
           dyn   ? "on: the game's own 100, 90 or 80 %"
           : up  ? "off while an upscaler (DLSS or FSR) upscales the scene: the scene stays at 100 %"
                 : "off: the scene stays at 100 %");
}

void res_wanted(unsigned out[2]) {
    decide();
    out[0] = R.ow, out[1] = R.oh;
}

void res_asked(unsigned out[2]) {
    decide();
    out[0] = R.aw, out[1] = R.ah;
}

// A TOTK_DLSS change while the game runs (vk_dlaa.c, at a present): the new scene size goes to the patch page, where
// the game reads it when it sets its render size (main+0x585e48). 1.4.3 does that once, at start: its renderer setup
// (main+0x7000e67028) calls main+0x585bd0(renderer, force), which picks the console mode's sizes and flags the render
// targets for re-creation. The setup call is caught through the function-entry hook (res_fn_hit, on only until then),
// and the next nvnQueuePresentTexture on the game's thread calls it again with force set (res_present), between frames
// as at start. The heap was sized for the largest scene a mode asks for. 1 when the size changed.
#define SET_RENDER_SIZE 0x7000585bd0ull
static uint64_t renderer;          // x0 of the game's own call of SET_RENDER_SIZE
static volatile int size_pending;  // the page holds a size the game has not set yet

void res_fn_hit(uint64_t addr, uint64_t x0) {
    if (addr != SET_RENDER_SIZE) return;
    renderer = x0;
    g_fnprof = 0;
    rt_log("resolution: renderer at %#llx; the scene size can change while the game runs", (unsigned long long)x0);
}

void res_present(Cpu *c) {
    // Should the game set its render size before res_init or never, the hook (FN_ENTER of the hooked functions,
    // recomp/patches-v143.txt `hook`) stops after 1800 presents (half a minute at 60 fps) and modes change at the
    // next start.
    static unsigned waited;
    if (g_fnprof && !renderer && ++waited == 1800) {
        g_fnprof = 0;
        rt_log("resolution: the game's render size setup was not seen; DLSS modes change at the next start");
    }
    if (!size_pending || !renderer) return;
    size_pending = 0;
    Cpu keep = *c;   // the guest's registers as at the present call: the setup runs as if it never happened
    rt_call(c, SET_RENDER_SIZE, 2, (uint64_t)renderer, (uint64_t)1);
    memcpy(c->x, keep.x, sizeof c->x);   // x0-x30 and sp (x[31]); the guest call returned with sp as it was anyway
    memcpy(c->v, keep.v, sizeof c->v);
    c->nzcv = keep.nzcv, c->fpsr = keep.fpsr;
    rt_log("resolution: the game set the scene size %ux%u", R.sw, R.sh);
}

int res_dlss_mode(const char *m) {
    decide();
    double k = dlss_share(m);
    if (k == R.dlss_k || !R.on) return 0;
    if (!RT_V143 || !renderer) {
        rt_log("resolution: DLSS %s takes effect at the next start (the game set its render size already)", m);
        return 0;
    }
    R.dlss_k = k;
    unsigned w, h;
    scene_for(k ? k : R.base_k, &w, &h);
    if (w == R.sw && h == R.sh) return 0;
    double s = scene_scale();
    float sc[2] = {(float)(w / s), (float)(h / s)};
    memcpy((uint8_t *)rt_patch_page() + 16, sc, sizeof sc);
    R.sw = w, R.sh = h;
    size_pending = 1;
    rt_log("resolution: DLSS %s: scene %ux%u", m, w, h);
    return 1;
}

void res_sizes(unsigned out[2], unsigned scene[2]) {
    decide();
    out[0] = R.on ? R.ow : BASE_W, out[1] = R.on ? R.oh : BASE_H;
    scene[0] = R.on ? R.sw : SCENE_W, scene[1] = R.on ? R.sh : SCENE_H;
}
