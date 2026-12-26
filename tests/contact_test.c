// Test of runtime/vk_contact.c on a pretended GPU: after which passes the march comes and with what, frame by frame, what is
// forgotten in time, and what is recorded for it.
//   contact_test [random <seed>] [trace]
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "contact_shadow_spv.h"
#include "host.h"
#include "vk_exec.h"
#include "vk_pass.h"
#include "vk_prof.h"
#ifdef CONTACT_SRC   // another file in place of runtime/vk_contact.c
#include CONTACT_SRC
#endif

#define CHECK(c, ...) ((c) ? (void)0 : wrong(__LINE__, __VA_ARGS__))
static uint32_t seed = 1;
static uint32_t rnd(uint32_t n) { seed = seed * 1664525u + 1013904223u; return (seed >> 8) % n; }
static char said[1 << 14];
static size_t said_n;
static _Noreturn void wrong(int line, const char *f, ...) {
    va_list a;
    va_start(a, f);
    printf("line %d: ", line), vprintf(f, a), printf("\n%s", said);
    va_end(a);
    exit(1);
}
void rt_log(const char *f, ...) {
    va_list a;
    va_start(a, f);
    if (said_n > sizeof said - 2048) said_n = 0;
    said_n += (size_t)vsnprintf(said + said_n, 1536, f, a);
    va_end(a);
    said[said_n++] = '\n', said[said_n] = 0;
}
static VkCtx ctx;
VkCtx *vk_ctx(void) { return &ctx; }
static int strength = 80;
static unsigned version = 1;
static const char *debug;
int cfg_int(const char *n) { CHECK(!strcmp(n, "TOTK_CONTACT_SHADOWS"), "asked for %s", n); return strength; }
const char *cfg_get(const char *n) { CHECK(!strcmp(n, "TOTK_CONTACT_DEBUG"), "asked for %s", n); return debug; }
unsigned cfg_version(void) { return version; }
GfxStats gfx_counters;
#include "fake_vulkan.h"

// ---- the game's passes. An image is known by its number.
enum { IMAGES = 40, WIDE = 1921, HIGH = 1081 };
static VkTexImage imgs[IMAGES];
static char texs[IMAGES];
static int gone = -1;   // this one's record is freed: only its texture may be asked for
static VkExecTarget target(int n) { return (VkExecTarget){.tex = (const tex_t *)&texs[n], .image = (VkImage)(uintptr_t)(FAKE_MOST + n), .img = &imgs[n], .width = WIDE, .height = HIGH, .samples = 1, .layers = 1}; }
static int number(const VkExecTarget *t) { return t->img ? (int)(t->img - imgs) : 0; }
static enum { OTHER, GBUFFER, LIGHTING, COMPOSITE, CUBE } kind;
static VkPassGbuf gbuf;
static VkExec ex;
static float camera[2][0x940 / 4];
int vk_pass_gbuffer(const VkExec *e, VkPassGbuf *g) { CHECK(e == &ex, "pass"); *g = kind == GBUFFER ? gbuf : (VkPassGbuf){0}; return kind == GBUFFER; }
int vk_pass_is_enclosure(const VkExec *e) { (void)e; return kind == CUBE; }
int vk_pass_is_lighting(const VkExec *e, const VkExecTarget *s) { (void)e; return s->image && kind == LIGHTING; }
int vk_pass_is_composite(const VkExec *e, const VkExecTarget *s) { return s->image && kind == COMPOSITE && s->image == e->color[1].image; }
float vk_depth_near(float n) { return n * 0.5f; }
const VkTexImage *vk_texture_get(const tex_t *t) { const int n = (int)((const char *)t - texs); CHECK(n > 0 && n < IMAGES, "a texture"); return n == gone ? NULL : &imgs[n]; }
static VkImageView views[IMAGES][6];
static int no_view = -1;
VkImageView vk_exec_target_view(const VkTexImage *t, VkFormat f, VkImageViewType vt, uint32_t aspect, uint32_t level, uint32_t layer, uint32_t layers, int blocks) {
    const int n = (int)(t - imgs);
    CHECK(n > 0 && n < IMAGES && n != gone && vt == VK_IMAGE_VIEW_TYPE_2D && aspect == VK_IMAGE_ASPECT_COLOR_BIT && !level && layers == 1 && !blocks && layer < 6, "a view of image %d, layer %u", n, layer);
    if (n == no_view) return VK_NULL_HANDLE;
    if (views[n][layer]) return views[n][layer];
    const VkImageViewCreateInfo vi = {.image = (VkImage)(uintptr_t)(FAKE_MOST + n), .format = f, .components.a = layer * 100};
    fake_step--;
    vkCreateImageView(ctx.device, &vi, NULL, &views[n][layer]);
    return views[n][layer];
}
VkImageView vk_scene_normal_view(const VkExecTarget *n, const VkExecTarget *s) { return n->img && s->img ? vk_exec_target_view(n->img, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0) : VK_NULL_HANDLE; }
static int fresh_binds, written, spans;
void vk_exec_barrier(VkExec *e) {   // everything before is finished and seen
    CHECK(e == &ex, "barrier");
    for (int i = FAKE_MOST; i < FAKE_MOST + IMAGES; i++) fake_img[i].layout = VK_IMAGE_LAYOUT_GENERAL, fake_img[i].used = 0, fake_img[i].wrote = 0, fake_img[i].ready = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, fake_img[i].sees = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    note("barrier of the replay\n");
}
void vk_exec_draw_new_cb(VkExec *e) { (void)e, fresh_binds++; }
void vk_texture_storage_written(const VkTexImage *t) { written = (int)(t - imgs); }
VkProfSpan vk_prof_begin(VkCommandBuffer cb, VkProfScope s) { (void)cb; CHECK(s == PROF_CONTACT, "scope"); spans++; return (VkProfSpan){0}; }
void vk_prof_end(VkCommandBuffer cb, const VkProfSpan *s, uint32_t n) { (void)cb, (void)s, (void)n; spans--; }
static void fake_dispatched(uint32_t x, uint32_t y, uint32_t z) { CHECK(x == (WIDE + 7) / 8 && y == (HIGH + 7) / 8 && z == 1 && spans == 1, "%u x %u groups", x, y); }

// The parameters, whichever way they are laid out.
typedef struct { float sx, sy, near, far, sun[3], strength; int w, h, show, up, normals; } Told;
static Told told(const void *v) {
    const float *f = v;
#ifdef CONTACT_SRC
    CHECK(f[7] == 0.6f && f[10] == 1 / f[8] && f[11] == 1 / f[9], "constants");
    return (Told){f[0], f[1], f[16], f[2], {f[4], f[5], f[6]}, f[3], (int)f[8], (int)f[9], (int)f[12], f[14] == 1, f[15] == 1};
#else
    const int *i = v;
    return (Told){f[0], f[1], f[2], f[3], {f[4], f[5], f[6]}, f[7], i[8], i[9], i[10], i[11] & 1, i[11] >> 1};
#endif
}

static VkExecJob job;
static int pass(int k, int from) {   // a pass of kind k begins, its images from number `from` on; 1: the march is due first
    kind = k;
    ex.color[0] = target(from), ex.color[1] = target(1);
    memset(&job, 0x55, sizeof job);
    return vk_contact_plan(&ex, 1, &job);
}
static int dispatch(void) { memset(&job, 0x55, sizeof job); return vk_contact_plan(&ex, 0, &job); }
static void g_buffer(int scene, int depth, int normal) {
    static VkExecTarget t[3];
    t[0] = target(scene), t[1] = target(depth), t[2] = target(normal);
    gbuf = (VkPassGbuf){.scene = scene ? &t[0] : NULL, .lin_depth = depth ? &t[1] : NULL, .normal = normal ? &t[2] : NULL};
    CHECK(!pass(GBUFFER, scene), "a march before a G-buffer");
}
static void start(void) {
    strength = 0, version++, dispatch();
    strength = 80, version++;
    memset(camera, 0, sizeof camera), memset(&ex, 0, sizeof ex);
    for (int i = 1; i < IMAGES; i++) imgs[i] = (VkTexImage){.image = (VkImage)(uintptr_t)(FAKE_MOST + i), .usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT};
    for (int c = 0; c < 2; c++) {
        float *u = camera[c];
        u[28] = 1.5f + (float)c, u[33] = 2.5f, u[56] = 0.25f, u[57] = 8000, u[176] = 3, u[177] = -4, u[178] = 12;
    }
    ex.ubo[1][1] = (p_bind_buf){.stage = 1, .index = 1, .addr = (uint64_t)(uintptr_t)camera[0], .size = 0x940}, ex.cb = (VkCommandBuffer)8;
    gfx_counters.frames += 100, gone = no_view = -1;
}
static int whole(void) { g_buffer(1, 2, 3); CHECK(!pass(LIGHTING, 4) && !pass(COMPOSITE, 1), "a march too soon"); return pass(OTHER, 9); }

static void plans(void) {
    start();
    CHECK(whole() && number(&job.scene) == 1 && number(&job.depth) == 2 && number(&job.normal) == 3 && number(&job.sun) == 4 && !number(&job.encl), "images %d %d %d %d %d", number(&job.scene), number(&job.depth), number(&job.normal), number(&job.sun), number(&job.encl));
    const Told p = told(job.pc);
    CHECK(p.sx == 1.5f && p.sy == 2.5f && p.far == 8000 && p.w == WIDE && p.h == HIGH && p.strength == 0.8f && fabsf(p.sun[0] + 3 / 13.0f) < 1e-6f && fabsf(p.sun[1] - 4 / 13.0f) < 1e-6f && fabsf(p.sun[2] + 12 / 13.0f) < 1e-6f, "the camera");
    CHECK(!pass(OTHER, 9) && !dispatch(), "twice");
    start(), g_buffer(1, 2, 3), pass(LIGHTING, 4), pass(COMPOSITE, 1);
    CHECK(dispatch(), "before a dispatch or copy");
    // What may come between the composite and the march.
    start(), g_buffer(1, 2, 3), pass(LIGHTING, 4), pass(COMPOSITE, 1);
    CHECK(!pass(CUBE, 5) && !pass(LIGHTING, 6) && pass(OTHER, 9) && number(&job.encl) == 5 && number(&job.sun) == 6, "passes in between");
    start(), g_buffer(1, 2, 3), pass(LIGHTING, 4), pass(COMPOSITE, 1), g_buffer(1, 2, 3);
    CHECK(!pass(OTHER, 9), "a new G-buffer comes first");
    start(), pass(LIGHTING, 4);
    CHECK(!pass(COMPOSITE, 1) && !pass(OTHER, 9), "without a G-buffer");
    // A G-buffer that cannot be used is a pass like others.
    for (int i = 0; i < 4; i++) {
        start(), g_buffer(1, 2, 3), pass(LIGHTING, 4), pass(COMPOSITE, 1);
        VkExecTarget s = target(1), d = target(2);
        if (i == 2) s.img = NULL;
        if (i == 3) imgs[7].usage = VK_IMAGE_USAGE_SAMPLED_BIT, s.img = &imgs[7];
        gbuf = (VkPassGbuf){.scene = i == 0 ? NULL : &s, .lin_depth = i == 1 ? NULL : &d};
        CHECK(pass(GBUFFER, 1), "G-buffer without part %d", i);
    }
    // The lighting counts for its own frame and scene.
    start(), g_buffer(1, 2, 3), pass(LIGHTING, 4), g_buffer(1, 2, 0), pass(COMPOSITE, 1);
    CHECK(pass(OTHER, 9) && number(&job.sun) == 4 && !number(&job.normal), "a second G-buffer pass over the scene");
    start(), g_buffer(1, 2, 3), pass(LIGHTING, 4), g_buffer(1, 7, 3), pass(COMPOSITE, 1);
    CHECK(pass(OTHER, 9) && !number(&job.sun), "over another depth");
    start(), g_buffer(8, 2, 3), pass(LIGHTING, 4), g_buffer(1, 2, 3), pass(COMPOSITE, 1);
    CHECK(pass(OTHER, 9) && !number(&job.sun), "over another scene");
    start(), g_buffer(1, 2, 3), pass(LIGHTING, 4), gfx_counters.frames++, pass(COMPOSITE, 1);
    CHECK(pass(OTHER, 9) && !number(&job.sun), "the lighting of the frame before");
    start(), g_buffer(1, 2, 3), pass(LIGHTING, 4), gfx_counters.frames++, g_buffer(1, 2, 3), gfx_counters.frames--, pass(COMPOSITE, 1);
    CHECK(pass(OTHER, 9) && !number(&job.sun), "the lighting before the next frame's G-buffer");
    start(), whole(), g_buffer(1, 2, 3), pass(COMPOSITE, 1);
    CHECK(pass(OTHER, 9) && !number(&job.sun), "a lighting serves one march");
    // The cube may be older.
    start(), pass(CUBE, 5), gfx_counters.frames += 30;
    CHECK(whole() && number(&job.encl) == 5, "a cube of 30 frames ago");
    gfx_counters.frames++;
    CHECK(whole() && !number(&job.encl), "a cube of 31 frames ago");
    // Off, on, and between.
    start(), pass(CUBE, 5), g_buffer(1, 2, 3), pass(LIGHTING, 4), pass(COMPOSITE, 1), strength = 0, version++;
    CHECK(!pass(OTHER, 9), "off");
    strength = 50, version++;
    CHECK(!pass(OTHER, 9) && !pass(COMPOSITE, 1) && !pass(OTHER, 9), "what was seen before it was off");
    CHECK(whole() && told(job.pc).strength == 0.5f && !number(&job.encl), "on again");
    static const int percent[][2] = {{-4, 0}, {0, 0}, {1, 1}, {100, 100}, {170, 100}};
    for (int i = 0; i < 5; i++) strength = percent[i][0], version++, CHECK(vk_contact_strength() == percent[i][1], "strength %d", strength);
    strength = 7;
    CHECK(vk_contact_strength() == 100, "read again though nothing changed");
    // The camera block.
    start(), ex.ubo[1][1].size = 0x930;
    CHECK(!whole(), "no camera block");
    ex.ubo[1][1].size = 0x940, ex.ubo[1][1].addr = 0;
    CHECK(!whole(), "nothing bound");
    ex.ubo[1][1].addr = (uint64_t)(uintptr_t)camera[1], pass(OTHER, 9), ex.ubo[1][1].addr = 0;
    CHECK(whole() && told(job.pc).sx == 2.5f, "the camera block of an earlier pass");
    static const struct { int at; float v; int ok; } bad[] = {{28, 0, 0}, {28, NAN, 0}, {33, -1, 0}, {57, 1, 0}, {57, 1.5f, 1}, {56, 0, 1}};
    for (int i = 0; i < 6; i++) start(), camera[0][bad[i].at] = bad[i].v, CHECK(whole() == bad[i].ok, "camera value %d", i);
    start(), camera[0][176] = camera[0][177] = camera[0][178] = 0;
    CHECK(!whole(), "no sun");
}

static int march(void) {   // records the job: 1 when it did
    noted_n = 0, noted[0] = 0, fresh_binds = 0, written = 0;
    const uint32_t before = (uint32_t)ex.recorded;
    vk_contact_exec(&ex, &job);
    if (!noted_n) { CHECK(!fresh_binds && !written && ex.recorded == before, "traces of nothing"); return 0; }
    CHECK(fresh_binds == 1 && written == number(&job.scene) && ex.recorded == before + 6 && !spans, "what the replay is told");
    const char *last = strstr(noted, "dispatch");
    CHECK(!strncmp(noted, "barrier of the replay\n", 22) && last && strstr(last, "barrier 10000/10000 to 10000/18000\n"), "barriers:\n%s", noted);
    return 1;
}
static void args(int n0, int n1, int n2, int n3, int n4) {
    const int n[5] = {n0, n1, n2, n3, n4}, f[5] = {VK_FORMAT_R32_SFLOAT, VK_FORMAT_B10G11R11_UFLOAT_PACK32, VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R16_SFLOAT, VK_FORMAT_R8G8B8A8_UNORM};
    for (int i = 0; i < 5; i++) {
        char want[100];
        const int k = i > 2 && n[i] == n[0] ? 0 : i;   // the depth stands in for what there is not
        sprintf(want, "arg %d game%d view %d layout 1 sampler %d\n", i, n[i], f[k] * 16 + (k == 3 ? 200 : 0), i == 1 ? 0 : 2);
        CHECK(strstr(noted, want), "wanted %sin\n%s", want, noted);
    }
}
static void marches(void) {
    start(), pass(CUBE, 5);
    CHECK(whole() && march(), "a march");
    args(2, 1, 4, 5, 3);
    Told p = told(pushed);
    CHECK(p.near == 0.125f && p.far == 8000 && p.sx == 1.5f && p.w == WIDE && p.up && p.normals && !p.show, "parameters");
    CHECK(strstr(said, "contact shadows on, strength 80%\n") && strstr(said, "on a 1921x1081 scene, sun toward -0.231 0.308 -0.923 (view space), far 8000; sunlit") && strstr(said, "enclosure cube found"), "what the log says");
    said_n = 0, said[0] = 0;
    CHECK(whole() && march() && !said_n, "the log says it once");
    job.normal = (VkExecTarget){0}, job.encl = (VkExecTarget){0};
    CHECK(march(), "without normals and cube");
    args(2, 1, 4, 2, 2), p = told(pushed);
    CHECK(!p.up && !p.normals, "says it has them");
    whole(), no_view = 1;
    CHECK(!march(), "no view of the scene");
    no_view = 2;
    CHECK(!march() && !said_n, "no view of the depth");
    no_view = -1;
    CHECK(march() && march(), "views again");
    job.sun = (VkExecTarget){0};
    CHECK(!march() && !march() && strstr(said, "no sun visibility after 5 frames"), "without the lighting");
    whole();
    CHECK(march() && strstr(said, "back after 2 frames"), "the lighting is back");
#ifndef CONTACT_SRC
    start(), pass(CUBE, 5), whole(), gone = 5;
    CHECK(march() && !told(pushed).up, "the cube is gone");
    gone = -1;
#endif
    vk_contact_release();
    static const struct { const char *s; int show; const char *says; } shows[] = {{"1", 1, "80% (debug view)\n"}, {"2", 2, "sun visibility)\n"}, {"3", 3, "overhead cover)\n"}, {"0", 0, "80%\n"}};
    for (int i = 0; i < 4; i++) {
        start(), debug = shows[i].s, said_n = 0, said[0] = 0;
        CHECK(whole() && march() && told(pushed).show == shows[i].show && strstr(said, shows[i].says), "TOTK_CONTACT_DEBUG=%s", debug);
        vk_contact_release();
        CHECK(!pass(COMPOSITE, 1) && !pass(OTHER, 9), "remembers after the release");
    }
    debug = NULL;
    memset(views, 0, sizeof views);
#ifndef CONTACT_SRC
    const int live = fake_live;
    for (int i = 1; i <= 5; i++) {
        start(), whole(), fake_step = 0, fake_fail = i, said_n = 0;
        CHECK(!march() && !march() && strstr(said, "contact shadows off: their pipeline"), "failure %d", i);
        fake_fail = 0, vk_contact_release();
        CHECK(fake_live == live, "failure %d leaves %d things", i, fake_live - live);
    }
#endif
    vk_contact_release();
}

static void many(int trace) {
    start();
    for (int i = 0; i < 3000; i++) {
        int due = 0;
        switch (rnd(12)) {
        case 0: gfx_counters.frames += rnd(6) ? 1 : rnd(40); break;
        case 1: if (rnd(9) == 0) strength = (int)rnd(130) - 20, version++; break;
        case 2: g_buffer(1 + (int)rnd(2) * 10, 2 + (int)rnd(6) / 5 * 10, rnd(4) ? 3 : 0); break;
        case 3: g_buffer(1, 2, 3); break;
        case 4: due = pass(LIGHTING, 4 + (int)rnd(3)); break;
        case 5: case 6: due = pass(COMPOSITE, 1); break;
        case 7: due = pass(CUBE, 20 + (int)rnd(3)); break;
        case 8: due = dispatch(); break;
        case 9: ex.ubo[1][1].addr = rnd(3) ? (uint64_t)(uintptr_t)camera[rnd(2)] : 0; break;
        case 10: camera[rnd(2)][176 + rnd(3)] = (float)rnd(100) - 50; break;
        default: due = pass(OTHER, 30);
        }
        if (!due) continue;
        const int did = march();
        if (!trace) continue;
        const Told a = told(job.pc), b = did ? told(pushed) : a;
        printf("%d: %d %d %d %d %d %g %g %g %g %g %g march %d", i, number(&job.scene), number(&job.depth), number(&job.normal), number(&job.sun), number(&job.encl), a.sx, a.sy, a.far, a.sun[0], a.sun[1], a.sun[2], did);
        if (did) printf(" %g %g %g %d %d %d %g\n%s", b.near, b.far, b.sun[2], b.w, b.up, b.normals, b.strength, strstr(noted, "arg"));
        printf("\n");
    }
    vk_contact_release();
}

int main(int n, char **v) {
    const int trace = !strcmp(v[n - 1], "trace");
    ctx.device = (VkDevice)(uintptr_t)0x100;
    if (n > 2 && !strcmp(v[1], "random")) return seed = (uint32_t)atoi(v[2]) * 2654435761u, many(trace), 0;
    vk_contact_release();
    plans(), marches();
}
