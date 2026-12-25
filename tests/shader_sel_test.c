// Runs runtime/vk_shader_sel.c without a translator: programs ask about random slots, textures change behind their
// handles, and every answer is compared with the shader the bound state asks for, worked out from scratch.
// Compile with a runtime file's flags: clang <flags> tests/shader_sel_test.c runtime/vk_shader_sel.c -o t && ./t
#include "vk_shader_sel.h"
#include "cfg.h"
#include "host.h"
#include "platform/platform.h"
#include "vk_views.h"
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { printf("line %d: %s\n", __LINE__, #c); fflush(stdout); _Exit(1); } } while (0)
#define PROGRAMS 6000
#define IDS 64
#define STEPS 400000

void rt_log(const char *f, ...) { (void)f; }
void rt_fatal(const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); puts(" (fatal)"); fflush(stdout); _Exit(2); }
static const char *memo = "1";
const char *cfg_value(const char *n) { (void)n; return memo; }
int cfg_int(const char *n) { (void)n; return 4; }

// ---- textures: id 0 is never registered
static int8_t kind[IDS];           // -1: no texture
static uint64_t token[IDS];
static uint32_t gen = 1;
static int locks, moving = IDS;    // ids from here on resolve otherwise from op to op in a chunk
void vk_texture_lock(void) { __atomic_add_fetch(&locks, 1, __ATOMIC_RELAXED); }
void vk_texture_unlock(void) { __atomic_sub_fetch(&locks, 1, __ATOMIC_RELAXED); }
uint32_t vk_texture_slots_gen(void) { return gen; }
uint64_t vk_texture_slot_token(int id) { return token[id]; }
int vk_texture_slot_moves(int id) { return id >= moving; }
static VkTexImage img[IDS];
const VkTexImage *vk_texture_by_id_locked(int id, view_t *v, int *hv) { (void)v; CHECK(locks > 0); *hv = 0; return kind[id] < 0 ? NULL : &img[id]; }
int vkv_gfx_type(const VkTexImage *i, const view_t *v, int hv) { (void)v, (void)hv; return kind[i - img]; }
static uint8_t type_now(uint64_t h) { return h && kind[h & 0xfffff] > 0 ? (uint8_t)kind[h & 0xfffff] : 0; }

// ---- programs and their translations
typedef struct { uint8_t ctl[0x800]; uint32_t reads; int stage, n, fails; } Code;
static Code *code_of[PROGRAMS][3];
struct GfxShader { const Code *c; GfxShaderAnswers a; const struct GfxShader *next; int waits; GfxShaderRes ssbo; };
static const GfxShader *first[1 << 16];
static uint64_t looked, translations;
static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;

static const GfxShader *intern(const Code *c, const GfxShaderAnswers *in) {
    GfxShaderAnswers a = *in;
    for (int i = 0; i < 32; i++) if (!(c->reads >> i & 1)) a.tex_type[i] = a.img_type[i] = 0;
    uint64_t h = (uint64_t)(uintptr_t)c;
    for (size_t i = 0; i < sizeof a; i++) h = (h ^ ((uint8_t *)&a)[i]) * 0x100000001b3ull;
    const GfxShader **at = &first[h >> 48], *s;
    pthread_mutex_lock(&m);
    for (s = *at; s && (s->c != c || memcmp(&s->a, &a, sizeof a)); s = s->next) {}
    if (!s) {
        GfxShader *n = calloc(1, sizeof *n);
        *n = (GfxShader){c, a, *at, (int)(h >> 40 & 3), {.flags = (uint8_t)(h >> 30 & 1)}};
        *at = s = n, translations++;
    }
    pthread_mutex_unlock(&m);
    return s;
}
static int fails(const Code *c, const GfxShaderAnswers *a) { return c->fails && a->attr_type[0] + a->frag_out_type[0] == 1; }
static const GfxShader *get(int stage, const uint8_t *ctl, const GfxShaderAnswers *a) {
    const Code *c = (const Code *)ctl;
    CHECK(c->stage == stage);
    __atomic_add_fetch(&looked, 1, __ATOMIC_RELAXED);
    return fails(c, a) ? NULL : intern(c, a);
}
const GfxShader *gfx_shader_get(int st, const uint8_t *ctl, const uint8_t *code, uint64_t n, const uint8_t *c1, const GfxShaderAnswers *a) { (void)code, (void)n, (void)c1; return get(st, ctl, a); }
const GfxShader *gfx_shader_await(int st, const uint8_t *ctl, const uint8_t *code, uint64_t n, const GfxShaderAnswers *a) { (void)code, (void)n; const GfxShader *s = get(st, ctl, a); if (s) ((GfxShader *)s)->waits = 0; return s; }
const GfxShader *gfx_shader_get_async(int st, const uint8_t *ctl, const uint8_t *code, uint64_t n, const GfxShaderAnswers *a, int *pending) {
    (void)code, (void)n;
    const GfxShader *s = get(st, ctl, a);
    *pending = s && s->waits > 0;
    if (*pending) { ((GfxShader *)s)->waits--; return NULL; }
    return s;
}
int vk_pipeline_async_on(void) { return 1; }
uint32_t gfx_shader_slot_mask(const GfxShader *s) { return s->c->reads; }
static const GfxShaderRes some_tex[8];
int gfx_shader_resources(const GfxShader *s, int k, const GfxShaderRes **r) {
    if (k == GFX_RES_TEX) { *r = some_tex; return s->c->n; }
    if (k == GFX_RES_SSBO) { *r = &s->ssbo; return 1; }
    return 0;
}
void vk_pipeline_answers(const VkPipeState *s, GfxShaderAnswers *vs, GfxShaderAnswers *fs) {
    for (int i = 0; vs && i < 16; i++) { uint8_t b; memcpy(&b, &s->vattr[i], 1); vs->attr_type[i] = b % 3; }
    for (int i = 0; fs && i < 8; i++) fs->frag_out_type[i] = (uint8_t)(s->color_fmt[i] % 3);
}

static _Thread_local uint64_t x = 88172645463325252ull;
static uint32_t rnd(uint32_t n) { x ^= x << 13, x ^= x >> 7, x ^= x << 17; return (uint32_t)(x >> 24) % n; }

static void bind(VkExec *ex, int p) {
    static const prog_t some;
    ex->prog = &some, ex->prog_serial = p < 3 ? 0 : (uint64_t)p + 1;   // a few without a serial
    for (int i = 0; i < 3; i++) {
        const Code *c = code_of[p][i];
        ex->prog_st[i] = (p_prog_stage){c ? c->ctl : NULL, c ? c->ctl : NULL, 100 + (uint32_t)p, 7};
    }
}
static uint64_t handle(void) { return rnd(5) ? (uint64_t)rnd(16) << 20 | (1 + rnd(IDS - 1)) : 0; }

static const GfxShader *want(const VkExec *ex, int i, int last_frame) {   // NULL: none or it fails
    static const int nvn[] = {0, 1, 5};
    const Code *c = (const Code *)ex->prog_st[i].ctl;
    if (!c) return NULL;
    GfxShaderAnswers a;
    memset(&a, 0, sizeof a);
    if (i < 2) vk_pipeline_answers(&ex->pipe, i ? NULL : &a, i ? &a : NULL);
    else for (int k = 0; k < 3; k++) { uint32_t n; memcpy(&n, c->ctl + 0x748 + 4 * k, 4); a.local[k] = (uint16_t)(n ? n : 1); }
    for (int s = 0; s < 32; s++) a.tex_type[s] = type_now(ex->tex[nvn[i]][s]), a.img_type[s] = type_now(ex->img[nvn[i]][s]);
    a.mvprev = (uint8_t)last_frame;
    return fails(c, &a) ? NULL : intern(c, &a);
}

static int stop;
static void *ask_known(void *arg) {
    uint64_t found = 0;
    x += (uint64_t)(uintptr_t)arg;
    while (!__atomic_load_n(&stop, __ATOMIC_ACQUIRE)) {
        int p = 3 + (int)rnd(PROGRAMS - 3), i = (int)rnd(3);
        const GfxShader *s = NULL;
        if (!vks_known((uint64_t)p + 1, i == 2 ? 5 : i, &s)) continue;
        CHECK(s ? s->c == code_of[p][i] : !code_of[p][i] || code_of[p][i]->fails);   // none only if there is none
        found++;
    }
    CHECK(found);
    return NULL;
}
static VkExec shared_from;
static void *draw(void *arg) {   // one context per thread, the textures stay
    VkExec *ex = malloc(sizeof *ex);
    *ex = shared_from, ex->sel = NULL;
    x += (uint64_t)(uintptr_t)arg * 977;
    for (int s = 0; s < 150000; s++) {
        int p = (int)rnd(PROGRAMS);
        bind(ex, p);
        VksPair q;
        vks_pair(ex, &q);
        CHECK(!q.vs || q.vs->c == code_of[p][0]);
        CHECK(!q.fs || q.fs->c == code_of[p][1]);
    }
    vks_free(ex), free(ex);
    return NULL;
}

int main(int argc, char **argv) {
    if (argc > 1) memo = argv[1];
    for (int i = 0; i < IDS; i++) kind[i] = (int8_t)rnd(11), token[i] = i ? (uint64_t)i : 0;
    kind[0] = -1;
    for (int p = 0; p < PROGRAMS; p++)
        for (int i = 0; i < 3; i++) {
            if (i == 2 ? p % 7 : i == 1 ? !rnd(9) : !rnd(40)) continue;
            Code *c = code_of[p][i] = calloc(1, sizeof *c);
            for (int k = rnd(5); k-- > 0;) c->reads |= 1u << rnd(32);
            c->stage = i == 0 ? GFX_STAGE_VS : i == 1 ? GFX_STAGE_FS : GFX_STAGE_CS, c->n = (int)rnd(8), c->fails = !rnd(20);
            uint32_t n = rnd(9);
            memcpy(c->ctl + 0x748, &n, 4);
        }
    VkExec *e = calloc(2, sizeof *e);
    e[1].chunked = 1, moving = IDS - 6;
    for (int k = 0; k < 2; k++) bind(&e[k], 5);
    uint64_t kept = 0, waits = 0, none = 0;
    for (int s = 0; s < STEPS; s++) {
        VkExec *ex = &e[rnd(2)];
        for (int n = (int)rnd(3); n-- > 0;) {
            uint32_t w = rnd(100), st = (uint32_t[]){0, 1, 5}[rnd(3)];
            if (w < 30) bind(ex, (int)(rnd(4) ? rnd(40) : rnd(PROGRAMS)));
            else if (w < 60) ex->tex[st][rnd(32)] = handle(), ex->tex_serial++;
            else if (w < 65) ex->img[st][rnd(32)] = handle(), ex->tex_serial++;
            else if (w < 70) { uint8_t b = (uint8_t)rnd(9); memcpy(&ex->pipe.vattr[rnd(16)], &b, 1), ex->ans_ok &= (uint8_t)~1u; }
            else if (w < 75) ex->pipe.color_fmt[rnd(8)] = (int)rnd(9), ex->ans_ok &= (uint8_t)~2u;
            else if (w < 77) { int id = 1 + (int)rnd((uint32_t)moving - 1); kind[id] = (int8_t)((int)rnd(12) - 1), token[id] += 1000, gen++; }
            else if (w < 78) gen++;                                                  // a slot nobody here has
            else if (w < 80) { kind[moving + (int)rnd(6)] = (int8_t)(rnd(11)); for (int k = 0; k < 2; k++) e[k].pass_serial++; token[moving]++, token[moving + 1]++, token[moving + 2]++, token[moving + 3]++, token[moving + 4]++, token[moving + 5]++, gen++; }
            else if (w < 81 && ex->chunked) kind[moving + (int)rnd(6)] = (int8_t)(rnd(11)), ex->pass_serial++, e[0].tex_serial++,   // in a chunk no token tells
                                             memset(e[0].tex, 0, sizeof e[0].tex), memset(e[0].img, 0, sizeof e[0].img);
        }
        if (rnd(10)) {
            VksPair p;
            int same = vks_pair(ex, &p);
            kept += (uint64_t)same;
            CHECK(p.has_vs == !!ex->prog_st[0].ctl && p.has_fs == !!ex->prog_st[1].ctl);
            CHECK(!same || !(p.vs_wait || p.fs_wait));
            CHECK(p.vs_wait ? !p.vs : p.vs == want(ex, 0, 0));
            CHECK(p.fs_wait ? !p.fs : p.fs == want(ex, 1, 0));
            const GfxShader *kn;
            if (p.vs && vks_known(ex->prog_serial, 0, &kn)) CHECK(kn && kn->c == p.vs->c);
            waits += (uint64_t)(p.vs_wait + p.fs_wait);
            int present;
            if (p.vs_wait && rnd(2)) CHECK(vks_shader(ex, 0, VKS_AWAIT, 0, &present, NULL) == want(ex, 0, 0) && present);
            if (p.vs && (!p.has_fs || p.fs)) {
                const GfxShaderRes *r;
                CHECK(vks_writes(ex, p.vs, p.fs) == ((p.vs->ssbo.flags & 1) || (p.fs && p.fs->ssbo.flags & 1)));
                if (p.fs) CHECK(vks_textures(ex, p.fs, &r) == p.fs->c->n);
            }
        } else {
            int i = rnd(2) ? 2 : 0, present, pending, last = !i;
            const GfxShader *g = vks_shader(ex, i ? 5 : 0, i ? VKS_NOW : VKS_LATER, last, &present, &pending);
            CHECK(present == !!ex->prog_st[i].ctl && (!i || !pending));
            CHECK(pending ? !g : g == want(ex, i, last));
            none += !present;
        }
        CHECK(!locks);
        const uint8_t *code; uint32_t len, c1;
        CHECK(vks_code(ex, 1, &code, &len, &c1) == !!ex->prog_st[1].ctl);
    }
    CHECK(kept > STEPS / 8 && waits && none);
    uint64_t asked = looked;
    for (int round = 0; round < 8; round++) {        // the same programs again and again: known after the first rounds
        uint64_t before = looked;
        for (int p = 3; p < 1200; p++) {
            if ((code_of[p][0] && code_of[p][0]->fails) || (code_of[p][1] && code_of[p][1]->fails)) continue;
            VksPair q;
            bind(&e[0], p), vks_pair(&e[0], &q);
        }
        CHECK(round < 7 || looked - before < 60);    // but for the few a full set gave up
    }
    vks_free(&e[1]);
    shared_from = e[0];
    pthread_t d[3], k;
    pthread_create(&k, 0, ask_known, (void *)9);
    for (uintptr_t i = 0; i < 3; i++) pthread_create(&d[i], 0, draw, (void *)i);
    for (int i = 0; i < 3; i++) pthread_join(d[i], 0);
    __atomic_store_n(&stop, 1, __ATOMIC_RELEASE);
    pthread_join(k, 0);
    printf("ok: %d steps, %.0f%% the same as the draw before, %.0f%% of lookups reached the translator, %llu translations\n", STEPS,
           100.0 * kept / STEPS, 100.0 * asked / (STEPS * 1.9), (unsigned long long)translations);
    return 0;
}
