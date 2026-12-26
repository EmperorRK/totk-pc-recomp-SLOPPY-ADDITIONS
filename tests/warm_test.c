// Building ahead (runtime/vk_warm.c) with pretend shaders and pipelines: what is asked to be built for the recorded
// pipelines, beside the game and at a preparation, from which shaders, on what threads, and what of them is left out.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "gfx_met.h"
#include "host.h"
#include "loadwin.h"
#include "platform/platform.h"
#include "vk_crashlist.h"
#include "vk_matlayer.h"
#include "vk_pipekeys.h"
#include "vk_pipes.h"
#include "vk_varying.h"
#include "vk_warm.h"

// Told, not given: on a busy machine an idle thread may not run for minutes.
static _Thread_local int priority = PLAT_PRIO_NORMAL;
static void set_priority(int p) { priority = p; }
#define plat_thread_priority set_priority
#include "vk_warm.c"
#undef plat_thread_priority
#undef N

#define CHECK(x) ((x) ? (void)0 : (printf("line %d (from %d): %s\n", __LINE__, from, #x), fflush(stdout), exit(1)))
#define ADD(x) __atomic_add_fetch(&(x), 1, __ATOMIC_SEQ_CST)
static int from;
static int over;                        // the builders beside the game have said that they are done
void rt_log(const char *f, ...) {
    va_list a;
    char text[900];
    va_start(a, f), vsnprintf(text, sizeof text, f, a), va_end(a);
    if (strstr(text, " is done")) __atomic_store_n(&over, 1, __ATOMIC_SEQ_CST);
}

// ---- settings
static const char *most = "1", *keep, *own_threads, *own_xlate;
const char *cfg_get(const char *k) { return !strcmp(k, "TOTK_LIB_PREBUILD_KEEP") ? keep : !strcmp(k, "TOTK_LIB_PREBUILD_THREADS") ? own_threads : !strcmp(k, "TOTK_PREWARM_XLATE") ? own_xlate : NULL; }
const char *cfg_value(const char *k) { CHECK(!strcmp(k, "TOTK_LIB_PREBUILD")); return most; }
int cfg_bool(const char *k) { return *cfg_value(k) != '0'; }
static VkCtx ctx;
VkCtx *vk_ctx(void) { return &ctx; }
VkCaps vk_caps;

// ---- shaders: number i is a vertex, fragment or compute one by i % 3. 0..99 the game's; 100 more: the smooth one that
// replaces a fragment shader; 200 more: with marks
typedef struct { int no, released; } Sh;
static Sh sh[300], own[300];
static int absent[300], loaded[300], privately[300], back[300], ordered;
static void id_of(int no, uint8_t id[32]) { memset(id, 0, 32), id[0] = (uint8_t)(no * 7 % 101), id[31] = (uint8_t)no; }
static int no_of(const GfxShader *s) { return s ? ((const Sh *)s)->no : -1; }
int gfx_shader_stage(const GfxShader *s) { static const int S[] = {GFX_STAGE_VS, GFX_STAGE_FS, GFX_STAGE_CS}; return S[no_of(s) % 100 % 3]; }
const GfxShader *gfx_shader_load_input(const uint8_t id[32], int xlate) {
    CHECK(!xlate && priority == PLAT_PRIO_NORMAL);
    ADD(loaded[id[31]]);
    return absent[id[31]] ? NULL : (const GfxShader *)&sh[id[31]];
}
const GfxShader *gfx_shader_load_private(const uint8_t id[32], int *mine) {
    ADD(privately[id[31]]);
    if (absent[id[31]]) return NULL;
    *mine = id[31] & 1;
    return (const GfxShader *)(*mine ? &own[id[31]] : &sh[id[31]]);
}
void gfx_shader_release_private(const GfxShader *s) { CHECK((const Sh *)s >= own && (const Sh *)s < own + 300), ADD(back[no_of(s)]); }
static int cel, layers, shaders_asked;
void gfx_shader_prewarm(const uint8_t (*id)[32], size_t n, const GfxShader **out, int threads, int procs, int off) {
    CHECK(threads == (int)plat_cpu_usable() && procs == vkwm_translators() && off == !cel);
    for (size_t i = 0; i < n; i++) CHECK(!i || memcmp(id[i - 1], id[i], 32) < 0), out[i] = absent[id[i][31]] ? NULL : (const GfxShader *)&sh[id[i][31]];
    shaders_asked = (int)n;
}
static GfxWarmEnt entry[100];
static size_t entries;
static const char *dir;
size_t gfxmet_all(GfxWarmEnt **out) { *out = malloc(sizeof entry), memcpy(*out, entry, sizeof entry); return entries; }
size_t gfxmet_prepared(const char *d, GfxWarmEnt **out) { CHECK(!strcmp(d, dir)), *out = NULL; return entries ? gfxmet_all(out) : 0; }
int vk_cel_enabled(void) { return cel; }
int vk_matlayer_on(void) { return layers; }
const GfxShader *vk_cel_select(const GfxShader *s) { int n = no_of(s); CHECK(gfx_shader_stage(s) == GFX_STAGE_FS); return !cel && n < 100 && n % 2 ? (const GfxShader *)&sh[n + 100] : s; }
const GfxShader *vk_cel_with_marks(const GfxShader *s) { int n = no_of(s); CHECK(!cel && layers && gfx_shader_stage(s) == GFX_STAGE_FS); return n >= 100 && n < 200 && n % 5 == 0 ? (const GfxShader *)&sh[n + 100] : NULL; }

// ---- recorded pipelines
static VkpkRecord rec[200];
static size_t records;
const VkpkRecord *vkpk_known(size_t *n) { return *n = records, rec; }
static int met[300][300], meets;
void vkvy_meet(const GfxShader *v, const GfxShader *f) { CHECK(!ordered), met[no_of(v)][no_of(f)]++, meets++; }
void vkvy_counts(uint32_t *s, uint64_t *l) { *s = 1, *l = 2; }

// ---- pipelines
void vkpb_key(const VkPipeState *s, int apart, VkpbKey *k) {
    *k = (VkpbKey){.vs = s->vs, .fs = s->fs, .samples = s->samples, .apart = (uint8_t)apart, .part = VKPB_WHOLE, .minus_w = s->depth_minus_w};
    k->state.clamp = s->depth_clamp, k->state.polygon = s->prim_restart;
}
void vkpb_part(const VkpbKey *w, int part, VkpbKey *k) {
    CHECK(w->apart);
    *k = (VkpbKey){.part = (uint8_t)part, .apart = 1};
    if (part == VKPB_VERTEX) k->vs = w->vs, k->state.clamp = w->state.clamp, k->state.polygon = w->state.polygon, k->minus_w = w->minus_w;
    else CHECK(part == VKPB_FRAGMENT), k->fs = w->fs, k->samples = w->samples;
}
static VkpbKey expected[500];
static int n_expected, helped, waited, slow_begin, low_seen;
int vkps_expect(const VkpbKey *k) {
    ordered = 1;
    for (int i = 0; i < n_expected; i++) if (!memcmp(&expected[i], k, sizeof *k)) return 0;
    return expected[n_expected++] = *k, 1;
}
void vkps_help(const int *low) { ADD(helped); if (*low) low_seen = 1; }
VkpsAhead vkps_ahead(int wait) { waited += wait; return (VkpsAhead){.built = 5, .failed = 2}; }
static struct { VkpbKey k; int keep, idle, prio, stage; } make[2000];
static int n_make, at_once, most_at_once;
int vkps_make(const VkpbKey *k, int keep_it, int idle, double *ms) {
    int n = ADD(n_make) - 1, now = ADD(at_once);
    if (now > most_at_once) most_at_once = now;
    make[n].k = *k, make[n].keep = keep_it, make[n].idle = idle, make[n].prio = priority;
    if (slow_begin) plat_sleep_ms(2);
    __atomic_sub_fetch(&at_once, 1, __ATOMIC_SEQ_CST);
    return *ms = 1, !keep_it ? VKPS_CACHED : n % 4 == 3 ? VKPS_FAILED : n % 4 == 2 ? VKPS_THERE : VKPS_KEPT;
}

// ---- the window and the list of crashes
static int begun, ended;
void lw_begin(LwStage s) { CHECK(s == LW_PIPELINES), begun++; }
void lw_end(LwStage s) { CHECK(s == LW_PIPELINES && !ended == !(begun - 1)), ended++; }
static uint64_t total;
void lw_count(LwStage s, uint64_t n, uint64_t (*done)(void *), void *c) { CHECK(s == LW_PIPELINES && done(c) == 7), total = n; }
void lw_count_end(LwStage s) { CHECK(s == LW_PIPELINES); }
static int crashed[300], opened, journal, journal_at[VKCL_SLOTS], journal_n;
void vkcl_open(const char *d, const VkPhysicalDeviceProperties *p) { CHECK(!strcmp(d, getenv("TEMP") ? getenv("TEMP") : "/tmp") && p == &ctx.props), opened++; }
int vkcl_listed(const uint8_t id[32]) { return crashed[id[31]]; }
void vkcl_begin(const char *d) { (void)d, CHECK(opened), journal = 1; }
void vkcl_at(int slot, const uint8_t id[32], int stage) {
    CHECK(slot >= 0 && slot < VKCL_SLOTS && journal_at[slot] == !id);
    if (id) CHECK(stage == gfx_shader_stage((const GfxShader *)&sh[id[31]]));
    journal_at[slot] = !!id, ADD(journal_n);
}
void vkcl_end(const char *d) { (void)d; CHECK(journal); for (int i = 0; i < VKCL_SLOTS; i++) CHECK(!journal_at[i]); journal = 0; }

static void clean(int line) {
    from = line, n_make = n_expected = helped = waited = meets = ordered = low_seen = begun = ended = most_at_once = journal_n = opened = shaders_asked = 0, total = 99;
    memset(met, 0, sizeof met), memset(loaded, 0, sizeof loaded), memset(privately, 0, sizeof privately), memset(back, 0, sizeof back), memset(absent, 0, sizeof absent), memset(crashed, 0, sizeof crashed);
    keep = own_threads = own_xlate = NULL, most = "1", slow_begin = 0;
}
#define CLEAN() clean(__LINE__)
static void record(int v, int f, int samples, int clamp, int polygon, int minus_w) {
    VkpkRecord *r = &rec[records++];
    memset(r, 0, sizeof *r);
    id_of(v, r->vs);
    if (f >= 0) id_of(f, r->fs), r->has_fs = 1;
    r->state.samples = (uint8_t)samples, r->state.depth_clamp = (uint8_t)clamp, r->state.prim_restart = (uint8_t)polygon, r->state.depth_minus_w = (uint8_t)minus_w;
}
static int has(int v, int f, int samples) {
    int n = 0;
    for (int i = 0; i < n_expected; i++) n += no_of(expected[i].vs) == v && no_of(expected[i].fs) == f && expected[i].samples == samples;
    return n;
}
static int made(int no) { int n = 0; for (int i = 0; i < n_make; i++) n += no_of(make[i].k.vs ? make[i].k.vs : make[i].k.fs) == no; return n; }
static void finish(void) { while (!__atomic_exchange_n(&over, 0, __ATOMIC_SEQ_CST)) plat_sleep_ms(1); }

int main(void) {
    dir = getenv("TEMP") ? getenv("TEMP") : "/tmp";
    for (int i = 0; i < 300; i++) sh[i].no = own[i].no = i;
    int cpus = (int)plat_cpu_usable();

    CLEAN(), CHECK(vkwm_translators() == (cpus / 2 > 16 ? 16 : cpus / 2 > 0 ? cpus / 2 : 1));
    own_xlate = "3", CHECK(vkwm_translators() == 3), own_xlate = "0", CHECK(vkwm_translators() == 1), own_xlate = "", CHECK(vkwm_translators() > 0);

    CLEAN(), vkwm_known(1), CHECK(!begun && !n_expected);               // nothing recorded

    // before any record: the usual state is TotK's
    vk_caps.gpl = 1, entries = 2, id_of(0, entry[0].iid), entry[0].stage = GFX_STAGE_VS, id_of(1, entry[1].iid), entry[1].stage = GFX_STAGE_FS;
    CLEAN(), cel = 1, keep = "9", vkwm_start(dir), finish(), vkwm_stop();
    CHECK(n_make == 2);
    for (int i = 0; i < 2; i++) CHECK(make[i].k.vs ? !make[i].k.state.clamp && !make[i].k.state.polygon && make[i].k.minus_w : make[i].k.samples == 1);

    // recorded ones
    for (int apart = 0; apart < 2; apart++) {
        for (int how = 0; how < 3; how++) {                             // with cel shading; without; and with marks
            CLEAN(), records = 0, cel = !how, layers = how == 2;
            for (int v = 0; v < 30; v += 3) for (int i = 0; i < 3; i++) record(v, (int[]){1, 4, 25}[i], 1 + v % 2, v % 2, 0, 1);
            size_t pairs = records;
            record(3, -1, 4, 0, 0, 1), record(33, 4, 1, 0, 0, 1), record(0, 34, 1, 0, 0, 1), record(33, -1, 1, 0, 0, 1);
            absent[33] = absent[34] = 1;
            vkwm_known(apart);
            CHECK(shaders_asked == 10 + 3 + 2);
            CHECK(meets == (apart ? (int)pairs : 0) && has(3, -1, 4) == 1 && begun == 1 && ended == 1 && total == (uint64_t)n_expected && waited == 1);
            CHECK(helped == (cpus < 64 ? cpus : 64) && !low_seen);
            int marked = 0;
            for (size_t i = 0; i < pairs; i++) {
                int v = rec[i].vs[31], f = rec[i].fs[31], smooth = !cel && f % 2 ? f + 100 : f, n = 1 + v % 2;
                CHECK(has(v, smooth, n) == 1 && met[v][smooth] == apart);
                if (how == 2 && smooth >= 100 && smooth % 5 == 0) CHECK(has(v, smooth + 100, n) == 1), marked++;
            }
            CHECK(n_expected == (int)pairs + 1 + marked && (how < 2 || marked));
            for (int i = 0; i < n_expected; i++) CHECK(expected[i].apart == apart);
        }
    }
    // what is usual now: 0..2 of the 3 states most of the records have
    CLEAN(), records = 0, cel = 1;
    for (int i = 0; i < 180; i++) record(i % 30 * 3, 1, i % 9 ? 4 : 8, 1, i % 9 ? 2 : 1, 0);
    for (int i = 0; i < 3; i++) ordered = begun = ended = 0, vkwm_known(1);
    CLEAN(), keep = "9", vkwm_start(dir), finish(), vkwm_stop();
    CHECK(n_make == 2);
    for (int i = 0; i < 2; i++) CHECK(make[i].k.vs ? make[i].k.state.clamp == 1 && make[i].k.state.polygon == 2 && !make[i].k.minus_w : make[i].k.samples == 4);
    // the game runs already
    CLEAN(), vkwm_guest_runs(), vkwm_known(1), CHECK(low_seen);

    // beside the game: compute ones first, then as many met in play as wanted
    for (entries = 0; entries < 90; entries++) id_of((int)entries, entry[entries].iid), entry[entries].stage = (uint8_t)gfx_shader_stage((const GfxShader *)&sh[entries]), entry[entries].prio = (uint8_t)(entries % 4);
    for (int how = 0; how < 7; how++) {
        CLEAN(), cel = how & 1, absent[2] = crashed[5] = 1;
        if (how == 2) keep = "7", own_threads = "1";
        if (how == 3) most = "10";
        if (how == 4) most = "0";
        if (how == 5) keep = "1000", own_threads = "3", slow_begin = 1;
        if (how == 6) keep = "4", vk_caps.gpl = 0;
        vkwm_start(dir);
        if (how == 4) { CHECK(!opened && !n_make); continue; }
        finish(), vkwm_stop(), vk_caps.gpl = 1;
        int graphics = 0;
        for (int i = 0; i < 90; i++) {
            if (i % 3 == 2) CHECK(made(i) == (i != 2 && i != 5 && (how != 3 || i < 30)) && loaded[i] == (i != 5 && (how != 3 || i < 30)));
            else {
                int m = made(i) + (i % 3 == 1 ? made(i + 100) : 0);
                CHECK(m <= 1 && (!m || i % 4 == 0) && (i % 2 == 0 || !m));
                graphics += m;
                if (how == 2 && m) CHECK(graphics <= 7 && i <= 40);
            }
        }
        CHECK(graphics == (how == 2 ? 7 : how == 5 ? 16 : 0));
        if (how == 2) CHECK(make[0].k.part == VKPS_COMPUTE && make[27].k.part == VKPS_COMPUTE && make[28].k.part != VKPS_COMPUTE && most_at_once == 1);
        if (how == 5) CHECK(most_at_once <= 3 && most_at_once > 1);
        for (int i = 0; i < n_make; i++) CHECK(make[i].keep && make[i].idle && make[i].prio == PLAT_PRIO_IDLE && make[i].k.part == (make[i].k.fs ? VKPB_FRAGMENT : no_of(make[i].k.vs) % 3 ? VKPS_COMPUTE : VKPB_VERTEX));
        CHECK(journal_n == n_make * 2 && !journal);
    }
    // without cel shading the smooth one is built
    CLEAN(), cel = 0, keep = "9", entries = 1, id_of(7, entry[0].iid), entry[0].stage = GFX_STAGE_FS, entry[0].prio = 0, vkwm_start(dir), finish(), vkwm_stop(), CHECK(made(107) == 1 && !made(7));
    // stopped in the middle
    CLEAN(), slow_begin = 1, own_threads = "2";
    for (entries = 0; entries < 90; entries++) id_of(89, entry[entries].iid), entry[entries].stage = GFX_STAGE_CS;
    vkwm_start(dir), plat_sleep_ms(10), vkwm_stop();
    int n = n_make;
    plat_sleep_ms(20), CHECK(n < 90 && n_make == n);
    CLEAN(), entries = 0, vkwm_start(dir), vkwm_stop(), CHECK(!n_make);

    // a preparation
    CLEAN(), entries = 0, CHECK(!vkwm_prepare(dir) && !opened);
    for (; entries < 90; entries++) id_of((int)entries, entry[entries].iid), entry[entries].stage = (uint8_t)gfx_shader_stage((const GfxShader *)&sh[entries]);
    for (int gpl = 0; gpl < 2; gpl++) {
        CLEAN(), cel = 0, vk_caps.gpl = gpl, absent[2] = absent[3] = crashed[6] = crashed[5] = 1;
        CHECK(vkwm_prepare(dir) == 1 && opened == 1);
        for (int i = 0; i < 90; i++) {
            int it = i != 2 && i != 3 && i != 5 && i != 6;
            CHECK(made(i) == (it && (gpl || i % 3 == 2)) && privately[i] == (i != 5 && i != 6) && back[i] == (it && i % 2));       // each its own shader, not the smooth one
        }
        CHECK(journal_n == 2 * n_make && !journal);
        for (int i = 0; i < n_make; i++) CHECK(!make[i].keep && !make[i].idle && make[i].prio == PLAT_PRIO_NORMAL);
    }
    printf("ok\n");
    return 0;
}
