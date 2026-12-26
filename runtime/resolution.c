// The sizes the game draws at: its output (the canvas with the HUD, and the window's pictures) and its 3D scene, which
// ships as 1920x1080 and 1600x900. The game does all the drawing itself. The patch sets of recomp/patches-*.txt make it
// read the sizes, and some of its camera, shadow and grass numbers, from the patch page instead of its own code, and this
// file writes that page:
// - at the start, from the settings that need one (res_init);
// - at any time, for the field of view and the dynamic resolution (res_fov_live, res_dynres_live);
// - between two frames, for the scene of another DLSS mode, on 1.4.3 (res_dlss_mode).
// The heaps that hold the larger pictures are grown in heap_growth.c. Without the grown table the game keeps its sizes.
//
// TOTK_OUTPUT_RES is <width>x<height>. TOTK_RENDER_SCALE is the scene's side in percent of the output's, or "game" for
// the game's own five sixths; above 100 the scene is drawn larger than it is shown, which smooths its edges. The game
// scales the scene to the output itself (FSR 1, its last pass), and vk_fsr.c the output to the window.
#ifndef _WIN32
#include <dirent.h>
#endif
#include <math.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "ov.h"
#include "platform/platform.h"
#include "resolution_own.h"
#include "ui_text.h"

// ---- the part of the patch page this file writes; recomp/patches.py lists who has the rest
typedef struct { uint32_t w, h; } PageSize;
typedef struct {
    uint8_t others0[16];
    float scene_w, scene_h;     // +16
    uint8_t others1[8];
    PageSize canvas;            // +32
    uint64_t renderer;          // +40: written by the patched code (1.2.1 its renderer, 1.4.3 its display settings)
    PageSize window;            // +48
    float aspect;               // +56
    float fov;                  // +60: times the game's own angle
    float cascade_ends[4];      // +64: metres
    uint8_t others2[12];
    int32_t shadow_side;        // +92
    uint8_t others3[32];
    float grass_extent, grass_step;               // +128: metres
    uint32_t grass_side, grass_cut_side;          // +136: texels
    float grass_half, grass_inverse;              // +144; the second on 1.1.0
    float map_left, map_right, map_bottom, map_top;   // +152
    float blade_lod, far_ring[4];                 // +168: 1.2.1 and 1.4.3
} PatchPage;
_Static_assert(offsetof(PatchPage, canvas) == 32 && offsetof(PatchPage, fov) == 60 && offsetof(PatchPage, shadow_side) == 92 &&
               offsetof(PatchPage, grass_extent) == 128 && offsetof(PatchPage, map_left) == 152 &&
               offsetof(PatchPage, far_ring) == 172, "the patched code reads these places");

static PatchPage *page(void) { return rt_patch_page(); }

// ---- upscaler libraries beside the program
// The sizes are settled before there is a graphics device to ask, so the files tell whether an upscaler can run. Where
// the program itself cannot be found the answer is yes: the upscaler then says no later, with a reason of its own.
static int program_folder(char *path, size_t cap) {
    char *end = plat_exe_path(path, cap) ? plat_last_sep(path) : NULL;
    if (end) *end = 0;
    return end != NULL;
}

#ifdef _WIN32
static int beside_program(const char *folder, const char *file) {
    char path[1024 + 64];
    snprintf(path, sizeof path, "%s/%s", folder, file);
    return plat_file_exists(path);
}
static int find_dlss(const char *folder) { return beside_program(folder, "nvngx_dlss.dll"); }
static int find_ffx(const char *folder) {   // the loader looks for the upscaler next to itself
    return beside_program(folder, "amd_fidelityfx_loader_vk.dll") && beside_program(folder, "amd_fidelityfx_upscaler_vk.dll");
}
#else
static int find_dlss(const char *folder) {   // its name ends in its version
    static const char stem[] = "libnvidia-ngx-dlss.so.";
    DIR *d = opendir(folder);
    if (!d) return 1;
    struct dirent *e;
    while ((e = readdir(d)) && strncmp(e->d_name, stem, sizeof stem - 1)) {}
    closedir(d);
    return e != NULL;
}
#endif

int res_dlss_dll(void) {
    static int found = -1;
    char folder[1024];
    if (found < 0) found = !program_folder(folder, sizeof folder) || find_dlss(folder);
    return found;
}

int res_ffx_dlls(void) {
#ifdef _WIN32
    static int found = -1;
    char folder[1024];
    if (found < 0) found = !program_folder(folder, sizeof folder) || find_ffx(folder);
    return found;
#else
    return 0;   // AMD has them for Windows only
#endif
}

static int upscaler_can_run(void) {
    switch (vk_upscaler_engine()) {
    case UPSCALER_DLSS: return res_dlss_dll();
    case UPSCALER_FSR4: return res_ffx_dlls();
    case UPSCALER_FSR3:
    case UPSCALER_TAA: return 1;   // in the program itself
    default: return 0;
    }
}

// ---- the sizes
static struct {
    int settled;
    ResSize asked;      // the output the setting names
    ResSize out;        // the output drawn: the same unless the HUD lacks a layout for its shape
    ResSize scene;
    double share;       // the scene's side by the output's, without a DLSS mode
    double mode_share;  // the same by the DLSS mode; 0: none has a say
    int own_scene;      // the game must be told the scene's size
    int can_change;     // a DLSS mode can take effect while the game runs
    unsigned shadow;    // the sun's shadow map; 0: sized by the game
    unsigned shadow_asked;   // before the heap budget: every scene of a run is measured beside this one
    int table_served;   // the game gets the heap table with room for all this
    int in_effect;      // the game was told
} S;

int res_is_16x9(unsigned w, unsigned h) {   // within 1 %, so that 1366x768 is
    double times = (double)w / h * 9 / 16;
    return times >= 0.99 && times <= 1.01;
}

int res_wants_wide_overlay(const unsigned out[2]) { return !res_is_16x9(out[0], out[1]) && rt_patch_set("aspect") >= 0; }

static ResSize read_output(void) {
    const char *v = cfg_value("TOTK_OUTPUT_RES");
    ResSize s;
    char more;
    if (sscanf(v, "%ux%u%c", &s.w, &s.h, &more) == 2 && s.w >= 1280 && s.w <= 7680 && s.h >= 720 && s.h <= 4320)
        return (ResSize){s.w & ~1u, s.h & ~1u};
    rt_log("resolution: TOTK_OUTPUT_RES=%s is not <width>x<height> in 1280x720..7680x4320; 1920x1080", v);
    return RES_OUT;
}

// The setting's scene share; 0 for the game's own.
static double read_share(void) {
    const char *v = cfg_value("TOTK_RENDER_SCALE");
    if (!strcmp(v, "game")) return 0;
    char *end;
    double percent = strtod(v, &end);
    if (end != v && !*end && percent >= 25 && percent <= 400) return percent / 100;
    rt_log("resolution: TOTK_RENDER_SCALE=%s is not game or a percentage 25..400; game", v);
    return 0;
}

static unsigned read_shadow(void) {
    const char *v = cfg_value("TOTK_SHADOW_RES");
    if (!strcmp(v, "game")) return 0;
    unsigned side = (unsigned)atoi(v);
    if (side >= 256 && side <= 4096 && side % 8 == 0) return side;
    rt_log("resolution: TOTK_SHADOW_RES=%s is not game or a size 256..4096 (a multiple of 8); game", v);
    return 0;
}

// The HUD of another shape than 16:9 needs its layouts redone (romfs-patches-<w>x<h>, which Setup makes and a developer
// makes by hand). A 16:9 HUD stretched over a wider view is worse than bars, so without them the game draws the largest
// 16:9 picture that fits and gfx_present.c puts the bars.
static ResSize output_with_hud(ResSize asked) {
    unsigned as_words[2] = {asked.w, asked.h};
    if (cfg_get("TOTK_ROMFS_PATCHES") || !res_wants_wide_overlay(as_words) || romfs_shaped_ready(asked.w, asked.h))
        return asked;
    ResSize fits = asked;
    if (asked.w * 9 <= asked.h * 16) fits.h = asked.w * 9 / 16 & ~1u;
    fits.w = fits.h * 16 / 9 & ~1u;
    rt_log("resolution: no romfs-patches-%ux%u for the HUD at this shape; the game draws %ux%u (16:9) and the present adds "
           "bars. Make the layout with: tools/make_romfs_patches.py --version <v121|v143> --aspect %ux%u --out "
           "build/<version>/romfs-patches-%ux%u", asked.w, asked.h, fits.w, fits.h, asked.w, asked.h, asked.w, asked.h);
    menu_toast(UI_RES_FALLBACK, 4000);
    return fits;
}

// The scene's share of the output under a TOTK_DLSS mode; 0 when the mode leaves it alone (dlaa) or no upscaler would
// scale the smaller scene up again.
static double share_of_mode(const char *mode) {
    double share = !strcmp(mode, "quality") ? 2.0 / 3 : !strcmp(mode, "balanced") ? 0.58 : !strcmp(mode, "performance") ? 0.5
                 : !strcmp(mode, "ultra_performance") ? 1.0 / 3 : 0;
    if (!share || !vk_upscaler_on()) return 0;
    if (upscaler_can_run()) return share;
    static int told;
    if (told++) return 0;
#ifdef _WIN32
    if (vk_upscaler_engine() == UPSCALER_FSR4)
        rt_log("resolution: FSR 4 %s needs amd_fidelityfx_loader_vk.dll and amd_fidelityfx_upscaler_vk.dll next to totk.exe, "
               "which are missing: the scene follows render_scale", mode);
    else
        rt_log("resolution: DLSS %s needs nvngx_dlss.dll next to totk.exe, which is missing: the scene follows render_scale",
               mode);
#else
    rt_log("resolution: DLSS %s needs libnvidia-ngx-dlss.so.<version> next to totk, which is missing: the scene follows "
           "render_scale", mode);
#endif
    return 0;
}

// A share of the output as a scene the game can take: 8192 a side at most, and past 4096 a side only as many pixels as
// the heap has room for. The heap alone never takes a scene below 4096, or an 8K output would lose the one it had.
static ResSize scene_at(double share, int *cut) {
    double w = S.out.w * share, h = S.out.h * share, side = fmax(w, h);
    double times = fmin(1, 8192 / side), pixels = heap_scene_pixels(S.out, S.shadow_asked);
    if (w * h * times * times > pixels) times = fmax(fmin(1, 4096 / side), sqrt(pixels / (w * h)));
    *cut = times < 1;
    return (ResSize){(unsigned)(w * times + 0.5), (unsigned)(h * times + 0.5)};
}

static void settle(void) {
    if (S.settled) return;
    S.settled = 1;
    S.asked = read_output();
    S.out = output_with_hud(S.asked);
    double scale = read_share();
    S.shadow_asked = read_shadow();
    S.share = scale ? scale : 5.0 / 6;

    const char *mode = cfg_value("TOTK_DLSS");
    S.mode_share = share_of_mode(mode);
    if (S.mode_share)
        rt_log("resolution: DLSS %s: the scene at %.0f %% of the output (render_scale ignored)", mode, S.mode_share * 100);
    S.can_change = RT_V143 && vk_upscaler_on() && upscaler_can_run();
    double share = S.mode_share ? S.mode_share : S.share;
    int cut;
    S.scene = scene_at(share, &cut);
    if (cut)
        rt_log("resolution: a %.0fx%.0f scene is larger than the port allows (8192 a side, a texture heap under 2 GiB past "
               "4096 a side); %ux%u", S.out.w * share, S.out.h * share, S.scene.w, S.scene.h);
    S.own_scene = scale || S.mode_share || S.can_change || cut;
    // The heaps cannot grow later, so they are made for the largest scene a change of mode can bring.
    ResSize most = S.can_change ? scene_at(fmax(S.share, 2.0 / 3), &cut) : S.scene;
    S.shadow = heap_growth_settle(S.out, most, S.shadow_asked);
}

static int larger_output(void) { return S.out.w != RES_OUT.w || S.out.h != RES_OUT.h; }

static void give(ResSize s, unsigned to[2]) { to[0] = s.w, to[1] = s.h; }

void res_wanted(unsigned out[2]) {
    settle();
    give(S.out, out);
}

void res_asked(unsigned out[2]) {
    settle();
    give(S.asked, out);
}

void res_sizes(unsigned out[2], unsigned scene[2]) {
    settle();
    give(S.in_effect ? S.out : RES_OUT, out);
    give(S.in_effect ? S.scene : RES_SCENE, scene);
}

// Textures of a scene that is scaled up are sampled as if for the output, so their detail is still there afterwards.
// Upscalers want one level more than this (vk_dlaa.c).
float res_dlss_lod_bias(void) {
    unsigned out[2], scene[2];
    res_sizes(out, scene);
    return scene[0] < out[0] ? (float)log2((double)scene[0] / out[0]) : 0;
}

void res_heapdef_served(void) { S.table_served = 1; }

// ---- telling the game
static void tell_scene(void) {
    // 1.4.3 multiplies the size it reads by its canvas width over the console mode's (main+0x585e48), 1920 docked and
    // 1280 handheld; 1.2.1 takes it as it is.
    double times = !RT_V143 ? 1 : (double)S.out.w / (ov_handheld() ? 1280 : RES_OUT.w);
    page()->scene_w = (float)(S.scene.w / times);
    page()->scene_h = (float)(S.scene.h / times);
}

static void tell_sizes(int output_set, int scene_set) {
    // 1.2.1 draws 1600x900 whatever the output is, so there the scene is told with every other output.
    int scene = S.own_scene || (!RT_V143 && larger_output());
    // Handheld, 1.4.3 has a canvas of 1280x720 unless it is told one, and the scene would be scaled by that.
    int output = larger_output() || (RT_V143 && scene && ov_handheld());
    tell_scene();
    page()->canvas = page()->window = (PageSize){S.out.w, S.out.h};
    page()->renderer = 0;
    rt_patch_switch(output_set, output);
    rt_patch_switch(scene_set, scene);
    S.in_effect = 1;
    if (S.can_change) g_fnprof = 1;   // to learn the renderer's address: res_fn_hit
}

static float vert_plus = 1;   // the factor that gives a narrower picture the width of a 16:9 view

// Of another shape than 16:9 the camera takes the output's: a wider picture shows more at the sides.
static void tell_shape(void) {
    int set = rt_patch_set("aspect");
    double shape = (double)S.out.w / S.out.h, times = shape / (16.0 / 9);
    int other = !res_is_16x9(S.out.w, S.out.h);
    if (other && set < 0) {
        rt_log("resolution: output %ux%u is not 16:9 and this game version has no camera aspect patch; the view is stretched",
               S.out.w, S.out.h);
    } else {
        if (other) page()->aspect = (float)shape;
        rt_patch_switch(set, other);
        if (other) {
            rt_log("resolution: camera aspect ratio %.4f (16:9 is %.4f)", shape, 16.0 / 9);
            // tan(v'/2) = tan(v/2) / times, for the game's usual upright angle of 51.2 degrees (measured on 1.4.3: a 4:3
            // picture at 130 % shows a 16:9 one at 0.730 of its size). The patch multiplies angles, so a zoomed view (bow,
            // scope) is a few percent off.
            double half = 25.6 * 3.14159265358979 / 180;
            if (times < 1) vert_plus = (float)(atan(tan(half) / times) / half);
        }
    }
    // The full map puts names and icons only within the layout's own 1920x1080 around its middle; the layout of another
    // shape is larger to the sides or up and down (tools/ultrawide_layout.py), and so are these bounds (#1560).
    int map = rt_patch_set("mapview");
    if (map < 0) return;
    if (other) {
        float x = (float)(960 * fmax(1, times)), y = (float)(540 * fmax(1, 1 / times));
        page()->map_left = -x, page()->map_right = x, page()->map_bottom = -y, page()->map_top = y;
        rt_log("resolution: the map's names and icons within %.0f x %.0f of its centre", x, y);
    }
    rt_patch_switch(map, other);
}

// The game sizes the sun's shadow map anew each frame to what it covers, down to about 400 texels near the ground, which
// makes the shadows of leaves blocky and lets them jump. One size for all frames keeps them sharp and still.
static void tell_shadow_size(void) {
    int set = rt_patch_set("shadow");
    if (!S.shadow) {
        rt_log("resolution: sun shadow map sized by the game (TOTK_SHADOW_RES=game)");
    } else if (set < 0) {
        rt_log("resolution: the generated C has no shadow patch set: the game sizes its shadow map");
    } else {
        page()->shadow_side = (int32_t)S.shadow;
        rt_patch_switch(set, 1);
        rt_log("resolution: sun shadow map %ux%u (TOTK_SHADOW_RES)", S.shadow, S.shadow);
    }
}

// TOTK_SHADOW_RANGE, percent: where the sun's four shadow cascades end. Further out the steps between them are away from
// the player, and each metre gets fewer texels, which TOTK_SHADOW_SCALE can pay back. In the field the game works the ends
// out itself; the patch there multiplies them by the first of these over 20.
static void tell_shadow_range(void) {
    int percent = cfg_int("TOTK_SHADOW_RANGE"), set = rt_patch_set("cascade");
    if (percent == 100) return;
    if (set < 0) {
        rt_log("resolution: the generated C has no cascade patch set; shadow_range stays 100");
        return;
    }
    float times = (float)(percent < 50 ? 50 : percent > 400 ? 400 : percent) / 100, *ends = page()->cascade_ends;
    for (int i = 0; i < 4; i++) ends[i] = (float)(20 << i) * times;
    rt_patch_switch(set, 1);
    rt_log("resolution: shadow cascades end at %g, %g, %g and %g m", ends[0], ends[1], ends[2], ends[3]);
}

// TOTK_GRASS_RANGE, percent: how far around the camera grass blades stand. The game keeps a map of the near grass, 62.5 m
// wide, in a texture of 256 texels and a second of 128 with the cut grass, which its CPU code reads too. Map, step and
// textures grow together, so a metre keeps its texels.
static uint32_t cut_side = 128;
uint32_t res_grass_cut_px(void) { return cut_side; }

static void tell_grass(void) {
    int percent = heap_grass_percent(), set = rt_patch_set("grass");
    if (percent == 100) return;
    if (set < 0) {
        rt_log("resolution: this game version has no grass patch set; grass_range stays 100");
        return;
    }
    PatchPage *p = page();
    float times = percent / 100.0f;
    p->grass_extent = 62.5f * times;
    p->grass_half = 31.25f * times;
    p->grass_step = 3.90625f * times;
    p->grass_side = (unsigned)(256 * percent / 100 + 16) / 32 * 32;   // whole tiles of 32
    p->grass_cut_side = (unsigned)(128 * percent / 100 + 16) / 32 * 32;
    if (RT_V110) p->grass_inverse = 100.0f / (float)percent;   // it picks its blades by this
    float blades = times, ring = 1;
    if (!RT_V110) {
        // The map reaches further than the blades. They, and the rings where the far grass fades, go by distance times a
        // level-of-detail factor: with the root of the setting's they reach twice as far at 400 %. The first ring takes a
        // second factor and so follows the map. 1.2.1 places no blade further out than about 1.4 times the usual, at 200
        // as at 400 %: a smaller factor would end them there in a hard edge before they have faded, so they stop at 1.35.
        float lod = sqrtf(100.0f / (float)percent);
        if (!RT_V143 && lod < 0.74f) lod = 0.74f;
        p->blade_lod = lod;
        p->far_ring[0] = 100.0f / (float)percent / lod;
        p->far_ring[1] = p->far_ring[2] = p->far_ring[3] = 1;
        blades = 1 / lod, ring = times;
    }
    rt_patch_switch(set, 1);
    cut_side = p->grass_cut_side;
    rt_log("resolution: grass map %g m, textures %ux%u and %ux%u, blade distance x%.2f, first far ring x%.2f "
           "(TOTK_GRASS_RANGE=%d)", p->grass_extent, p->grass_side, p->grass_side, cut_side, cut_side, blades, ring, percent);
}

void res_init(void) {
    settle();
    int far = rt_patch_set("texplace");
    if (far >= 0 && !heap_texture_far()) rt_patch_disable(far);
    tell_shadow_range();
    tell_grass();
    if (!larger_output() && !S.own_scene && S.shadow <= RES_SHADOW) {
        rt_log("resolution: the game's own (output 1920x1080, scene 1600x900)");
        tell_shadow_size();
        return;
    }
    int output = rt_patch_set("output"), scene = rt_patch_set("scene");
    if (output < 0 || scene < 0) {
        rt_log("resolution: the generated C has no output and scene patch sets; the game keeps its own resolution");
        return;
    }
    fs_init();   // makes the heap table: res_heapdef_served
    if (res_heap_extra_kib() && !S.table_served) {
        rt_log("resolution: no grown HeapDef table; the game keeps its own resolution");
        return;
    }
    tell_sizes(output, scene);
    tell_shape();
    tell_shadow_size();
    rt_log("resolution: output %ux%u, scene %ux%u%s; texture heap +%llu KiB", S.out.w, S.out.h, S.scene.w, S.scene.h,
           rt_patch_enabled(scene) ? "" : " (the game's own 5/6 of the output)", (unsigned long long)res_heap_extra_kib());
}

// ---- settings that follow the menu while the game runs (gfx_present.c settings_follow)

// TOTK_FOV, percent of the game's upright angle; the other follows by the shape. TOTK_VERT_PLUS: a picture narrower than
// 16:9 also gets the factor that shows as much at the sides as 16:9 does.
void res_fov_live(void) {
    static int shown = 100, shown_plus;
    int percent = cfg_int("TOTK_FOV"), plus = vert_plus != 1 && cfg_bool("TOTK_VERT_PLUS"), set = rt_patch_set("fov");
    percent = percent < 70 ? 70 : percent > 140 ? 140 : percent;
    if (percent == shown && plus == shown_plus) return;
    if (set >= 0 && !page()) return;   // a graphics probe without the game: later, when there is one
    shown = percent, shown_plus = plus;
    if (set < 0) {
        if (percent != 100 || plus)
            rt_log("resolution: this game version has no field-of-view patch; TOTK_FOV=%d and Vert+ do nothing", percent);
        return;
    }
    float times = percent / 100.0f * (plus ? vert_plus : 1);
    page()->fov = times;   // before the switch, whose code reads it
    rt_patch_switch(set, times != 1);
    if (plus)
        rt_log("resolution: field of view %d%% of the game's, times %.4f for Vert+ (the 16:9 width at this narrower shape)",
               percent, vert_plus);
    else
        rt_log("resolution: field of view %d%% of the game's", percent);
}

// TOTK_DYNAMIC_RES 0 keeps the scene at its full size. The game draws it at 100, 90 or 80 % by a cost it works out from
// object counts and the scene's width, made for the Switch's GPU: on 1.2.1 a scene wider than about 2970 never gets
// 100 %, however fast the PC is. Under an upscaler the size is always held: each step would start its history over, and
// below 100 % the game ends its frame another way (codexx-dev measured the picture going soft and sharp in turns, #1245).
void res_dynres_live(void) {
    enum { UNKNOWN, STEPS, HELD, HELD_FOR_UPSCALER };
    static int shown = UNKNOWN;
    int state = vk_upscaler_on() ? HELD_FOR_UPSCALER : cfg_bool("TOTK_DYNAMIC_RES") ? STEPS : HELD, set = rt_patch_set("fixres");
    if (state == shown) return;
    shown = state;
    if (set < 0) {
        if (state != STEPS)
            rt_log("resolution: this game version has no fixed-resolution patch; the game keeps its dynamic resolution");
        return;
    }
    rt_patch_switch(set, state != STEPS);
    rt_log("resolution: dynamic resolution %s",
           state == STEPS  ? "on: the game's own 100, 90 or 80 %"
           : state == HELD ? "off: the scene stays at 100 %"
                           : "off while an upscaler (DLSS or FSR) upscales the scene: the scene stays at 100 %");
}

// ---- another DLSS mode while the game runs
// 1.4.3 reads the scene's size when its renderer starts, in main+0x585bd0(renderer, force). A hook at function entries
// catches that call for the renderer's address. With force set the same function makes the pictures anew, which is safe
// where the game does it itself: between two frames, on the thread that presents.
#define GUEST_SET_SIZES 0x7000585bd0ull
static uint64_t renderer;
static atomic_int size_due;   // set by the menu's thread, taken by the game's

void res_fn_hit(uint64_t function, uint64_t x0) {
    if (function != GUEST_SET_SIZES) return;
    renderer = x0;
    g_fnprof = 0;   // the hook costs every call a little
    rt_log("resolution: renderer at %#llx; the scene size can change while the game runs", (unsigned long long)x0);
}

int res_dlss_mode(const char *mode) {
    settle();
    double share = share_of_mode(mode);
    if (share == S.mode_share || !S.in_effect) return 0;
    if (!RT_V143 || !renderer) {
        rt_log("resolution: DLSS %s takes effect at the next start (the game set its render size already)", mode);
        return 0;
    }
    S.mode_share = share;
    int cut;
    ResSize scene = scene_at(share ? share : S.share, &cut);
    if (scene.w == S.scene.w && scene.h == S.scene.h) return 0;
    S.scene = scene;
    tell_scene();
    atomic_store(&size_due, 1);
    rt_log("resolution: DLSS %s: scene %ux%u", mode, scene.w, scene.h);
    return 1;
}

void res_present(Cpu *c) {
    static unsigned waited;
    if (g_fnprof && !renderer && ++waited == 1800) {   // half a minute: it came before the hook, or never does
        g_fnprof = 0;
        rt_log("resolution: the game's render size setup was not seen; DLSS modes change at the next start");
    }
    if (!renderer || !atomic_exchange(&size_due, 0)) return;
    // The game does not know of this call, so it finds its registers as it left them.
    Cpu before = *c;
    rt_call(c, GUEST_SET_SIZES, 2, renderer, (uint64_t)1);
    memcpy(c->x, before.x, sizeof c->x);
    memcpy(c->v, before.v, sizeof c->v);
    c->nzcv = before.nzcv;
    c->fpsr = before.fpsr;
    rt_log("resolution: the game set the scene size %ux%u", S.scene.w, S.scene.h);
}
