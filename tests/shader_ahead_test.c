// Shaders made ready before they are asked for (runtime/gfx_ahead.c), with everything around it made up here: which are
// loaded, translated or left alone, what is counted, and the list an installer asks back.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gfx.h"
#include "gfx_met.h"
#include "gfx_store.h"
#include "gfx_translator.h"
#include "host.h"
#include "loadwin.h"
#include "platform/platform.h"

#define CHECK(x) ((x) ? (void)0 : (printf("line %d, step %d: %s\n", __LINE__, step, #x), fflush(stdout), plat_exit(1)))
static int step;
int vk_memx_mode = 1;
void vk_memx_bad(const char *f, int l, size_t n) { (void)f, (void)l, (void)n; }
_Noreturn void rt_fatal(const char *f, ...) { printf("fatal: %s\n", f), fflush(stdout), plat_exit(2); }
static char last_log[1000], first_log[1000];
static int logs;
void rt_log(const char *f, ...) {
    va_list a;
    va_start(a, f), vsnprintf(last_log, sizeof last_log, f, a), va_end(a);
    if (!logs++) strcpy(first_log, last_log);
}

// A shader is a number: the first two bytes of its id, whose third says what becomes of it.
enum { FINE = 0, UNTRANSLATED = 1, HOPELESS = 2 };
struct GfxShader { uint8_t id[32]; };
static GfxShader shader[3000];
static int32_t loads[3000], cels[3000], asks[3000], translated, failures, limit_now, limits[8], n_limits, now, most_now, slow, opened;
static const char *folder = "cache";
static uint8_t (*stored)[32];
static size_t n_stored;
static int number(const uint8_t *id) { return id[0] | id[1] << 8; }
static void name(uint8_t id[32], int n, int what) { memset(id, 0, 32), id[0] = (uint8_t)n, id[1] = (uint8_t)(n >> 8), id[2] = (uint8_t)what; }
static const GfxShader *make(const uint8_t *id) {
    if (id[2]) plat_inc32(id[2] == HOPELESS ? &failures : &translated);
    int n = number(id);
    return id[2] == HOPELESS ? NULL : (memcpy(shader[n].id, id, 32), &shader[n]);
}
static void enter(void) {
    CHECK(opened && limit_now > 0);
    for (int32_t n = plat_inc32(&now), m = most_now; n > m && !__atomic_compare_exchange_n(&most_now, &m, n, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED);) {}
    if (slow) plat_sleep_ms((uint32_t)slow);
    __atomic_sub_fetch(&now, 1, __ATOMIC_RELAXED);
}
void gfx_shader_open(void) { opened = 1; }
const char *gfxst_dir(void) { return folder; }
void gfxtr_limit(int n) { limit_now = n, limits[n_limits++ & 7] = n; }
void gfx_shader_counts(uint64_t *keys, uint64_t *n) { *keys = 1, *n = (uint64_t)translated; }
uint64_t gfx_shader_failures(void) { return (uint64_t)failures; }
const uint8_t *gfx_shader_input_id(const GfxShader *s) { return s->id; }
const GfxShader *gfx_shader_load_input(const uint8_t id[32], int xlate) { CHECK(xlate == 1), enter(), plat_inc32(&loads[number(id)]); return make(id); }
const GfxShader *gfx_shader_cel_off(const GfxShader *s) { plat_inc32(&cels[number(s->id)]); return NULL; }
void gfxpr_key(const uint8_t id[32], uint8_t key[32]) { memcpy(key, id, 32), key[31] = 0x77; }
int gfxst_has(int kind, const uint8_t key[32]) { CHECK(kind == GFXST_SPIRV && key[31] == 0x77); return key[2] == FINE; }
uint8_t (*gfxst_names(int kind, size_t *n))[32] {
    CHECK(kind == GFXST_INPUTS);
    uint8_t (*all)[32] = malloc(n_stored * 32 + 1);
    memcpy(all, stored, n_stored * 32), *n = n_stored;
    return all;
}
static uint64_t (*count)(void *), count_total;
static void *count_of;
static char stages[9];
void lw_begin(LwStage s) { CHECK(s == LW_SHADERS), strcat(stages, "b"); }
void lw_count(LwStage s, uint64_t total, uint64_t (*done)(void *), void *ctx) { CHECK(s == LW_SHADERS && done(ctx) == 0), count = done, count_of = ctx, count_total = total, strcat(stages, "c"); }
void lw_count_end(LwStage s) { CHECK(s == LW_SHADERS && count(count_of) == count_total), strcat(stages, "d"); }
void lw_end(LwStage s) { CHECK(s == LW_SHADERS), strcat(stages, "e"); }

// ---- lists

static const struct { int n, what, stage, priority; } *list;
static int list_n, unloaded, own, written_ok = 1;
static char asked_for[600];
static GfxWarmEnt written[100];
static size_t n_written;
static uint8_t control[4], code[9], c1[5];
int gfxmet_load(GfxMetList *l, const char *answers, const char *programs) {
    snprintf(asked_for, sizeof asked_for, "%s %s", answers, programs);
    return *l = (GfxMetList){.n = (size_t)list_n, .n_programs = 7}, list_n >= 0;
}
int gfxmet_load_own(GfxMetList *l) { return own ? gfxmet_load(l, "", "") : 0; }
int gfxmet_at(const GfxMetList *l, size_t i, GfxMet *m) {
    static uint8_t answers[100][GFXPR_ANSWERS];
    CHECK(!unloaded && i < l->n && i < 100);
    if (list[i].n < 0) return 0;
    answers[i][0] = (uint8_t)list[i].n, answers[i][1] = (uint8_t)list[i].what;
    *m = (GfxMet){.stage = (uint32_t)list[i].stage, .priority = (uint32_t)list[i].priority, .length = 9, .answers = answers[i], .control = control, .code = code, .c1 = c1};
    return 1;
}
void gfxmet_unload(GfxMetList *l) { (void)l, unloaded++; }
void gfxpr_unpack(const uint8_t in[GFXPR_ANSWERS], GfxShaderAnswers *a) { memset(a, 0, sizeof *a), a->tex_type[0] = in[0], a->tex_type[1] = in[1]; }
const GfxShader *gfx_shader_get(int stage, const uint8_t *ctl, const uint8_t *cd, uint64_t size, const uint8_t *k, const GfxShaderAnswers *a) {
    CHECK(ctl == control && cd == code && size == 9 && k == c1 && (stage == GFX_STAGE_VS || stage == GFX_STAGE_CS));
    enter(), plat_inc32(&asks[a->tex_type[0]]);
    uint8_t id[32];
    name(id, a->tex_type[0], a->tex_type[1]);
    return make(id);
}
int gfxmet_prepared_write(const char *dir, const GfxWarmEnt *e, size_t n) { return CHECK(!strcmp(dir, "some")), memcpy(written, e, n * sizeof *e), n_written = n, written_ok; }

static void clear(void) {
    memset(loads, 0, sizeof loads), memset(cels, 0, sizeof cels), memset(asks, 0, sizeof asks), memset(limits, 0, sizeof limits), memset(stages, 0, sizeof stages);
    translated = 1000, failures = 500, n_limits = most_now = logs = unloaded = opened = 0, *asked_for = 0;
}

int main(void) {
    static uint8_t all[2000][32], ids[600][32];
    static const GfxShader *out[601];
    stored = all, n_stored = 2000;
    for (int i = 0; i < 2000; i++) name(all[i], (i * 7) % 2000, (i * 7) % 2000 % 5 == 1 ? UNTRANSLATED : (i * 7) % 2000 % 50 == 3 ? HOPELESS : FINE);
    for (int i = 0; i < 600; i++) name(ids[i], i < 500 ? i * 3 : 2000 + i, i < 500 ? (i * 3 % 5 == 1 ? UNTRANSLATED : i * 3 % 50 == 3 ? HOPELESS : FINE) : FINE);

    for (int run = 0; run < 3; run++) {         // the start of a game
        step = 1 + run, clear();
        for (int i = 0; i < 601; i++) out[i] = (const GfxShader *)8;
        gfx_shader_prewarm(ids, 600, out, run == 0 ? 12 : run == 1 ? 1 : 0, run == 2 ? 0 : 5, run == 0);
        int missing = 0, others = 0, there = 0, made = 0;
        for (int i = 0; i < 600; i++) {
            int n = number(ids[i]);
            CHECK(loads[n] == 1 && out[i] == (ids[i][2] == HOPELESS ? NULL : &shader[n]) && cels[n] == (run == 0 && out[i]));
            missing += !out[i], made += ids[i][2] == UNTRANSLATED;
        }
        CHECK(out[600] == (const GfxShader *)8);
        for (int i = 0; i < 2000; i++) {
            int n = number(all[i]), named = n % 3 == 0 && n < 1500;
            if (named) continue;
            others++, there += all[i][2] == FINE, made += all[i][2] == UNTRANSLATED;
            CHECK(loads[n] == (all[i][2] != FINE) && !cels[n]);
        }
        CHECK(count_total == 600 + (uint64_t)others && !strcmp(stages, "bcde") && n_limits == 2 && limits[0] == (run == 2 ? 1 : 5) && limits[1] == 0);
        char want[300];
        snprintf(want, sizeof want, "gfx_shader: prewarm: 600 shaders of the stored pipelines (%d not to be had), %d others (%d were there); %d translated, %d failed", missing, others, there, made, failures - 500);
        CHECK(!strncmp(last_log, want, strlen(want)) && missing && made && failures > 500);
    }
    step = 4, clear(), n_stored = 0, slow = 150;
    gfx_shader_prewarm(ids, 200, out, 200, 5, 0), CHECK(most_now > 40 && most_now <= 64);       // no more than there is room for
    clear(), gfx_shader_prewarm(ids, 40, out, 3, 5, 0), CHECK(most_now == 3);
    clear(), gfx_shader_prewarm(ids, 0, out, 3, 5, 0), CHECK(!strcmp(stages, "bcde") && !count_total);
    slow = 900, clear(), gfx_shader_prewarm(ids, 3, out, 1, 5, 0), CHECK(logs >= 2 && first_log[21] >= '1' && first_log[21] <= '2' && !strncmp(first_log + 22, " of 3 shaders, ", 15)), slow = 0;
    folder = "", clear(), out[0] = out[1] = (const GfxShader *)8, gfx_shader_prewarm(ids, 1, out, 3, 5, 0), CHECK(!out[0] && out[1] && !loads[0] && !*stages && !n_limits);

    step = 5;                                   // what was met in play
    static const __typeof__(*list) some[] = {{5, 1, GFX_STAGE_VS, 1}, {6, 2, GFX_STAGE_VS, 0}, {5, 1, GFX_STAGE_VS, 0}, {-1, 0, 0, 0}, {7, 0, GFX_STAGE_CS, 0}, {8, 1, GFX_STAGE_VS, 9}, {-1, 0, 0, 0}, {9, 0, GFX_STAGE_CS, 2}, {-1, 0, 0, 0}};
    list = some, list_n = 9;
    clear(), gfx_shader_prepare_recorded(4, 3), CHECK(!unloaded && !asks[5] && logs == 1 && !strstr(last_log, "programs"));
    own = 1, opened = 1, clear(), opened = 1, gfx_shader_prepare_recorded(4, 3);
    CHECK(unloaded == 1 && asks[5] == 2 && asks[6] == 1 && asks[7] == 1 && asks[8] == 1 && asks[9] == 1 && n_limits == 2 && limits[0] == 3 && !limits[1]);
    static const char done[] = "gfx_shader: prepare: 9 shaders of 7 programs: 3 translated, 1 failed, 3 without their program; ";
    CHECK(!strncmp(last_log, done, strlen(done)));

    step = 6;                                   // an installer's list
    clear(), opened = 1, freopen("NUL", "w", stderr), CHECK(gfx_shader_prepare_seed("some", 1, 3) == 0 && !strcmp(asked_for, "some/seed-answers.bin some/seed-programs.bin") && unloaded == 1);
    static const struct { int n, stage, prio; } want[] = {{5, GFX_STAGE_VS, 1}, {7, GFX_STAGE_CS, 0}, {8, GFX_STAGE_VS, 2}, {9, GFX_STAGE_CS, 2}};
    CHECK(n_written == 4 && !strncmp(last_log, done, strlen(done)));
    for (int i = 0; i < 4; i++) CHECK(number(written[i].iid) == want[i].n && written[i].stage == want[i].stage && written[i].prio == want[i].prio);
    written_ok = 0, clear(), opened = 1, CHECK(gfx_shader_prepare_seed("some", 4, 3) == 1);
    list_n = -1, clear(), CHECK(gfx_shader_prepare_seed("some", 4, 3) == 1 && !logs && !n_limits);
    printf("ok\n"), fflush(stdout);
    plat_exit(0);
}
