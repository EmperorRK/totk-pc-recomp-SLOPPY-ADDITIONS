// Per-Call & Per-Option Hardware GPU + CPU Graphics Pipeline Profiler (Phase 9).
// Replay pool: 6-frame ring of 256 timestamp pairs/frame, reset on host via hostQueryReset,
// written via vkCmdWriteTimestamp2 (wrapped by vk_rec.h for async recording), and resolved
// asynchronously on vk_sync's completion thread via vk_completion_add (zero stalls).
// Present pool: 8 swapchain slots x 8 timestamp pairs, read back after gfx_present's g_fence[slot].
#include "vk_prof.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "cfg.h"
#include "host.h"
#include "platform/platform.h"
#include "vk.h"
#include "vk_rec.h"

#define PROF_RING            6
#define PROF_MAX_SPANS       256
#define PROF_Q_PER_FRAME     (PROF_MAX_SPANS * 2)
#define PROF_PRES_SLOTS      8
#define PROF_PRES_MAX_SPANS  8
#define PROF_PRES_Q_PER_SLOT (PROF_PRES_MAX_SPANS * 2)

static const char *const GRP_NAMES[PROF_GRP_COUNT] = {
    [PROF_GRP_GAME]     = "Base Game (TotK)",
    [PROF_GRP_MSAA]     = "Hardware MSAA",
    [PROF_GRP_HWRT]     = "Hardware Ray Tracing",
    [PROF_GRP_SCENE]    = "Scene Prep (Hi-Z / MV)",
    [PROF_GRP_GTAO]     = "XeGTAO",
    [PROF_GRP_SSRT]     = "Tier 1 SSR + SSGI",
    [PROF_GRP_DOF]      = "Photo-Mode DoF",
    [PROF_GRP_COLOR]    = "Colour Grading",
    [PROF_GRP_SMAA]     = "Pre-HUD SMAA 1x",
    [PROF_GRP_UPSCALER] = "DLSS / FSR Upscaler",
    [PROF_GRP_PRESENT]  = "Present & Overlay",
};

typedef struct { const char *name; VkProfGroup grp; } ScopeMeta;
static const ScopeMeta SCOPE_META[PROF_SCOPE_COUNT] = {
    [PROF_GAME_PREPASS]   = {"Pre-Pass / Cubemaps",          PROF_GRP_GAME},
    [PROF_GAME_GBUF]      = {"G-Buffer Opaque",              PROF_GRP_GAME},
    [PROF_GAME_DEPTH]     = {"Depth Linearize / Downsample", PROF_GRP_GAME},
    [PROF_GAME_DECAL]     = {"Deferred Decals",              PROF_GRP_GAME},
    [PROF_GAME_SHADOW]    = {"Shadow Cascades",              PROF_GRP_GAME},
    [PROF_GAME_LIGHT]     = {"Half-Res Lighting & Fog",      PROF_GRP_GAME},
    [PROF_GAME_COMP]      = {"Lighting Composite",           PROF_GRP_GAME},
    [PROF_GAME_FWD]       = {"Forward 3D / Water / VFX",     PROF_GRP_GAME},
    [PROF_GAME_BLOOM]     = {"Bloom & Post Chain",           PROF_GRP_GAME},
    [PROF_GAME_TONEMAP]   = {"Tonemap Pass",                 PROF_GRP_GAME},
    [PROF_GAME_HUD]       = {"HUD & UI",                     PROF_GRP_GAME},
    [PROF_GAME_OTHER]     = {"Other / Compute",              PROF_GRP_GAME},

    [PROF_MSAA_EXPAND_R32]= {"MSAA: R32F Expand",            PROF_GRP_MSAA},
    [PROF_MSAA_GBUF_RES]  = {"MSAA: G-Buffer Resolve (L-A)", PROF_GRP_MSAA},
    [PROF_MSAA_LIT_EDGE]  = {"MSAA: Silhouette Blend (L-C)", PROF_GRP_MSAA},
    [PROF_MSAA_FWD_EXP]   = {"MSAA: Forward Expand (L-B)",   PROF_GRP_MSAA},
    [PROF_MSAA_FWD_RES]   = {"MSAA: Forward Resolve (L-B)",  PROF_GRP_MSAA},

    [PROF_RT_XFB_CLEAR]   = {"RT: XFB Clear",                PROF_GRP_HWRT},
    [PROF_RT_COMPACT]     = {"RT: Compact & World Xform",    PROF_GRP_HWRT},
    [PROF_RT_BLAS]        = {"RT: BLAS Build / Cache",       PROF_GRP_HWRT},
    [PROF_RT_CELL_BAKE]   = {"RT: Static Cell Bake",         PROF_GRP_HWRT},
    [PROF_RT_TLAS]        = {"RT: TLAS Build",               PROF_GRP_HWRT},
    [PROF_RT_SHARC]       = {"RT: Radiance Cache (SHARC)",   PROF_GRP_HWRT},
    [PROF_RT_SHADOW_AO]   = {"RT: Shadows & RTAO Trace",     PROF_GRP_HWRT},
    [PROF_RT_REFLECT]     = {"RT: GGX Reflections Trace",    PROF_GRP_HWRT},
    [PROF_RT_GI]          = {"RT: Multi-Bounce GI Trace",    PROF_GRP_HWRT},
    [PROF_RT_DENOISE]     = {"RT: Denoise & Composite",      PROF_GRP_HWRT},

    [PROF_SCENE_HIZ]      = {"Scene: Hi-Z 5-Level Pyramid",  PROF_GRP_SCENE},
    [PROF_SCENE_MV]       = {"Scene: Motion Vectors",        PROF_GRP_SCENE},

    [PROF_GTAO_TRACE]     = {"XeGTAO: Horizon Trace",        PROF_GRP_GTAO},
    [PROF_GTAO_DENOISE]   = {"XeGTAO: Bilateral Denoise",    PROF_GRP_GTAO},

    [PROF_SHAFTS]         = {"Sun rays: Sky, March, Apply", PROF_GRP_SCENE},
    [PROF_MBLUR]          = {"Motion blur: Blur, Copy",     PROF_GRP_SCENE},
    [PROF_SKYCOLOR]       = {"Sky and Environment Color", PROF_GRP_SCENE},
    [PROF_VFOG]           = {"Volumetric Fog: March, Apply", PROF_GRP_SCENE},
    [PROF_BEAMS]          = {"Light beams: March, Apply",   PROF_GRP_SCENE},
    [PROF_WET]            = {"Wet surfaces: Cover, Trace, Apply", PROF_GRP_SCENE},
    [PROF_WATER]          = {"Realistic water", PROF_GRP_SCENE},
    [PROF_PARTICLES]      = {"Particles: Drips, Draw",      PROF_GRP_SCENE},
    [PROF_RAIN_LENS]      = {"Rain on the lens",            PROF_GRP_SCENE},
    [PROF_MAP_FOG]        = {"Map fog of war",              PROF_GRP_SCENE},
    [PROF_WLIGHT]         = {"Placed lights: Shade",        PROF_GRP_SCENE},
    [PROF_CONTACT]        = {"Contact shadows: March",      PROF_GRP_SCENE},
    [PROF_EYELIGHT]       = {"Eye light: Shade",            PROF_GRP_SCENE},
    [PROF_DIST_FADE]      = {"Distance fade-in",            PROF_GRP_SCENE},
    [PROF_OUTLINE]        = {"Outlines: Measure, Draw",     PROF_GRP_SCENE},

    [PROF_SSRT_SSR]       = {"SSRT: Hi-Z SSR Trace",         PROF_GRP_SSRT},
    [PROF_SSRT_SSGI]      = {"SSRT: Multi-Bounce SSGI",      PROF_GRP_SSRT},
    [PROF_SSRT_DENOISE]   = {"SSRT: A-Trous Denoise",        PROF_GRP_SSRT},
    [PROF_SSRT_APPLY]     = {"SSRT: Bilateral Apply",        PROF_GRP_SSRT},

    [PROF_DOF_BOKEH]      = {"DoF: HDR Bokeh Gather",        PROF_GRP_DOF},

    [PROF_COLOR_STAGE2]   = {"Colour: Grade + Clarity + LUT",PROF_GRP_COLOR},
    [PROF_COLOR_SDR10]    = {"Colour: 10-bit / HDR10 Encode",PROF_GRP_COLOR},
    [PROF_EXPOSURE]       = {"Colour: Adaptive Exposure",    PROF_GRP_COLOR},
    [PROF_DEPTH_FX]       = {"Colour: Depth Effects",        PROF_GRP_COLOR},
    [PROF_WATERCOLOR]     = {"Colour: Watercolor",           PROF_GRP_COLOR},
    [PROF_DEBAND]         = {"Colour: Debanding",            PROF_GRP_COLOR},
    [PROF_SHARPEN]        = {"Colour: Sharpening",           PROF_GRP_COLOR},
    [PROF_MIRROR]         = {"Colour: Mirrored World",       PROF_GRP_COLOR},
    [PROF_RETRO]          = {"Colour: Retro Screen Filter",  PROF_GRP_COLOR},

    [PROF_SMAA_EDGE]      = {"SMAA: Edge Detection",         PROF_GRP_SMAA},
    [PROF_SMAA_WEIGHT]    = {"SMAA: Blending Weights",       PROF_GRP_SMAA},
    [PROF_SMAA_BLEND]     = {"SMAA: Neighborhood Blend",     PROF_GRP_SMAA},

    [PROF_UP_MV]          = {"Upscaler: Motion Vectors",     PROF_GRP_UPSCALER},
    [PROF_UP_EVAL]        = {"Upscaler: DLSS / FSR Eval",    PROF_GRP_UPSCALER},

    [PROF_PRES_SCALE]     = {"Present: Downscale / Blit",    PROF_GRP_PRESENT},
    [PROF_PRES_OVERLAY]   = {"Present: ImGui Overlay",       PROF_GRP_PRESENT},
};

const char *vk_prof_scope_name(VkProfScope s) {
    return (unsigned)s < PROF_SCOPE_COUNT ? SCOPE_META[s].name : "?";
}
const char *vk_prof_group_name(VkProfGroup g) {
    return (unsigned)g < PROF_GRP_COUNT ? GRP_NAMES[g] : "?";
}
VkProfGroup vk_prof_scope_group(VkProfScope s) {
    return (unsigned)s < PROF_SCOPE_COUNT ? SCOPE_META[s].grp : PROF_GRP_GAME;
}

// ---- internal state

typedef struct {
    VkProfScope scope;
    uint32_t draws;
    uint64_t cpu_ns;
    int ended;
} ProfSpanRec;

typedef struct {
    int in_flight;
    int opened;
    uint64_t frame;
    int n_spans;
    ProfSpanRec spans[PROF_MAX_SPANS];
} ProfFrameSlot;

typedef struct {
    int opened;
    int n_spans;
    ProfSpanRec spans[PROF_PRES_MAX_SPANS];
} ProfPresSlot;

typedef struct {
    float gpu_ema;
    float gpu_peak;
    float gpu_last;
    float cpu_ema;
    uint32_t calls;
    uint32_t draws;
    uint64_t last_seen_ns;
    uint64_t peak_reset_ns;
    float base_gpu_ms;
} ScopeAccum;

static struct {
    PlatMutex init_lock;
    PlatMutex agg_lock;
    int tried, ok;
    int enabled;
    unsigned cfg_seen;
    double ns_per_tick;
    uint64_t ts_mask;

    VkQueryPool replay_pool;
    VkQueryPool pres_pool;

    // Replay ring (written on replay thread, read back on vk_sync completion thread)
    ProfFrameSlot ring[PROF_RING];
    int cur_slot;

    // Present slots (owned strictly by present thread, synced to gfx_present's g_fence[slot])
    ProfPresSlot pres[PROF_PRES_SLOTS];

    // Running EMA / peak statistics + pinned baseline + published snapshot
    ScopeAccum acc[PROF_SCOPE_COUNT];
    int has_baseline;
    float base_total_gpu_ms;
    float base_custom_fx_ms;
    VkProfSnapshot snap;
} P = {.init_lock = PLAT_MUTEX_INIT, .agg_lock = PLAT_MUTEX_INIT, .cur_slot = -1, .cfg_seen = ~0u};

static int ensure_init(void) {
    if (__atomic_load_n(&P.tried, __ATOMIC_ACQUIRE)) return __atomic_load_n(&P.ok, __ATOMIC_ACQUIRE);
    VkCtx *c = vk_ctx();
    if (!c || !c->device) return 0;
    plat_mutex_lock(&P.init_lock);
    if (!P.tried) {
        int ok = 0;
        uint32_t nq = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(c->phys, &nq, NULL);
        uint32_t bits = 0;
        if (nq > 0) {
            VkQueueFamilyProperties qp[16];
            uint32_t cap = nq > 16 ? 16 : nq;
            vkGetPhysicalDeviceQueueFamilyProperties(c->phys, &cap, qp);
            if (c->gfx_family < cap) bits = qp[c->gfx_family].timestampValidBits;
        }
        float period = c->props.limits.timestampPeriod;
        if (c->has_host_query_reset && bits > 0 && period > 0.0f) {
            VkQueryPoolCreateInfo qi = {
                .sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
                .queryType = VK_QUERY_TYPE_TIMESTAMP,
                .queryCount = PROF_RING * PROF_Q_PER_FRAME};
            VkQueryPoolCreateInfo pi = {
                .sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
                .queryType = VK_QUERY_TYPE_TIMESTAMP,
                .queryCount = PROF_PRES_SLOTS * PROF_PRES_Q_PER_SLOT};
            if (vkCreateQueryPool(c->device, &qi, NULL, &P.replay_pool) == VK_SUCCESS &&
                vkCreateQueryPool(c->device, &pi, NULL, &P.pres_pool) == VK_SUCCESS) {
                vkResetQueryPool(c->device, P.replay_pool, 0, PROF_RING * PROF_Q_PER_FRAME);
                vkResetQueryPool(c->device, P.pres_pool, 0, PROF_PRES_SLOTS * PROF_PRES_Q_PER_SLOT);
                P.ns_per_tick = (double)period;
                P.ts_mask = bits >= 64 ? ~0ull : (1ull << bits) - 1ull;
                ok = 1;
                rt_log("vk_prof: GPU pipeline profiler ready (%u-bit timestamps, %.3f ns/tick, %d ring slots)",
                       bits, period, PROF_RING);
            } else {
                if (P.replay_pool) vkDestroyQueryPool(c->device, P.replay_pool, NULL), P.replay_pool = VK_NULL_HANDLE;
                if (P.pres_pool) vkDestroyQueryPool(c->device, P.pres_pool, NULL), P.pres_pool = VK_NULL_HANDLE;
                rt_log("vk_prof: VkQueryPool creation failed; GPU pipeline profiler disabled");
            }
        } else {
            rt_log("vk_prof: GPU timestamps unavailable (hostQueryReset=%d bits=%u period=%.3f)",
                   c->has_host_query_reset, bits, period);
        }
        __atomic_store_n(&P.ok, ok, __ATOMIC_RELEASE);
        __atomic_store_n(&P.tried, 1, __ATOMIC_RELEASE);
    }
    plat_mutex_unlock(&P.init_lock);
    return __atomic_load_n(&P.ok, __ATOMIC_ACQUIRE);
}

void vk_prof_set_enabled(int on) {
    __atomic_store_n(&P.enabled, on ? 1 : 0, __ATOMIC_RELEASE);
}

int vk_prof_active(void) {
    unsigned v = cfg_version();
    if (__atomic_load_n(&P.cfg_seen, __ATOMIC_ACQUIRE) != v) {
        const char *ov = cfg_value("TOTK_PERF_OVERLAY");
        int on = (ov && !strcmp(ov, "pipeline")) ? 1 : 0;
        __atomic_store_n(&P.enabled, on, __ATOMIC_RELEASE);
        __atomic_store_n(&P.cfg_seen, v, __ATOMIC_RELEASE);
    }
    return __atomic_load_n(&P.enabled, __ATOMIC_ACQUIRE);
}

static void publish_snapshot_locked(uint64_t frame, uint64_t now_ns) {
    VkProfSnapshot s;
    memset(&s, 0, sizeof s);
    s.valid = 1;
    s.has_baseline = P.has_baseline;
    s.frame = frame;
    s.base_total_gpu_ms = P.base_total_gpu_ms;
    s.base_custom_fx_ms = P.base_custom_fx_ms;

    for (int i = 0; i < PROF_SCOPE_COUNT; i++) {
        ScopeAccum *a = &P.acc[i];
        int act = (a->last_seen_ns != 0 && now_ns >= a->last_seen_ns && (now_ns - a->last_seen_ns) < 1000000000ull);
        if (!act) {
            a->gpu_ema = a->gpu_peak = a->gpu_last = a->cpu_ema = 0.0f;
            a->calls = a->draws = 0;
        }
        VkProfScopeStat *st = &s.scopes[i];
        st->gpu_ms = a->gpu_ema;
        st->gpu_peak_ms = a->gpu_peak;
        st->gpu_last_ms = a->gpu_last;
        st->cpu_ms = a->cpu_ema;
        st->base_gpu_ms = a->base_gpu_ms;
        st->calls = a->calls;
        st->draws = a->draws;
        st->active = act;

        VkProfGroup g = SCOPE_META[i].grp;
        VkProfGroupStat *gs = &s.groups[g];
        if (act) {
            gs->gpu_ms += st->gpu_ms;
            gs->gpu_peak_ms += st->gpu_peak_ms;
            gs->cpu_ms += st->cpu_ms;
            gs->calls += st->calls;
            gs->draws += st->draws;
            gs->active = 1;
        }
        gs->base_gpu_ms += a->base_gpu_ms;
    }

    s.base_game_ms = s.groups[PROF_GRP_GAME].gpu_ms;
    s.present_ms = s.groups[PROF_GRP_PRESENT].gpu_ms;
    s.custom_fx_ms = 0.0f;
    s.total_gpu_ms = 0.0f;
    s.total_cpu_ms = 0.0f;
    for (int g = 0; g < PROF_GRP_COUNT; g++) {
        s.total_gpu_ms += s.groups[g].gpu_ms;
        s.total_cpu_ms += s.groups[g].cpu_ms;
        if (g != PROF_GRP_GAME && g != PROF_GRP_PRESENT) s.custom_fx_ms += s.groups[g].gpu_ms;
    }
    P.snap = s;
}

static void apply_frame_totals(const float scope_gpu_ms[PROF_SCOPE_COUNT], const float scope_cpu_ms[PROF_SCOPE_COUNT],
                               const uint32_t scope_calls[PROF_SCOPE_COUNT], const uint32_t scope_draws[PROF_SCOPE_COUNT],
                               int is_present, uint64_t frame) {
    uint64_t now_ns = plat_now_ns();
    plat_mutex_lock(&P.agg_lock);
    const float alpha = 0.12f; // smooth ~8-frame EMA (~130 ms @ 60 fps)
    for (int i = 0; i < PROF_SCOPE_COUNT; i++) {
        int want = (SCOPE_META[i].grp == PROF_GRP_PRESENT) ? is_present : !is_present;
        if (!want || scope_calls[i] == 0) continue;
        ScopeAccum *a = &P.acc[i];
        float g = scope_gpu_ms[i];
        float c = scope_cpu_ms[i];
        if (a->last_seen_ns == 0 || (now_ns - a->last_seen_ns) >= 1000000000ull) {
            a->gpu_ema = g;
            a->cpu_ema = c;
            a->gpu_peak = g;
            a->peak_reset_ns = now_ns;
        } else {
            a->gpu_ema += (g - a->gpu_ema) * alpha;
            a->cpu_ema += (c - a->cpu_ema) * alpha;
            if (g > a->gpu_peak || (now_ns - a->peak_reset_ns) >= 1000000000ull) {
                a->gpu_peak = (now_ns - a->peak_reset_ns) >= 1000000000ull ? g : (g > a->gpu_peak ? g : a->gpu_peak);
                if ((now_ns - a->peak_reset_ns) >= 1000000000ull) a->peak_reset_ns = now_ns;
            }
        }
        a->gpu_last = g;
        a->calls = scope_calls[i];
        a->draws = scope_draws[i];
        a->last_seen_ns = now_ns;
    }
    publish_snapshot_locked(frame ? frame : P.snap.frame, now_ns);
    plat_mutex_unlock(&P.agg_lock);
}

// Replay ring open (called lazily on first vk_prof_begin of a frame)
static int ensure_replay_slot(void) {
    if (P.cur_slot >= 0) return P.cur_slot;
    VkCtx *c = vk_ctx();
    if (!c || !ensure_init()) return -1;
    for (int i = 0; i < PROF_RING; i++) {
        if (!__atomic_load_n(&P.ring[i].in_flight, __ATOMIC_ACQUIRE)) {
            vkResetQueryPool(c->device, P.replay_pool, (uint32_t)(i * PROF_Q_PER_FRAME), PROF_Q_PER_FRAME);
            P.ring[i].opened = 1;
            P.ring[i].n_spans = 0;
            P.ring[i].frame = 0;
            P.cur_slot = i;
            return i;
        }
    }
    return -1; // all ring slots still in flight on GPU; drop profiling for this frame cleanly
}

VkProfSpan vk_prof_begin(VkCommandBuffer cb, VkProfScope scope) {
    VkProfSpan sp = {-1, -1, 0};
    if (!cb || (unsigned)scope >= PROF_SCOPE_COUNT || !vk_prof_active()) return sp;
    int slot = ensure_replay_slot();
    if (slot < 0) return sp;
    ProfFrameSlot *f = &P.ring[slot];
    int idx = __atomic_fetch_add(&f->n_spans, 1, __ATOMIC_ACQ_REL);
    if (idx < 0 || idx >= PROF_MAX_SPANS) return sp;
    f->spans[idx] = (ProfSpanRec){.scope = scope, .draws = 0, .cpu_ns = 0, .ended = 0};
    uint32_t q0 = (uint32_t)(slot * PROF_Q_PER_FRAME + idx * 2);
    vkCmdWriteTimestamp2(cb, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, P.replay_pool, q0);
    sp.slot = slot;
    sp.span = idx;
    sp.cpu_t0 = plat_now_ns();
    return sp;
}

void vk_prof_end(VkCommandBuffer cb, const VkProfSpan *sp, uint32_t draws) {
    if (!cb || !sp || sp->slot < 0 || sp->span < 0 || sp->span >= PROF_MAX_SPANS) return;
    ProfFrameSlot *f = &P.ring[sp->slot];
    uint32_t q1 = (uint32_t)(sp->slot * PROF_Q_PER_FRAME + sp->span * 2 + 1);
    vkCmdWriteTimestamp2(cb, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, P.replay_pool, q1);
    ProfSpanRec *r = &f->spans[sp->span];
    r->draws = draws;
    r->cpu_ns = plat_now_ns() - sp->cpu_t0;
    __atomic_store_n(&r->ended, 1, __ATOMIC_RELEASE);
}

static void prof_readback_replay(void *arg) {
    int slot = (int)(uintptr_t)arg;
    VkCtx *c = vk_ctx();
    ProfFrameSlot *f = &P.ring[slot];
    if (c && P.replay_pool && f->opened) {
        int n = f->n_spans;
        if (n > PROF_MAX_SPANS) n = PROF_MAX_SPANS;
        uint64_t ts[PROF_Q_PER_FRAME * 2]; // pairs of (timestamp, availability)
        VkResult r_ok = n > 0 ? vkGetQueryPoolResults(
            c->device, P.replay_pool, (uint32_t)(slot * PROF_Q_PER_FRAME), (uint32_t)(n * 2),
            (size_t)(n * 2) * 2 * sizeof(uint64_t), ts, 2 * sizeof(uint64_t),
            VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT) : VK_NOT_READY;
        if (r_ok == VK_SUCCESS || r_ok == VK_NOT_READY) {
            float gpu_ms[PROF_SCOPE_COUNT] = {0};
            float cpu_ms[PROF_SCOPE_COUNT] = {0};
            uint32_t calls[PROF_SCOPE_COUNT] = {0};
            uint32_t draws[PROF_SCOPE_COUNT] = {0};
            int any = 0;
            for (int i = 0; i < n; i++) {
                const ProfSpanRec *r = &f->spans[i];
                if (!r->ended || (unsigned)r->scope >= PROF_SCOPE_COUNT) continue;
                uint64_t t0 = ts[(i * 2) * 2 + 0], a0 = ts[(i * 2) * 2 + 1];
                uint64_t t1 = ts[(i * 2 + 1) * 2 + 0], a1 = ts[(i * 2 + 1) * 2 + 1];
                if (!a0 || !a1) continue;
                uint64_t dt = (t1 - t0) & P.ts_mask;
                double ms = (double)dt * P.ns_per_tick * 1e-6;
                if (ms >= 0.0 && ms < 500.0) gpu_ms[r->scope] += (float)ms;
                cpu_ms[r->scope] += (float)((double)r->cpu_ns * 1e-6);
                calls[r->scope]++;
                draws[r->scope] += r->draws;
                any = 1;
            }
            if (any) apply_frame_totals(gpu_ms, cpu_ms, calls, draws, 0, f->frame);
        }
    }
    f->opened = 0;
    f->n_spans = 0;
    __atomic_store_n(&f->in_flight, 0, __ATOMIC_RELEASE);
}

void vk_prof_frame_end(uint64_t fence, uint64_t frame) {
    int slot = P.cur_slot;
    if (slot < 0) return;
    P.cur_slot = -1;
    ProfFrameSlot *f = &P.ring[slot];
    f->frame = frame;
    __atomic_store_n(&f->in_flight, 1, __ATOMIC_RELEASE);
    vk_completion_add(fence, prof_readback_replay, (void *)(uintptr_t)slot);
}

// ---- present-thread timestamp scopes (raw VkCommandBuffer synced to gfx_present's g_fence[slot])
#undef vkCmdWriteTimestamp2

void vk_prof_present_slot_begin(VkCommandBuffer cb, int slot) {
    (void)cb;
    if (slot < 0 || slot >= PROF_PRES_SLOTS) return;
    VkCtx *c = vk_ctx();
    if (!c || !ensure_init()) return;
    ProfPresSlot *ps = &P.pres[slot];
    if (ps->opened && ps->n_spans > 0) {
        int n = ps->n_spans > PROF_PRES_MAX_SPANS ? PROF_PRES_MAX_SPANS : ps->n_spans;
        uint64_t ts[PROF_PRES_Q_PER_SLOT * 2];
        VkResult r_ok = vkGetQueryPoolResults(
            c->device, P.pres_pool, (uint32_t)(slot * PROF_PRES_Q_PER_SLOT), (uint32_t)(n * 2),
            (size_t)(n * 2) * 2 * sizeof(uint64_t), ts, 2 * sizeof(uint64_t),
            VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
        if (r_ok == VK_SUCCESS || r_ok == VK_NOT_READY) {
            float gpu_ms[PROF_SCOPE_COUNT] = {0};
            float cpu_ms[PROF_SCOPE_COUNT] = {0};
            uint32_t calls[PROF_SCOPE_COUNT] = {0};
            uint32_t draws[PROF_SCOPE_COUNT] = {0};
            int any = 0;
            for (int i = 0; i < n; i++) {
                const ProfSpanRec *r = &ps->spans[i];
                if (!r->ended || (unsigned)r->scope >= PROF_SCOPE_COUNT) continue;
                uint64_t t0 = ts[(i * 2) * 2 + 0], a0 = ts[(i * 2) * 2 + 1];
                uint64_t t1 = ts[(i * 2 + 1) * 2 + 0], a1 = ts[(i * 2 + 1) * 2 + 1];
                if (!a0 || !a1) continue;
                uint64_t dt = (t1 - t0) & P.ts_mask;
                double ms = (double)dt * P.ns_per_tick * 1e-6;
                if (ms >= 0.0 && ms < 500.0) gpu_ms[r->scope] += (float)ms;
                cpu_ms[r->scope] += (float)((double)r->cpu_ns * 1e-6);
                calls[r->scope]++;
                any = 1;
            }
            if (any) apply_frame_totals(gpu_ms, cpu_ms, calls, draws, 1, 0);
        }
    }
    ps->opened = 0;
    ps->n_spans = 0;
    if (vk_prof_active()) {
        vkResetQueryPool(c->device, P.pres_pool, (uint32_t)(slot * PROF_PRES_Q_PER_SLOT), PROF_PRES_Q_PER_SLOT);
        ps->opened = 1;
    }
}

VkProfSpan vk_prof_present_begin(VkCommandBuffer cb, int slot, VkProfScope scope) {
    VkProfSpan sp = {-1, -1, 0};
    if (!cb || slot < 0 || slot >= PROF_PRES_SLOTS || (unsigned)scope >= PROF_SCOPE_COUNT) return sp;
    ProfPresSlot *ps = &P.pres[slot];
    if (!ps->opened || ps->n_spans >= PROF_PRES_MAX_SPANS) return sp;
    int idx = ps->n_spans++;
    ps->spans[idx] = (ProfSpanRec){.scope = scope, .draws = 0, .cpu_ns = 0, .ended = 0};
    uint32_t q0 = (uint32_t)(slot * PROF_PRES_Q_PER_SLOT + idx * 2);
    vkCmdWriteTimestamp2(cb, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, P.pres_pool, q0);
    sp.slot = slot;
    sp.span = idx;
    sp.cpu_t0 = plat_now_ns();
    return sp;
}

void vk_prof_present_end(VkCommandBuffer cb, const VkProfSpan *sp) {
    if (!cb || !sp || sp->slot < 0 || sp->slot >= PROF_PRES_SLOTS || sp->span < 0 || sp->span >= PROF_PRES_MAX_SPANS)
        return;
    ProfPresSlot *ps = &P.pres[sp->slot];
    uint32_t q1 = (uint32_t)(sp->slot * PROF_PRES_Q_PER_SLOT + sp->span * 2 + 1);
    vkCmdWriteTimestamp2(cb, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, P.pres_pool, q1);
    ps->spans[sp->span].cpu_ns = plat_now_ns() - sp->cpu_t0;
    ps->spans[sp->span].ended = 1;
}

// ---- snapshot, baseline pinning, CSV export, release

void vk_prof_snapshot(VkProfSnapshot *out) {
    if (!out) return;
    plat_mutex_lock(&P.agg_lock);
    *out = P.snap;
    plat_mutex_unlock(&P.agg_lock);
}

void vk_prof_pin_baseline(void) {
    plat_mutex_lock(&P.agg_lock);
    for (int i = 0; i < PROF_SCOPE_COUNT; i++) P.acc[i].base_gpu_ms = P.snap.scopes[i].gpu_ms;
    P.base_total_gpu_ms = P.snap.total_gpu_ms;
    P.base_custom_fx_ms = P.snap.custom_fx_ms;
    P.has_baseline = 1;
    publish_snapshot_locked(P.snap.frame, plat_now_ns());
    plat_mutex_unlock(&P.agg_lock);
    rt_log("vk_prof: pinned baseline (total=%.2f ms, base_game=%.2f ms, custom_fx=%.2f ms)",
           P.base_total_gpu_ms, P.snap.base_game_ms, P.base_custom_fx_ms);
}

void vk_prof_clear_baseline(void) {
    plat_mutex_lock(&P.agg_lock);
    for (int i = 0; i < PROF_SCOPE_COUNT; i++) P.acc[i].base_gpu_ms = 0.0f;
    P.base_total_gpu_ms = P.base_custom_fx_ms = 0.0f;
    P.has_baseline = 0;
    publish_snapshot_locked(P.snap.frame, plat_now_ns());
    plat_mutex_unlock(&P.agg_lock);
}

int vk_prof_has_baseline(void) {
    plat_mutex_lock(&P.agg_lock);
    int h = P.has_baseline;
    plat_mutex_unlock(&P.agg_lock);
    return h;
}

int vk_prof_export_csv(char *out_path, size_t cap) {
    VkProfSnapshot s;
    vk_prof_snapshot(&s);
    if (!s.valid) return 0;
    plat_file_mkdir_p("logs");
    time_t t = time(NULL);
    struct tm tm_v;
#ifdef _WIN32
    localtime_s(&tm_v, &t);
#else
    localtime_r(&t, &tm_v);
#endif
    char path[256];
    snprintf(path, sizeof path, "logs/pipeline_profile_%04d%02d%02d_%02d%02d%02d.csv",
             tm_v.tm_year + 1900, tm_v.tm_mon + 1, tm_v.tm_mday, tm_v.tm_hour, tm_v.tm_min, tm_v.tm_sec);
    FILE *f = fopen(path, "w");
    if (!f) return 0;
    fprintf(f, "# TotK Recomp Pipeline Profile (frame=%llu, total_gpu_ms=%.3f, base_game_ms=%.3f, custom_fx_ms=%.3f)\n",
            (unsigned long long)s.frame, s.total_gpu_ms, s.base_game_ms, s.custom_fx_ms);
    fprintf(f, "# msaa=%s msaa_shading=%s hwrt=%s gtao=%s ssr=%s ssgi=%s smaa=%s upscaler=%s color_curve=%s\n",
            cfg_value("TOTK_MSAA"), cfg_value("TOTK_MSAA_SHADING"), cfg_value("TOTK_HWRT"),
            cfg_value("TOTK_GTAO_QUALITY"), cfg_value("TOTK_SSR_QUALITY"), cfg_value("TOTK_SSGI_QUALITY"),
            cfg_value("TOTK_SMAA"), cfg_value("TOTK_SCENE_UPSCALER"), cfg_value("TOTK_COLOR_CURVE"));
    fprintf(f, "group,scope,active,gpu_avg_ms,gpu_peak_ms,gpu_last_ms,delta_base_ms,cpu_rec_ms,calls,draws,pct_gpu\n");
    float denom = s.total_gpu_ms > 0.001f ? s.total_gpu_ms : 1.0f;
    for (int i = 0; i < PROF_SCOPE_COUNT; i++) {
        const VkProfScopeStat *st = &s.scopes[i];
        if (!st->active && !s.has_baseline) continue;
        fprintf(f, "\"%s\",\"%s\",%d,%.4f,%.4f,%.4f,%.4f,%.4f,%u,%u,%.2f\n",
                GRP_NAMES[SCOPE_META[i].grp], SCOPE_META[i].name, st->active,
                st->gpu_ms, st->gpu_peak_ms, st->gpu_last_ms,
                s.has_baseline ? (st->gpu_ms - st->base_gpu_ms) : 0.0f,
                st->cpu_ms, st->calls, st->draws, st->gpu_ms * 100.0f / denom);
    }
    fclose(f);
    if (out_path && cap) snprintf(out_path, cap, "%s", path);
    rt_log("vk_prof: exported pipeline profile to %s", path);
    return 1;
}

// At the end of a run with the profiler on (perf_overlay = pipeline; vk_backend.c's exit statistics): the last
// averages of every active scope go to the log, so a scripted run can read what an effect costs. The overlay is drawn
// after the picture a screenshot takes, and the CSV export needs a key press.
void vk_prof_exit_log(void) {
    static int32_t done;
    if (!P.tried || plat_xchg32(&done, 1)) return;
    VkProfSnapshot s;
    vk_prof_snapshot(&s);
    if (!s.valid) return;
    rt_log("vk_prof: at exit: GPU %.3f ms a frame (game %.3f, effects %.3f)", s.total_gpu_ms, s.base_game_ms,
           s.custom_fx_ms);
    for (int i = 0; i < PROF_SCOPE_COUNT; i++) {
        const VkProfScopeStat *st = &s.scopes[i];
        if (st->active)
            rt_log("vk_prof: at exit: %s: %.3f ms, peak %.3f ms, %u calls", SCOPE_META[i].name, st->gpu_ms,
                   st->gpu_peak_ms, st->calls);
    }
}

void vk_prof_release(void) {
    VkCtx *c = vk_ctx();
    if (!c || !P.tried) return;
    if (P.replay_pool) vkDestroyQueryPool(c->device, P.replay_pool, NULL);
    if (P.pres_pool) vkDestroyQueryPool(c->device, P.pres_pool, NULL);
    memset(&P, 0, sizeof P);
    P.init_lock = (PlatMutex)PLAT_MUTEX_INIT;
    P.agg_lock = (PlatMutex)PLAT_MUTEX_INIT;
    P.cur_slot = -1;
    P.cfg_seen = ~0u;
}
