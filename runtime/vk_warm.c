#include "vk_warm.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "loadwin.h"
#include "platform/platform.h"
#include "vk_crashlist.h"
#include "vk_matlayer.h"
#include "vk_pipekeys.h"
#include "vk_pipes.h"
#include "vk_varying.h"

static double ms_since(uint64_t t) { return (double)(plat_now_ns() - t) / 1e6; }
#define N(x) ((unsigned long long)(x))

int vkwm_translators(void) {
    const char *own = cfg_get("TOTK_PREWARM_XLATE");
    int n = own && *own ? atoi(own) : (int)plat_cpu_usable() / 2 < 16 ? (int)plat_cpu_usable() / 2 : 16;
    return n > 0 ? n : 1;
}

// What the parts of a pipeline are mostly built with besides their shader: clamping, polygon mode and depth range of the
// vertex shader's, samples of the fragment shader's. Counted by the recorded pipelines, or as TotK has it.
static struct { uint32_t vertex[2][3][2], samples[4]; } usual = {.vertex[0][0][1] = 1, .samples[0] = 1};

static void count_usual(const VkpbKey *k) {
    int s = 0;
    while (s < 3 && 2 << s <= k->samples) s++;
    usual.samples[s]++, usual.vertex[k->state.clamp & 1][k->state.polygon % 3][k->minus_w & 1]++;
}

// The key of a part for a draw that is as usual
static void usual_part(const GfxShader *s, int part, VkpbKey *k) {
    VkpbKey all = {.apart = 1};
    *(part == VKPB_VERTEX ? &all.vs : &all.fs) = s;
    int best = 0, bs = 0;
    for (int i = 0; i < 12; i++) best = (&usual.vertex[0][0][0])[i] > (&usual.vertex[0][0][0])[best] ? i : best;
    for (int i = 0; i < 4; i++) bs = usual.samples[i] > usual.samples[bs] ? i : bs;
    all.state.clamp = (uint8_t)(best / 6), all.state.polygon = (uint8_t)(best / 2 % 3), all.minus_w = best & 1, all.samples = (uint8_t)(1 << bs);
    vkpb_part(&all, part, k);
}

// ---- before the game

static int guest_runs;
void vkwm_guest_runs(void) { __atomic_store_n(&guest_runs, 1, __ATOMIC_RELAXED); }
static void help(void *none) { (void)none, vkps_help(&guest_runs); }
static uint64_t done_so_far(void *none) {
    (void)none;
    VkpsAhead a = vkps_ahead(0);
    return (uint64_t)a.built + a.failed;
}

static int by_id(const void *a, const void *b) { return memcmp(a, b, 32); }

void vkwm_known(int apart) {
    size_t n, ids = 0;
    const VkpkRecord *r = vkpk_known(&n);
    if (!n) return;
    uint64_t start = plat_now_ns();
    // Each shader once, in order of its id
    uint8_t (*id)[32] = malloc(2 * n * sizeof *id);
    const GfxShader **shader = calloc(2 * n, sizeof *shader), *(*of)[2] = calloc(n, sizeof *of);
    if (!id || !shader || !of) goto out;
    for (size_t i = 0; i < n; i++) {
        memcpy(id[ids++], r[i].vs, 32);
        if (r[i].has_fs) memcpy(id[ids++], r[i].fs, 32);
    }
    qsort(id, ids, sizeof *id, by_id);
    size_t all = ids;
    ids = 0;
    for (size_t i = 0; i < all; i++)
        if (!ids || memcmp(id[ids - 1], id[i], 32)) memmove(id[ids++], id[i], 32);
    int threads = (int)plat_cpu_usable(), cel = vk_cel_enabled(), marks = !cel && vk_matlayer_on();
    gfx_shader_prewarm((const uint8_t(*)[32])id, ids, shader, threads, vkwm_translators(), !cel);
    // Without cel shading draws use other fragment shaders, made from these: made now, before any pipeline waits for one
    for (size_t i = 0; i < ids && !cel; i++) {
        if (!shader[i] || gfx_shader_stage(shader[i]) != GFX_STAGE_FS) continue;
        shader[i] = vk_cel_select(shader[i]);
        if (marks) vk_cel_with_marks(shader[i]);
    }
    double shaders_ms = ms_since(start);
    uint64_t built = plat_now_ns();
    // Every pair first, as a vertex shader's outputs depend on all that it is drawn with
    for (size_t i = 0; i < n; i++) {
        const uint8_t (*v)[32] = bsearch(r[i].vs, id, ids, 32, by_id), (*f)[32] = r[i].has_fs ? bsearch(r[i].fs, id, ids, 32, by_id) : NULL;
        of[i][0] = shader[v - id], of[i][1] = f ? shader[f - id] : NULL;
        if (apart && of[i][0] && of[i][1]) vkvy_meet(of[i][0], of[i][1]);
    }
    unsigned expected = 0, lost = 0;
    for (size_t i = 0; i < n; i++) {
        if (!of[i][0] || (r[i].has_fs && !of[i][1])) {
            lost++;
            continue;
        }
        VkPipeState s = r[i].state;
        VkpbKey k;
        s.vs = of[i][0], s.fs = of[i][1];
        vkpb_key(&s, apart, &k), count_usual(&k);
        expected += (unsigned)vkps_expect(&k);
        if (!marks || !s.fs || !(s.fs = vk_cel_with_marks(s.fs))) continue;
        vkpb_key(&s, apart, &k);
        expected += (unsigned)vkps_expect(&k);
    }

    lw_begin(LW_PIPELINES);
    lw_count(LW_PIPELINES, expected, done_so_far, NULL);
    PlatThread *t[64];
    int helpers = 0;
    while (expected && helpers < threads && helpers < 64 && (t[helpers] = plat_thread_new(help, NULL, "pipe prewarm"))) helpers++;
    if (!helpers) help(NULL);
    for (int i = 0; i < helpers; i++)
        while (!plat_thread_join_ns(t[i], 2000000000)) rt_log("vk_warm: %llu of %u pipelines, %.0f ms", N(done_so_far(NULL)), expected, ms_since(built));
    VkpsAhead a = vkps_ahead(1);
    lw_count_end(LW_PIPELINES);
    lw_end(LW_PIPELINES);
    uint32_t vertex;
    uint64_t outputs;
    vkvy_counts(&vertex, &outputs);
    rt_log("vk_warm: %zu recorded pipelines: %u built, %u failed, %u without their shaders; %zu shaders in %.0f ms, pipelines in %.0f ms on %d threads; "
           "%u vertex shaders with %.1f outputs each", n, a.built, a.failed, lost, ids, shaders_ms, ms_since(built), helpers, vertex, vertex ? (double)outputs / vertex : 0);
out:
    free(id), free(shader), free(of);
}

// ---- shader by shader

enum { VERTEX, FRAGMENT, COMPUTE };
static struct {
    GfxWarmEnt *list;
    size_t n;
    int64_t next;
    int32_t left, stop;                 // threads at it; they shall end
    int prepare;                        // into the driver's cache only, with a journal; else kept, on idle threads
    int threads;
    PlatThread *thread[VKCL_SLOTS];
    uint64_t start;
    PlatMutex lock;                     // of what follows
    struct { uint64_t n[4]; double ms; } did[3];        // by what vkps_make says
    uint64_t done, crashers, no_shader, no_parts;
} L = {.lock = PLAT_MUTEX_INIT};

static void report(const char *how) {
    static const char *const KIND[] = {"vertex parts", "fragment parts", "compute pipelines"};
    char text[400];
    int at = 0;
    plat_mutex_lock(&L.lock);
    for (int k = 0; k < 3; k++) {
        const uint64_t *d = L.did[k].n;
        uint64_t built = d[VKPS_KEPT] + d[VKPS_CACHED];
        at += snprintf(text + at, sizeof text - (size_t)at, "%s%llu %s (%.1f ms each), %llu there, %llu failed", k ? "; " : "", N(built), KIND[k],
                       built ? L.did[k].ms / (double)built : 0, N(d[VKPS_THERE]), N(d[VKPS_FAILED]));
    }
    rt_log("vk_warm: %s %s, %llu of %zu shaders in %.0f ms: %s; %llu have no translation, %llu crashed the driver before, %llu wait as the driver links no parts",
           L.prepare ? "preparation" : "building beside the game", how, N(L.done), L.n, ms_since(L.start), text, N(L.no_shader), N(L.crashers), N(L.no_parts));
    plat_mutex_unlock(&L.lock);
}

// What became of one: a counter to be raised, or NULL when the build has counted itself.
static uint64_t *one(const GfxWarmEnt *e, int slot) {
    if (vkcl_listed(e->iid)) return &L.crashers;
    int mine = 0;
    // The shader cache has locks, which no idle thread should sleep on
    if (!L.prepare) plat_thread_priority(PLAT_PRIO_NORMAL);
    const GfxShader *s = L.prepare ? gfx_shader_load_private(e->iid, &mine) : gfx_shader_load_input(e->iid, 0);
    if (!L.prepare) plat_thread_priority(PLAT_PRIO_IDLE);
    if (!s) return &L.no_shader;
    int stage = gfx_shader_stage(s), kind = stage == GFX_STAGE_VS ? VERTEX : stage == GFX_STAGE_FS ? FRAGMENT : COMPUTE;
    uint64_t *how = &L.no_parts;
    if (kind == COMPUTE || vk_caps.gpl) {
        VkpbKey k = {.vs = s, .part = VKPS_COMPUTE};
        if (kind == FRAGMENT && !L.prepare) s = vk_cel_select(s);
        if (kind != COMPUTE) usual_part(s, kind == VERTEX ? VKPB_VERTEX : VKPB_FRAGMENT, &k);
        double ms;
        vkcl_at(slot, e->iid, e->stage);
        int got = vkps_make(&k, !L.prepare, !L.prepare, &ms);
        vkcl_at(slot, NULL, 0);
        plat_mutex_lock(&L.lock);
        L.did[kind].n[got]++, L.did[kind].ms += got == VKPS_KEPT || got == VKPS_CACHED ? ms : 0;
        plat_mutex_unlock(&L.lock);
        how = NULL;
    }
    if (mine) gfx_shader_release_private(s);
    return how;
}

static void build_list(void *slot) {
    if (!L.prepare) plat_thread_priority(PLAT_PRIO_IDLE);
    for (size_t i; !__atomic_load_n(&L.stop, __ATOMIC_RELAXED) && (i = (size_t)__atomic_fetch_add(&L.next, 1, __ATOMIC_RELAXED)) < L.n;) {
        uint64_t *how = one(&L.list[i], (int)(intptr_t)slot);
        plat_mutex_lock(&L.lock);
        if (how) ++*how;
        int tell = ++L.done % 4000 == 0 && L.prepare;
        plat_mutex_unlock(&L.lock);
        if (tell) report("goes on");
    }
    if (!plat_dec32(&L.left)) report(L.stop ? "stopped" : "is done");
}

static void begin(GfxWarmEnt *list, size_t n, int prepare, int threads) {
    L.list = list, L.n = n, L.prepare = prepare, L.next = 0, L.stop = 0, L.start = plat_now_ns(), L.threads = 0;
    L.done = L.crashers = L.no_shader = L.no_parts = 0, memset(L.did, 0, sizeof L.did);
    threads = threads < 1 ? 1 : threads > VKCL_SLOTS ? VKCL_SLOTS : threads;
    if ((size_t)threads > n) threads = (int)n;
    L.left = threads;
    for (int i = 0; i < threads; i++) {
        if ((L.thread[L.threads] = plat_thread_new(build_list, (void *)(intptr_t)L.threads, prepare ? "lib warm" : "lib prebuild"))) L.threads++;
        else plat_dec32(&L.left);
    }
}

static void end(void) {
    for (int i = 0; i < L.threads; i++) plat_thread_join(L.thread[i]);
    free(L.list), L.list = NULL, L.n = 0, L.threads = 0;
}

void vkwm_start(const char *dir) {
    const char *most = cfg_value("TOTK_LIB_PREBUILD"), *own = cfg_get("TOTK_LIB_PREBUILD_THREADS"), *keep = cfg_get("TOTK_LIB_PREBUILD_KEEP");
    if (!cfg_bool("TOTK_LIB_PREBUILD") || L.list) return;
    vkcl_open(dir, &vk_ctx()->props);
    GfxWarmEnt *all = NULL;
    size_t total = gfx_shader_warm_list(&all), n = 0, compute;
    GfxWarmEnt *list = malloc((total + 1) * sizeof *list);
    if (list) {
        for (size_t i = 0; i < total; i++) if (all[i].stage == GFX_STAGE_CS) list[n++] = all[i];
        compute = n;
        for (size_t i = 0, room = keep && atoi(keep) > 0 ? (size_t)atoi(keep) : 0; i < total && room; i++)
            if (all[i].stage != GFX_STAGE_CS && !all[i].prio) list[n++] = all[i], room--;
        if (atoi(most) > 1 && (size_t)atoi(most) < n) n = (size_t)atoi(most);       // 1 is just on
        rt_log("vk_warm: %zu shaders to build beside the game, %zu of them compute", n, compute < n ? compute : n);
    }
    free(all);
    if (n) begin(list, n, 0, own && *own ? atoi(own) : (int)plat_cpu_usable() / 4);
    else free(list);
}

void vkwm_stop(void) {
    __atomic_store_n(&L.stop, 1, __ATOMIC_RELAXED);
    end();
}

int vkwm_prepare(const char *dir) {
    enum { HEAD = 16, RECORD = 36 };            // of gfx_shader_prepare_seed: stage, priority, two zeros, the input id
    char path[PLAT_PATH_MAX * 2 + 32];
    snprintf(path, sizeof path, "%s/shader-prepared.bin", dir);
    uint64_t size = 0;
    uint8_t *f = plat_file_read(path, &size);
    size_t n = size > HEAD ? (size_t)(size - HEAD) / RECORD : 0;
    GfxWarmEnt *list = f ? calloc(n + 1, sizeof *list) : NULL;
    for (size_t i = 0; list && i < n; i++) {
        const uint8_t *r = f + HEAD + i * RECORD;
        list[i].stage = r[0], list[i].prio = r[1], memcpy(list[i].iid, r + 4, 32);
    }
    free(f);
    if (!list || !n) return free(list), 0;
    vkcl_open(dir, &vk_ctx()->props);
    vkcl_begin(dir);
    begin(list, n, 1, (int)plat_cpu_usable());
    int threads = L.threads;
    if (!threads) L.left = 1, build_list(0);
    double ms;
    end(), ms = ms_since(L.start);
    vkcl_end(dir);
    printf("prepare-shaders: %zu variants built into the driver cache on %d threads in %.0f ms\n", n - (size_t)(L.crashers + L.no_parts), threads, ms);
    if (L.no_parts) printf("prepare-shaders: %llu vertex and fragment variants left for their first draw: the driver links no pipelines from parts\n", N(L.no_parts));
    if (L.crashers) printf("prepare-shaders: %llu variants skipped: the graphics driver crashed while building them in an earlier run "
                           "(shader-prepare-skip.txt); they build at their first draw\n", N(L.crashers));         // installer/steps.py reads this line
    return 1;
}
