// Runs runtime/vk_drawstate.c and vk_streams.c without a GPU: random state writes, vertex ranges, command buffers and
// memory moves. A command buffer model keeps what the commands set, and at every draw that must be what the bound state
// gives from scratch. Compile with a runtime file's flags:
// clang <flags> tests/drawstate_test.c runtime/vk_drawstate.c runtime/vk_streams.c -o t && ./t
#include "vk_drawstate.h"
#include "vk_streams.h"
#include "host.h"
#include "memx.h"
#include "vk_dlaa.h"
#include "vk_rec.h"
#include "vk_views.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { printf("line %d, step %d: %s\n", __LINE__, step, #c); fflush(stdout); _Exit(1); } } while (0)
enum { STEPS = 600000, KNOWN = 1 << 16 };
static int step;
static uint64_t seed = 88172645463325252ull;
static uint32_t rnd(uint32_t n) { seed ^= seed << 13, seed ^= seed >> 7, seed ^= seed << 17; return (uint32_t)(seed >> 20) % n; }
static uint64_t mix(uint64_t a, uint64_t b) { a = (a ^ b) * 0x9E3779B97F4A7C15ull; return a ^ a >> 29; }
static uint64_t of(const void *p, size_t n) {
    uint64_t h = n, w;
    for (size_t i = 0; i < n; i += 8) w = 0, memcpy(&w, (const uint8_t *)p + i, n - i < 8 ? n - i : 8), h = mix(h, w);
    return h;
}

void rt_log(const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); puts(""); va_end(a); }
void rt_fatal(const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); puts(" (fatal)"); fflush(stdout); _Exit(2); }
int vk_memx_mode = 1, vk_mem_counting, vk_mem_census_on;
void vk_memx_bad(const char *f, int l, size_t n) { (void)f, (void)l, (void)n; }
void vk_mem_bound_note(void *p) { (void)p; }
VkvNothing vkv_nothing = {.buf = (VkBuffer)7};

// ---- the command buffer
static struct {
    VkPipeline pipe[2];
    uint64_t dynamic;               // of the state last set
    int dynamic_ok;
    VkStreamSet s;
    uint32_t set;
    float bias[3], blend[4];
    VkViewport vp;
    VkRect2D sc;
    uint32_t st[2][3];
} cb;
static uint64_t commands, looks, makes;
static int fixed_strides;

#define CMD(name, ...) VKAPI_ATTR void VKAPI_CALL name(VkCommandBuffer c, __VA_ARGS__)
CMD(vkCmdBindPipeline, VkPipelineBindPoint bp, VkPipeline p) { (void)c, commands++, cb.pipe[bp == VK_PIPELINE_BIND_POINT_COMPUTE] = p; }
CMD(vkCmdBindVertexBuffers2, uint32_t lo, uint32_t n, const VkBuffer *b, const VkDeviceSize *o, const VkDeviceSize *z, const VkDeviceSize *t) {
    (void)c, commands++;
    CHECK(n && lo + n <= VST_N && !!t == fixed_strides);
    for (uint32_t i = 0; i < n; i++) {
        cb.s.buffer[lo + i] = b[i], cb.s.offset[lo + i] = o[i], cb.s.size[lo + i] = z[i], cb.set |= 1u << (lo + i);
        if (t) cb.s.stride[lo + i] = t[i];
    }
}
CMD(vkCmdSetViewportWithCount, uint32_t n, const VkViewport *v) { (void)c, (void)n, cb.vp = *v; }
CMD(vkCmdSetScissorWithCount, uint32_t n, const VkRect2D *r) { (void)c, (void)n, cb.sc = *r; }
CMD(vkCmdSetDepthBias, float u, float k, float f) { (void)c, cb.bias[0] = u, cb.bias[1] = k, cb.bias[2] = f; }
CMD(vkCmdSetBlendConstants, const float b[4]) { (void)c, memcpy(cb.blend, b, sizeof cb.blend); }
static void face(VkStencilFaceFlags f, int k, uint32_t v) {
    if (f & VK_STENCIL_FACE_FRONT_BIT) cb.st[0][k] = v;
    if (f & VK_STENCIL_FACE_BACK_BIT) cb.st[1][k] = v;
}
CMD(vkCmdSetStencilCompareMask, VkStencilFaceFlags f, uint32_t v) { (void)c, face(f, 0, v); }
CMD(vkCmdSetStencilWriteMask, VkStencilFaceFlags f, uint32_t v) { (void)c, face(f, 1, v); }
CMD(vkCmdSetStencilReference, VkStencilFaceFlags f, uint32_t v) { (void)c, face(f, 2, v); }

// ---- the pipelines
struct VkVtxIn { uint64_t of; };
static struct { VkPipeState s; VkPipeInfo info; int used; } known[KNOWN];
static uint32_t reads_of(const VkPipeState *s) { return ((uint32_t)of(s->vattr, sizeof s->vattr) & 0x3f7) | 1u << VK_PIPE_ZERO_BINDING; }
static uint64_t input_of(const VkPipeState *s) { return mix(mix((uint64_t)(uintptr_t)s->vs, of(s->vattr, sizeof s->vattr)), of(s->vstream, sizeof s->vstream)); }
uint32_t vk_pipeline_set_dynamic_delta(VkCommandBuffer c, const VkPipeState *s, int valid, VkVtxIn **vi, uint32_t *n) {
    (void)c;
    uint64_t now = of(s, sizeof *s);
    CHECK(!valid || cb.dynamic_ok);
    if (!*vi) *vi = malloc(sizeof **vi), (*vi)->of = input_of(s);
    CHECK((*vi)->of == input_of(s));
    *n = !valid || now != cb.dynamic, commands += *n;
    cb.dynamic = now, cb.dynamic_ok = 1;
    return reads_of(s);
}
int vk_pipeline_vertex_input_dynamic(void) { return !fixed_strides; }
int vk_pipeline_volume_bias(const VkPipeState *s) { return (int)(s->ds.df % 3) - 1; }
static const VkPipeInfo *pipeline_of(const VkPipeState *s) {
    uint32_t i = (uint32_t)(of(s, sizeof *s) % KNOWN);
    while (known[i].used && memcmp(&known[i].s, s, sizeof *s)) i = (i + 1) % KNOWN;
    if (!known[i].used) known[i].used = 1, known[i].s = *s, known[i].info.pipeline = (VkPipeline)(uintptr_t)(1000 + ++makes * 2);
    return &known[i].info;
}

// ---- the memory
static uint64_t gen = 1;
static int restless;                // a lookup moves the memory this often, in 1000
uint64_t vk_mem_gen(void) { return gen; }
static VkMemSpan span_of(uint64_t a) {
    uint64_t h = mix(gen, a >> 12);
    return (VkMemSpan){.buffer = (VkBuffer)(uintptr_t)(16 + h % 1024), .offset = a & 0xfff, .avail = 4096 + h % 5000, .cls = 1};
}
static int backed(uint64_t a) { return a % 11 != 0; }
int vk_mem_resolve(uint64_t a, uint64_t n, VkMemSpan *o) {
    (void)n, looks++;
    if (!backed(a)) return 0;
    *o = span_of(a);
    if ((int)rnd(1000) < restless) gen++;
    return 1;
}
int vk_mirror_on, vk_ahead_on;
void vk_mem_use(VkMemSpan *s, uint64_t n) { (void)s, (void)n; }
void vk_mem_count_add(int cls, int use, uint64_t bytes) {}
void vk_ahead_span(const VkMemSpan *s, uint64_t a, uint64_t n, int use) { (void)s, (void)a, (void)n, (void)use; }

static float jitter;
void vk_dlaa_viewport(VkExec *ex, VkViewport *v) { (void)ex, v->x += jitter; }
VkRect2D vk_exec_scissor(const VkExec *ex) { return (VkRect2D){{ex->scissor.x, ex->scissor.y}, {10, 10}}; }

// ---- the run
static VkExec *ex;
static VkPipeState objects[24];     // what the game's state objects hold: few, so that states come back
static uint64_t address[40];
static void touch(void *to, const void *from, size_t n) { if (memcmp(to, from, n)) memcpy(to, from, n), ex->pipe_gen++; }
static void new_cb(VkDrawState *d, VkStreams *v) {
    memset(&cb, 0xee, sizeof cb), cb.set = 0, cb.dynamic_ok = 0, cb.pipe[0] = cb.pipe[1] = VK_NULL_HANDLE;
    ex->dirty = VK_EXEC_DIRTY_ALL;
    vk_exec_dirty_all(ex);
    vkd_forget(d), vst_forget(v);
}

static void change(void) {
    const VkPipeState *o = &objects[rnd(24)];
    switch (rnd(12)) {
    case 0: touch(&ex->pipe.ds, &o->ds, sizeof o->ds); break;
    case 1: touch(&ex->pipe.poly, &o->poly, sizeof o->poly); break;
    case 2: touch(&ex->pipe.blend[0], &o->blend[0], sizeof o->blend[0]); break;
    case 3: touch(&ex->pipe.vattr, &o->vattr, sizeof o->vattr); break;
    case 4: touch(&ex->pipe.vstream, &o->vstream, sizeof o->vstream); break;
    case 5: ex->has_vp = rnd(9) != 0, ex->pass_scale = 1 + (int)rnd(2), ex->vp[0][0] = (float)rnd(3), ex->vp[0][2] = (float)rnd(900), ex->dirty |= VK_EXEC_DIRTY_VIEWPORT; break;
    case 6: ex->poly_offset.units = (float)rnd(3), ex->dirty |= VK_EXEC_DIRTY_DEPTH_BIAS; break;
    case 7: ex->st_ref[rnd(2)] = rnd(200), ex->dirty |= VK_EXEC_DIRTY_STENCIL; break;
    case 8: ex->blend_color[rnd(4)] = (float)rnd(4), ex->dirty |= VK_EXEC_DIRTY_BLEND_CONST; break;
    default: {
        uint32_t i = rnd(16);
        NVNbufferRange r = {address[rnd(40)], rnd(5) ? 64 * rnd(200) : 0};
        if (memcmp(&ex->vbuf[i], &r, sizeof r)) ex->vbuf[i] = r, ex->dirt.vbuf |= 1u << i;
    }
    }
}

static void right_streams(const VkStreams *v, uint32_t reads, uint64_t before) {
    CHECK(cb.set == VK_PIPE_ALL_BINDINGS);
    CHECK(!memcmp(cb.s.buffer, vst_bound(v)->buffer, sizeof cb.s.buffer) && !memcmp(cb.s.size, vst_bound(v)->size, sizeof cb.s.size));
    if (before != gen) return;      // moved while the draw looked: the next one is right again
    for (int i = 0; i < VST_N; i++) {
        if (!(reads >> i & 1) || vst_lent(v) >> i & 1) continue;
        uint64_t a = i < 16 ? ex->vbuf[i].address : 0, n = i < 16 ? ex->vbuf[i].size : 0;
        VkMemSpan s = a && backed(a) ? span_of(a) : (VkMemSpan){.buffer = vkv_nothing.buf, .avail = VKV_ZEROS};
        if (!a || !backed(a)) n = 0;
        CHECK(cb.s.buffer[i] == s.buffer && cb.s.offset[i] == s.offset && cb.s.size[i] == (n && n < s.avail ? n : s.avail));
        if (fixed_strides && i < 16) CHECK(cb.s.stride[i] == ex->pipe.vstream[i].stride);
    }
}

static void run(int keep) {
    VkDrawState *d = vkd_new(keep);
    VkStreams *v = vst_new(keep);
    uint64_t drawn = 0, asked = 0;
    memset(ex, 0, sizeof *ex);
    ex->pipe = objects[0], ex->pass_w = 640, ex->pass_h = 360;
    new_cb(d, v);
    commands = looks = 0;
    for (step = 0; step < STEPS; step++) {
        if (!rnd(3000)) new_cb(d, v);
        if (!rnd(40000)) vkd_forget_pipelines(d);
        if (!rnd(700)) gen++;
        for (uint32_t n = rnd(4) ? 0 : 1 + rnd(3); n; n--) change();
        if (!rnd(500)) { vkd_record_compute(d, ex, (VkPipeline)99); CHECK(cb.pipe[1] == (VkPipeline)99); }
        static uint32_t vs, fb;
        if (!rnd(6)) vs = rnd(5);
        if (!rnd(60)) fb = rnd(3);
        VkdDraw w = {.vs = (const GfxShader *)(uintptr_t)(8 + vs * 8), .prim = 4, .feedback = (uint8_t)fb, .hold_alpha = !rnd(200)};
        VkPipeState want = ex->pipe;
        want.vs = w.vs, want.fs = NULL, want.prim = 4, want.prim_restart = 0, want.feedback = w.feedback, want.depth_minus_w = 0, want.y_flip = 1;
        if (w.hold_alpha) want.chmask.mask &= ~8u;
        const VkPipeState *s = vkd_state(d, ex, &w);
        CHECK(!memcmp(s, &want, sizeof want));
        VkPipeInfo *right = (VkPipeInfo *)pipeline_of(&want);
        if (!vkd_known(d)) {
            CHECK(!vkd_record(d, ex));
            asked++;
            if (!rnd(4)) continue;          // still building: the draw is left out
            vkd_found(d, right);
        }
        CHECK(vkd_known(d) == right);
        if (!rnd(5000)) right->pipeline = (VkPipeline)((uintptr_t)right->pipeline | 1);     // its optimised build
        CHECK(vkd_record(d, ex));
        CHECK(cb.pipe[0] == right->pipeline && cb.dynamic == of(&want, sizeof want));
        CHECK(!memcmp(vkd_recorded(d), &want, sizeof want) && vkd_streams(d) == reads_of(&want));
        if (!rnd(50)) jitter = (float)rnd(3) / 4, ex->dirty |= VK_EXEC_DIRTY_VIEWPORT;
        vkd_record_rest(d, ex);
        CHECK(!ex->dirty);
        VkViewport vp = vkd_viewport(ex);
        CHECK(!memcmp(&cb.vp, &vp, sizeof vp) && vp.height < 0 && vp.width >= 1 && vp.maxDepth == ex->depth_range[1]);
        int bias = vk_pipeline_volume_bias(&want);
        CHECK(cb.bias[0] == (bias ? (float)bias * VOLUME_BIAS_UNITS : ex->poly_offset.units));
        CHECK(!memcmp(cb.blend, ex->blend_color, sizeof cb.blend) && cb.st[0][2] == ex->st_ref[0] && cb.st[1][2] == ex->st_ref[1]);
        uint64_t before = gen;
        vst_bind(v, ex, vkd_streams(d));
        CHECK(!vst_lent(v));
        if (!rnd(30)) {
            int i = (int)rnd(16);
            vst_lend(v, ex, i, (VkBuffer)5, 256, 77);
            CHECK(vst_lent(v) == 1u << i && cb.s.buffer[i] == (VkBuffer)5 && cb.s.size[i] == 77);
        }
        right_streams(v, vkd_streams(d), before);
        memset(&ex->dirt, 0, sizeof ex->dirt);
        drawn++;
    }
    CHECK(!vkd_wrong(d) && !vst_wrong(v));
    printf("ok: keep %d%s: %llu draws, %llu pipelines asked for, %.2f stream lookups and %.2f commands a draw\n", keep, fixed_strides ? ", strides with the buffers" : "",
           (unsigned long long)drawn, (unsigned long long)asked, (double)looks / (double)drawn, (double)commands / (double)drawn);
}

int main(int argc, char **argv) {
    ex = calloc(1, sizeof *ex);
    for (int i = 0; i < 40; i++) address[i] = i ? 0x1000ull * (1 + rnd(400)) + 16 * rnd(256) : 0;
    for (int i = 0; i < 24; i++) {
        uint32_t pick = rnd(5);
        memset(&objects[i], 0, sizeof objects[i]);
        for (size_t k = 0; k < sizeof objects[i].vattr; k++) ((uint8_t *)objects[i].vattr)[k] = (uint8_t)(k * pick);
        objects[i].ds.df = rnd(3), objects[i].ds.dt = rnd(2), objects[i].poly.cull = rnd(4), objects[i].chmask.mask = 0xf;
        objects[i].blend[0].src_rgb = rnd(3), objects[i].vstream[rnd(4)].stride = 4 * (1 + rnd(4));
    }
    // one of 0-6, or all: how much is kept, strides with the buffers or not, memory that moves while a draw looks
    int only = argc > 1 ? atoi(argv[1]) : -1;
    for (int i = 0; i < 7; i++)
        if (only < 0 || only == i) fixed_strides = i & 1, restless = i >= 5 ? 3 : 0, run(i == 6 ? 1 : i / 2);
    return 0;
}
