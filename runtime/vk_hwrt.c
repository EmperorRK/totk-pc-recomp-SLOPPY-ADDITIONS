// Tier 2 Experimental Hardware Ray Tracing (Milestone 6 — opt-in via TOTK_HWRT=rtao|shadows|both, restart required).
// Captures TotK's G-buffer post-VS clip-space triangles via per-draw disjoint VK_EXT_transform_feedback slices
// (zero counter-buffer hazards, zero vkCmdBindPipeline conflicts), converts them to exact view-space triangles in
// hwrt_compact.comp, builds a dynamic per-frame BLAS + 1-instance TLAS via VK_KHR_acceleration_structure, traces
// RT Sun Shadows & Hardware RTAO via VK_KHR_ray_query (hwrt_trace.comp), and applies edge-aware joint-bilateral
// denoising & multi-bounce HDR compositing onto the scene target (hwrt_denoise.comp).
#include "vk_hwrt.h"

#include <math.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "hwrt_added_spv.h"
#include "hwrt_char_ambient_spv.h"
#include "hwrt_char_filter_spv.h"
#include "hwrt_char_trace_spv.h"
#include "hwrt_compact_spv.h"
#include "hwrt_skylight_spv.h"
#include "hwrt_sunlight_spv.h"
#include "hwrt_temporal_spv.h"
#include "msaa_fs_spv.h"   // the shared fullscreen-triangle vertex stage
#include "rt_matrix.h"   // Phase 10C: temporal reprojection (see hwrt_temporal.comp)
#include "hwrt_denoise_spv.h"
#include "hwrt_trace_spv.h"
#include "nvn_api.h"
#include "platform/platform.h"
#include "vk_exec.h"
#include "vk_matlayer.h"
#include "vk_pass.h"
#include "vk_prof.h"
#include "vk_rec.h"
#include "vk_rt_mat.h"
#include "vk_rt_mv.h"
#include "vk_rt_probes.h"
#include "vk_rt_scene.h"
#include "vk_scene.h"
#include "vk_wlight.h"

// Phase 10B: a vertex record is clip_pos (16 B) plus the UV0 vec4 (16 B) when the draw's fragment stage samples a
// material texture with an interpolated varying; draws without one keep the 16-byte position-only record. The buffer
// is sized for the wider record: 1572864 triangles x 96 B = 144 MiB. The camera's passes alone ask for 670,000 to
// 780,000 triangles in four outdoor scenes and 1,130,000 at the Lightning Temple's entrance (2026-12-16, the count
// in the "vk_hwrt: casters" log line); the cascades add 500,000 or more. A draw that finds the buffer full is not
// captured, and the terrain pass is the last camera pass, so an overflow takes the ground out first.
//
// That is the full size. A graphics card short of memory gets half (hwrt_short_of_memory): room for the camera's passes
// in the four outdoor scenes above, too little at the Lightning Temple's entrance, where far ground then casts nothing.
#define HWRT_FULL_TRIS      1572864u
#define HWRT_SMALL_TRIS     786432u
#define HWRT_MAX_XFB_TRIS   (H.max_tris)
#define HWRT_XFB_BYTES      ((VkDeviceSize)HWRT_MAX_XFB_TRIS * 96ull)
#define HWRT_XFB_STRIDE_MAX 32u
#define HWRT_RT_UV_BYTES    ((VkDeviceSize)HWRT_MAX_BLAS_TRIS * 48ull)  // 3 x vec4: UV0 + packed normal
#define HWRT_MAX_BLAS_TRIS  HWRT_MAX_XFB_TRIS                          // every captured triangle is a BLAS primitive
#define HWRT_RT_VERT_BYTES  ((VkDeviceSize)HWRT_MAX_BLAS_TRIS * 36ull) // 36 bytes/tri (3 * vec3)
#define HWRT_TRI_META_BYTES ((VkDeviceSize)HWRT_MAX_BLAS_TRIS * 4ull)  // per-tri flags + mat_id
// How far a sky ray looks for something between a surface and the sky, in metres (hwrt_trace.comp sky_visibility)
#define HWRT_SKY_REACH_M    40
// The counters the compute passes write and the next frame reads back: the trace's 20 values (hwrt_trace.comp
// RtStats) and the probes' eight after them (vk_rt_probes.h)
#define HWRT_STATS_BYTES    (RT_PROBE_STATS_OFF + RT_PROBE_STATS_BYTES)

typedef struct {
    int mode;         // startup-constant: 0=off, 1=rtao, 2=shadows, 3=both
    float strength;   // 0..1.5 (live)
    float softness;   // 0..1.0 (live)
    int static_cache; // 0|1 persistent world-space static BLAS cache (live)
    int debug;        // 0..9 (live)
    int alpha_test;   // 0|1 alpha cutout live toggle (TOTK_RT_ALPHA_TEST, default on)
    int cover_casts;  // 1 only in the B blocks of hwrt_ab = grass: ground cover casts like any other triangle
    float alpha_cut;  // 0..1 cutoff (TOTK_RT_ALPHA_CUT percent, default 50)
    float shadow_dist; // metres along the sun direction a primary shadow ray looks for a caster (default 60)
    int casters;      // 0|1 capture the sun's shadow cascade passes too (live)
    unsigned cascades; // bit n: capture cascade layer n (live, default all four)
    int sunlight;     // 0|1 the sun shadows go into the game's sunlight term before the composite (live, default 1)
    int chars;        // 0|1 characters get their own shadows at full size (live, hwrt_chars)
    int char_view;    // 1 show them alone (hwrt_debug 29)
    int lights;       // 0|1 placed lights get ray-traced shadows (live, default 1)
    float sky;        // 0..1 how much of its ambient light a place with no sky loses (live, hwrt_sky percent)
    int gi;           // 0|1 the GI probe (hwrt_gi), which takes the sky visibility's channel while it is on
    float rtgi;       // the bounce light of the world probes as a factor (live, rtgi percent; 0: off)
    float ambient;    // 0..1 how much of the game's ambient light the probes replace (live, rt_ambient percent)
} HwrtSnap;

// TOTK_HWRT_AB names one change the B blocks of an A/B run (TOTK_AB, perf.c rt_ab) make to the settings, so that one
// start of the game measures or shows both sides in the same weather: "off" idles ray tracing (no capture, no trace),
// "nocache" drops the static cells, "nocasters" the cascade capture, "noalpha" the cutout test, "grass" lets ground
// cover cast again (RT_DRAW_GROUND), "nochars" drops the detailed character shadows, "recapture" starts the capture over
// at a second G-buffer of a frame, "noambient" leaves the ambient light to the game (rt_ambient). Read once; without TOTK_AB every frame is an A frame.
enum { HWRT_AB_NONE, HWRT_AB_OFF, HWRT_AB_NOCACHE, HWRT_AB_NOCASTERS, HWRT_AB_NOALPHA, HWRT_AB_GRASS, HWRT_AB_NOCHARS,
       HWRT_AB_RECAPTURE, HWRT_AB_NOAMBIENT };

static int hwrt_test(void) {
    static int mode = -1;
    int m = __atomic_load_n(&mode, __ATOMIC_ACQUIRE);
    if (m >= 0) return m;
    static const char *const names[] = {"", "off", "nocache", "nocasters", "noalpha", "grass", "nochars", "recapture",
                                        "noambient"};
    const char *v = cfg_get("TOTK_HWRT_AB");
    int want = HWRT_AB_NONE;
    for (int i = 1; v && i < (int)(sizeof names / sizeof *names); i++)
        if (!strcmp(v, names[i])) want = i;
    if (want) rt_log("vk_hwrt: the B blocks of an A/B run change: %s (TOTK_HWRT_AB)", names[want]);
    __atomic_store_n(&mode, want, __ATOMIC_RELEASE);
    return want;
}

static struct {
    int mode_cached;  // -1 until queried
    unsigned seen;
    int cur;
    HwrtSnap snap[2];
    PlatMutex lock;
} P = {.mode_cached = -1, .seen = ~0u, .lock = PLAT_MUTEX_INIT};

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

static int parse_mode(const char *v) {
    if (!v) return 0;
    if (!strcmp(v, "both")) return 3;
    if (!strcmp(v, "shadows")) return 2;
    if (!strcmp(v, "rtao")) return 1;
    return 0;
}

// The levels of the menu's ray tracing row (rt_preset): the mode, the sky visibility's strength and the bounce light's
// each stands for. Off turns the mode off and leaves the other two as they are.
static const struct { const char *name, *mode; int sky, gi; } RT_LEVELS[] = {
    {"low", "shadows", 0, 0}, {"medium", "both", 60, 0}, {"high", "both", 60, 100}};

int vk_hwrt_preset_apply(const char *name) {
    if (!name) return 0;
    if (!strcmp(name, "off")) {
        cfg_set("TOTK_HWRT", "off");
        return 1;
    }
    for (size_t i = 0; i < sizeof RT_LEVELS / sizeof RT_LEVELS[0]; i++) {
        if (strcmp(name, RT_LEVELS[i].name)) continue;
        char v[16];
        cfg_set("TOTK_HWRT", RT_LEVELS[i].mode);
        snprintf(v, sizeof v, "%d", RT_LEVELS[i].sky);
        cfg_set("TOTK_HWRT_SKY", v);
        snprintf(v, sizeof v, "%d", RT_LEVELS[i].gi);
        cfg_set("TOTK_RTGI", v);
        return 1;
    }
    return 0;
}

// From the player's own values, also during an effects bypass: the menu writes the answer to rt_preset.
const char *vk_hwrt_preset_current(void) {
    const char *m = cfg_own_value("TOTK_HWRT");
    if (!parse_mode(m)) return "off";
    const char *kv = cfg_value("TOTK_HWRT_SKY");
    int sky = kv && *kv ? (int)(atof(kv) + 0.5) : 60, gi = (int)(cfg_own_double("TOTK_RTGI") + 0.5);
    for (size_t i = 0; i < sizeof RT_LEVELS / sizeof RT_LEVELS[0]; i++)
        if (!strcmp(m, RT_LEVELS[i].mode) && sky == RT_LEVELS[i].sky && gi == RT_LEVELS[i].gi) return RT_LEVELS[i].name;
    return "custom";
}

int vk_hwrt_supported(void) {
    VkCtx *c = vk_ctx();
    return c && c->has_ray_query && c->has_accel_struct && c->has_transform_feedback && c->has_buffer_device_address;
}

static int startup_mode(void) {
    int m = __atomic_load_n(&P.mode_cached, __ATOMIC_ACQUIRE);
    if (m >= 0) return m;
    plat_mutex_lock(&P.lock);
    if (P.mode_cached < 0) {
        int want = parse_mode(cfg_value("TOTK_HWRT"));
        if (want && !vk_hwrt_supported()) {
            VkCtx *c = vk_ctx();
            rt_log("vk_hwrt: TOTK_HWRT requested but GPU lacks required extensions (rq=%d as=%d xfb=%d bda=%d); disabled",
                   c ? c->has_ray_query : 0, c ? c->has_accel_struct : 0,
                   c ? c->has_transform_feedback : 0, c ? c->has_buffer_device_address : 0);
            want = 0;
        } else if (want) {
            rt_log("vk_hwrt: Tier 2 Experimental Hardware RT armed (mode=%s, disjoint XFB + BLAS/TLAS + VK_KHR_ray_query)",
                   cfg_value("TOTK_HWRT"));
        }
        __atomic_store_n(&P.mode_cached, want, __ATOMIC_RELEASE);
    }
    m = P.mode_cached;
    plat_mutex_unlock(&P.lock);
    return m;
}

int vk_hwrt_xfb_enabled(void) { return startup_mode() != 0; }

static HwrtSnap read_snap(void) {
    int mode = startup_mode();
    unsigned v = cfg_version();
    if (__atomic_load_n(&P.seen, __ATOMIC_ACQUIRE) != v) {
        plat_mutex_lock(&P.lock);
        if (P.seen != v) {
            HwrtSnap *s = &P.snap[!P.cur];
            // Armed at start, the parts follow the setting: shadows, occlusion, both, or none (the capture idles).
            // Not armed, nothing was set up to capture the scene and the setting waits for a restart.
            s->mode = mode ? parse_mode(cfg_value("TOTK_HWRT")) : 0;
            s->strength = clampf((float)cfg_double("TOTK_HWRT_STRENGTH"), 0.0f, 150.0f) / 100.0f;
            s->softness = clampf((float)cfg_double("TOTK_HWRT_SOFTNESS"), 0.0f, 100.0f) / 100.0f;
            s->static_cache = cfg_bool("TOTK_RT_STATIC_CACHE");
            int dbg = (int)cfg_double("TOTK_HWRT_DEBUG");
            // 20, not 10: the temporal and GI diagnostics are numbered 12..17, and this clamp silently turned every one of them
    // into view 10 - which is why six attempts to look at a diagnostic showed a plausible picture of something else.
    s->debug = dbg < 0 ? 0 : dbg > 30 ? 30 : dbg;
            const char *av = cfg_value("TOTK_RT_ALPHA_TEST");
            s->alpha_test = av && *av ? (atoi(av) != 0) : 1;
            s->alpha_cut = clampf((float)cfg_double("TOTK_RT_ALPHA_CUT"), 0.0f, 100.0f) / 100.0f;
            // How far a shadow ray looks. 120 m was the constant until 2026-12-04 and it makes anything thin and far
            // cast a bar across the whole field at a low sun - geometry the game's own shadow map never shades, which is
            // why the picture disagreed with the rest of the art. 60 m keeps every nearby caster.
            s->shadow_dist = clampf((float)cfg_double("TOTK_HWRT_SHADOW_DIST"), 20.0f, 150.0f);
            // The G-buffer passes hold only what the camera's own culling kept, so a caster behind the camera or above
            // the frame is missing from the BLAS and its shadow with it. The sun's shadow map draws exactly the
            // casters the game itself shades with, wherever they are relative to the camera. Off unless asked for:
            // the four cascades ask for 500,000 triangles or more on top of the camera's (HWRT_MAX_XFB_TRIS has the
            // figures), and the game's own shadow map already shades what the camera cannot see. The ray-traced term
            // adds the contact detail that map is too coarse for.
            const char *cv = cfg_value("TOTK_HWRT_CASTERS");
            s->casters = cv && *cv ? (atoi(cv) != 0) : 0;
            const char *lv = cfg_value("TOTK_HWRT_CASCADES");
            s->cascades = lv && *lv ? (unsigned)atoi(lv) & 15u : 15u;
            // Darkening the finished colour also darkens the ambient light, the fog and glowing surfaces, which a
            // shadow does not touch; inside the sunlight term the rays take away direct sunlight only, as the game's
            // shadow maps do (vk_hwrt_sunlight).
            const char *sv = cfg_value("TOTK_HWRT_SUNLIGHT");
            s->sunlight = sv && *sv ? (atoi(sv) != 0) : 1;
            s->chars = cfg_bool("TOTK_HWRT_CHARS") ? 1 : 0;
            // A placed light's own shadows are marched through the depth on screen (wlight.comp contact), which
            // reaches 2.5 m and knows nothing the picture does not show; the rays go all the way to the light.
            const char *pv = cfg_value("TOTK_HWRT_LIGHTS");
            s->lights = pv && *pv ? (atoi(pv) != 0) : 1;
            // The game's ambient light reaches every surface alike, whatever stands over it; the rays ask how much
            // of the sky a place sees and the ambient light is scaled by it (hwrt_skylight.frag).
            const char *kv = cfg_value("TOTK_HWRT_SKY");
            s->sky = kv && *kv ? clampf((float)atof(kv), 0.0f, 100.0f) / 100.0f : 0.6f;
            s->gi = cfg_double("TOTK_HWRT_GI") > 0.5;
            // Light the sun puts on one surface and that surface passes on: the world light probes (vk_rt_probes.c)
            s->rtgi = clampf((float)cfg_double("TOTK_RTGI"), 0.0f, 300.0f) / 100.0f;
            // The probes in the place of the game's ambient light (hwrt_skylight.frag). The game's own holds light off
            // the ground too, so what replaces it always has the bounce light, at full strength when rtgi is off.
            s->ambient = clampf((float)cfg_double("TOTK_RT_AMBIENT"), 0.0f, 100.0f) / 100.0f;
            __atomic_store_n(&P.cur, !P.cur, __ATOMIC_RELEASE);
            __atomic_store_n(&P.seen, v, __ATOMIC_RELEASE);
        }
        plat_mutex_unlock(&P.lock);
    }
    HwrtSnap s = P.snap[__atomic_load_n(&P.cur, __ATOMIC_ACQUIRE)];
    int test = hwrt_test();
    if (test && rt_ab()) {
        if (test == HWRT_AB_OFF) s.mode = 0;
        else if (test == HWRT_AB_NOCACHE) s.static_cache = 0;
        else if (test == HWRT_AB_NOCASTERS) s.casters = 0;
        else if (test == HWRT_AB_NOALPHA) s.alpha_test = 0;
        else if (test == HWRT_AB_GRASS) s.cover_casts = 1;
        else if (test == HWRT_AB_NOCHARS) s.chars = 0;
        else if (test == HWRT_AB_NOAMBIENT) s.ambient = 0.0f;
    }
    if (s.ambient > 0.0f) {
        if (s.rtgi <= 0.0f) s.rtgi = s.ambient;
        // Without the scenery behind the camera a ray that way would see the sky, and the light would change with
        // every turn of the camera
        s.static_cache = 1;
    }
    if (s.debug == 29) s.debug = 0, s.char_view = 1;   // the picture in every pass but the last (denoise_composite)
    return s;
}

int vk_hwrt_wanted(void) {
    if (!vk_hwrt_xfb_enabled()) return 0;
    HwrtSnap s = read_snap();
    return s.mode != 0 && (s.strength > 0.0f || s.debug > 0);
}

static PlatMutex init_lock = PLAT_MUTEX_INIT;   // the first use sets ray tracing up once

static struct {
    int tried, ok, logged_init, logged_world, logged_cells;
    uint32_t max_tris;               // triangles the buffers have room for: HWRT_FULL_TRIS or HWRT_SMALL_TRIS
    int no_memory;                   // init_hwrt stopped because an allocation failed
    int frame_started;
    // The frame has been traced and its triangles are still in the buffer: the game can draw more of its G-buffer after
    // the lighting pass and light again, and that second trace needs the first part of the scene as well.
    int cap_kept;
    // The watch for ray tracing that flickers (vk_hwrt_world_frame_end, watch_counts): traces this frame and what kept one
    // from being made; world frames with a trace, and without one since; the first such frame; the lines and the total
    uint32_t w_traces, w_run, w_gap, w_gap_tris, w_gap_draws, w_logs, w_lost;
    const char *w_why, *w_gap_why;
    float w_tris;                    // the running mean of the triangles a trace holds
    uint32_t w_dip, w_dip_tris;      // traces in a row far below it, and the first one's count
    float w_hits;                    // the same for the pixels its rays found something over
    uint32_t w_hdip, w_hdip_n, w_hdip_far, w_hdip_tris;
    struct { uint32_t frame; uint16_t w, h, id; uint32_t n; char k; } trail[64];   // trail_add
    uint32_t trail_n;
    uint32_t cap_resumed, cap_resume_logs;   // such frames since the last log line; lines written about single ones
    VkDeviceSize xfb_cursor;
    int xfb_cleared_once;
    // Triangles streamed this frame. Records are 48 or 96 bytes a triangle depending on the draw, so the byte cursor
    // does not count them: the compactor numbers triangles by this and finds each one's bytes through its slice.
    uint32_t tri_cursor;
    uint32_t frame_draws;
    uint32_t frame_plants;    // camera-pass draws of the frame left out because they are grass or flowers
    uint32_t frame_overlay;   // camera-pass draws of the frame left out because they are no solid surface
    // Triangles the frame's draws asked for, whether or not the capture buffer had room: [0..2] the first three camera
    // passes that captured (the last also takes any later one), [3] the cascades. The log line compares them with
    // what was captured, which is how an overflow shows and which pass it cut.
    uint64_t want[4];
    uint32_t cam_pass;
    uint32_t frame_capped;    // draws of the frame cut at the per-draw limit
    uint32_t frame_idx;
    uint64_t draws_seen, draws_alpha_state, draws_scan_kill, draws_flagged;
    uint64_t draws_alpha_tex, draws_alpha_view, draws_alpha_slot;
    // Shadow-cascade capture (RT_DRAW_OWN_XFORM): the camera block the pass's draws were last seen with and its inverse,
    // and per frame: draws and triangles taken per cascade layer, draws refused for want of a usable camera block.
    uint64_t cas_addr;
    double cas_inv[16];
    int cas_ok;
    uint32_t cas_layer, cas_logged;
    uint32_t cas_draws[4], cas_tris[4], cas_refused, cas_full;
    float cas_extent[4];

    PFN_vkCmdPushDescriptorSetKHR push;
    PFN_vkCmdBindTransformFeedbackBuffersEXT cmd_bind_xfb;
    PFN_vkCmdBeginTransformFeedbackEXT cmd_begin_xfb;
    PFN_vkCmdEndTransformFeedbackEXT cmd_end_xfb;

    // Pipelines & descriptor layouts
    VkDescriptorSetLayout dsl_comp, dsl_trace0, dsl_den;
    VkPipelineLayout l_comp, l_trace, l_den;
    VkPipeline p_comp, p_trace, p_den;
    VkSampler lin_samp, near_samp;
    // Shadows in the sunlight term (vk_hwrt_sunlight): the alpha-only MIN-blend pass over the game's lighting target,
    // made on first use for that target's format. traced: this frame's rays are done and res_view holds the signal
    // the passes after the trace read (the accumulated one when the temporal pass ran); in_light: the sun shadows
    // went into the sunlight term, so the pass after the composite must not darken the colour again. Both are
    // cleared where a frame's capture starts (vk_hwrt_pass_prepare).
    VkDescriptorSetLayout dsl_sun;
    VkPipelineLayout l_sun;
    VkPipeline p_sun;
    VkFormat sun_fmt;
    int sun_failed, traced, in_light;
    // Sky visibility in the ambient light (vk_hwrt_sunlight): the blend pass over the game's ambient target,
    // hwrt_skylight.frag. sky_traced: this frame's trace put the sky visibility into the signal's blue channel;
    // sky_in: it went into the ambient light.
    VkDescriptorSetLayout dsl_sky;
    VkPipelineLayout l_sky;
    VkPipeline p_sky;
    VkFormat sky_fmt;
    int sky_failed, sky_traced, sky_in;
    uint32_t sky_applied, sky_missed;
    // What the game's light volumes add to the ambient target (hwrt_added.comp): an image of the target's size.
    // ad_from: the target the copy in it was made of, in this frame; added_finish then sets ad_ready.
    VkDescriptorSetLayout dsl_ad;
    VkPipelineLayout l_ad;
    VkPipeline p_ad;
    VkImage ad_img, ad_from;
    VmaAllocation ad_alloc;
    VkImageView ad_view;
    uint32_t ad_w, ad_h;
    int ad_tried, ad_failed, ad_ready;
    uint32_t sky_masked;   // frames of sky_applied that had the game's interior mask (skylight_apply)
    float cam_sky;      // the share of the sky the camera itself sees, smoothed (trace_frame); cam_sky_ok: measured
    int cam_sky_ok;
    // The bounce light (rtgi): what the last trace_frame left for the probes' rays (the frame's triangle count, whether
    // static cells are traced, its depth and albedo views, where its material records start), the probes' counters
    // read back, and a block bound in the probes' place while they are off.
    uint32_t tr_tris;
    int tr_cells;
    VkImageView tr_depth, tr_alb;
    float tr_rec_base;
    uint32_t probe_stats[RT_PROBE_STATS_BYTES / 4];
    uint32_t gi_applied;
    VkBuffer none_ubo;
    VmaAllocation none_alloc;
    VkImage none_vox;          // one voxel that stands in for the probes' colour cache
    VmaAllocation none_vox_alloc;
    VkImageView none_vox_view;
    int none_vox_fresh;        // its layout is still undefined
    int lvis_logged;
    // Detailed character shadows (char_frame): the scene's size, made while the setting is on
    VkDescriptorSetLayout dsl_ch[2];
    VkPipelineLayout l_ch[2];
    VkPipeline p_ch[2];
    VkImage ch_img[3], ch_none;
    VmaAllocation ch_alloc[3], ch_none_alloc;
    VkImageView ch_view[3], ch_none_view;
    VkBuffer ch_ubo;
    VmaAllocation ch_ubo_alloc;
    void *ch_ubo_ptr;
    uint32_t ch_w, ch_h;
    int ch_tried, ch_failed, ch_none_fresh;
    int ch_ready;       // this frame's characters are traced
    VkImage ch_light;   // the game's lighting target the full-size copy was made from this frame; none: no copy
    uint64_t ch_frame;  // the frame (gfx_counters.frames) ch_ready is about: ray tracing can stop from one to the next
    uint32_t ch_frames, ch_draws;   // since the last log line
    // The characters' ambient light from the probes (char_ambient): the scene's size, made while rt_ambient is on
    VkDescriptorSetLayout dsl_ca;
    VkPipelineLayout l_ca;
    VkPipeline p_ca;
    VkImage ca_img;
    VmaAllocation ca_alloc;
    VkImageView ca_view;
    uint32_t ca_w, ca_h;
    int ca_tried, ca_failed;
    int ca_ready;       // this frame's light is in it, for the frame ca_frame as ch_ready is for ch_frame
    uint64_t ca_frame;
    uint32_t ca_frames, ca_draws;   // since the last log line
    VkImageView res_view;
    uint32_t sun_applied, sun_missed;   // since the last log line: frames in the sunlight term, frames that fell back

    // Geometry capture & live dynamic BLAS buffers (static cache & multi-instance TLAS live in vk_rt_scene)
    VkBuffer xfb_buf, stats_buf, readback_buf, rt_vert_buf, tri_meta_buf, rt_uv_buf;
    VmaAllocation xfb_alloc, stats_alloc, readback_alloc, rt_vert_alloc, tri_meta_alloc, rt_uv_alloc;
    void *readback_ptr;
    uint64_t rt_vert_addr;

    VkBuffer blas_buf, scratch_buf;
    VmaAllocation blas_alloc, scratch_alloc;
    VkAccelerationStructureKHR blas;
    uint64_t blas_addr, scratch_addr;

    // Half-res raw RT output image (RG16F: r = sun_vis, g = rtao_vis)
    VkImage raw_img;
    // Placed lights: the half-size RGBA8 image the trace writes each traced light's visibility into, a channel a light
    // (hwrt_trace.comp u_lvis), the serials of the lights of this frame's trace by channel, and how many (0: none traced
    // this frame, vk_hwrt_light_vis gives nothing).
    VkImage lvis_img;
    VmaAllocation lvis_alloc;
    VkImageView lvis_view;
    uint32_t lvis_serial[4];
    int lvis_n;
    uint64_t lvis_frame;   // the frame (gfx_counters.frames) that trace belongs to: an older answer is not given out
    // Phase 10C: ping-pong history for the temporal pass. rgba16f so the accumulated signal and the frame
    // count survive; the temporal shader reads one and writes the other, then they swap.
    VkImage hist_img[2];
    VmaAllocation hist_alloc[2];
    VkImageView hist_view[2];
    int hist_parity, hist_ready;
    // hist_ready means the images EXIST; hist_valid means one has been written at least once. The layout choice
    // depends on the second: declaring GENERAL for an image that was never initialized is what produced the layout
    // validation error when this was first attempted.
    int hist_valid;
    // 1 when the image at hist_parity was written by the frame before this one: a frame on which the pass did not run
    // (a debug view, the setting off) leaves a history that belongs to an older camera and must not be read.
    int hist_valid_frame;
    // The temporal pass's camera block, a slice a frame (CAM_RING): the GPU can still be reading the frame before while
    // this one is recorded, and with one block for all it would carry its history by the wrong camera movement
    VkBuffer cam_buf;
    VmaAllocation cam_alloc;
    void *cam_ptr;
    float prev_rows[12];              // last frame's view rows, for reprojection
    float prev_px, prev_py;
    int have_prev_cam;
    VkDescriptorSetLayout dsl_temporal;
    VkPipelineLayout l_temporal;
    VkPipeline p_temporal;
    VmaAllocation raw_alloc;
    VkImageView raw_view;
    uint32_t hw, hh;
} H;

static uint64_t buf_bda(VkCtx *c, VkBuffer b) {
    VkBufferDeviceAddressInfo ai = {.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, .buffer = b};
    return vkGetBufferDeviceAddress(c->device, &ai);
}

static int make_buf(VkCtx *c, VkDeviceSize sz, VkBufferUsageFlags usage, VmaMemoryUsage musage,
                    VmaAllocationCreateFlags flags, VkBuffer *b, VmaAllocation *a, void **mapped) {
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = sz, .usage = usage,
                             .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
    VmaAllocationCreateInfo ai = {.usage = musage, .flags = flags};
    VmaAllocationInfo info = {0};
    if (vmaCreateBuffer(c->vma, &bi, &ai, b, a, &info) != VK_SUCCESS) {
        *b = VK_NULL_HANDLE;
        return 0;
    }
    if (mapped) *mapped = info.pMappedData;
    return 1;
}

static VkPipeline make_cs(VkCtx *c, VkPipelineLayout lay, const uint32_t *code, size_t bytes) {
    VkShaderModuleCreateInfo mi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = bytes, .pCode = code};
    VkShaderModule m = VK_NULL_HANDLE;
    if (vkCreateShaderModule(c->device, &mi, NULL, &m) != VK_SUCCESS) return VK_NULL_HANDLE;
    VkComputePipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                                      .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main"},
                                      .layout = lay};
    VkPipeline p = VK_NULL_HANDLE;
    VkResult r = vkCreateComputePipelines(c->device, VK_NULL_HANDLE, 1, &ci, NULL, &p);
    vkDestroyShaderModule(c->device, m, NULL);
    return r == VK_SUCCESS ? p : VK_NULL_HANDLE;
}

static void free_raw_img(VkCtx *c) {
    if (H.raw_view) vkDestroyImageView(c->device, H.raw_view, NULL);
    if (H.lvis_view) vkDestroyImageView(c->device, H.lvis_view, NULL), H.lvis_view = VK_NULL_HANDLE;
    if (H.lvis_img) vmaDestroyImage(c->vma, H.lvis_img, H.lvis_alloc), H.lvis_img = VK_NULL_HANDLE;
    H.lvis_n = 0;
    for (int i = 0; i < 2; i++) {
        if (H.hist_view[i]) vkDestroyImageView(c->device, H.hist_view[i], NULL), H.hist_view[i] = VK_NULL_HANDLE;
        if (H.hist_img[i]) vmaDestroyImage(c->vma, H.hist_img[i], H.hist_alloc[i]), H.hist_img[i] = VK_NULL_HANDLE;
    }
    H.hist_ready = 0, H.hist_parity = 0;
    if (H.raw_img) vmaDestroyImage(c->vma, H.raw_img, H.raw_alloc);
    H.raw_view = VK_NULL_HANDLE, H.raw_img = VK_NULL_HANDLE;
    H.hw = H.hh = 0;
}

#define CAM_RING   8u     // as RT_MAT_META_RING
#define CAM_STRIDE 256u   // the largest alignment a uniform buffer's offset can ask for

static int ensure_raw_img(VkCtx *c, uint32_t w, uint32_t h) {
    uint32_t hw = (w + 1) / 2, hh = (h + 1) / 2;
    if (H.raw_img && H.hw == hw && H.hh == hh) return 1;
    vk_queue_lock();
    vkDeviceWaitIdle(c->device);
    vk_queue_unlock();
    free_raw_img(c);
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                            .format = VK_FORMAT_R16G16B16A16_SFLOAT, .extent = {hw, hh, 1}, .mipLevels = 1, .arrayLayers = 1,   // four channels: r shadow, g RTAO, b GI escape, a spare
                            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(c->vma, &ii, &ai, &H.raw_img, &H.raw_alloc, NULL) != VK_SUCCESS) {
        H.raw_img = VK_NULL_HANDLE;
        return 0;
    }
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = H.raw_img,
                                .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R16G16B16A16_SFLOAT,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    if (vkCreateImageView(c->device, &vi, NULL, &H.raw_view) != VK_SUCCESS) {
        free_raw_img(c);
        return 0;
    }
    // The placed lights' visibility, a channel a light. The trace binds it whether or not a light is placed.
    VkImageCreateInfo li = ii;
    li.format = VK_FORMAT_R8G8B8A8_UNORM;
    VkImageViewCreateInfo lv = vi;
    lv.format = VK_FORMAT_R8G8B8A8_UNORM;
    if (vmaCreateImage(c->vma, &li, &ai, &H.lvis_img, &H.lvis_alloc, NULL) != VK_SUCCESS) {
        H.lvis_img = VK_NULL_HANDLE;
        free_raw_img(c);
        return 0;
    }
    lv.image = H.lvis_img;
    if (vkCreateImageView(c->device, &lv, NULL, &H.lvis_view) != VK_SUCCESS) {
        H.lvis_view = VK_NULL_HANDLE;
        free_raw_img(c);
        return 0;
    }
    H.hw = hw, H.hh = hh;

    // Phase 10C: the history pair. If it cannot be allocated the temporal pass simply stays off; the RT suite is useful
    // without it and must not be lost because of it.
    H.hist_ready = 0;
    for (int i = 0; i < 2; i++) {
        VkImageCreateInfo hi = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                                .format = VK_FORMAT_R16G16B16A16_SFLOAT, .extent = {hw, hh, 1}, .mipLevels = 1,
                                .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                                .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT};
        VmaAllocationCreateInfo hai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
        if (vmaCreateImage(c->vma, &hi, &hai, &H.hist_img[i], &H.hist_alloc[i], NULL) != VK_SUCCESS) {
            H.hist_img[i] = VK_NULL_HANDLE, H.hist_alloc[i] = NULL;
            continue;
        }
        VkImageViewCreateInfo hv = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = H.hist_img[i],
                                    .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R16G16B16A16_SFLOAT,
                                    .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        if (vkCreateImageView(c->device, &hv, NULL, &H.hist_view[i]) != VK_SUCCESS) {
            vmaDestroyImage(c->vma, H.hist_img[i], H.hist_alloc[i]);
            H.hist_img[i] = VK_NULL_HANDLE, H.hist_alloc[i] = NULL, H.hist_view[i] = VK_NULL_HANDLE;
        }
    }
    // The temporal pass needs the camera: this frame's rigid inverse to unproject, and last frame's rows to reproject.
    // New images hold nothing yet: their first use starts from an undefined layout and reads no history.
    H.have_prev_cam = 0;
    H.hist_valid = 0, H.hist_valid_frame = 0;
    if (!H.cam_buf) {
        VkBufferCreateInfo bci = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = CAM_RING * CAM_STRIDE,
                                  .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT};
        VmaAllocationCreateInfo bai = {.usage = VMA_MEMORY_USAGE_AUTO,
                                       .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                                                VMA_ALLOCATION_CREATE_MAPPED_BIT};
        VmaAllocationInfo binf;
        if (vmaCreateBuffer(c->vma, &bci, &bai, &H.cam_buf, &H.cam_alloc, &binf) == VK_SUCCESS) {
            H.cam_ptr = binf.pMappedData;
        } else {
            H.cam_buf = VK_NULL_HANDLE, H.cam_alloc = NULL, H.cam_ptr = NULL;
        }
    }
    H.hist_parity = 0;
    H.hist_ready = (H.hist_img[0] && H.hist_img[1] && H.hist_view[0] && H.hist_view[1]) ? 1 : 0;
    if (!H.hist_ready) rt_log("vk_hwrt: temporal history unavailable; 10C denoise stays off");

    return 1;
}

static void hwrt_free(VkCtx *c);

static int init_hwrt(VkCtx *c, int small) {
    H.tried = 1;
    H.max_tris = small ? HWRT_SMALL_TRIS : HWRT_FULL_TRIS;
    if (!vk_hwrt_supported()) return 0;

    H.push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR");
    H.cmd_bind_xfb = (PFN_vkCmdBindTransformFeedbackBuffersEXT)vkGetDeviceProcAddr(c->device, "vkCmdBindTransformFeedbackBuffersEXT");
    H.cmd_begin_xfb = (PFN_vkCmdBeginTransformFeedbackEXT)vkGetDeviceProcAddr(c->device, "vkCmdBeginTransformFeedbackEXT");
    H.cmd_end_xfb = (PFN_vkCmdEndTransformFeedbackEXT)vkGetDeviceProcAddr(c->device, "vkCmdEndTransformFeedbackEXT");
    if (!H.push || !H.cmd_bind_xfb || !H.cmd_begin_xfb || !H.cmd_end_xfb) {
        rt_log("vk_hwrt: missing XFB or push descriptor entry points");
        return 0;
    }
    // The trace's push constant block is 208 bytes (hwrt_trace.comp HwrtTracePC); Vulkan guarantees 128, and the
    // graphics cards with ray queries give 256 or more.
    VkPhysicalDeviceProperties pp;
    vkGetPhysicalDeviceProperties(c->phys, &pp);
    if (pp.limits.maxPushConstantsSize < 208) {
        rt_log("vk_hwrt: off: the device takes %u bytes of push constants, the trace needs 208",
               pp.limits.maxPushConstantsSize);
        return 0;
    }

    // 1. Allocate disjoint XFB capture buffer, valid-triangle stats buffer, host readback, RT vertex & tri_meta buffers
    if (!make_buf(c, HWRT_XFB_BYTES,
                  VK_BUFFER_USAGE_TRANSFORM_FEEDBACK_BUFFER_BIT_EXT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                  VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                  VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, 0, &H.xfb_buf, &H.xfb_alloc, NULL) ||
        !make_buf(c, HWRT_STATS_BYTES,
                  VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                  VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, 0, &H.stats_buf, &H.stats_alloc, NULL) ||
        !make_buf(c, HWRT_STATS_BYTES,
                  VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                  VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                  VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT,
                  &H.readback_buf, &H.readback_alloc, &H.readback_ptr) ||
        !make_buf(c, HWRT_RT_VERT_BYTES,
                  VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
                  VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                  VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, 0, &H.rt_vert_buf, &H.rt_vert_alloc, NULL) ||
        !make_buf(c, HWRT_TRI_META_BYTES,
                  VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                  VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, 0, &H.tri_meta_buf, &H.tri_meta_alloc, NULL) ||
        !make_buf(c, HWRT_RT_UV_BYTES,
                  VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                  VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, 0, &H.rt_uv_buf, &H.rt_uv_alloc, NULL)) {
        rt_log("vk_hwrt: failed to allocate XFB/RT vertex buffers");
        H.no_memory = 1;
        return 0;
    }
    if (H.readback_ptr) memset(H.readback_ptr, 0, HWRT_STATS_BYTES);
    H.rt_vert_addr = buf_bda(c, H.rt_vert_buf);

    // Phase 10B: the bindless material heap must exist before the trace layout is created; without it the cutout has no
    // texture to test and the pass is not built at all (rather than binding an empty set and failing validation).
    if (!vk_rt_mat_init(c)) {
        rt_log("vk_hwrt: bindless material heap unavailable; hardware RT disabled");
        return 0;
    }
    // Phase 10C: motion vectors are optional; a GPU that cannot run this pass still gets the rest of the RT suite.
    vk_rt_mv_init(c);

    // 2. Initialize persistent world-space static BLAS cache & multi-instance TLAS (vk_rt_scene.c)
    if (!vk_rt_scene_init(c, small ? RT_STATIC_CELLS_MIN : RT_STATIC_CELLS)) {
        rt_log("vk_hwrt: vk_rt_scene_init failed");
        H.no_memory = 1;
        return 0;
    }

    // 3. Query dynamic live BLAS size and allocate BLAS + shared aligned scratch buffer
    // Phase 10B: not OPAQUE. The trace shader confirms opaque triangles at once and alpha-tests the rest against the
    // bindless material heap; VK_GEOMETRY_INSTANCE_FORCE_OPAQUE_BIT_KHR keeps the persistent static cells out of that path.
    VkAccelerationStructureGeometryKHR blas_geom = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
        .geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR,
        .flags = 0,
        .geometry.triangles = {
            .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR,
            .vertexFormat = VK_FORMAT_R32G32B32_SFLOAT,
            .vertexData.deviceAddress = H.rt_vert_addr,
            .vertexStride = 12,
            .maxVertex = HWRT_MAX_BLAS_TRIS * 3u - 1u,
            .indexType = VK_INDEX_TYPE_NONE_KHR}};
    VkAccelerationStructureBuildGeometryInfoKHR blas_bgi = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR,
        .type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
        .flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR,
        .mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR,
        .geometryCount = 1,
        .pGeometries = &blas_geom};
    uint32_t max_blas_prim = HWRT_MAX_BLAS_TRIS;
    VkAccelerationStructureBuildSizesInfoKHR blas_sz = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    c->vkGetAccelerationStructureBuildSizesKHR(c->device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                                               &blas_bgi, &max_blas_prim, &blas_sz);

    uint64_t align = c->rt_scratch_align ? (uint64_t)c->rt_scratch_align : 256ull;
    VkDeviceSize rs_scratch = vk_rt_scene_min_scratch();
    VkDeviceSize scratch_need = blas_sz.buildScratchSize > rs_scratch ? blas_sz.buildScratchSize : rs_scratch;
    if (scratch_need < 4096) scratch_need = 4096;

    if (!make_buf(c, blas_sz.accelerationStructureSize,
                  VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                  VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, 0, &H.blas_buf, &H.blas_alloc, NULL) ||
        !make_buf(c, scratch_need + align,
                  VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                  VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, 0, &H.scratch_buf, &H.scratch_alloc, NULL)) {
        rt_log("vk_hwrt: failed to allocate BLAS/scratch buffers");
        H.no_memory = 1;
        return 0;
    }

    VkAccelerationStructureCreateInfoKHR asci = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR,
        .buffer = H.blas_buf, .offset = 0, .size = blas_sz.accelerationStructureSize,
        .type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR};
    if (c->vkCreateAccelerationStructureKHR(c->device, &asci, NULL, &H.blas) != VK_SUCCESS) {
        rt_log("vk_hwrt: vkCreateAccelerationStructureKHR(BLAS) failed");
        return 0;
    }

    VkAccelerationStructureDeviceAddressInfoKHR asdai = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR,
        .accelerationStructure = H.blas};
    H.blas_addr = c->vkGetAccelerationStructureDeviceAddressKHR(c->device, &asdai);
    H.scratch_addr = (buf_bda(c, H.scratch_buf) + align - 1ull) & ~(align - 1ull);

    // 4. Descriptor set layouts, pipeline layouts, samplers, and compute pipelines
    VkDescriptorSetLayoutBinding b_comp[6] = {
        {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {5, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
    VkDescriptorSetLayoutBinding b_tr0[8] = {
        // the G-buffer's class target, by which the occlusion rays know a character and its hair
        {7, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {6, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        // 10D: the G-buffer albedo, so a bounce ray can return the colour of the surface it landed on.
        {5, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
    VkDescriptorSetLayoutBinding b_den[7] = {
        {6, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {4, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {5, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};

    VkDescriptorSetLayoutCreateInfo d_comp = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                              .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                              .bindingCount = 6, .pBindings = b_comp};
    VkDescriptorSetLayoutCreateInfo d_tr0 = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                             .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                             .bindingCount = 8, .pBindings = b_tr0};
    VkDescriptorSetLayoutCreateInfo d_den = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                             .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                             .bindingCount = 7, .pBindings = b_den};

    VkSamplerCreateInfo sl = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
                              .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR,
                              .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
                              .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
    VkSamplerCreateInfo sn = sl;
    sn.magFilter = sn.minFilter = VK_FILTER_NEAREST;

    if (vkCreateDescriptorSetLayout(c->device, &d_comp, NULL, &H.dsl_comp) != VK_SUCCESS ||
        vkCreateDescriptorSetLayout(c->device, &d_tr0, NULL, &H.dsl_trace0) != VK_SUCCESS ||
        vkCreateDescriptorSetLayout(c->device, &d_den, NULL, &H.dsl_den) != VK_SUCCESS ||
        vkCreateSampler(c->device, &sl, NULL, &H.lin_samp) != VK_SUCCESS ||
        vkCreateSampler(c->device, &sn, NULL, &H.near_samp) != VK_SUCCESS) {
        rt_log("vk_hwrt: descriptor/sampler init failed");
        return 0;
    }

    VkPushConstantRange pr_comp = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 80};
    VkPushConstantRange pr_tr   = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 208};   // hwrt_trace.comp HwrtTracePC
    VkPushConstantRange pr_den  = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 48};
    VkDescriptorSetLayout tr_sets[3] = {H.dsl_trace0, vk_rt_scene_tlas_dsl(), vk_rt_mat_dsl()};
    VkPipelineLayoutCreateInfo lc = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                     .pSetLayouts = &H.dsl_comp, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr_comp};
    VkPipelineLayoutCreateInfo lt = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 3,
                                     .pSetLayouts = tr_sets, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr_tr};
    VkPipelineLayoutCreateInfo ld = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                     .pSetLayouts = &H.dsl_den, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr_den};
    if (vkCreatePipelineLayout(c->device, &lc, NULL, &H.l_comp) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &lt, NULL, &H.l_trace) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &ld, NULL, &H.l_den) != VK_SUCCESS) {
        rt_log("vk_hwrt: pipeline layout init failed");
        return 0;
    }

    H.p_comp  = make_cs(c, H.l_comp,  hwrt_compact_spv, sizeof hwrt_compact_spv);
    H.p_trace = make_cs(c, H.l_trace, hwrt_trace_spv,   sizeof hwrt_trace_spv);
    // Phase 10C: the temporal pass. Four sampled inputs, one storage target, and the camera block.
    VkDescriptorSetLayoutBinding b_tmp[8] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {4, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {5, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {6, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {7, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
    VkDescriptorSetLayoutCreateInfo dl_tmp = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                              .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                              .bindingCount = 8, .pBindings = b_tmp};
    VkPushConstantRange pr_tmp = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 48};
    VkPipelineLayoutCreateInfo pl_tmp = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                         .setLayoutCount = 1, .pSetLayouts = &H.dsl_temporal,
                                         .pushConstantRangeCount = 1, .pPushConstantRanges = &pr_tmp};
    if (vkCreateDescriptorSetLayout(c->device, &dl_tmp, NULL, &H.dsl_temporal) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &pl_tmp, NULL, &H.l_temporal) != VK_SUCCESS) {
        rt_log("vk_hwrt: temporal layout failed; 10C stays off");
        H.dsl_temporal = VK_NULL_HANDLE, H.l_temporal = VK_NULL_HANDLE;
    }
    H.p_den   = make_cs(c, H.l_den,   hwrt_denoise_spv, sizeof hwrt_denoise_spv);
    if (!H.p_comp || !H.p_trace || !H.p_den) {
        rt_log("vk_hwrt: compute pipeline creation failed (comp=%p trace=%p den=%p)",
               (void *)H.p_comp, (void *)H.p_trace, (void *)H.p_den);
        return 0;
    }

    rt_log("vk_hwrt: initialized live BLAS (%.1f MiB) + scratch (%.1f MiB) + XFB (%.1f MiB) + UV/normal (%.1f MiB) + world static cache",
           blas_sz.accelerationStructureSize / 1048576.0,
           (scratch_need + align) / 1048576.0, HWRT_XFB_BYTES / 1048576.0, HWRT_RT_UV_BYTES / 1048576.0);
    return H.ok = 1;
}

// Should ray tracing take the smaller buffers (about 290 instead of 480 MiB)? When the memory the system lets the game
// use is small as a whole, since most of the game's textures are loaded after ray tracing is set up, or when the full
// size would leave little of it now. A player's 8 GB card with other programs open had a budget of 4.7 GB, nearly all
// of it in use, and long frames.
#define HWRT_FULL_NEED   (480ull << 20)
#define HWRT_ROOM_AFTER  (512ull << 20)
#define HWRT_SMALL_UNDER (6144ull << 20)
static int hwrt_short_of_memory(void) {
    uint64_t used = 0, budget = 0;
    int exact = 0;
    if (!vk_mem_vram(&used, &budget, &exact)) return 0;
    int small = budget < HWRT_SMALL_UNDER || used + HWRT_FULL_NEED + HWRT_ROOM_AFTER > budget;
    rt_log("vk_hwrt: %.0f of %.0f MiB of graphics memory in use before ray tracing: %s buffers", used / 1048576.0,
           budget / 1048576.0, small ? "the smaller" : "full-size");
    return small;
}

// init_hwrt with the size that fits, and once more with the smaller one when the full size could not be allocated. A
// failed attempt gives back what it had made; nothing recorded names it yet.
static void hwrt_setup(VkCtx *c) {
    int small = hwrt_short_of_memory();
    if (init_hwrt(c, small)) return;
    int again = H.no_memory && !small;
    hwrt_free(c);
    H.tried = 1;
    if (!again) return;
    rt_log("vk_hwrt: trying again with the smaller buffers");
    if (init_hwrt(c, 1)) return;
    hwrt_free(c);
    H.tried = 1;
}

static void mem_barrier(VkCommandBuffer cb, VkPipelineStageFlags2 ss, VkAccessFlags2 sa,
                        VkPipelineStageFlags2 ds, VkAccessFlags2 da) {
    VkMemoryBarrier2 mb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                           .srcStageMask = ss, .srcAccessMask = sa,
                           .dstStageMask = ds, .dstAccessMask = da};
    VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &mb};
    vkCmdPipelineBarrier2(cb, &d);
}

static void img_barrier(VkCommandBuffer cb, VkImage img, VkImageLayout old_l, VkImageLayout new_l,
                        VkPipelineStageFlags2 ss, VkAccessFlags2 sa, VkPipelineStageFlags2 ds, VkAccessFlags2 da) {
    VkImageMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                               .srcStageMask = ss, .srcAccessMask = sa,
                               .dstStageMask = ds, .dstAccessMask = da,
                               .oldLayout = old_l, .newLayout = new_l,
                               .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .image = img,
                               .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cb, &d);
}

static uint64_t tri_upper_bound(int prim, uint32_t count, uint32_t inst) {
    if (!inst) inst = 1;
    switch (prim) {
    case NVN_DRAW_PRIMITIVE_TRIANGLES:
        return (uint64_t)(count / 3u) * inst;
    case NVN_DRAW_PRIMITIVE_TRIANGLE_STRIP:
    case NVN_DRAW_PRIMITIVE_TRIANGLE_FAN:
    case NVN_DRAW_PRIMITIVE_QUAD_STRIP:
    case NVN_DRAW_PRIMITIVE_POLYGON:
        return count >= 3u ? (uint64_t)(count - 2u) * inst : 0ull;
    case NVN_DRAW_PRIMITIVE_QUADS:
        return (uint64_t)(count / 4u) * 2ull * inst;
    default:
        return 0ull;
    }
}

// The watch for a flicker: ray tracing that is gone for a frame or a few and then back, between frames that have it.
// What stays gone is a cut, a loading screen or a dark place and is not reported. Two ways it can go: no trace was made
// for a frame of the world (told at its tonemap), or a trace found a scene with next to nothing in it (told by the
// counts of a trace a frame or two back). A few lines a run and a total, so that a player's log names the cause.
enum { WATCH_BACK = 6, WATCH_LINES = 24 };

// The order of what happened to the capture in the last frames, printed with a report of the watch: g a G-buffer pass,
// c a shadow cascade, T a trace, t one that found no capture, r a tonemap (it ends the frame's capture). Passes of the
// same kind in a row are one entry with their number. After # a mark of the depth image: d a pass that wrote the one
// the trace is to read (vk_scene.c), and T the one it read.
static void trail_put(char k, uint32_t w, uint32_t h, uint64_t img) {
    const uint16_t id = (uint16_t)((img >> 4) ^ (img >> 20) ^ (img >> 36));
    const uint32_t f = (uint32_t)__atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    if (H.trail_n) {
        uint32_t l = (H.trail_n - 1u) % 64u;
        if (H.trail[l].k == k && H.trail[l].frame == f && H.trail[l].w == w && H.trail[l].h == h &&
            H.trail[l].id == id) {
            H.trail[l].n++;
            return;
        }
    }
    uint32_t i = H.trail_n++ % 64u;
    H.trail[i].frame = f, H.trail[i].w = (uint16_t)w, H.trail[i].h = (uint16_t)h, H.trail[i].n = 1, H.trail[i].k = k;
    H.trail[i].id = id;
}

static void trail_add(char k, uint32_t w, uint32_t h) { trail_put(k, w, h, 0); }

void vk_hwrt_note_depth(uint32_t w, uint32_t h, uint64_t img) {
    if (H.ok) trail_put('d', w, h, img);
}

static void trail_log(void) {
    char b[640];
    int n = 0;
    uint32_t last = 0;
    for (uint32_t i = H.trail_n > 40u ? H.trail_n - 40u : 0u; i < H.trail_n && n < (int)sizeof b - 48; i++) {
        uint32_t e = i % 64u;
        if (H.trail[e].frame != last || !n) n += snprintf(b + n, sizeof b - (size_t)n, " | %u:", last = H.trail[e].frame);
        n += snprintf(b + n, sizeof b - (size_t)n, " %c%u", H.trail[e].k, H.trail[e].w);
        if (H.trail[e].n > 1) n += snprintf(b + n, sizeof b - (size_t)n, "x%u", H.trail[e].n);
        if (H.trail[e].id) n += snprintf(b + n, sizeof b - (size_t)n, "#%x", H.trail[e].id);
    }
    if (n) rt_log("vk_hwrt: the frames before that:%s", b);
}

void vk_hwrt_world_frame_end(void) {
    if (!H.ok) return;
    // The inventory draws Link's figure as a scene of its own, with one G-buffer pass and nothing the capture takes, after
    // the world of the same frame or without one. It is no frame of the world.
    if (!H.w_traces && H.cam_pass <= 1u && !H.frame_draws) {
        H.w_why = NULL;
        return;
    }
    if (H.w_traces) {
        if (H.w_gap && H.w_gap <= WATCH_BACK && H.w_run >= 30u) {
            H.w_lost++;
            if (H.w_logs < WATCH_LINES) {
                H.w_logs++;
                rt_log("vk_hwrt: ray tracing was missing for %u frame(s) up to %llu: %s; %u triangles in %u draws captured",
                       H.w_gap, (unsigned long long)__atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED) - 1ull,
                       H.w_gap_why, H.w_gap_tris, H.w_gap_draws);
                trail_log();
            }
        }
        if (H.w_gap) H.w_run = H.w_gap <= WATCH_BACK ? H.w_run : 0;
        H.w_gap = 0;
        H.w_run++;
    } else {
        if (!H.w_gap++) {
            H.w_gap_why = H.w_why ? H.w_why : "the lighting composite asked for none";
            H.w_gap_tris = H.tri_cursor, H.w_gap_draws = H.frame_draws;
        }
        if (!vk_hwrt_wanted()) H.w_run = 0;
    }
    H.w_traces = 0;
    H.w_why = NULL;
}

static void watch_counts(uint32_t tris) {
    const float t = (float)tris;
    if (H.w_tris > 5000.0f && t < H.w_tris * 0.25f) {
        if (!H.w_dip++) H.w_dip_tris = tris;
        if (H.w_dip <= WATCH_BACK) return;   // the mean waits to see whether it comes back
        H.w_dip = 0;
        H.w_tris = t;
        return;
    }
    if (H.w_dip && t > H.w_tris * 0.5f) {
        H.w_lost++;
        if (H.w_logs < WATCH_LINES) {
            H.w_logs++;
            rt_log("vk_hwrt: the traced scene was nearly empty for %u frame(s) just before frame %llu: %u triangles "
                   "between frames with %.0f and %u", H.w_dip,
                   (unsigned long long)__atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED), H.w_dip_tris,
                   (double)H.w_tris, tris);
        }
    }
    H.w_dip = 0;
    H.w_tris += (t - H.w_tris) * 0.2f;
}

// The same for what the rays found. A trace of a whole scene that finds nothing over any pixel used a wrong depth image,
// a wrong camera or a broken acceleration structure; the counts of the temporal pass tell it (hwrt_temporal.comp).
static void watch_hits(uint32_t hits, uint32_t far, uint32_t tris) {
    const float t = (float)hits;
    if (H.w_hits > 2000.0f && t < H.w_hits * 0.3f) {
        if (!H.w_hdip++) H.w_hdip_n = hits, H.w_hdip_far = far, H.w_hdip_tris = tris;
        if (H.w_hdip <= WATCH_BACK) return;
        H.w_hdip = 0;
        H.w_hits = t;
        return;
    }
    if (H.w_hdip && t > H.w_hits * 0.5f) {
        H.w_lost++;
        if (H.w_logs < WATCH_LINES) {
            H.w_logs++;
            rt_log("vk_hwrt: the rays found almost nothing for %u frame(s) just before frame %llu: %u pixels between frames "
                   "with %.0f and %u; %u pixels far or sky (now %u), %u triangles", H.w_hdip,
                   (unsigned long long)__atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED), H.w_hdip_n,
                   (double)H.w_hits, hits, H.w_hdip_far, far, H.w_hdip_tris);
            trail_log();
        }
    }
    H.w_hdip = 0;
    H.w_hits += (t - H.w_hits) * 0.2f;
}

// Ray tracing switched off in the menu gives its memory back; switched on again, the next G-buffer pass sets it up anew.
// Only the player's own setting counts: the A/B switch and the effects bypass turn it off for moments. After OFF_FRAMES
// frames without it no recording still names its objects, and once the GPU is past what was submitted by then, nothing
// it runs does.
#define OFF_FRAMES 90u
static void free_when_off(void) {
    static uint32_t off;
    static uint64_t fence;
    if (!H.tried || read_snap().mode || parse_mode(cfg_own_value("TOTK_HWRT"))) {
        off = 0;
        return;
    }
    if (off < OFF_FRAMES) {
        if (++off == OFF_FRAMES) fence = vk_sync_issued() + 1;
        return;
    }
    VkCtx *c = vk_ctx();
    if (!c || vk_sync_fence_done() < fence) return;
    uint64_t before = 0, after = 0, budget = 0;
    int exact = 0;
    vk_mem_vram(&before, &budget, &exact);
    plat_mutex_lock(&init_lock);
    hwrt_free(c);
    plat_mutex_unlock(&init_lock);
    off = 0;
    vk_texture_own_changed();   // the replay's descriptor memos may hold a view that is gone
    vk_mem_vram(&after, &budget, &exact);
    rt_log("vk_hwrt: ray tracing is off: its memory is free again (graphics memory in use %.0f MiB, before %.0f MiB)",
           after / 1048576.0, before / 1048576.0);
}

void vk_hwrt_frame_reset(uint32_t w, uint32_t h) {
    trail_add('r', w, h);
    H.frame_started = 0;
    H.cap_kept = 0;
    free_when_off();
}

// Goes on with the capture of a frame that has been traced already (H.cap_kept): what its second G-buffer draws is added
// behind what the first one left, so the second trace sees the whole scene. Started over, that trace would hold only the
// few late draws, find nothing over any surface, and take all ray-traced shadow out of the picture for that frame.
static void capture_resume(VkExec *ex) {
    // The counters count from nothing in every trace
    mem_barrier(ex->cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    vkCmdFillBuffer(ex->cb, H.stats_buf, 0, HWRT_STATS_BYTES, 0);
    mem_barrier(ex->cb, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_2_TRANSFORM_FEEDBACK_BIT_EXT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                VK_ACCESS_2_TRANSFORM_FEEDBACK_WRITE_BIT_EXT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT |
                    VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    ex->recorded += 3;
    // The trace moved on to the next set of per-draw records; the first part's go with it
    const uint8_t *from = vk_rt_mat_meta_ptr((H.frame_idx - 1u) % RT_MAT_META_RING);
    uint8_t *to = vk_rt_mat_meta_ptr(H.frame_idx % RT_MAT_META_RING);
    const uint32_t n = H.frame_draws < RT_MAT_META_MAX ? H.frame_draws : RT_MAT_META_MAX;
    if (from && to) memcpy(to, from, (size_t)n * sizeof(RtDrawMeta));
    H.cap_resumed++;
    H.frame_started = 1;
}

// Inverts a row-major 4x4 in double. 0 when it is singular.
static int inv4(const double m[16], double o[16]) {
    double a[16];
    a[0] = m[5] * m[10] * m[15] - m[5] * m[11] * m[14] - m[9] * m[6] * m[15] + m[9] * m[7] * m[14] + m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
    a[4] = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] + m[8] * m[6] * m[15] - m[8] * m[7] * m[14] - m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
    a[8] = m[4] * m[9] * m[15] - m[4] * m[11] * m[13] - m[8] * m[5] * m[15] + m[8] * m[7] * m[13] + m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
    a[12] = -m[4] * m[9] * m[14] + m[4] * m[10] * m[13] + m[8] * m[5] * m[14] - m[8] * m[6] * m[13] - m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
    a[1] = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] + m[9] * m[2] * m[15] - m[9] * m[3] * m[14] - m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
    a[5] = m[0] * m[10] * m[15] - m[0] * m[11] * m[14] - m[8] * m[2] * m[15] + m[8] * m[3] * m[14] + m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
    a[9] = -m[0] * m[9] * m[15] + m[0] * m[11] * m[13] + m[8] * m[1] * m[15] - m[8] * m[3] * m[13] - m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
    a[13] = m[0] * m[9] * m[14] - m[0] * m[10] * m[13] - m[8] * m[1] * m[14] + m[8] * m[2] * m[13] + m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
    a[2] = m[1] * m[6] * m[15] - m[1] * m[7] * m[14] - m[5] * m[2] * m[15] + m[5] * m[3] * m[14] + m[13] * m[2] * m[7] - m[13] * m[3] * m[6];
    a[6] = -m[0] * m[6] * m[15] + m[0] * m[7] * m[14] + m[4] * m[2] * m[15] - m[4] * m[3] * m[14] - m[12] * m[2] * m[7] + m[12] * m[3] * m[6];
    a[10] = m[0] * m[5] * m[15] - m[0] * m[7] * m[13] - m[4] * m[1] * m[15] + m[4] * m[3] * m[13] + m[12] * m[1] * m[7] - m[12] * m[3] * m[5];
    a[14] = -m[0] * m[5] * m[14] + m[0] * m[6] * m[13] + m[4] * m[1] * m[14] - m[4] * m[2] * m[13] - m[12] * m[1] * m[6] + m[12] * m[2] * m[5];
    a[3] = -m[1] * m[6] * m[11] + m[1] * m[7] * m[10] + m[5] * m[2] * m[11] - m[5] * m[3] * m[10] - m[9] * m[2] * m[7] + m[9] * m[3] * m[6];
    a[7] = m[0] * m[6] * m[11] - m[0] * m[7] * m[10] - m[4] * m[2] * m[11] + m[4] * m[3] * m[10] + m[8] * m[2] * m[7] - m[8] * m[3] * m[6];
    a[11] = -m[0] * m[5] * m[11] + m[0] * m[7] * m[9] + m[4] * m[1] * m[11] - m[4] * m[3] * m[9] - m[8] * m[1] * m[7] + m[8] * m[3] * m[5];
    a[15] = m[0] * m[5] * m[10] - m[0] * m[6] * m[9] - m[4] * m[1] * m[10] + m[4] * m[2] * m[9] + m[8] * m[1] * m[6] - m[8] * m[2] * m[5];
    double det = m[0] * a[0] + m[1] * a[4] + m[2] * a[8] + m[3] * a[12];
    if (!(fabs(det) > 1e-30) || !isfinite(det)) return 0;
    for (int i = 0; i < 16; i++) o[i] = a[i] / det;
    return 1;
}

// The clip-to-world inverse of the camera block the draw's vertex stage reads (c4: rows 0..2 the 3x4 view, 3..6 the
// 4x4 view-projection, 7..10 the projection, all row-major; the layout vk_scene.c reads for the main camera). In a
// shadow cascade pass the block is the cascade's light camera, so the inverse takes the cascade's clip positions,
// which transform feedback streams, back to world space. The block is taken as of the submission
// (vk_usnap_bytes) and refused unless its view-projection is the product of its projection and view: a block of
// another layout, or one rewritten since, is not used. Memoised by address for the draws of one pass.
static int cascade_inverse(VkExec *ex, const double **inv) {
    const p_bind_buf *b = &ex->ubo[0][1];   // vertex stage, c4
    if (!b->addr || (b->size && b->size < 11 * 16)) return 0;
    if (b->addr == H.cas_addr) {
        *inv = H.cas_inv;
        return H.cas_ok;
    }
    H.cas_addr = b->addr;
    H.cas_ok = 0;
    const float *u = (const float *)vk_usnap_bytes(b->addr, 11 * 16);
    if (!u) {
        if (!mem_guest_readable(b->addr, 11 * 16)) return 0;
        u = (const float *)(uintptr_t)b->addr;
    }
    double vp[16], pv[16], scale = 0.0;
    for (int i = 0; i < 44; i++)
        if (!isfinite(u[i])) return 0;
    for (int i = 0; i < 16; i++) vp[i] = u[12 + i], scale = fmax(scale, fabs(vp[i]));
    for (int r = 0; r < 4; r++)
        for (int k = 0; k < 4; k++) {
            double acc = (double)u[28 + r * 4 + 3] * (k == 3 ? 1.0 : 0.0);
            for (int j = 0; j < 3; j++) acc += (double)u[28 + r * 4 + j] * (double)u[j * 4 + k];
            pv[r * 4 + k] = acc;
        }
    if (!(scale > 0.0)) return 0;
    for (int i = 0; i < 16; i++)
        if (fabs(pv[i] - vp[i]) > 1e-3 * scale + 1e-3 * fabs(vp[i])) return 0;
    if (!inv4(vp, H.cas_inv)) return 0;
    // Diagnostic: once per layer every 600 frames, what the block holds - its view-projection rows, and whether its view
    // is the main camera's (then it is not the cascade's light camera, and the inverse would misplace the triangles).
    if (H.cas_layer < 4 && (H.frame_idx % 600u) == 20u && !(H.cas_logged & (1u << H.cas_layer))) {
        H.cas_logged |= 1u << H.cas_layer;
        const VkSceneCam *mc = vk_scene_camera();
        double dv = 0.0;
        for (int i = 0; mc && i < 12; i++) dv = fmax(dv, fabs((double)mc->view[i] - (double)u[i]));
        rt_log("vk_hwrt: cascade %u block %#llx: max |view - main camera view| %.4g; vp r0 %.4g %.4g %.4g %.4g r1 %.4g %.4g "
               "%.4g %.4g r2 %.4g %.4g %.4g %.4g r3 %.4g %.4g %.4g %.4g", H.cas_layer, (unsigned long long)b->addr, dv,
               vp[0], vp[1], vp[2], vp[3], vp[4], vp[5], vp[6], vp[7], vp[8], vp[9], vp[10], vp[11], vp[12], vp[13],
               vp[14], vp[15]);
    }
    if ((H.frame_idx % 600u) == 21u) H.cas_logged = 0;
    // Half-width of an orthographic cascade, logged so the layers can be told apart: 1 / |row 0 of the view-projection|.
    double rx = sqrt(vp[0] * vp[0] + vp[1] * vp[1] + vp[2] * vp[2]);
    if (H.cas_layer < 4 && rx > 0.0) H.cas_extent[H.cas_layer] = (float)(1.0 / rx);
    *inv = H.cas_inv;
    return H.cas_ok = 1;
}

int vk_hwrt_pass_prepare(VkExec *ex) {
    if (!vk_hwrt_xfb_enabled() || !ex || ex->chunked) return 0;
    HwrtSnap s = read_snap();
    if (!s.mode) return 0;   // idled by the A/B switch: nothing is captured, vk_hwrt_exec returns at once
    VkScenePassKind kind = vk_scene_classify_pass(ex);
    int cap = kind == SCENE_PASS_GBUF ? 1 : 0;
    if (kind == SCENE_PASS_SHADOW) {
        uint32_t layer = ex->depth.base_layer;
        if (s.casters && layer < 4 && (s.cascades & (1u << layer))) cap = 2;
        H.cas_addr = 0;
        H.cas_layer = layer;
    }
    if (!cap) return 0;
    VkCtx *c = vk_ctx();
    if (!c) return 0;
    if (!H.tried) {
        plat_mutex_lock(&init_lock);
        if (!H.tried) hwrt_setup(c);
        plat_mutex_unlock(&init_lock);
    }
    if (!H.ok) return 0;
    trail_add(cap == 1 ? 'g' : 'c', ex->pass_w, ex->pass_h);
    if (!H.frame_started && H.cap_kept && !(hwrt_test() == HWRT_AB_RECAPTURE && rt_ab())) {
        capture_resume(ex);
        H.traced = H.in_light = H.sky_in = 0;
        H.ch_ready = 0, H.ch_light = VK_NULL_HANDLE;
        H.lvis_n = 0;
    }
    if (!H.frame_started) {
        if (H.cap_kept) H.cap_resumed++;   // the A/B run's old way
        // First G-buffer pass of the frame (outside render pass): zero XFB capture buffer & stats
        VkProfSpan p_clr = vk_prof_begin(ex->cb, PROF_RT_XFB_CLEAR);
        mem_barrier(ex->cb,
                    VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                    VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                    VK_ACCESS_2_TRANSFER_WRITE_BIT);
        // Only the bytes the frame before streamed into can be non-zero: every frame clears what the one before it
        // wrote, so the rest of the buffer is still zero from its own last clear (or from the first, which is whole).
        VkDeviceSize dirty = H.xfb_cleared_once ? H.xfb_cursor : HWRT_XFB_BYTES;
        H.xfb_cleared_once = 1;
        if (dirty) vkCmdFillBuffer(ex->cb, H.xfb_buf, 0, dirty, 0);
        vkCmdFillBuffer(ex->cb, H.stats_buf, 0, HWRT_STATS_BYTES, 0);
        mem_barrier(ex->cb,
                    VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                    VK_ACCESS_2_TRANSFER_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_TRANSFORM_FEEDBACK_BIT_EXT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                    VK_ACCESS_2_TRANSFORM_FEEDBACK_WRITE_BIT_EXT |
                    VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        vk_prof_end(ex->cb, &p_clr, 0);
        ex->recorded += 4;
        H.xfb_cursor = 0;
        H.tri_cursor = 0;
        H.frame_draws = 0;
        H.frame_overlay = 0;
        H.frame_plants = 0;
        memset(H.want, 0, sizeof H.want);
        H.cam_pass = 0;
        H.frame_capped = 0;
        H.frame_started = 1;
        H.traced = H.in_light = H.sky_in = 0;
        H.ch_ready = 0, H.ch_light = VK_NULL_HANDLE;
        H.ca_ready = 0;
        H.lvis_n = 0;
        memset(H.cas_draws, 0, sizeof H.cas_draws);
        memset(H.cas_tris, 0, sizeof H.cas_tris);
        H.cas_refused = H.cas_full = 0;
        vk_rt_scene_frame_begin();
    }
    if (cap == 1) H.cam_pass++;
    return cap;
}

void vk_hwrt_draw_begin(VkExec *ex, int prim, uint32_t count, uint32_t instances, uint32_t vs_ubo_mask,
                        const VkRtPipeInfo *rt, VkImageView alpha_view, int alpha_state, int solid,
                        int two_sided) {
    if (!ex || !ex->hwrt_pass_cap || !H.ok) return;
    // Camera-pass draws that are no solid surface are not captured (hwrt_begin in vk_exec_draw.c says which and why).
    // The cascade passes hold casters only.
    if (!solid && ex->hwrt_pass_cap == 1) {
        H.frame_overlay++;
        return;
    }
    // Terrain, or what grows on it (vk_rt_scene.h RT_DRAW_GROUND). The ground is drawn from one side and plants from
    // both, and plants cast nothing (hwrt_trace.comp says why), so they stay out of the capture: the blades near the
    // camera, and the half-metre cards with blades painted on them farther away, which stood on the ground as walls
    // and turned every patch of them black.
    int ground = !(vs_ubo_mask & (1u << 5 | 1u << 6 | 1u << 7));
    if (ground && two_sided && ex->hwrt_pass_cap == 1 && !read_snap().cover_casts) {
        H.frame_plants++;
        return;
    }
    uint64_t tris = tri_upper_bound(prim, count, instances);
    if (!tris) return;
    const double *xform = NULL;
    if (ex->hwrt_pass_cap == 2 && !cascade_inverse(ex, &xform)) {
        H.cas_refused++;
        return;
    }
    H.want[xform ? 3 : H.cam_pass >= 3 ? 2 : H.cam_pass ? H.cam_pass - 1 : 0] += tris;
    // Cap any single giant instanced draw slice so one foliage batch never exhausts the whole frame budget
    if (tris > 131072ull) tris = 131072ull, H.frame_capped++;
    uint32_t stride = rt && rt->stride ? rt->stride : 16u;
    if (stride < 16u || stride > HWRT_XFB_STRIDE_MAX) stride = 16u;
    uint32_t uv_off = stride > 16u ? 16u : 0xffffffffu;
    // A triangle is three records. The range used to be tris * stride, a third of that, and transform feedback stops
    // at the end of its range: every draw lost the last two thirds of its triangles.
    VkDeviceSize tri_bytes = 3ull * stride;
    VkDeviceSize rem = HWRT_XFB_BYTES > H.xfb_cursor ? ((HWRT_XFB_BYTES - H.xfb_cursor) / tri_bytes) * tri_bytes : 0;
    if (rem < tri_bytes) return;
    VkDeviceSize bytes = (VkDeviceSize)tris * tri_bytes;
    if (bytes > rem) bytes = rem;
    VkDeviceSize off = H.xfb_cursor;
    uint32_t ntris = (uint32_t)(bytes / stride / 3u);
    if (!ntris) return;
    bytes = (VkDeviceSize)ntris * 3ull * stride;
    // Classify static world vs skinned dynamic geometry:
    // ex->ubo[0][2] (c5) is sticky across NVDA draws, so require the active VS to actually declare bank c5 (bit 5)
    // AND bind >= 2 bone matrices (>= 0x60 bytes; single-bone rigid shapes bind 0x30/0x40 bytes).
    int reads_c5 = (vs_ubo_mask & (1u << 5)) != 0;
    int is_skinned = reads_c5 && (ex->ubo[0][2].addr != 0 && ex->ubo[0][2].size >= 0x60);
    // The draw alpha-tests when the game's NVN colour state says so (the authoritative per-draw state) or when the
    // fragment stage carries a discard instruction. Either signal marks the geometry; the scan alone also supplies the
    // texture the cutout samples.
    int alpha = (rt && rt->alpha) || alpha_state;
    uint32_t flags = is_skinned ? RT_DRAW_CHAR : RT_DRAW_STATIC;
    if (alpha) flags |= RT_DRAW_ALPHA;
    if (ground) flags |= RT_DRAW_GROUND;
    H.draws_seen++;
    if (alpha_state) H.draws_alpha_state++;
    if (rt && rt->alpha) H.draws_scan_kill++;
    if (alpha) H.draws_flagged++;
    if (rt && rt->has_tex) H.draws_alpha_tex++;

    // Phase 10B: one RtDrawMeta record per draw, indexed by the material id the compactor stores in the triangle
    // metadata. Only a draw whose material texture could be registered gets a slot; every other draw stays solid.
    RtDrawMeta *recs = (RtDrawMeta *)vk_rt_mat_meta_ptr(H.frame_idx % RT_MAT_META_RING);
    if (recs) {
        RtDrawMeta *m = recs + (H.frame_draws & (RT_MAT_META_MAX - 1u));
        m->tex_slot = 0xFFFFFFFFu;
        m->flags = 0;
        m->alpha_cut = 0.5f;
        m->pad = 0;
        if (rt && alpha && rt->has_tex) {
            H.draws_alpha_view++;
            if (alpha_view) {
                int slot = vk_rt_mat_slot(alpha_view);
                if (slot >= 0) {
                    HwrtSnap sn = read_snap();
                    m->tex_slot = (uint32_t)slot;
                    m->flags = (uint32_t)(sn.alpha_test ? RT_MAT_META_ALPHA : 0u);
                    m->alpha_cut = sn.alpha_cut;
                    H.draws_alpha_slot++;
                }
            }
        }
    }
    // A cascade draw whose slice cannot be recorded is not captured at all: without its transform the compactor would
    // read its light-space positions as camera clip positions.
    if (!vk_rt_scene_record_draw(H.tri_cursor, H.tri_cursor + ntris, (uint32_t)off, flags, H.frame_draws, stride,
                                 uv_off, xform)) {
        if (xform) H.cas_full++;
        return;
    }
    if (xform && H.cas_layer < 4) H.cas_draws[H.cas_layer]++, H.cas_tris[H.cas_layer] += ntris;
    rec_xfb_begin(H.cmd_bind_xfb, H.cmd_begin_xfb, ex->cb, H.xfb_buf, off, bytes);
    ex->hwrt_xfb_active = 1;
    H.xfb_cursor += bytes;
    H.tri_cursor += ntris;
    H.frame_draws++;
    ex->recorded += 2;
}

void vk_hwrt_draw_end(VkExec *ex) {
    if (!ex || !ex->hwrt_xfb_active || !H.ok) return;
    rec_xfb_end(H.cmd_end_xfb, ex->cb);
    ex->hwrt_xfb_active = 0;
    ex->recorded++;
}

void vk_hwrt_pass_end(VkExec *ex) {
    if (!ex) return;
    vk_hwrt_draw_end(ex);
    ex->hwrt_pass_cap = 0;
}

// The checks and the lazy initialisation both entry points share; 0 when ray tracing does nothing this frame.
static int hwrt_begin(const VkExecJob *j, HwrtSnap *out) {
    if (!vk_hwrt_xfb_enabled() || !j || !j->scene.img || !j->depth.img) return 0;
    HwrtSnap s = read_snap();
    if (!s.mode || (s.strength <= 0.0f && s.debug == 0)) {
        H.frame_started = 0;
        return 0;
    }
    VkCtx *c = vk_ctx();
    if (!c) return 0;
    if (!H.tried) {
        plat_mutex_lock(&init_lock);
        if (!H.tried) hwrt_setup(c);
        plat_mutex_unlock(&init_lock);
    }
    if (!H.ok) return 0;
    *out = s;
    return 1;
}

// The views the sky visibility is applied in: the picture, the checkerboard, and the two views of the terms the
// passes before the composite write (22 no direct sun, 24 no ambient light, 25 the bounce light in the ambient
// light's place). Every other view overwrites the scene.
static int sky_view(const HwrtSnap *s) {
    return s->debug == 0 || s->debug == 20 || s->debug == 22 || s->debug >= 24;
}

// Does this frame's trace shoot the sky rays? For the pass that applies them and for the view of the signal (23).
// Not while the GI probe is on: the two share the signal's blue channel.
static int sky_traced_for(const HwrtSnap *s) {
    return !s->gi && ((sky_view(s) && (s->sky > 0.0f || s->debug == 24)) || s->debug == 23);
}

// Builds the frame's ray-traced scene and traces it: the compaction, the live BLAS, the static cells and the TLAS, the
// trace and the temporal pass. It reads the depth, the albedo and the captured triangles, none of which the lighting
// composite changes, so it runs before the composite (vk_hwrt_sunlight) or after it (vk_hwrt_exec) alike. H.res_view
// gets the signal the passes after it read. One trace a frame: it takes H.frame_started. 0 when nothing was traced.
static int trace_frame(VkExec *ex, const VkExecJob *j, const HwrtSnap *sp) {
    const HwrtSnap s = *sp;
    VkCtx *c = vk_ctx();
    trail_put(H.frame_started ? 'T' : 't', j->scene.width, j->scene.height, (uint64_t)(uintptr_t)j->depth.image);
    if (!c || !H.ok || !H.frame_started) {
        if (!H.w_traces) H.w_why = "no G-buffer pass was captured";
        return 0;
    }
    H.frame_started = 0;
    if (H.cap_kept && H.cap_resume_logs < 8u) {
        H.cap_resume_logs++;
        rt_log("vk_hwrt: the game lit frame %llu again after drawing more of it: the second trace holds %u triangles in "
               "%u draws", (unsigned long long)__atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED), H.tri_cursor,
               H.frame_draws);
    }
    H.cap_kept = 0;

    uint32_t raw_tris = H.tri_cursor;
    if (raw_tris > HWRT_MAX_XFB_TRIS) raw_tris = HWRT_MAX_XFB_TRIS;
    if (!raw_tris) {
        H.w_why = "nothing was captured";
        return 0;
    }
    uint32_t build_tris = raw_tris > HWRT_MAX_BLAS_TRIS ? HWRT_MAX_BLAS_TRIS : raw_tris;

    uint32_t W = j->scene.width, Hh = j->scene.height;
    if (!ensure_raw_img(c, W, Hh)) {
        H.w_why = "no image for the signal";
        return 0;
    }

    VkImageView depth_view = vk_exec_target_view(j->depth.img, VK_FORMAT_R32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D,
                                                 VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    if (!depth_view) {
        H.w_why = "no view of the depth";
        return 0;
    }
    VkImageView alb_view = j->albedo.img ? vk_exec_target_view(j->albedo.img, j->albedo.format, VK_IMAGE_VIEW_TYPE_2D,
                                                               VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0) : VK_NULL_HANDLE;
    // Phase 10C: this frame's full-res camera motion vectors, independent of any upscaler.
    vk_rt_mv_run(ex, depth_view, W, Hh);
    VkImageView mv_view = vk_rt_mv_view();

    const VkSceneCam *cam = vk_scene_camera();
    if (!cam || !cam->valid) return 0;

    uint32_t prev_stats[HWRT_STATS_BYTES / 4] = {0};
    if (H.readback_ptr) {
        vmaInvalidateAllocation(c->vma, H.readback_alloc, 0, HWRT_STATS_BYTES);
        memcpy(prev_stats, H.readback_ptr, HWRT_STATS_BYTES);
        watch_counts(prev_stats[0]);
        // The record is copied out twice a frame, before the temporal pass and after it; the first copy has none of its
        // counts, not even the pixels it reprojected (12)
        if (H.hist_valid_frame && prev_stats[12]) watch_hits(prev_stats[17], prev_stats[18], prev_stats[0]);
        memcpy(H.probe_stats, prev_stats + RT_PROBE_STATS_OFF / 4, sizeof H.probe_stats);
        // The camera's own share of the sky (hwrt_trace.comp main: slot 16 is 1 + the open rays of 64), smoothed
        // over about a quarter of a second: 64 rays a frame are a coarse count, and the ambient light must not
        // flicker with it. The count is a frame or two old, which a walking pace does not show.
        if (prev_stats[16]) {
            float now = (float)(prev_stats[16] - 1u) / 64.0f;
            H.cam_sky = H.cam_sky_ok ? H.cam_sky + (now - H.cam_sky) * 0.06f : now;
            H.cam_sky_ok = 1;
        }
        if ((H.frame_idx % 120u) == 0u && H.hw && H.hh) {
            // The temporal pass counts accepted pixels into the stats slot it shares with the other RT passes
            // (index 11, which was spare). Read here because this is where prev_stats is refreshed, every frame.
            double n = (double)(H.hw * H.hh);
            double u = 100.0 * (double)prev_stats[12] / n;
            double h = 100.0 * (double)prev_stats[13] / n;
            double d = 100.0 * (double)prev_stats[14] / n;
            double mean_px = prev_stats[12] ? ((double)prev_stats[11] / 16.0) / (double)prev_stats[12] : 0.0;
            double rows_diff = 0.0;
            if (cam) for (int k = 0; k < 12; k++) {
                double dv = fabs((double)H.prev_rows[k] - (double)cam->view[k]);
                if (dv > rows_diff) rows_diff = dv;
            }
            // The rigid inverse is only an inverse if R * pos + t == 0 for the rows we actually use. Log that residual:
            // if it is not ~0, every reprojection is displaced no matter how well the matrices agree.
            double res[3] = {0, 0, 0};
            if (cam) {
                RtCamInv chk; rt_cam_inv_from_rows(&chk, cam->view);
                for (int r = 0; r < 3; r++)
                    for (int c = 0; c < 3; c++) res[r] += (double)cam->view[r * 4 + c] * (double)chk.pos[c];
                for (int r = 0; r < 3; r++) res[r] += (double)cam->view[r * 4 + 3];
                rt_log("vk_hwrt: 10C cam: |R*pos + t| = %.6f %.6f %.6f   pos %.3f %.3f %.3f",
                       res[0], res[1], res[2], (double)chk.pos[0], (double)chk.pos[1], (double)chk.pos[2]);
            }
            rt_log("vk_hwrt: 10C cam: max |prev_rows - view| = %.6f, prev px/py %.4f/%.4f, cur %.4f/%.4f",
                   rows_diff, (double)H.prev_px, (double)H.prev_py, (double)j->pc[0], (double)j->pc[1]);
            rt_log("vk_hwrt: temporal: history position on screen %.1f%%, had history %.1f%%, accepted %.1f%%, mean move %.2f px of %u px",
                   u, h, d, mean_px, (unsigned)(H.hw * H.hh));
        }
    }

    VkCommandBuffer cb = ex->cb;
    const VkPipelineStageFlags2 CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    const VkPipelineStageFlags2 ASB = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;

    // 1. Pass 1: Compact & unproject XFB clip-space triangles into camera-centered world space + per-tri metadata
    VkBuffer sl_buf = VK_NULL_HANDLE;
    VkDeviceSize sl_off = 0, sl_sz = 0;
    uint32_t n_slices = 0;
    vk_rt_scene_upload_slices(c, cam, &sl_buf, &sl_off, &sl_sz, &n_slices);

    VkProfSpan p_comp = vk_prof_begin(cb, PROF_RT_COMPACT);
    mem_barrier(cb,
                VK_PIPELINE_STAGE_2_TRANSFORM_FEEDBACK_BIT_EXT | VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                VK_ACCESS_2_TRANSFORM_FEEDBACK_WRITE_BIT_EXT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                CS,
                VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, H.p_comp);
    VkDescriptorBufferInfo bi_comp[6] = {
        {H.xfb_buf, 0, HWRT_XFB_BYTES},
        {H.stats_buf, 0, HWRT_STATS_BYTES},
        {H.rt_vert_buf, 0, (VkDeviceSize)build_tris * 36ull},
        {sl_buf, sl_off, sl_sz},
        {H.tri_meta_buf, 0, (VkDeviceSize)build_tris * 4ull},
        {H.rt_uv_buf, 0, (VkDeviceSize)build_tris * 48ull}};
    VkWriteDescriptorSet w_comp[6];
    for (int i = 0; i < 6; i++)
        w_comp[i] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                                           .dstBinding = (uint32_t)i, .descriptorCount = 1,
                                           .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                           .pBufferInfo = &bi_comp[i]};
    rec_push(H.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, H.l_comp, 0, 6, w_comp);
    float comp_pc[20] = {
        j->pc[0], j->pc[1], j->pc[2], (float)raw_tris,
        (float)build_tris, 180.0f, 160.0f, (float)n_slices,
        cam->view[0], cam->view[1], cam->view[2],  cam->view[3],
        cam->view[4], cam->view[5], cam->view[6],  cam->view[7],
        cam->view[8], cam->view[9], cam->view[10], cam->view[11]};
    vkCmdPushConstants(cb, H.l_comp, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof comp_pc, comp_pc);
    vkCmdDispatch(cb, (build_tris + 127u) / 128u, 1, 1);
    vk_prof_end(cb, &p_comp, H.frame_draws);

    // 2. Copy valid/static/dynamic triangle telemetry + build live dynamic BLAS
    mem_barrier(cb, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                ASB | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR |
                VK_ACCESS_2_TRANSFER_READ_BIT);
    VkProfSpan p_blas = vk_prof_begin(cb, PROF_RT_BLAS);
    if (rec_owns(cb)) rec_drain();

    // Phase 10B: not OPAQUE — this is the per-frame build, not only the size query above. The trace shader confirms
    // opaque triangles at once and alpha-tests the rest against the bindless material heap.
    VkAccelerationStructureGeometryKHR blas_geom = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
        .geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR,
        .flags = 0,
        .geometry.triangles = {
            .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR,
            .vertexFormat = VK_FORMAT_R32G32B32_SFLOAT,
            .vertexData.deviceAddress = H.rt_vert_addr,
            .vertexStride = 12,
            .maxVertex = build_tris * 3u - 1u,
            .indexType = VK_INDEX_TYPE_NONE_KHR}};
    VkAccelerationStructureBuildGeometryInfoKHR blas_bgi = {
        .sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR,
        .type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
        .flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR,
        .mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR,
        .dstAccelerationStructure = H.blas,
        .geometryCount = 1,
        .pGeometries = &blas_geom,
        .scratchData.deviceAddress = H.scratch_addr};
    VkAccelerationStructureBuildRangeInfoKHR blas_rng = {.primitiveCount = build_tris};
    const VkAccelerationStructureBuildRangeInfoKHR *p_blas_rng = &blas_rng;
    c->vkCmdBuildAccelerationStructuresKHR(cb, 1, &blas_bgi, &p_blas_rng);
    vk_prof_end(cb, &p_blas, build_tris);

    // 3. Update persistent world-space static cell cache (<=1 cell/frame) + build multi-instance world TLAS
    uint32_t active_cells = 0, baked_cells = 0;
    // The cell bake reads the material table and the heap, as the trace does further down
    vk_rt_mat_meta_flush(H.frame_idx % RT_MAT_META_RING);
    vk_rt_mat_dummy_prime(cb);
    const RtLiveTris live = {H.rt_vert_buf, H.tri_meta_buf, H.rt_uv_buf, build_tris,
                             (H.frame_idx % RT_MAT_META_RING) * RT_MAT_META_MAX};
    vk_rt_scene_update_and_build(cb, cam, &live, H.blas_addr, H.scratch_addr, s.static_cache,
                                 &active_cells, &baked_cells);

    if (!H.logged_init || (!H.logged_world && prev_stats[0] > 40000u) ||
        (!H.logged_cells && active_cells >= 2u && prev_stats[1] > 10000u) ||
        (s.debug >= 8 && (H.frame_idx % 120u) == 60u)) {
        if (prev_stats[0] > 40000u) H.logged_world = 1;
        if (active_cells >= 2u && prev_stats[1] > 10000u) H.logged_cells = 1;
        H.logged_init = 1;
        rt_log("vk_hwrt: Hardware RT active (%ux%u, mode=%d, str=%d%%, soft=%d%%, dist=%um, draws=%u, xfb=%u, blas=%u, "
               "valid=%u [stat=%u dyn=%u alpha=%u], alpha %s cut=%d%%, cand=%u tested=%u cut=%u, cells=%u/%u)",
               W, Hh, s.mode, (int)(s.strength * 100.0f + 0.5f), (int)(s.softness * 100.0f + 0.5f),
               (unsigned)(s.shadow_dist + 0.5f),
               H.frame_draws, raw_tris, build_tris, prev_stats[0], prev_stats[1], prev_stats[2], prev_stats[3],
               s.alpha_test ? "on" : "off", (int)(s.alpha_cut * 100.0f + 0.5f),
               prev_stats[4], prev_stats[5], prev_stats[6], active_cells, baked_cells);
        {
            uint64_t scanned = 0, kill = 0, cuttable = 0;
            vk_rt_shader_stats(&scanned, &kill, &cuttable);
            rt_log("vk_hwrt: alpha signals: stages scanned=%llu kill=%llu cuttable=%llu; draws seen=%llu "
                   "alpha-state=%llu scan-kill=%llu has-tex=%llu view=%llu slot=%llu; alpha tris=%u "
                   "(cand=%u tested=%u cut=%u meta=%u slot=%u noslot=%u)",
                   (unsigned long long)scanned, (unsigned long long)kill, (unsigned long long)cuttable,
                   (unsigned long long)H.draws_seen, (unsigned long long)H.draws_alpha_state,
                   (unsigned long long)H.draws_scan_kill, (unsigned long long)H.draws_alpha_tex,
                   (unsigned long long)H.draws_alpha_view, (unsigned long long)H.draws_alpha_slot, prev_stats[3],
                   prev_stats[4], prev_stats[5], prev_stats[6], prev_stats[8], prev_stats[9], prev_stats[10]);
            if (H.draws_flagged && prev_stats[3] == 0 && prev_stats[4] == 0 && (H.frame_idx % 600u) == 0u)
                rt_log("vk_hwrt: WARNING %llu draws are alpha-tested but no alpha triangle reached the BLAS: the "
                       "G-buffer pass did not capture them, or the geometry is in another pass",
                       (unsigned long long)H.draws_flagged);
        }
    }

    if ((H.frame_idx % 600u) == 30u && H.cap_resumed) {
        rt_log("vk_hwrt: %u frames went on capturing after their first trace", H.cap_resumed);
        H.cap_resumed = 0;
    }
    if ((H.frame_idx % 600u) == 30u)
        rt_log("vk_hwrt: casters %s: cascade draws %u/%u/%u/%u, tris %u/%u/%u/%u, half-width %.0f/%.0f/%.0f/%.0f m, "
               "refused %u, table full %u; slices %u; xfb %u of %u tris, asked for %llu/%llu/%llu by the camera passes "
               "and %llu by the cascades, %u draws cut at 131072; %u valid triangles the frame before; %u draws that are no "
               "solid surface and %u of plants left out",
               s.casters ? "on" : "off", H.cas_draws[0], H.cas_draws[1], H.cas_draws[2], H.cas_draws[3],
               H.cas_tris[0], H.cas_tris[1], H.cas_tris[2], H.cas_tris[3], (double)H.cas_extent[0],
               (double)H.cas_extent[1], (double)H.cas_extent[2], (double)H.cas_extent[3], H.cas_refused, H.cas_full,
               n_slices, raw_tris, HWRT_MAX_XFB_TRIS, (unsigned long long)H.want[0], (unsigned long long)H.want[1],
               (unsigned long long)H.want[2], (unsigned long long)H.want[3], H.frame_capped, prev_stats[0], H.frame_overlay,
               H.frame_plants);

    if (s.static_cache && (H.frame_idx % 600u) == 30u) {
        uint32_t cells = 0, tris = 0, fullest = 0, dropped = 0;
        vk_rt_scene_cache_stats(&cells, &tris, &fullest, &dropped);
        rt_log("vk_hwrt: static cells: %u traced, holding %u triangles, %u bakes so far; the fullest asked for %u of "
               "%u, %u triangles dropped for want of room",
               cells, tris, baked_cells, fullest, RT_CELL_MAX_TRIS, dropped);
    }

    // 4. Pass 2: Hardware rayQueryEXT trace in camera-centered world space against multi-instance TLAS
    mem_barrier(cb, ASB, VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                CS, VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);
    img_barrier(cb, H.raw_img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    img_barrier(cb, H.lvis_img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    // The placed lights whose shadows this trace takes over (vk_wlight.c): view-space position and reach, and the
    // serial that tells the lights' own pass which channel is whose.
    float lpos[4][4] = {{0}};
    uint32_t lserial[4] = {0};
    int n_lights = s.lights ? vk_wlight_shadow_list(&j->fr, lpos, lserial) : 0;

    VkProfSpan p_tr = vk_prof_begin(cb, PROF_RT_SHADOW_AO);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, H.p_trace);
    VkDescriptorSet tr_sets2[2] = {vk_rt_scene_tlas_set(), vk_rt_mat_set()};
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, H.l_trace, 1, 2, tr_sets2, 0, NULL);
    // The class target (hwrt_trace.comp u_class), or the depth view in its place with mode bit 4 clear: under hardware
    // MSAA or when the G-buffer pass left the slot out (vk_scene_normal_view checks)
    VkImageView class_view = vk_scene_normal_view(&j->obj_id, &j->scene);
    VkDescriptorImageInfo ii_tr[5] = {
        {H.near_samp, depth_view, VK_IMAGE_LAYOUT_GENERAL},
        {VK_NULL_HANDLE, H.raw_view, VK_IMAGE_LAYOUT_GENERAL},
        // 10D: the hit albedo. Bound to the depth view when the G-buffer has no albedo target; alpha.z's bit 1 is 0
        // then and the shader never samples it.
        {H.near_samp, alb_view ? alb_view : depth_view, VK_IMAGE_LAYOUT_GENERAL},
        {VK_NULL_HANDLE, H.lvis_view, VK_IMAGE_LAYOUT_GENERAL},
        {H.near_samp, class_view ? class_view : depth_view, VK_IMAGE_LAYOUT_GENERAL}};
    VkDescriptorBufferInfo bi_tr[3] = {
        {H.rt_uv_buf, 0, (VkDeviceSize)build_tris * 48ull},
        {H.tri_meta_buf, 0, (VkDeviceSize)build_tris * 4ull},
        {H.stats_buf, 0, HWRT_STATS_BYTES}};
    VkWriteDescriptorSet w_tr[8] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 7, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii_tr[4]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 6, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &ii_tr[3]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii_tr[0]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &ii_tr[1]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 2, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &bi_tr[0]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 3, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &bi_tr[1]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 4, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &bi_tr[2]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 5, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii_tr[2]}};
    rec_push(H.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, H.l_trace, 0, 8, w_tr);
    float cone_tan = 0.006f + s.softness * 0.052f;
    const int sky_trace = sky_traced_for(&s);
    H.sky_traced = sky_trace;
    float tr_pc[52] = {
        j->pc[0], j->pc[1], j->pc[2], (float)(s.mode | (class_view ? 4 : 0)),
        cam->sun_world[0], cam->sun_world[1], cam->sun_world[2], cone_tan,
        (float)H.hw, (float)H.hh, (float)W, (float)Hh,
        2.2f, s.shadow_dist, (float)(H.frame_idx & 63u), (float)s.debug,
        // the alpha push block below carries the GI flag in its spare z slot
        
        cam->view[0], cam->view[1], cam->view[2],  cam->view[3],
        cam->view[4], cam->view[5], cam->view[6],  cam->view[7],
        cam->view[8], cam->view[9], cam->view[10], cam->view[11],
        s.alpha_cut, s.alpha_test ? 1.0f : 0.0f,
        // alpha.z packs the GI switches: bit 0 the probe, bit 1 the hit albedo image exists. Both are read per frame; the
        // albedo bit is what makes the probe fall back to the primary pixel instead of sampling a depth view as colour.
        // Bit 2 asks for the sky visibility, with its rays' reach in metres above it.
        (float)((s.gi ? 1 : 0) | (alb_view ? 2 : 0) | (sky_trace ? 4 | HWRT_SKY_REACH_M << 3 : 0)),
        (float)((H.frame_idx % RT_MAT_META_RING) * RT_MAT_META_MAX),
        j->fr.znear, active_cells ? 1.0f : 0.0f, s.cover_casts ? 1.0f : 0.0f, (float)n_lights};
    memcpy(tr_pc + 36, lpos, sizeof lpos);
    H.cap_kept = 1;
    H.w_traces++;
    H.tr_tris = build_tris, H.tr_cells = active_cells != 0, H.tr_depth = depth_view, H.tr_alb = alb_view;
    H.tr_rec_base = (float)((H.frame_idx % RT_MAT_META_RING) * RT_MAT_META_MAX);
    H.frame_idx++;
    vkCmdPushConstants(cb, H.l_trace, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof tr_pc, tr_pc);
    vkCmdDispatch(cb, (H.hw + 7u) / 8u, (H.hh + 7u) / 8u, 1);
    vk_prof_end(cb, &p_tr, 1);
    // The lights' pass samples the visibility later in the frame (wlight.comp)
    memcpy(H.lvis_serial, lserial, sizeof H.lvis_serial);
    H.lvis_n = n_lights;
    H.lvis_frame = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    if (n_lights) {
        mem_barrier(cb, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        if (!H.lvis_logged) {
            H.lvis_logged = 1;
            rt_log("vk_hwrt: placed lights: ray-traced shadows for %d light(s) (hwrt_lights)", n_lights);
        }
    }
    {
        // After the dispatch, so the next frame reads this frame's candidates/cutout counters: the G-buffer fill of the
        // next frame would otherwise wipe them before the copy could see them.
        mem_barrier(cb, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
        VkBufferCopy bc_tr = {0, 0, RT_PROBE_STATS_OFF};
        vkCmdCopyBuffer(cb, H.stats_buf, H.readback_buf, 1, &bc_tr);
    }

    // Phase 10C: reproject last frame's filtered signal and blend it with this frame's noisy one, between the trace and
    // the denoise passes. The camera half comes from depth and the previous view rows; the object half from the motion
    // buffer. Off until the history pair exists, and it never fails the pass if it does not.
    // The pipeline can only be made once the camera buffer exists, and that is allocated with the images - after
    // init_hwrt has run. So it is created lazily, once, here.
    if (!H.p_temporal && H.l_temporal && H.cam_ptr) {
        H.p_temporal = make_cs(c, H.l_temporal, hwrt_temporal_spv, sizeof hwrt_temporal_spv);
        if (H.p_temporal) rt_log("vk_hwrt: temporal pass ready (10C)");
        else rt_log("vk_hwrt: temporal pipeline creation failed; 10C stays off");
    }
    // hwrt_temporal is live: read every frame, logged when it changes. The pipeline exists either way, so "ready"
    // above says nothing about whether the pass runs; this line does.
    static int temporal_logged = -1;
    const int temporal_on = cfg_bool("TOTK_HWRT_TEMPORAL") ? 1 : 0;
    if (temporal_logged != temporal_on) {
        rt_log("vk_hwrt: temporal accumulation %s", temporal_on ? "on" : "off (hwrt_temporal = 0)");
        temporal_logged = temporal_on;
    }
    {
        static int dbg_logged = 0;
        if (!dbg_logged) {
            dbg_logged = 1;
            rt_log("vk_hwrt: debug value reaching the passes = %d (hwrt_debug)", s.debug);
            // The mode, not "something was created": 10D's two parts are read per frame, and a log line that names only
            // the probe would hide a missing albedo image the way "temporal pass ready" once hid an inert setting.
            rt_log("vk_hwrt: 10D GI probe %s, hit albedo %s",
                   cfg_double("TOTK_HWRT_GI") > 0.5 ? "on" : "off (hwrt_gi = 0)",
                   alb_view ? "bound (G-buffer)" : "absent (falls back to the primary pixel)");
        }
    }

    // The other debug views are written by the trace pass in place of the signal, and blending those over frames would
    // show something else than what they measure: the pass runs for the picture and for its own views (12..14) only.
    const int temporal_run = temporal_on && H.p_temporal && H.hist_ready && H.cam_ptr && cam &&
                             (s.debug == 0 || (s.debug >= 12 && s.debug <= 14) || s.debug >= 22);
    if (!temporal_run) H.have_prev_cam = 0, H.hist_valid_frame = 0;
    if (temporal_run) {
        const int rd = H.hist_parity & 1, wr = rd ^ 1;
        // One rigid transform from this frame's view space straight into the previous frame's: rows of Rp * R^T with
        // the translation Rp * pos + tp, where pos = -R^T * t is this camera's position. Worked out in double here,
        // because the positions are thousands of metres from the origin and the difference between two frames is
        // what matters; the shader then never handles a world position. (An earlier version uploaded the rows of R
        // where the shader expected R^T, which threw every history sample off the screen or onto another surface.)
        const VkDeviceSize cam_off = (VkDeviceSize)(H.frame_idx % CAM_RING) * CAM_STRIDE;
        float *cbuf = (float *)((uint8_t *)H.cam_ptr + cam_off);
        const float *cv = cam->view, *pv = H.have_prev_cam ? H.prev_rows : cam->view;
        double pos[3];
        for (int r = 0; r < 3; r++)
            pos[r] = -((double)cv[0 * 4 + r] * cv[3] + (double)cv[1 * 4 + r] * cv[7] + (double)cv[2 * 4 + r] * cv[11]);
        for (int r = 0; r < 3; r++) {
            for (int k = 0; k < 3; k++)
                cbuf[r * 4 + k] = (float)((double)pv[r * 4 + 0] * cv[k * 4 + 0] + (double)pv[r * 4 + 1] * cv[k * 4 + 1] +
                                          (double)pv[r * 4 + 2] * cv[k * 4 + 2]);
            cbuf[r * 4 + 3] = (float)((double)pv[r * 4 + 0] * pos[0] + (double)pv[r * 4 + 1] * pos[1] +
                                      (double)pv[r * 4 + 2] * pos[2] + (double)pv[r * 4 + 3]);
        }
        cbuf[12] = H.have_prev_cam ? H.prev_px : j->pc[0];
        cbuf[13] = H.have_prev_cam ? H.prev_py : j->pc[1];
        cbuf[14] = j->pc[0];
        cbuf[15] = j->pc[1];
        vmaFlushAllocation(c->vma, H.cam_alloc, cam_off, 128);

        // The history must SURVIVE between frames. Transitioning from UNDEFINED declares the previous contents
        // irrelevant, discarding everything the pass accumulated - the one thing a temporal filter cannot
        // lose. Only before the first write may that happen; after it, the contents ARE the accumulation.
        const VkImageLayout prev_hist_layout = H.hist_valid ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_UNDEFINED;
        img_barrier(cb, H.hist_img[rd], prev_hist_layout, VK_IMAGE_LAYOUT_GENERAL,
                    VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        img_barrier(cb, H.hist_img[wr], prev_hist_layout, VK_IMAGE_LAYOUT_GENERAL,
                    VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

        VkProfSpan p_tmp = vk_prof_begin(cb, PROF_RT_DENOISE);
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, H.p_temporal);
        VkDescriptorImageInfo ii_t[5] = {
            // The temporal pass reads the RAW signal here, always. An earlier version routed this to the history image - the
            // choice the denoise pass wants - so the pass blended the previous output with itself: the blend was a no-op and
            // the measured roughness ratio was exactly 1.000, which is what gave it away.
            {H.near_samp, H.raw_view, VK_IMAGE_LAYOUT_GENERAL},
            {H.near_samp, depth_view, VK_IMAGE_LAYOUT_GENERAL},
            {H.near_samp, mv_view ? mv_view : depth_view, VK_IMAGE_LAYOUT_GENERAL},
            {H.near_samp, H.hist_view[rd], VK_IMAGE_LAYOUT_GENERAL},
            {VK_NULL_HANDLE, H.hist_view[wr], VK_IMAGE_LAYOUT_GENERAL}};
        VkDescriptorImageInfo ii_alb = {H.near_samp, alb_view ? alb_view : depth_view, VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorBufferInfo bi_tstats = {H.stats_buf, 0, HWRT_STATS_BYTES};
        VkDescriptorBufferInfo bi_cam = {H.cam_buf, cam_off, 128};
        VkWriteDescriptorSet w_t[8] = {
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1,
             .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii_t[0]},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1,
             .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii_t[1]},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 2, .descriptorCount = 1,
             .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii_t[2]},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 3, .descriptorCount = 1,
             .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii_t[3]},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 4, .descriptorCount = 1,
             .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &ii_t[4]},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 5, .descriptorCount = 1,
             .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .pBufferInfo = &bi_cam},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 6, .descriptorCount = 1,
             .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii_alb},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 7, .descriptorCount = 1,
             .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &bi_tstats}};
        rec_push(H.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, H.l_temporal, 0, 8, w_t);
        // hwrt_temporal.comp PC: the half size, whether last frame's history may be read, the debug view; the weight
        // of the new sample, the clamp width in standard deviations, the near and far planes (as the trace pass gets
        // them); the relative distance difference that rejects a history tap.
        float tmp_pc[12] = {(float)H.hw, (float)H.hh, (H.have_prev_cam && H.hist_valid_frame) ? 1.0f : 0.0f,
                            (float)s.debug,
                            0.15f, 1.5f, j->fr.znear, j->pc[2],
                            0.10f, 0.0f, 0.0f, 0.0f};
        vkCmdPushConstants(cb, H.l_temporal, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof tmp_pc, tmp_pc);
        vkCmdDispatch(cb, (H.hw + 7u) / 8u, (H.hh + 7u) / 8u, 1);
        vk_prof_end(cb, &p_tmp, 1);

        for (int i = 0; i < 12; i++) H.prev_rows[i] = cam->view[i];
        H.prev_px = j->pc[0];
        H.prev_py = j->pc[1];
        H.have_prev_cam = 1;
        H.hist_parity = wr;
        H.hist_valid = 1;   // from now on the contents are the accumulation
        H.hist_valid_frame = 1;
        ex->recorded += 8;
        // The denoise pass samples what was just written, so the two must be ordered.
        img_barrier(cb, H.hist_img[wr], VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                    CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    }

    // The stats copy above happens before the temporal pass, so anything that pass adds is wiped by the next frame's
    // fill before the host ever sees it. A second copy after it keeps the acceptance counter.
    if (temporal_run) {
        mem_barrier(cb, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
        VkBufferCopy bc_t2 = {0, 0, RT_PROBE_STATS_OFF};
        vkCmdCopyBuffer(cb, H.stats_buf, H.readback_buf, 1, &bc_t2);
    }

    if ((H.frame_idx % 600u) == 31u && (s.mode & 2) && s.sunlight) {
        rt_log("vk_hwrt: sunlight: %u frames with the sun shadows in the game's sunlight term, %u fell back to "
               "darkening the finished colour", H.sun_applied, H.sun_missed);
        H.sun_applied = H.sun_missed = 0;
    }
    if ((H.frame_idx % 600u) == 31u && s.chars) {
        rt_log("vk_hwrt: detailed character shadows: %u frames, %u character draws of the composite read them",
               H.ch_frames, H.ch_draws);
        H.ch_frames = H.ch_draws = 0;
    }
    if ((H.frame_idx % 600u) == 31u && s.ambient > 0.0f) {
        const float *a = j->fr.char_amb;
        rt_log("vk_hwrt: characters' ambient light from the probes: %u frames, %u character draws read it; the game's "
               "own is %.3f %.3f %.3f to %.3f %.3f %.3f", H.ca_frames, H.ca_draws, (double)a[0], (double)a[1],
               (double)a[2], (double)a[4], (double)a[5], (double)a[6]);
        H.ca_frames = H.ca_draws = 0;
    }
    if ((H.frame_idx % 600u) == 31u && sky_trace) {
        rt_log("vk_hwrt: sky light: %u frames with the sky visibility in the game's ambient light, %u without it; "
               "the camera sees %.0f %% of the sky; %u frames with the game's interior mask, where the ambient light "
               "stays as the game has it", H.sky_applied, H.sky_missed, H.cam_sky_ok ? 100.0 * H.cam_sky : 100.0,
               H.sky_masked);
        H.sky_applied = H.sky_missed = H.sky_masked = 0;
    }
    if ((H.frame_idx % 600u) == 32u && H.gi_applied) {
        char what[256];
        vk_rt_probes_describe(what, sizeof what);
        rt_log("vk_hwrt: bounce light: %u frames with the probes' light in the game's ambient light; %s",
               H.gi_applied, what);
        H.gi_applied = 0;
    }
    H.res_view = temporal_run ? H.hist_view[H.hist_parity] : H.raw_view;
    H.traced = 1;
    ex->recorded += 14;
    return 1;
}

// A full-screen pipeline that blends a fragment shader's output over one target of the game's lighting pass, of
// format fmt: nbind push descriptors, sampled images but for a uniform block at binding ubo_at (-1: none), and
// pc_bytes of fragment push constants. The layouts are made once, the pipeline again when the format changes. 0 when
// it could not be made.
static int make_light_pipe(VkCtx *c, VkFormat fmt, const uint32_t *fs, size_t fs_bytes, uint32_t nbind, int ubo_at,
                           uint32_t pc_bytes, const VkPipelineColorBlendAttachmentState *cba,
                           VkDescriptorSetLayout *dsl, VkPipelineLayout *layout, VkPipeline *pipe) {
    if (!*layout) {
        VkDescriptorSetLayoutBinding b[12];
        for (uint32_t i = 0; i < nbind; i++)
            b[i] = (VkDescriptorSetLayoutBinding){i, (int)i == ubo_at ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
                                                                      : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                                  1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
        VkDescriptorSetLayoutCreateInfo dl = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                              .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                              .bindingCount = nbind, .pBindings = b};
        VkPushConstantRange pr = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, pc_bytes};
        if (!*dsl && vkCreateDescriptorSetLayout(c->device, &dl, NULL, dsl) != VK_SUCCESS) return 0;
        VkPipelineLayoutCreateInfo pl = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                         .pSetLayouts = dsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
        if (vkCreatePipelineLayout(c->device, &pl, NULL, layout) != VK_SUCCESS) return 0;
    }
    if (*pipe) vkDestroyPipeline(c->device, *pipe, NULL), *pipe = VK_NULL_HANDLE;
    VkShaderModuleCreateInfo vmi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                    .codeSize = sizeof msaa_fs_spv, .pCode = msaa_fs_spv};
    VkShaderModuleCreateInfo fmi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                    .codeSize = fs_bytes, .pCode = fs};
    VkShaderModule vm = VK_NULL_HANDLE, fm = VK_NULL_HANDLE;
    if (vkCreateShaderModule(c->device, &vmi, NULL, &vm) != VK_SUCCESS ||
        vkCreateShaderModule(c->device, &fmi, NULL, &fm) != VK_SUCCESS) {
        if (vm) vkDestroyShaderModule(c->device, vm, NULL);
        return 0;
    }
    VkPipelineShaderStageCreateInfo st[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT,
         .module = vm, .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
         .module = fm, .pName = "main"}};
    VkPipelineVertexInputStateCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
                                                 .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkPipelineViewportStateCreateInfo vp = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    VkPipelineRasterizationStateCreateInfo rs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
                                                 .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE,
                                                 .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, .lineWidth = 1.0f};
    VkPipelineMultisampleStateCreateInfo ms = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                                               .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    VkPipelineColorBlendStateCreateInfo cbs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
                                               .attachmentCount = 1, .pAttachments = cba};
    VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT_WITH_COUNT, VK_DYNAMIC_STATE_SCISSOR_WITH_COUNT};
    VkPipelineDynamicStateCreateInfo dy = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
                                           .dynamicStateCount = 2, .pDynamicStates = dyn};
    VkPipelineRenderingCreateInfo ri = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
                                        .colorAttachmentCount = 1, .pColorAttachmentFormats = &fmt};
    VkGraphicsPipelineCreateInfo gi = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &ri,
                                       .stageCount = 2, .pStages = st, .pVertexInputState = &vi,
                                       .pInputAssemblyState = &ia, .pViewportState = &vp, .pRasterizationState = &rs,
                                       .pMultisampleState = &ms, .pColorBlendState = &cbs, .pDynamicState = &dy,
                                       .layout = *layout};
    VkResult r = vkCreateGraphicsPipelines(c->device, VK_NULL_HANDLE, 1, &gi, NULL, pipe);
    vkDestroyShaderModule(c->device, vm, NULL);
    vkDestroyShaderModule(c->device, fm, NULL);
    if (r != VK_SUCCESS) {
        *pipe = VK_NULL_HANDLE;
        return 0;
    }
    return 1;
}

// The alpha-only MIN-blend pipeline of hwrt_sunlight.frag for a lighting target of format fmt.
static int make_sun_pipe(VkCtx *c, VkFormat fmt) {
    // Only alpha is written, as min(destination, source): the colour channels hold the game's other lighting terms.
    VkPipelineColorBlendAttachmentState cba = {
        .blendEnable = VK_TRUE,
        .srcColorBlendFactor = VK_BLEND_FACTOR_ZERO, .dstColorBlendFactor = VK_BLEND_FACTOR_ONE,
        .colorBlendOp = VK_BLEND_OP_ADD,
        .srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE, .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
        .alphaBlendOp = VK_BLEND_OP_MIN,
        .colorWriteMask = VK_COLOR_COMPONENT_A_BIT};
    if (!make_light_pipe(c, fmt, hwrt_sunlight_spv, sizeof hwrt_sunlight_spv, 2, -1, 32, &cba, &H.dsl_sun, &H.l_sun,
                         &H.p_sun))
        return 0;
    H.sun_fmt = fmt;
    rt_log("vk_hwrt: sunlight pass ready (lighting target format %d): the ray-traced sun shadows go into the game's "
           "sunlight term", (int)fmt);
    return 1;
}

// The pipeline of hwrt_skylight.frag for an ambient target of format fmt: new = old * alpha + colour, the shader's
// alpha being the sky visibility and its colour the lamp light the darkening must not take.
static int make_sky_pipe(VkCtx *c, VkFormat fmt) {
    VkPipelineColorBlendAttachmentState cba = {
        .blendEnable = VK_TRUE,
        .srcColorBlendFactor = VK_BLEND_FACTOR_ONE, .dstColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA,
        .colorBlendOp = VK_BLEND_OP_ADD,
        .srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO, .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
        .alphaBlendOp = VK_BLEND_OP_ADD,
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT};
    // Bindings 5..9 are the world light probes' block and images (vk_rt_probes.c). The shader names them whether or
    // not the bounce light is on, so a frame without it binds a block of zeros, the depth and one voxel in their
    // place.
    if (!H.none_ubo && !make_buf(c, 1024, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, VMA_MEMORY_USAGE_AUTO,
                                 VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT, &H.none_ubo, &H.none_alloc,
                                 NULL))
        return 0;
    if (!H.none_vox) {
        VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_3D,
                                .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {1, 1, 1}, .mipLevels = 1,
                                .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                                .usage = VK_IMAGE_USAGE_SAMPLED_BIT};
        VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
        if (vmaCreateImage(c->vma, &ii, &ai, &H.none_vox, &H.none_vox_alloc, NULL) != VK_SUCCESS) {
            H.none_vox = VK_NULL_HANDLE;
            return 0;
        }
        VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = H.none_vox,
                                    .viewType = VK_IMAGE_VIEW_TYPE_3D, .format = VK_FORMAT_R8G8B8A8_UNORM,
                                    .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        if (vkCreateImageView(c->device, &vi, NULL, &H.none_vox_view) != VK_SUCCESS) return 0;
        H.none_vox_fresh = 1;
    }
    if (!make_light_pipe(c, fmt, hwrt_skylight_spv, sizeof hwrt_skylight_spv, 12, 5, 80, &cba, &H.dsl_sky, &H.l_sky,
                         &H.p_sky))
        return 0;
    H.sky_fmt = fmt;
    rt_log("vk_hwrt: sky light pass ready (ambient target format %d): the ray-traced sky visibility scales the "
           "game's ambient light", (int)fmt);
    return 1;
}

// Writes min(the game's sun visibility, the ray-traced one) into the alpha of the half-size lighting target before the
// composite reads it (hwrt_sunlight.frag). 0 when it could not; the pass after the composite then darkens the colour
// as it did before.
static int sunlight_apply(VkExec *ex, const VkExecJob *j, const HwrtSnap *s) {
    const VkExecTarget *t = &j->sun;
    VkCtx *c = vk_ctx();
    if (!c || !t->img || !t->image || t->samples != 1 || !H.res_view || H.sun_failed) return 0;
    // The shader reads the signal at the lighting target's own pixel: the two must be the same half-size grid (a pixel
    // of difference comes from rounding an odd scene size and is clamped there).
    if (t->width + 1 < H.hw || t->width > H.hw + 1 || t->height + 1 < H.hh || t->height > H.hh + 1) return 0;
    VkImageView depth_view = vk_exec_target_view(j->depth.img, VK_FORMAT_R32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D,
                                                 VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    if (!depth_view) return 0;
    if ((!H.p_sun || H.sun_fmt != t->format) && !make_sun_pipe(c, t->format)) {
        H.sun_failed = 1;
        rt_log("vk_hwrt: sunlight pass could not be made (format %d): the ray-traced sun shadows darken the finished "
               "colour instead", (int)t->format);
        return 0;
    }
    VkImageView v = vk_exec_target_view(t->img, t->format, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT, t->level,
                                        t->base_layer, 1, 0);
    if (!v) return 0;
    VkCommandBuffer cb = ex->cb;
    const VkPipelineStageFlags2 CA = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    mem_barrier(cb, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    // Memory barriers, not image barriers: the target stays in GENERAL, and these cover whichever layer it is.
    mem_barrier(cb, CA, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                CA, VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    VkProfSpan p_sun = vk_prof_begin(cb, PROF_RT_DENOISE);
    VkRenderingAttachmentInfo ca = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = v,
                                    .imageLayout = VK_IMAGE_LAYOUT_GENERAL, .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD,
                                    .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
    VkRenderingInfo ri = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = {{0, 0}, {t->width, t->height}},
                          .layerCount = 1, .colorAttachmentCount = 1, .pColorAttachments = &ca};
    vkCmdBeginRendering(cb, &ri);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, H.p_sun);
    VkViewport vp = {0.0f, 0.0f, (float)t->width, (float)t->height, 0.0f, 1.0f};
    VkRect2D sc = {{0, 0}, {t->width, t->height}};
    vkCmdSetViewportWithCount(cb, 1, &vp);
    vkCmdSetScissorWithCount(cb, 1, &sc);
    VkDescriptorImageInfo ii[2] = {{H.near_samp, H.res_view, VK_IMAGE_LAYOUT_GENERAL},
                                   {H.near_samp, depth_view, VK_IMAGE_LAYOUT_GENERAL}};
    VkWriteDescriptorSet w[2];
    for (uint32_t i = 0; i < 2; i++)
        w[i] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = i,
                                      .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                      .pImageInfo = &ii[i]};
    rec_push(H.push, cb, VK_PIPELINE_BIND_POINT_GRAPHICS, H.l_sun, 0, 2, w);
    // hwrt_sunlight.frag PC: strength, debug view, the last pixel of the signal; far plane, the last pixel of the depth,
    // near plane.
    // Views 26 to 28 show the ambient target's light alone: the sun goes as in view 22
    float pc[8] = {s->strength > 1.0f ? 1.0f : s->strength, (float)(s->debug >= 26 ? 22 : s->debug),
                   (float)H.hw - 1.0f, (float)H.hh - 1.0f,
                   j->pc[2], (float)j->depth.width - 1.0f, (float)j->depth.height - 1.0f, j->fr.znear};
    vkCmdPushConstants(cb, H.l_sun, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, pc);
    vkCmdDraw(cb, 3, 1, 0, 0);
    vkCmdEndRendering(cb);
    vk_prof_end(cb, &p_sun, 1);
    mem_barrier(cb, CA, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT |
                VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    ex->recorded += 10;
    ex->dirty = VK_EXEC_DIRTY_ALL;
    return 1;
}

// Scales the game's ambient light by the ray-traced sky visibility (sky) and adds the bounce light of the world light
// probes (pr, NULL for none), in layer 0 of the lighting pass's third target, before the composite reads it
// (hwrt_skylight.frag). 0 when it could not.
static int skylight_apply(VkExec *ex, const VkExecJob *j, const HwrtSnap *s, int sky, const VkRtProbeOut *pr) {
    const VkExecTarget *t = &j->amb;
    VkCtx *c = vk_ctx();
    sky = sky && H.sky_traced;
    if (!c || !t->img || !t->image || t->samples != 1 || !H.res_view || (!sky && !pr) || H.sky_failed) return 0;
    // The same half-size grid as the signal, as in sunlight_apply
    if (t->width + 1 < H.hw || t->width > H.hw + 1 || t->height + 1 < H.hh || t->height > H.hh + 1) return 0;
    VkImageView depth_view = vk_exec_target_view(j->depth.img, VK_FORMAT_R32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D,
                                                 VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    if (!depth_view) return 0;
    if ((!H.p_sky || H.sky_fmt != t->format) && !make_sky_pipe(c, t->format)) {
        H.sky_failed = 1;
        rt_log("vk_hwrt: sky light pass could not be made (format %d): the ambient light stays as the game has it",
               (int)t->format);
        return 0;
    }
    VkImageView v = vk_exec_target_view(t->img, t->format, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT, t->level,
                                        t->base_layer, 1, 0);
    if (!v) return 0;
    // Optional inputs: without the lamp image the lamps' light is scaled with the ambient light; without the object
    // classes a character's lamp light is.
    const VkExecTarget *l = &j->lamps;
    VkImageView lamp_view = VK_NULL_HANDLE;
    if (l->img && l->samples == 1 && !l->is3d && !l->blocks && (l->img->usage & VK_IMAGE_USAGE_SAMPLED_BIT))
        lamp_view = vk_exec_target_view(l->img, l->format, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT, l->level,
                                        l->base_layer, 1, 0);
    // Full-size RGBA8 targets of one sample, or none (vk_scene_normal_view checks)
    VkImageView norm_view = vk_scene_normal_view(&j->normal, &j->scene);
    VkImageView class_view = vk_scene_normal_view(&j->obj_id, &j->scene);
    // The game's mask of the places it lights as an interior: without it every place counts as the open
    const VkExecTarget *m = &j->interior;
    VkImageView mask_view = VK_NULL_HANDLE;
    if (m->img && m->samples == 1 && !m->is3d && !m->blocks && (m->img->usage & VK_IMAGE_USAGE_SAMPLED_BIT))
        mask_view = vk_exec_target_view(m->img, m->format, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT, m->level,
                                        m->base_layer, 1, 0);
    if (sky && mask_view) H.sky_masked++;
    VkCommandBuffer cb = ex->cb;
    const VkPipelineStageFlags2 CA = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    if (H.none_vox_fresh) {
        // Never read (the shader asks the cache only while the probes are bound); the binding wants a layout all the
        // same
        img_barrier(cb, H.none_vox, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_NONE, 0,
                    VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        H.none_vox_fresh = 0;
    }
    mem_barrier(cb, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    // Memory barriers, not image barriers: the targets stay in GENERAL. The lamp image and the G-buffer were rendered
    // into earlier in the frame and are sampled here; the ambient target is blended over.
    mem_barrier(cb, CA, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    mem_barrier(cb, CA, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                CA, VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    VkProfSpan p_sky = vk_prof_begin(cb, PROF_RT_DENOISE);
    VkRenderingAttachmentInfo ca = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = v,
                                    .imageLayout = VK_IMAGE_LAYOUT_GENERAL, .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD,
                                    .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
    VkRenderingInfo ri = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = {{0, 0}, {t->width, t->height}},
                          .layerCount = 1, .colorAttachmentCount = 1, .pColorAttachments = &ca};
    vkCmdBeginRendering(cb, &ri);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, H.p_sky);
    VkViewport vp = {0.0f, 0.0f, (float)t->width, (float)t->height, 0.0f, 1.0f};
    VkRect2D sc = {{0, 0}, {t->width, t->height}};
    vkCmdSetViewportWithCount(cb, 1, &vp);
    vkCmdSetScissorWithCount(cb, 1, &sc);
    VkDescriptorImageInfo ii[12] = {{H.near_samp, H.res_view, VK_IMAGE_LAYOUT_GENERAL},
                                   {H.near_samp, depth_view, VK_IMAGE_LAYOUT_GENERAL},
                                   {H.lin_samp, lamp_view ? lamp_view : depth_view, VK_IMAGE_LAYOUT_GENERAL},
                                   {H.near_samp, norm_view ? norm_view : depth_view, VK_IMAGE_LAYOUT_GENERAL},
                                   {H.near_samp, class_view ? class_view : depth_view, VK_IMAGE_LAYOUT_GENERAL},
                                   {0},
                                   {H.lin_samp, pr ? pr->irr : depth_view, VK_IMAGE_LAYOUT_GENERAL},
                                   {H.lin_samp, pr ? pr->dist : depth_view, VK_IMAGE_LAYOUT_GENERAL},
                                   {H.near_samp, pr ? pr->state : depth_view, VK_IMAGE_LAYOUT_GENERAL},
                                   {H.near_samp, pr ? pr->vox : H.none_vox_view, VK_IMAGE_LAYOUT_GENERAL},
                                   {H.lin_samp, mask_view ? mask_view : depth_view, VK_IMAGE_LAYOUT_GENERAL},
                                   {H.near_samp, H.ad_ready ? H.ad_view : depth_view, VK_IMAGE_LAYOUT_GENERAL}};
    VkDescriptorBufferInfo ub = {pr ? pr->ubo : H.none_ubo, pr ? pr->ubo_off : 0, pr ? pr->ubo_bytes : 1024};
    VkWriteDescriptorSet w[12];
    for (uint32_t i = 0; i < 12; i++)
        w[i] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = i,
                                      .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                      .pImageInfo = &ii[i]};
    w[5].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, w[5].pImageInfo = NULL, w[5].pBufferInfo = &ub;
    rec_push(H.push, cb, VK_PIPELINE_BIND_POINT_GRAPHICS, H.l_sky, 0, 12, w);
    // hwrt_skylight.frag PC: strength, debug view, the last pixel of the signal; far plane, the last pixel of the depth,
    // near plane; which of the optional inputs are bound, the camera's share of the sky; the game's occlusion curve;
    // the bounce light's strength, 1 with the interior mask bound, the share of the ambient light the probes replace, 1
    // with the light volumes' light bound.
    float pc[20] = {sky ? s->sky : 0.0f, (float)s->debug, (float)H.hw - 1.0f, (float)H.hh - 1.0f,
                    j->pc[2], (float)j->depth.width - 1.0f, (float)j->depth.height - 1.0f, j->fr.znear,
                    lamp_view ? 1.0f : 0.0f, norm_view ? 1.0f : 0.0f, class_view ? (H.ca_ready ? 2.0f : 1.0f) : 0.0f,
                    H.cam_sky_ok ? H.cam_sky : 1.0f,
                    j->fr.occ_curve[0], j->fr.occ_curve[1], j->fr.occ_curve[2], j->fr.occ_curve[3],
                    // View 25 shows the bounce light at full strength whatever the setting
                    pr ? (s->debug >= 25 && s->rtgi <= 0.0f ? 1.0f : s->rtgi) : 0.0f, mask_view ? 1.0f : 0.0f,
                    pr ? s->ambient : 0.0f, H.ad_ready ? 1.0f : 0.0f};
    vkCmdPushConstants(cb, H.l_sky, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, pc);
    vkCmdDraw(cb, 3, 1, 0, 0);
    vkCmdEndRendering(cb);
    vk_prof_end(cb, &p_sky, 1);
    mem_barrier(cb, CA, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT |
                VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    ex->recorded += 11;
    ex->dirty = VK_EXEC_DIRTY_ALL;
    return 1;
}

// The pass after the lighting composite: the joint-bilateral denoise and the composite of the occlusion and the GI
// probe onto the lit scene, the sun shadows too when they did not go into the sunlight term (in_light 0), and the test
// views.
// ---- Detailed character shadows (hwrt_chars): hwrt_char_trace.comp and hwrt_char_filter.comp, between the trace and
// the lighting composite. Their images are the scene's size and exist while the setting is on.

// hwrt_char_trace.comp CharFrame
typedef struct {
    float vrow[12], proj[4], sun[4], size[4], alpha[4], flags[4], fade[4], sm[64];
} CharUbo;
typedef char char_ubo_size_check[(sizeof(CharUbo) == 400u) ? 1 : -1];
#define CHAR_UBO_RING   8u     // as RT_MAT_META_RING
#define CHAR_UBO_STRIDE 512u   // over every device's alignment of a uniform block's offset (256 at most)
enum { CHAR_RAW, CHAR_COPY, CHAR_RES, CHAR_IMGS };   // the trace's output and in the end the filtered signal, the lighting
                                                     // target's copy, the filter's first step

// Close shadows on skin (hwrt_char_trace.comp SKIN). TOTK_CHAR_SKIN: 0 to 3, "cycle" for each in turn, a
// second long, or "ab" for 0 against 2 in the blocks of an A/B run (perf.c rt_ab).
static float char_skin(void) {
    static int v = -1;
    if (v < 0) {
        const char *e = cfg_get("TOTK_CHAR_SKIN");
        v = !e || !*e ? 2 : !strcmp(e, "cycle") ? 4 : !strcmp(e, "ab") ? 5 : atoi(e) & 3;
        rt_log("vk_hwrt: close shadows on skin: %d (4: each in turn, 5: A/B)", v);
    }
    if (v < 4) return (float)v;
    if (v == 5) return rt_ab() ? 2.0f : 0.0f;
    int64_t w = frame_step_world_us();
    return w < 0 ? 0.0f : (float)(w / 1000000 % 4);
}

static void char_free(VkCtx *c) {
    for (int i = 0; i < CHAR_IMGS; i++) {
        if (H.ch_view[i]) vkDestroyImageView(c->device, H.ch_view[i], NULL), H.ch_view[i] = VK_NULL_HANDLE;
        if (H.ch_img[i]) vmaDestroyImage(c->vma, H.ch_img[i], H.ch_alloc[i]), H.ch_img[i] = VK_NULL_HANDLE;
    }
    H.ch_w = H.ch_h = 0;
}

static int char_images(VkCtx *c, uint32_t w, uint32_t h) {
    if (H.ch_w == w && H.ch_h == h) return 1;
    vk_queue_lock();
    vkDeviceWaitIdle(c->device);
    vk_queue_unlock();
    char_free(c);
    for (int i = 0; i < CHAR_IMGS; i++) {
        VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                                .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {w, h, 1}, .mipLevels = 1,
                                .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                                .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT};
        VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
        VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
                                    .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM,
                                    .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        if (vmaCreateImage(c->vma, &ii, &ai, &H.ch_img[i], &H.ch_alloc[i], NULL) != VK_SUCCESS)
            H.ch_img[i] = VK_NULL_HANDLE;
        vi.image = H.ch_img[i];
        if (!H.ch_img[i] || vkCreateImageView(c->device, &vi, NULL, &H.ch_view[i]) != VK_SUCCESS) {
            char_free(c);
            return 0;
        }
    }
    H.ch_w = w, H.ch_h = h;
    // The copy has a new view behind the same handle: the replay's descriptor memos must look it up again
    vk_texture_own_changed();
    return 1;
}

static int char_init(VkCtx *c) {
    static const VkDescriptorType S = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, I = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                                  B = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, U = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    const VkDescriptorType tr[9] = {S, I, B, B, B, S, S, S, U}, fl[5] = {S, S, S, I, I};
    VkDescriptorSetLayoutBinding bt[9], bf[5];
    for (uint32_t i = 0; i < 9; i++) bt[i] = (VkDescriptorSetLayoutBinding){i, tr[i], 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL};
    for (uint32_t i = 0; i < 5; i++) bf[i] = (VkDescriptorSetLayoutBinding){i, fl[i], 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL};
    VkDescriptorSetLayoutCreateInfo dt = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                          .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                          .bindingCount = 9, .pBindings = bt}, df = dt;
    df.bindingCount = 5, df.pBindings = bf;
    if (vkCreateDescriptorSetLayout(c->device, &dt, NULL, &H.dsl_ch[0]) != VK_SUCCESS ||
        vkCreateDescriptorSetLayout(c->device, &df, NULL, &H.dsl_ch[1]) != VK_SUCCESS) return 0;
    VkDescriptorSetLayout sets[3] = {H.dsl_ch[0], vk_rt_scene_tlas_dsl(), vk_rt_mat_dsl()};
    VkPushConstantRange pr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 32};
    VkPipelineLayoutCreateInfo lt = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 3,
                                     .pSetLayouts = sets};
    VkPipelineLayoutCreateInfo lf = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                     .pSetLayouts = &H.dsl_ch[1], .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    if (vkCreatePipelineLayout(c->device, &lt, NULL, &H.l_ch[0]) != VK_SUCCESS ||
        vkCreatePipelineLayout(c->device, &lf, NULL, &H.l_ch[1]) != VK_SUCCESS) return 0;
    if (!make_buf(c, CHAR_UBO_RING * CHAR_UBO_STRIDE, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, VMA_MEMORY_USAGE_AUTO,
                  VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT, &H.ch_ubo,
                  &H.ch_ubo_alloc, &H.ch_ubo_ptr) || !H.ch_ubo_ptr) return 0;
    // One texel in the place of the game's shadow cascades on a frame that has none
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                            .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {1, 1, 1}, .mipLevels = 1, .arrayLayers = 1,
                            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = VK_IMAGE_USAGE_SAMPLED_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(c->vma, &ii, &ai, &H.ch_none, &H.ch_none_alloc, NULL) != VK_SUCCESS) {
        H.ch_none = VK_NULL_HANDLE;
        return 0;
    }
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = H.ch_none,
                                .viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY, .format = VK_FORMAT_R8G8B8A8_UNORM,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    if (vkCreateImageView(c->device, &vi, NULL, &H.ch_none_view) != VK_SUCCESS) return 0;
    H.ch_none_fresh = 1;
    H.p_ch[0] = make_cs(c, H.l_ch[0], hwrt_char_trace_spv, sizeof hwrt_char_trace_spv);
    H.p_ch[1] = make_cs(c, H.l_ch[1], hwrt_char_filter_spv, sizeof hwrt_char_filter_spv);
    return H.p_ch[0] && H.p_ch[1];
}

static VkWriteDescriptorSet char_write(uint32_t b, VkDescriptorType t, const VkDescriptorImageInfo *i,
                                       const VkDescriptorBufferInfo *u) {
    return (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = b,
                                  .descriptorCount = 1, .descriptorType = t, .pImageInfo = i, .pBufferInfo = u};
}

// Traces the characters of the frame trace_frame has just built the scene of. light: 1 when the composite is still to
// come and the sun shadows are asked for, so the lighting target's copy is wanted (H.ch_light). H.ch_ready: H.ch_view
// [CHAR_RAW] holds this frame's characters.
static void char_frame(VkExec *ex, const VkExecJob *j, const HwrtSnap *s, int light) {
    if (!s->chars || H.ch_failed || !H.traced || !H.tr_tris) return;
    VkCtx *c = vk_ctx();
    const VkSceneCam *cam = vk_scene_camera();
    // Without the class target nothing tells a character from a wall (hardware MSAA, a G-buffer pass without it)
    VkImageView classes = vk_scene_normal_view(&j->obj_id, &j->scene);
    if (!c || !cam || !cam->valid || !classes) return;
    const int occ = (s->mode & 1) != 0;
    light = light && j->sun.img && j->sun.samples == 1;
    if (!light && !occ) return;
    if (!H.ch_tried) {
        H.ch_tried = 1;
        if (!char_init(c)) {
            H.ch_failed = 1;
            rt_log("vk_hwrt: detailed character shadows could not be set up; characters keep the half-size shadows");
            return;
        }
        rt_log("vk_hwrt: detailed character shadows ready (hwrt_chars)");
    }
    uint32_t W = j->scene.width, Hh = j->scene.height;
    if (!char_images(c, W, Hh)) {
        H.ch_failed = 1;
        rt_log("vk_hwrt: no memory for the detailed character shadows (%ux%u); off", W, Hh);
        return;
    }
    VkImageView sun = light ? vk_exec_target_view(j->sun.img, j->sun.format, VK_IMAGE_VIEW_TYPE_2D,
                                                  VK_IMAGE_ASPECT_COLOR_BIT, j->sun.level, j->sun.base_layer, 1, 0)
                            : VK_NULL_HANDLE;
    light = sun != VK_NULL_HANDLE;
    VkImageView normal = vk_scene_normal_view(&j->normal, &j->scene);
    const VkTexImage *sh = j->shadow.img;
    VkImageView shadow = VK_NULL_HANDLE;
    if (sh && sh->layers >= 4 && sh->samples == 1 && (sh->usage & VK_IMAGE_USAGE_SAMPLED_BIT))
        shadow = vk_exec_target_view(sh, sh->format, VK_IMAGE_VIEW_TYPE_2D_ARRAY, VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 4, 0);

    CharUbo u = {.proj = {j->pc[0], j->pc[1], j->pc[2], j->fr.znear},
                 .sun = {cam->sun_world[0], cam->sun_world[1], cam->sun_world[2], 0.006f + s->softness * 0.052f},
                 .size = {(float)W, (float)Hh, s->shadow_dist, 1.6f},
                 .alpha = {s->alpha_cut, s->alpha_test ? 1.0f : 0.0f, H.tr_cells ? 1.0f : 0.0f, H.tr_rec_base},
                 .flags = {light ? 1.0f : 0.0f, occ ? 1.0f : 0.0f, shadow ? 1.0f : 0.0f, normal ? 1.0f : 0.0f},
                 .fade = {18.0f, 28.0f, s->cover_casts ? 1.0f : 0.0f, char_skin()}};
    memcpy(u.vrow, cam->view, sizeof u.vrow);
    memcpy(u.sm, j->fr.shadow_m, sizeof u.sm);
    const uint32_t off = (H.frame_idx % CHAR_UBO_RING) * CHAR_UBO_STRIDE;
    memcpy((uint8_t *)H.ch_ubo_ptr + off, &u, sizeof u);
    vmaFlushAllocation(c->vma, H.ch_ubo_alloc, off, sizeof u);

    VkCommandBuffer cb = ex->cb;
    const VkPipelineStageFlags2 CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, ALL = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    const VkImageLayout G = VK_IMAGE_LAYOUT_GENERAL;
    const VkDescriptorType S = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, I = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                           B = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    // The lighting target's alpha was just written (sunlight_apply), the shadow maps earlier in the frame
    mem_barrier(cb, ALL, VK_ACCESS_2_MEMORY_WRITE_BIT, CS,
                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT |
                VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);
    if (H.ch_none_fresh) {
        H.ch_none_fresh = 0;
        img_barrier(cb, H.ch_none, VK_IMAGE_LAYOUT_UNDEFINED, G, ALL, 0, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    }
    for (int i = 0; i < CHAR_IMGS; i++)
        img_barrier(cb, H.ch_img[i], VK_IMAGE_LAYOUT_UNDEFINED, G, ALL, 0, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

    VkProfSpan span = vk_prof_begin(cb, PROF_RT_SHADOW_AO);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, H.p_ch[0]);
    VkDescriptorSet sets[2] = {vk_rt_scene_tlas_set(), vk_rt_mat_set()};
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, H.l_ch[0], 1, 2, sets, 0, NULL);
    VkDescriptorImageInfo depth = {H.near_samp, H.tr_depth, G}, raw_out = {VK_NULL_HANDLE, H.ch_view[CHAR_RAW], G},
                          cls = {H.near_samp, classes, G}, nrm = {H.near_samp, normal ? normal : classes, G},
                          shm = {H.near_samp, shadow ? shadow : H.ch_none_view, G};
    VkDescriptorBufferInfo uv = {H.rt_uv_buf, 0, (VkDeviceSize)H.tr_tris * 48ull},
                           meta = {H.tri_meta_buf, 0, (VkDeviceSize)H.tr_tris * 4ull},
                           stats = {H.stats_buf, 0, HWRT_STATS_BYTES}, ubo = {H.ch_ubo, off, sizeof u};
    VkWriteDescriptorSet wt[9] = {
        char_write(0, S, &depth, NULL), char_write(1, I, &raw_out, NULL), char_write(2, B, NULL, &uv),
        char_write(3, B, NULL, &meta),  char_write(4, B, NULL, &stats),   char_write(5, S, &cls, NULL),
        char_write(6, S, &nrm, NULL),   char_write(7, S, &shm, NULL),
        char_write(8, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, NULL, &ubo)};
    rec_push(H.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, H.l_ch[0], 0, 9, wt);
    vkCmdDispatch(cb, (W + 7u) / 8u, (Hh + 7u) / 8u, 1);
    vk_prof_end(cb, &span, 1);

    mem_barrier(cb, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    span = vk_prof_begin(cb, PROF_RT_DENOISE);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, H.p_ch[1]);
    // Two steps: the trace's image to CHAR_RES, then back into it, which leaves the result in CHAR_RAW
    for (int step = 0; step < 2; step++) {
        VkDescriptorImageInfo raw_in = {H.near_samp, H.ch_view[step ? CHAR_RES : CHAR_RAW], G},
                              lit = {H.lin_samp, light ? sun : H.tr_depth, G},
                              copy = {VK_NULL_HANDLE, H.ch_view[CHAR_COPY], G},
                              res = {VK_NULL_HANDLE, H.ch_view[step ? CHAR_RAW : CHAR_RES], G};
        VkWriteDescriptorSet wf[5] = {char_write(0, S, &raw_in, NULL), char_write(1, S, &depth, NULL),
                                      char_write(2, S, &lit, NULL), char_write(3, I, &copy, NULL),
                                      char_write(4, I, &res, NULL)};
        rec_push(H.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, H.l_ch[1], 0, 5, wf);
        float pc[8] = {(float)W, (float)Hh, j->pc[2], j->fr.znear, s->strength > 1.0f ? 1.0f : s->strength,
                       light && step ? 1.0f : 0.0f, s->debug == 22 || s->debug >= 26 ? 1.0f : 0.0f, (float)step};
        vkCmdPushConstants(cb, H.l_ch[1], VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, pc);
        vkCmdDispatch(cb, (W + 7u) / 8u, (Hh + 7u) / 8u, 1);
        if (!step)
            mem_barrier(cb, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, CS,
                        VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    }
    vk_prof_end(cb, &span, 1);
    mem_barrier(cb, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | CS,
                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    ex->recorded += 12;
    ex->dirty = VK_EXEC_DIRTY_ALL;
    H.ch_ready = 1;
    H.ch_frame = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    H.ch_light = light ? j->sun.image : VK_NULL_HANDLE;
    H.ch_frames++;
}

static void ca_free(VkCtx *c) {
    if (H.ca_view) vkDestroyImageView(c->device, H.ca_view, NULL), H.ca_view = VK_NULL_HANDLE;
    if (H.ca_img) vmaDestroyImage(c->vma, H.ca_img, H.ca_alloc), H.ca_img = VK_NULL_HANDLE;
    H.ca_w = H.ca_h = 0;
}

// The pipeline once, the image whenever the scene's size changes
static int ca_init(VkCtx *c, uint32_t w, uint32_t h) {
    if (!H.ca_tried) {
        H.ca_tried = 1;
        VkDescriptorSetLayoutBinding b[9];
        for (uint32_t i = 0; i < 9; i++)
            b[i] = (VkDescriptorSetLayoutBinding){i, i == 4 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
                                                   : i == 8 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
                                                            : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                                  1, VK_SHADER_STAGE_COMPUTE_BIT, NULL};
        VkDescriptorSetLayoutCreateInfo di = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                              .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                              .bindingCount = 9, .pBindings = b};
        if (vkCreateDescriptorSetLayout(c->device, &di, NULL, &H.dsl_ca) != VK_SUCCESS) return 0;
        VkPushConstantRange pr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 80};
        VkPipelineLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                         .pSetLayouts = &H.dsl_ca, .pushConstantRangeCount = 1,
                                         .pPushConstantRanges = &pr};
        if (vkCreatePipelineLayout(c->device, &li, NULL, &H.l_ca) != VK_SUCCESS) return 0;
        H.p_ca = make_cs(c, H.l_ca, hwrt_char_ambient_spv, sizeof hwrt_char_ambient_spv);
    }
    if (!H.p_ca) return 0;
    if (H.ca_w == w && H.ca_h == h) return 1;
    vk_queue_lock();
    vkDeviceWaitIdle(c->device);
    vk_queue_unlock();
    ca_free(c);
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                            .format = VK_FORMAT_B10G11R11_UFLOAT_PACK32, .extent = {w, h, 1}, .mipLevels = 1,
                            .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(c->vma, &ii, &ai, &H.ca_img, &H.ca_alloc, NULL) != VK_SUCCESS) {
        H.ca_img = VK_NULL_HANDLE;
        return 0;
    }
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = H.ca_img,
                                .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_B10G11R11_UFLOAT_PACK32,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    if (vkCreateImageView(c->device, &vi, NULL, &H.ca_view) != VK_SUCCESS) {
        ca_free(c);
        return 0;
    }
    H.ca_w = w, H.ca_h = h;
    vk_texture_own_changed();   // as in char_images
    return 1;
}

// The ambient light of the frame's characters from the probes (hwrt_char_ambient.comp), before the composite's
// character draws read it (vk_hwrt_char_draw). H.ca_ready: H.ca_view holds it.
static void char_ambient(VkExec *ex, const VkExecJob *j, const HwrtSnap *s, const VkRtProbeOut *pr) {
    VkCtx *c = vk_ctx();
    if (!c || s->ambient <= 0.0f || s->debug >= 22 || H.ca_failed || !H.tr_depth || !j->fr.char_amb_ok) return;
    VkImageView classes = vk_scene_normal_view(&j->obj_id, &j->scene), normal = vk_scene_normal_view(&j->normal, &j->scene);
    if (!classes || !normal) return;
    uint32_t W = j->scene.width, Hh = j->scene.height;
    if (!ca_init(c, W, Hh)) {
        H.ca_failed = 1;
        rt_log("vk_hwrt: the characters' ambient light could not be set up; they keep the game's");
        return;
    }
    const VkExecTarget *m = &j->interior;
    VkImageView mask = VK_NULL_HANDLE;
    if (m->img && m->samples == 1 && !m->is3d && !m->blocks && (m->img->usage & VK_IMAGE_USAGE_SAMPLED_BIT))
        mask = vk_exec_target_view(m->img, m->format, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT, m->level,
                                   m->base_layer, 1, 0);
    VkCommandBuffer cb = ex->cb;
    const VkPipelineStageFlags2 CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, ALL = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    const VkImageLayout G = VK_IMAGE_LAYOUT_GENERAL;
    mem_barrier(cb, ALL, VK_ACCESS_2_MEMORY_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    img_barrier(cb, H.ca_img, VK_IMAGE_LAYOUT_UNDEFINED, G, ALL, 0, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    VkProfSpan span = vk_prof_begin(cb, PROF_RT_DENOISE);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, H.p_ca);
    VkDescriptorImageInfo ii[9] = {{H.near_samp, H.tr_depth, G}, {H.near_samp, normal, G}, {H.near_samp, classes, G},
                                   {H.lin_samp, mask ? mask : H.tr_depth, G}, {0}, {H.lin_samp, pr->irr, G},
                                   {H.lin_samp, pr->dist, G}, {H.near_samp, pr->state, G},
                                   {VK_NULL_HANDLE, H.ca_view, G}};
    VkDescriptorBufferInfo ub = {pr->ubo, pr->ubo_off, pr->ubo_bytes};
    VkWriteDescriptorSet w[9];
    for (uint32_t i = 0; i < 9; i++)
        w[i] = i == 4 ? char_write(i, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, NULL, &ub)
                      : char_write(i, i == 8 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
                                             : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &ii[i], NULL);
    rec_push(H.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, H.l_ca, 0, 9, w);
    const float *a = j->fr.char_amb, *t = j->fr.cave_tint;
    float pc[20] = {(float)W, (float)Hh, j->pc[2], j->fr.znear, s->ambient, s->rtgi, vk_cel_enabled() ? 0.0f : 1.0f,
                    mask ? 1.0f : 0.0f, a[0], a[1], a[2], 0.0f, a[4], a[5], a[6], 0.0f, t[0], t[1], t[2],
                    j->fr.light_ok ? t[3] : 0.0f};
    vkCmdPushConstants(cb, H.l_ca, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, pc);
    vkCmdDispatch(cb, (W + 7u) / 8u, (Hh + 7u) / 8u, 1);
    vk_prof_end(cb, &span, 1);
    mem_barrier(cb, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    ex->recorded += 6;
    ex->dirty = VK_EXEC_DIRTY_ALL;
    H.ca_ready = 1;
    H.ca_frame = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    H.ca_frames++;
}

// The draw hook (vk_pass.c vk_fx_hooks): a character draw of the lighting composite reads the sun shadow from the
// full-size copy instead of the game's half-size target. The binding is found by what it holds, the image the copy was
// made from. With the characters' ambient light made this frame it takes that too, bound in the place of the
// environment mask its shader would tint the game's colour with. (Ray tracing replays on one thread; a chunk that
// recorded this draw beside the trace's would have to wait for it.)
int vk_hwrt_char_draw(VkExec *ex, VkFxDraw *d) {
    enum { LIGHT_SLOT = 16,     // texture handle 0x28 of the composite: the lighting pass's first target
           ENV_SLOT = 11 };     // 0x1e: the environment mask
    const int sun = H.ch_ready && H.ch_light;
    if ((!sun && !H.ca_ready) || !d->has_fs || !d->fs) return 0;
    if (ex->pass_ncolor != 1 || ex->depth.format != VK_FORMAT_D16_UNORM || !vk_cel_is_composite(d->fs)) return 0;
    const uint64_t frame = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    const uint64_t env = ex->tex[1][ENV_SLOT];
    if (H.ca_ready && env && frame - H.ca_frame <= 1) {
        const GfxShader *fs = vk_cel_with_ambient(d->fs);
        if (fs) {
            d->fs = fs;
            d->texture_slot4 = ENV_SLOT;
            d->texture4 = (env & ~0xfffffull) | (uint64_t)VK_MATL_AMB_ID;
            H.ca_draws++;
        } else {
            H.ca_failed = 1;   // vk_cel.c has logged it
        }
    }
    if (!sun || frame - H.ch_frame > 1) return 0;
    uint64_t h = ex->tex[1][LIGHT_SLOT];   // 1: NVN's fragment stage (vk_exec_draw.c NVN_STAGE_FS)
    if (!h) return 0;
    vk_texture_lock();
    const VkTexImage *img = vk_texture_by_id_locked((int)(h & 0xfffff), NULL, NULL);
    int same = img && img->image == H.ch_light;
    vk_texture_unlock();
    if (!same) return 0;
    d->texture_slot3 = LIGHT_SLOT;
    d->texture3 = (h & ~0xfffffull) | (uint64_t)VK_MATL_SUN_ID;
    H.ch_draws++;
    return 0;
}

int vk_hwrt_char_view(VkImageView *view, VkImage *image) {
    if (!H.ch_view[CHAR_COPY]) return 0;
    *view = H.ch_view[CHAR_COPY], *image = H.ch_img[CHAR_COPY];
    return 1;
}

int vk_hwrt_char_amb_view(VkImageView *view, VkImage *image) {
    if (!H.ca_view) return 0;
    *view = H.ca_view, *image = H.ca_img;
    return 1;
}

static void denoise_composite(VkExec *ex, const VkExecJob *j, const HwrtSnap *sp, int in_light) {
    const HwrtSnap s = *sp;
    uint32_t W = j->scene.width, Hh = j->scene.height;
    // With the shadows in the sunlight term and no occlusion, GI probe or test view left to add, this pass would
    // rewrite the scene unchanged.
    if (in_light && !(s.mode & 1) && (s.debug == 0 || s.debug == 22 || s.debug >= 24) && !s.gi &&
        !s.char_view) return;
    VkImageView scene_view = vk_exec_target_view(j->scene.img, j->scene.format, VK_IMAGE_VIEW_TYPE_2D,
                                                 VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    VkImageView depth_view = vk_exec_target_view(j->depth.img, VK_FORMAT_R32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D,
                                                 VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    if (!scene_view || !depth_view || !H.res_view) return;
    VkImageView sun_view = j->sun.img ? vk_exec_target_view(j->sun.img, j->sun.format, VK_IMAGE_VIEW_TYPE_2D,
                                                            VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0) : VK_NULL_HANDLE;
    VkImageView alb_view = j->albedo.img ? vk_exec_target_view(j->albedo.img, j->albedo.format, VK_IMAGE_VIEW_TYPE_2D,
                                                               VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0) : VK_NULL_HANDLE;
    VkImageView mv_view = vk_rt_mv_view();
    VkCommandBuffer cb = ex->cb;
    const VkPipelineStageFlags2 CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;

    // Pass 3: Joint-bilateral 5x5 denoise & HDR scene composite. The signal was written by a compute pass, before or
    // after the game's composite.
    mem_barrier(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

    VkProfSpan p_den = vk_prof_begin(cb, PROF_RT_DENOISE);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, H.p_den);
    const int ch = H.ch_ready && H.ch_w == W && H.ch_h == Hh;
    VkDescriptorImageInfo ii_den[7] = {
        // Sample the accumulated signal when the temporal pass ran this frame, the raw one otherwise. This is the binding
        // that makes the temporal pass visible at all: while it pointed at the raw image, the pass could smooth perfectly and
        // the composite would never see it.
        {H.near_samp, H.res_view, VK_IMAGE_LAYOUT_GENERAL},
        {H.near_samp, depth_view, VK_IMAGE_LAYOUT_GENERAL},
        {H.lin_samp, sun_view ? sun_view : depth_view, VK_IMAGE_LAYOUT_GENERAL},
        {H.near_samp, alb_view ? alb_view : depth_view, VK_IMAGE_LAYOUT_GENERAL},
        {VK_NULL_HANDLE, scene_view, VK_IMAGE_LAYOUT_GENERAL},
        {H.near_samp, mv_view ? mv_view : depth_view, VK_IMAGE_LAYOUT_GENERAL},
        {H.near_samp, ch ? H.ch_view[CHAR_RAW] : depth_view, VK_IMAGE_LAYOUT_GENERAL}};
    VkWriteDescriptorSet w_den[7] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 6, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii_den[6]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii_den[0]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii_den[1]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 2, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii_den[2]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 3, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii_den[3]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 4, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &ii_den[4]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 5, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii_den[5]}};
    rec_push(H.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, H.l_den, 0, 7, w_den);
    float den_pc[12] = {
        (float)W, (float)Hh, (float)H.hw, (float)H.hh,
        // Mode bit 4: the signal's blue channel is the sky visibility, not the GI probe. 22 and 24 are the views of
        // the passes before the composite.
        // 8: the characters' own image is bound, 16: show it.
        (float)(s.mode | (H.sky_traced ? 4 : 0) | (ch ? 8 : 0) | (ch && s.char_view ? 16 : 0)), s.strength, j->pc[2],
        (float)(s.debug == 22 || s.debug >= 24 ? 0 : s.debug),
        sun_view ? 1.0f : 0.0f, alb_view ? 1.0f : 0.0f, j->fr.znear, in_light ? 1.0f : 0.0f};
    vkCmdPushConstants(cb, H.l_den, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof den_pc, den_pc);
    vkCmdDispatch(cb, (W + 7u) / 8u, (Hh + 7u) / 8u, 1);
    vk_prof_end(cb, &p_den, 1);

    img_barrier(cb, j->scene.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    ex->recorded += 10;
}

// The test views the trace or the temporal pass write in place of the signal (7 to 14, 17, 21) would put something
// else than a sun visibility into the sunlight term, so the shadows go there for the picture, the checkerboard and
// views 22 and 24 only (sky_view); every other view overwrites the scene anyway.
static int sunlight_view(const HwrtSnap *s) { return sky_view(s); }

// The placed lights' pass asks for a light's ray-traced visibility: the channel of the light with this serial in
// this frame's trace (0..3), -1 when the trace did not take it (ray tracing off or idle, hwrt_lights = 0, a light
// placed since). *view and the size of the half-size image come with it.
int vk_hwrt_light_vis(uint32_t serial, VkImageView *view, uint32_t *hw, uint32_t *hh) {
    // Ray tracing can idle from one frame to the next (strength 0, nothing captured): the image then holds an old
    // frame's shadows. One frame of difference is the game presenting while this frame is still being replayed.
    if (__atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED) - H.lvis_frame > 1) return -1;
    for (int i = 0; i < H.lvis_n; i++)
        if (H.lvis_serial[i] == serial && H.lvis_view) {
            *view = H.lvis_view, *hw = H.hw, *hh = H.hh;
            return i;
        }
    return -1;
}

// The sky visibility goes into the ambient light in this frame: asked for, and in a view that shows the picture
static int sky_applied_for(const HwrtSnap *s) { return !H.sky_failed && sky_view(s) && sky_traced_for(s); }
// The bounce light is added in this frame: asked for, or shown by view 25, in a view that shows the picture
static int gi_applied_for(const HwrtSnap *s) {
    return !H.sky_failed && sky_view(s) && (s->rtgi > 0.0f || s->debug >= 25);
}

int vk_hwrt_sunlight_wanted(void) {
    if (!vk_hwrt_xfb_enabled()) return 0;
    HwrtSnap s = read_snap();
    if (!s.mode || (s.strength <= 0.0f && s.debug == 0)) return 0;
    return (!H.sun_failed && (s.mode & 2) && s.sunlight && sunlight_view(&s)) || sky_applied_for(&s) ||
           gi_applied_for(&s);
}

int vk_hwrt_lamps_wanted(void) {
    if (!vk_hwrt_xfb_enabled() || H.ad_failed) return 0;
    HwrtSnap s = read_snap();
    if (!s.mode || (s.strength <= 0.0f && s.debug == 0)) return 0;
    return sky_applied_for(&s) || (gi_applied_for(&s) && s.ambient > 0.0f);
}

static void added_free(VkCtx *c) {
    if (H.ad_view) vkDestroyImageView(c->device, H.ad_view, NULL), H.ad_view = VK_NULL_HANDLE;
    if (H.ad_img) vmaDestroyImage(c->vma, H.ad_img, H.ad_alloc), H.ad_img = VK_NULL_HANDLE;
    H.ad_w = H.ad_h = 0;
}

// The pipeline once, the image whenever the target's size changes
static int added_init(VkCtx *c, uint32_t w, uint32_t h) {
    if (!H.ad_tried) {
        H.ad_tried = 1;
        VkDescriptorSetLayoutBinding b[2] = {
            {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
            {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
        VkDescriptorSetLayoutCreateInfo di = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                              .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                              .bindingCount = 2, .pBindings = b};
        if (vkCreateDescriptorSetLayout(c->device, &di, NULL, &H.dsl_ad) != VK_SUCCESS) return 0;
        VkPushConstantRange r = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 16};
        VkPipelineLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                         .pSetLayouts = &H.dsl_ad, .pushConstantRangeCount = 1,
                                         .pPushConstantRanges = &r};
        if (vkCreatePipelineLayout(c->device, &li, NULL, &H.l_ad) != VK_SUCCESS) return 0;
        H.p_ad = make_cs(c, H.l_ad, hwrt_added_spv, sizeof hwrt_added_spv);
        if (H.p_ad) rt_log("vk_hwrt: the light of the game's light volumes is kept apart from its ambient light");
    }
    if (!H.p_ad) return 0;
    if (H.ad_w == w && H.ad_h == h) return 1;
    vk_queue_lock();
    vkDeviceWaitIdle(c->device);
    vk_queue_unlock();
    added_free(c);
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                            .format = VK_FORMAT_R16G16B16A16_SFLOAT, .extent = {w, h, 1}, .mipLevels = 1,
                            .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                            .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(c->vma, &ii, &ai, &H.ad_img, &H.ad_alloc, NULL) != VK_SUCCESS) {
        H.ad_img = VK_NULL_HANDLE;
        return 0;
    }
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = H.ad_img,
                                .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R16G16B16A16_SFLOAT,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    if (vkCreateImageView(c->device, &vi, NULL, &H.ad_view) != VK_SUCCESS) {
        added_free(c);
        return 0;
    }
    H.ad_w = w, H.ad_h = h;
    return 1;
}

// One dispatch of hwrt_added.comp over the ambient target t (GENERAL, as every target of the game)
static int added_dispatch(VkExec *ex, const VkExecTarget *t, int mode) {
    VkImageView v = vk_exec_target_view(t->img, t->format, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT, t->level,
                                        t->base_layer, 1, 0);
    if (!v) return 0;
    VkCommandBuffer cb = ex->cb;
    const VkPipelineStageFlags2 CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, ALL = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    mem_barrier(cb, ALL, VK_ACCESS_2_MEMORY_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    img_barrier(cb, H.ad_img, mode ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, ALL,
                VK_ACCESS_2_MEMORY_WRITE_BIT, CS, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    VkProfSpan span = vk_prof_begin(cb, PROF_RT_DENOISE);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, H.p_ad);
    VkDescriptorImageInfo src = {H.near_samp, v, VK_IMAGE_LAYOUT_GENERAL},
                          dst = {VK_NULL_HANDLE, H.ad_view, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet w[2] = {char_write(0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &src, NULL),
                                 char_write(1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &dst, NULL)};
    rec_push(H.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, H.l_ad, 0, 2, w);
    int32_t pc[4] = {mode, 0, 0, 0};
    vkCmdPushConstants(cb, H.l_ad, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, pc);
    vkCmdDispatch(cb, (H.ad_w + 7u) / 8u, (H.ad_h + 7u) / 8u, 1);
    vk_prof_end(cb, &span, 1);
    // The game blends into the target next, or our own passes read the image
    mem_barrier(cb, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, ALL, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    ex->recorded += 6;
    ex->dirty = VK_EXEC_DIRTY_ALL;
    return 1;
}

void vk_hwrt_lamps_begin(VkExec *ex, const VkExecJob *j) {
    HwrtSnap s;
    H.ad_from = VK_NULL_HANDLE;
    VkCtx *c = vk_ctx();
    const VkExecTarget *t = &j->amb;
    if (!c || !t->img || t->samples != 1 || !(t->img->usage & VK_IMAGE_USAGE_SAMPLED_BIT) || !hwrt_begin(j, &s)) return;
    if (!added_init(c, t->width, t->height)) {
        if (!H.ad_failed) rt_log("vk_hwrt: the light volumes' light could not be kept apart from the ambient light");
        H.ad_failed = 1;
        return;
    }
    if (added_dispatch(ex, t, 0)) H.ad_from = t->image;
}

// Before the passes that read it: the copy becomes what the volumes added. Without one this frame they added nothing.
static void added_finish(VkExec *ex, const VkExecJob *j) {
    H.ad_ready = H.ad_from && H.ad_from == j->amb.image && H.ad_w == j->amb.width && H.ad_h == j->amb.height &&
                 added_dispatch(ex, &j->amb, 1);
    H.ad_from = VK_NULL_HANDLE;
}

// The frame's update of the world light probes (vk_rt_probes.c), after trace_frame has built the scene their rays
// cross. 0 when the probes hold nothing to add.
static int probes_frame(VkExec *ex, const VkExecJob *j, const HwrtSnap *s, VkRtProbeOut *out) {
    VkCtx *c = vk_ctx();
    if (!c || !H.tr_tris || !H.tr_depth) return 0;
    // The game's shadow cascades of this frame, as the light beams read them (vk_beams.c)
    const VkTexImage *sh = j->shadow.img;
    VkImageView shadow = VK_NULL_HANDLE;
    if (sh && sh->layers >= 4 && sh->samples == 1 && (sh->usage & VK_IMAGE_USAGE_SAMPLED_BIT))
        shadow = vk_exec_target_view(sh, sh->format, VK_IMAGE_VIEW_TYPE_2D_ARRAY, VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 4, 0);
    VkRtProbeIn in = {.push = H.push, .lin = H.lin_samp, .nearest = H.near_samp,
                      .uv_buf = H.rt_uv_buf, .meta_buf = H.tri_meta_buf, .stats_buf = H.stats_buf,
                      .uv_bytes = (VkDeviceSize)H.tr_tris * 48ull, .meta_bytes = (VkDeviceSize)H.tr_tris * 4ull,
                      .stats_bytes = HWRT_STATS_BYTES, .depth = H.tr_depth, .albedo = H.tr_alb,
                      .classes = vk_scene_normal_view(&j->obj_id, &j->scene), .full_w = j->depth.width,
                      .full_h = j->depth.height, .shadow = shadow,
                      .rec_base = H.tr_rec_base, .cover_casts = s->cover_casts, .has_cells = H.tr_cells,
                      .cutout = s->alpha_test, .prev_stats = H.probe_stats};
    if (s->ambient > 0.0f) {
        in.ambient = 1, in.env_scale = j->fr.env_scale;
        // The cube the game lights with
        const VkTexImage *env = j->sky_cube.img;
        if (env && env->view_type == VK_IMAGE_VIEW_TYPE_CUBE && env->layers == 6 && env->samples == 1 &&
            env->levels >= 4 && (env->usage & VK_IMAGE_USAGE_SAMPLED_BIT))
            for (uint32_t i = 0; i < 2; i++)
                *(i ? &in.env_amb : &in.env) = vk_exec_target_view(env, env->format, VK_IMAGE_VIEW_TYPE_CUBE,
                                                                   VK_IMAGE_ASPECT_COLOR_BIT, 2 + i, 0, 6, 0);
        if (!in.env_amb) in.env = VK_NULL_HANDLE;
        const VkExecTarget *l = &j->lamps;
        if (l->img && l->samples == 1 && !l->is3d && !l->blocks && (l->img->usage & VK_IMAGE_USAGE_SAMPLED_BIT))
            in.lamps = vk_exec_target_view(l->img, l->format, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT, l->level,
                                           l->base_layer, 1, 0);
        in.added = H.ad_ready ? H.ad_view : VK_NULL_HANDLE;
        in.lights = vk_wlight_bounce_list(&j->fr, in.lpos, in.lcol);
        if (H.gi_applied % 1200u == 60u)
            rt_log("vk_hwrt: ambient light from the probes at %.0f %%: cube %s x %.2f, lamp light %s, %d placed lights",
                   (double)(100.0f * s->ambient), in.env ? "bound" : "missing", (double)in.env_scale,
                   in.lamps ? "bound" : "missing", in.lights);
    }
    VkCommandBuffer cb = ex->cb;
    const VkPipelineStageFlags2 CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    // The trace's counters were copied out; the probes' rays count into the same buffer
    mem_barrier(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, CS,
                VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT |
                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    int ok = vk_rt_probes_update(c, cb, &j->fr, &in, out);
    if (ok) {
        mem_barrier(cb, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                    VK_ACCESS_2_TRANSFER_READ_BIT);
        VkBufferCopy bc = {RT_PROBE_STATS_OFF, RT_PROBE_STATS_OFF, RT_PROBE_STATS_BYTES};
        vkCmdCopyBuffer(cb, H.stats_buf, H.readback_buf, 1, &bc);
    }
    ex->recorded += 24;
    ex->dirty = VK_EXEC_DIRTY_ALL;
    return ok;
}

void vk_hwrt_sunlight(VkExec *ex, const VkExecJob *j) {
    HwrtSnap s;
    if (!j || !hwrt_begin(j, &s)) return;
    int sun = j->sun.img && (s.mode & 2) && s.sunlight && sunlight_view(&s);
    int sky = j->amb.img && sky_applied_for(&s);
    int gi = j->amb.img && gi_applied_for(&s);
    if ((!sun && !sky && !gi) || !trace_frame(ex, j, &s)) return;
    if (sun && sunlight_apply(ex, j, &s)) H.in_light = 1, H.sun_applied++;
    char_frame(ex, j, &s, sun);
    added_finish(ex, j);
    VkRtProbeOut pr;
    gi = gi && probes_frame(ex, j, &s, &pr);
    if (gi) char_ambient(ex, j, &s, &pr);
    if ((sky || gi) && skylight_apply(ex, j, &s, sky, gi ? &pr : NULL)) {
        if (sky) H.sky_in = 1, H.sky_applied++;
        if (gi) H.gi_applied++;
    }
}

void vk_hwrt_exec(VkExec *ex, const VkExecJob *j) {
    HwrtSnap s;
    if (!hwrt_begin(j, &s)) return;
    // Traced before the composite already: the sun shadows are in the light, and the occlusion, the GI probe and the
    // test views are left.
    int in_light = H.traced && H.in_light;
    if (!H.traced) {
        if (!trace_frame(ex, j, &s)) return;
        char_frame(ex, j, &s, 0);
    }
    if (!in_light && (s.mode & 2) && s.sunlight && sunlight_view(&s)) H.sun_missed++;
    if (!H.sky_in && sky_applied_for(&s)) H.sky_missed++;
    H.traced = H.in_light = H.sky_in = 0;
    denoise_composite(ex, j, &s, in_light);
}

void vk_hwrt_alpha_stats(uint64_t *draws, uint64_t *alpha_state, uint64_t *scan_kill, uint64_t *flagged) {
    if (draws) *draws = H.draws_seen;
    if (alpha_state) *alpha_state = H.draws_alpha_state;
    if (scan_kill) *scan_kill = H.draws_scan_kill;
    if (flagged) *flagged = H.draws_flagged;
}

// Destroys all of ray tracing's objects but the material heap, which other threads tell about released textures at any
// time (vk_rt_mat_view_gone) and which is small. The GPU is done with them.
static void hwrt_free(VkCtx *c) {
    free_raw_img(c);
    if (H.p_comp) vkDestroyPipeline(c->device, H.p_comp, NULL);
    if (H.p_trace) vkDestroyPipeline(c->device, H.p_trace, NULL);
    if (H.p_den) vkDestroyPipeline(c->device, H.p_den, NULL);
    if (H.p_sun) vkDestroyPipeline(c->device, H.p_sun, NULL);
    if (H.l_sun) vkDestroyPipelineLayout(c->device, H.l_sun, NULL);
    if (H.dsl_sun) vkDestroyDescriptorSetLayout(c->device, H.dsl_sun, NULL);
    if (H.p_sky) vkDestroyPipeline(c->device, H.p_sky, NULL);
    if (H.l_sky) vkDestroyPipelineLayout(c->device, H.l_sky, NULL);
    if (H.dsl_sky) vkDestroyDescriptorSetLayout(c->device, H.dsl_sky, NULL);
    added_free(c);
    if (H.p_ad) vkDestroyPipeline(c->device, H.p_ad, NULL);
    if (H.l_ad) vkDestroyPipelineLayout(c->device, H.l_ad, NULL);
    if (H.dsl_ad) vkDestroyDescriptorSetLayout(c->device, H.dsl_ad, NULL);
    ca_free(c);
    if (H.p_ca) vkDestroyPipeline(c->device, H.p_ca, NULL);
    if (H.l_ca) vkDestroyPipelineLayout(c->device, H.l_ca, NULL);
    if (H.dsl_ca) vkDestroyDescriptorSetLayout(c->device, H.dsl_ca, NULL);
    char_free(c);
    for (int i = 0; i < 2; i++) {
        if (H.p_ch[i]) vkDestroyPipeline(c->device, H.p_ch[i], NULL);
        if (H.l_ch[i]) vkDestroyPipelineLayout(c->device, H.l_ch[i], NULL);
        if (H.dsl_ch[i]) vkDestroyDescriptorSetLayout(c->device, H.dsl_ch[i], NULL);
    }
    if (H.ch_ubo) vmaDestroyBuffer(c->vma, H.ch_ubo, H.ch_ubo_alloc);
    if (H.ch_none_view) vkDestroyImageView(c->device, H.ch_none_view, NULL);
    if (H.ch_none) vmaDestroyImage(c->vma, H.ch_none, H.ch_none_alloc);
    if (H.none_ubo) vmaDestroyBuffer(c->vma, H.none_ubo, H.none_alloc);
    if (H.none_vox_view) vkDestroyImageView(c->device, H.none_vox_view, NULL);
    if (H.none_vox) vmaDestroyImage(c->vma, H.none_vox, H.none_vox_alloc);
    vk_rt_probes_release(c);
    if (H.l_comp) vkDestroyPipelineLayout(c->device, H.l_comp, NULL);
    if (H.l_trace) vkDestroyPipelineLayout(c->device, H.l_trace, NULL);
    if (H.l_den) vkDestroyPipelineLayout(c->device, H.l_den, NULL);
    if (H.dsl_comp) vkDestroyDescriptorSetLayout(c->device, H.dsl_comp, NULL);
    if (H.dsl_trace0) vkDestroyDescriptorSetLayout(c->device, H.dsl_trace0, NULL);
    if (H.dsl_den) vkDestroyDescriptorSetLayout(c->device, H.dsl_den, NULL);
    if (H.lin_samp) vkDestroySampler(c->device, H.lin_samp, NULL);
    if (H.near_samp) vkDestroySampler(c->device, H.near_samp, NULL);
    if (H.blas && c->vkDestroyAccelerationStructureKHR) c->vkDestroyAccelerationStructureKHR(c->device, H.blas, NULL);
    if (H.scratch_buf) vmaDestroyBuffer(c->vma, H.scratch_buf, H.scratch_alloc);
    if (H.blas_buf) vmaDestroyBuffer(c->vma, H.blas_buf, H.blas_alloc);
    if (H.rt_uv_buf) vmaDestroyBuffer(c->vma, H.rt_uv_buf, H.rt_uv_alloc);
    if (H.tri_meta_buf) vmaDestroyBuffer(c->vma, H.tri_meta_buf, H.tri_meta_alloc);
    if (H.rt_vert_buf) vmaDestroyBuffer(c->vma, H.rt_vert_buf, H.rt_vert_alloc);
    if (H.readback_buf) vmaDestroyBuffer(c->vma, H.readback_buf, H.readback_alloc);
    if (H.stats_buf) vmaDestroyBuffer(c->vma, H.stats_buf, H.stats_alloc);
    if (H.xfb_buf) vmaDestroyBuffer(c->vma, H.xfb_buf, H.xfb_alloc);
    if (H.cam_buf) vmaDestroyBuffer(c->vma, H.cam_buf, H.cam_alloc);
    vk_rt_scene_release(c);
    vk_rt_mv_release(c);
    memset(&H, 0, sizeof H);
}

void vk_hwrt_release(void) {
    VkCtx *c = vk_ctx();
    if (!c) return;
    if (H.tried) hwrt_free(c);
    vk_rt_mat_release(c);
}
