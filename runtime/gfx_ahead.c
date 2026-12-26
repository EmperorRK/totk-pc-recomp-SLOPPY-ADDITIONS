// Shaders made ready before a draw asks for them: at the game's start those that the stored pipelines name, and then all
// others whose requests lie in the cache folder and that this translator has not done yet; for an installer or a test
// every shader of a list of met ones (gfx_met.h).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gfx.h"
#include "gfx_met.h"
#include "gfx_program.h"
#include "gfx_store.h"
#include "gfx_translator.h"
#include "host.h"
#include "loadwin.h"
#include "nvn_hmap.h"
#include "platform/platform.h"

// ---- many threads over a row of things to do

typedef struct {
    void (*one)(void *job, size_t i);
    void *job;
    size_t n, taken, done;
} Crew;

static void crew_member(void *crew) {
    Crew *c = crew;
    for (size_t i; (i = __atomic_fetch_add(&c->taken, 1, __ATOMIC_RELAXED)) < c->n;) {
        c->one(c->job, i);
        __atomic_add_fetch(&c->done, 1, __ATOMIC_RELAXED);
    }
}
static uint64_t crew_done(void *crew) { return __atomic_load_n(&((Crew *)crew)->done, __ATOMIC_RELAXED); }

typedef struct { uint64_t start, translated, failed; } Before;
static uint64_t translated(void) {
    uint64_t keys, n;
    return gfx_shader_counts(&keys, &n), n;
}
static Before begin(void) { return (Before){plat_now_ms(), translated(), gfx_shader_failures()}; }

// Returns when all is done; every so many seconds the log says how far it is.
static void crew_run(Crew *c, int threads, int procs, const char *title, const char *things, int seconds, const Before *b) {
    PlatThread *t[64];
    int n = 0;
    gfxtr_limit(procs < 1 ? 1 : procs);
    for (int i = 0; i < threads && i < 64 && (size_t)i < c->n; i++)
        if ((t[n] = plat_thread_new(crew_member, c, title))) n++;
    if (!n) crew_member(c);
    while (n) {
        if (plat_thread_join_ns(t[n - 1], seconds * 1000000000ull)) n--;
        else rt_log("gfx_shader: %s: %llu of %zu %s, %llu translated, %llu ms", title, (unsigned long long)crew_done(c), c->n, things,
                    (unsigned long long)(translated() - b->translated), (unsigned long long)(plat_now_ms() - b->start));
    }
    gfxtr_limit(0);
}

// ---- at the start of the game

typedef struct {
    const uint8_t (*named)[32];
    const GfxShader **out;
    size_t n_named;
    uint8_t (*rest)[32];
    int cel_off;
    uint64_t missing, there;
} Warm;

static void warm_one(void *job, size_t i) {
    Warm *w = job;
    if (i < w->n_named) {
        w->out[i] = gfx_shader_load_input(w->named[i], 1);
        if (!w->out[i]) __atomic_add_fetch(&w->missing, 1, __ATOMIC_RELAXED);
        else if (w->cel_off) gfx_shader_cel_off(w->out[i]);         // here, where many threads can do it
        return;
    }
    const uint8_t *id = w->rest[i - w->n_named];
    uint8_t key[32];
    gfxpr_key(id, key);
    if (gfxst_has(GFXST_SPIRV, key)) __atomic_add_fetch(&w->there, 1, __ATOMIC_RELAXED);       // on the disk is enough
    else gfx_shader_load_input(id, 1);
}

void gfx_shader_prewarm(const uint8_t (*ids)[32], size_t n, const GfxShader **out, int threads, int procs, int cel_off) {
    memset(out, 0, n * sizeof *out);
    gfx_shader_open();
    if (!*gfxst_dir()) return;
    Before b = begin();
    Warm w = {.named = ids, .out = out, .n_named = n, .cel_off = cel_off};
    size_t stored = 0, rest = 0;
    nvn_hmap named = {.klen = 32};
    for (size_t i = 0; i < n; i++) nvn_hm_put(&named, ids[i], &w);
    w.rest = gfxst_names(GFXST_INPUTS, &stored);
    for (size_t i = 0; i < stored; i++)
        if (!nvn_hm_get(&named, w.rest[i])) memmove(w.rest[rest++], w.rest[i], 32);
    free(named.keys), free(named.vals);

    Crew c = {.one = warm_one, .job = &w, .n = n + rest};
    lw_begin(LW_SHADERS);
    lw_count(LW_SHADERS, c.n, crew_done, &c);
    crew_run(&c, threads, procs, "prewarm", "shaders", 2, &b);
    lw_count_end(LW_SHADERS);
    lw_end(LW_SHADERS);
    rt_log("gfx_shader: prewarm: %zu shaders of the stored pipelines (%llu not to be had), %zu others (%llu were there); %llu translated, "
           "%llu failed, %d threads, %d translators, %llu ms", n, (unsigned long long)w.missing, rest, (unsigned long long)w.there,
           (unsigned long long)(translated() - b.translated), (unsigned long long)(gfx_shader_failures() - b.failed), threads, procs,
           (unsigned long long)(plat_now_ms() - b.start));
    free(w.rest);
}

// ---- from a list. installer/steps.py reads the lines "N of N pairs" and "translated ... programs"

typedef struct {
    GfxMetList met;
    GfxWarmEnt *made;                   // one per entry of met
    uint64_t failed, missing;
} Listed;
enum { NOT_MADE = 255 };                // as a stage

static void listed_one(void *job, size_t i) {
    Listed *l = job;
    GfxMet m;
    GfxShaderAnswers a;
    l->made[i].stage = NOT_MADE;
    if (!gfxmet_at(&l->met, i, &m)) {
        __atomic_add_fetch(&l->missing, 1, __ATOMIC_RELAXED);
        return;
    }
    gfxpr_unpack(m.answers, &a);
    const GfxShader *s = gfx_shader_get((int)m.stage, m.control, m.code, m.length, m.c1, &a);
    if (!s) {
        __atomic_add_fetch(&l->failed, 1, __ATOMIC_RELAXED);
        return;
    }
    l->made[i] = (GfxWarmEnt){.stage = (uint8_t)m.stage, .prio = m.priority > 2 ? 2 : (uint8_t)m.priority};
    memcpy(l->made[i].iid, gfx_shader_input_id(s), 32);
}

static void make_listed(Listed *l, int threads, int procs) {
    Before b = begin();
    Crew c = {.one = listed_one, .job = l, .n = l->met.n};
    if (!(l->made = calloc(l->met.n + 1, sizeof *l->made))) rt_fatal("gfx_shader: out of memory");
    crew_run(&c, threads, procs, "prepare", "pairs", 5, &b);
    rt_log("gfx_shader: prepare: %zu shaders of %zu programs: %llu translated, %llu failed, %llu without their program; %llu ms", l->met.n,
           l->met.n_programs, (unsigned long long)(translated() - b.translated), (unsigned long long)l->failed, (unsigned long long)l->missing,
           (unsigned long long)(plat_now_ms() - b.start));
}

void gfx_shader_prepare_recorded(int threads, int procs) {
    Listed l = {0};
    if (!gfxmet_load_own(&l.met)) {
        rt_log("gfx_shader: prepare: no shaders were met in play yet");
        return;
    }
    make_listed(&l, threads, procs);
    free(l.made), gfxmet_unload(&l.met);
}

int gfx_shader_prepare_seed(const char *dir, int threads, int procs) {
    char answers[PLAT_PATH_MAX + 40], programs[PLAT_PATH_MAX + 40];
    Listed l = {0};
    snprintf(answers, sizeof answers, "%s/seed-answers.bin", dir), snprintf(programs, sizeof programs, "%s/seed-programs.bin", dir);
    if (!gfxmet_load(&l.met, answers, programs)) return fprintf(stderr, "prepare-shaders: no shader list in %s\n", dir), 1;
    make_listed(&l, threads, procs);

    // Many of the list come down to the same shader. It is wanted as soon as the first of them.
    size_t n = 0, of[3] = {0};
    nvn_hmap seen = {.klen = 32};
    for (size_t i = 0; i < l.met.n; i++) {
        GfxWarmEnt e = l.made[i];
        if (e.stage != NOT_MADE && !nvn_hm_put(&seen, e.iid, &l)) l.made[n++] = e, of[e.prio]++;
    }
    free(seen.keys), free(seen.vals);
    int ok = gfxmet_prepared_write(dir, l.made, n);
    printf("prepare-shaders: %zu shaders for the %zu of the list (%zu for the title, %zu to warm up, %zu others), %llu failed%s\n", n, l.met.n,
           of[0], of[1], of[2], (unsigned long long)l.failed, ok ? "" : "; shader-prepared.bin cannot be written");
    free(l.made), gfxmet_unload(&l.met);
    return !ok;
}
