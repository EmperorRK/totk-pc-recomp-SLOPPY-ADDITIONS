// totk.exe --probe-vkexec: small recordings with known results through the whole Vulkan back end, as the game's front end
// would hand them over. Each part makes its own pools and textures, checks every byte or texel, and stops at the first
// thing that is wrong. At the end validation must have been silent, and the report of a lost device is tried, too.
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "gfx.h"
#include "host.h"
#include "nvn_api.h"
#include "nvn_tex.h"
#include "platform/platform.h"
#include "probe_census.h"
#include "vk.h"
#include "vk_exec.h"
#include "vk_transient.h"

void vk_exec_draw_shutdown(void);
void vk_exec_xfer_shutdown(void);
uint64_t vk_exec_split_set(int draws, int us);

#define KIB 1024u
#define SECOND 1000000000ull
#define LL(x) ((unsigned long long)(x))

static const GfxBackend *const gpu = &gfx_vulkan_backend;
static uint8_t *heap;                   // 16 MiB of guest memory; only one part runs at a time, so all begin at its start
static jmp_buf part_failed;
static char said[2048];                 // what a part has to tell

// ---- checks
__attribute__((format(printf, 2, 3))) static void need(int ok, const char *wrong, ...) {
    if (ok) return;
    va_list a;
    va_start(a, wrong);
    printf("probe-vkexec: FAILED: "), vprintf(wrong, a), printf("\n");
    va_end(a);
    longjmp(part_failed, 1);
}
__attribute__((format(printf, 1, 2))) static void tell(const char *text, ...) {
    va_list a;
    size_t n = strlen(said);
    va_start(a, text);
    vsnprintf(said + n, sizeof said - n, text, a);
    va_end(a);
}
static void same_bytes(const char *what, const void *is, const void *should, size_t n) {
    const uint8_t *a = is, *b = should;
    if (!memcmp(a, b, n)) return;
    for (size_t i = 0; i < n; i++) need(a[i] == b[i], "%s: byte %#zx is %02x, not %02x", what, i, a[i], b[i]);
}
static void all_bytes(const char *what, const uint8_t *is, uint8_t should, size_t n) {
    for (size_t i = 0; i < n; i++) need(is[i] == should, "%s: byte %#zx is %02x, not %02x", what, i, is[i], should);
}
static void fill(uint8_t *at, uint32_t seed, size_t n) { for (size_t i = 0; i < n; i++) at[i] = (uint8_t)(i * (2 * seed + 1) + (i >> 8) * 11 + seed); }

// ---- pools and textures
enum { CPU_POOL = 0x22, GPU_POOL = 0x189 };     // flags: the CPU sees it, uncached for the GPU; only the GPU, compressible
static uint32_t heap_used;
static void pool_new(pool_t *p, uint32_t flags, uint32_t size) {
    uint8_t *at = heap + heap_used;
    heap_used += size;
    *p = (pool_t){.magic = NVN_POOL_MAGIC, .flags = flags, .mem = flags == GPU_POOL ? (uint8_t *)(uintptr_t)RT_GPU_VA_BASE : at, .size = size, .game_mem = at};
    need(heap_used <= 16 << 20 && gpu->pool_init(p), "a pool of %u KiB with flags %#x is refused", size / KIB, flags);
}
static uint64_t addr(const void *p) { return (uint64_t)(uintptr_t)p; }

static void tex_new(tex_t *t, pool_t *pool, uint32_t off, uint32_t room, int format, int w, int h) {
    static uint64_t serial = 100;
    *t = (tex_t){.magic = NVN_TEX_MAGIC, .pool = pool, .pool_flags = (uint16_t)pool->flags, .off = off, .mem = pool->mem + off, .serial = ++serial};
    t->d.target = NVN_TEXTURE_TARGET_2D, t->d.format = format, t->d.width = w, t->d.height = h, t->d.depth = t->d.levels = 1;
    nvn_tex_layout(&t->d, &t->L);
    need(t->L.size <= room, "a texture of %dx%d takes %#llx bytes", w, h, LL(t->L.size));
}
static NVNcopyRegion all_of(const tex_t *t) { return (NVNcopyRegion){0, 0, 0, t->d.width, t->d.height, 1}; }
static void texels(const tex_t *t, void *out) {         // of 4 bytes
    const NVNcopyRegion r = all_of(t);
    gpu->read_texels(t, NULL, &r, out, t->d.width * 4, (int64_t)t->d.width * t->d.height * 4);
}
static uint32_t rgba8(const float c[4]) {
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) v |= (uint32_t)(c[i] * 255.0f + 0.5f) << (8 * i);
    return v;
}
static const float BLUISH[4] = {0.2f, 0.4f, 0.6f, 1.0f}, RED[4] = {1.0f, 0.0f, 0.0f, 1.0f};

// ---- recordings
typedef struct { _Alignas(8) uint8_t at[16 * KIB]; uint32_t n; } Ops;
static Ops ring[64], *rec = ring;       // the last ones stay: the replay may still read them when submit returns
static void op(uint32_t kind, const void *payload, size_t size) {
    op_hdr h = {kind, (uint32_t)((sizeof h + size + 7) & ~(size_t)7)};
    need(rec->n + h.size <= sizeof rec->at, "a recording is too long");
    memset(rec->at + rec->n, 0, h.size), memcpy(rec->at + rec->n, &h, sizeof h);
    if (size) memcpy(rec->at + rec->n + sizeof h, payload, size);
    rec->n += h.size;
}
#define OP(kind, type, ...) op(kind, &(type){__VA_ARGS__}, sizeof(type))
static void begin(void) { rec = &ring[(rec - ring + 1) % 64], rec->n = 0, op(OP_BEGIN, NULL, 0); }
static void waits(uint64_t value) { need(gpu->fence_wait(value, 20 * SECOND), "submission %llu is not over after 20 s", LL(value)); }
static uint64_t submit(void) { return gpu->submit(&(uint64_t){addr(rec->at)}, 1); }
static uint64_t run(void) { op(OP_END, NULL, 0); uint64_t v = submit(); waits(v); return v; }

static void op_target(const tex_t *color, const tex_t *depth) { OP(OP_SET_RT, p_set_rt, .n = 1, .color = {color}, .depth = depth); }
static void op_clear(const float c[4]) { OP(OP_CLEAR_COLOR, p_clear_color, 0, 0xf, {c[0], c[1], c[2], c[3]}); }
static void op_copy(const void *from, const void *to, uint64_t n) { OP(OP_COPY_B2B, p_copy_b2b, addr(from), addr(to), n); }
static void op_fill(const void *at, uint32_t value, uint64_t n) { OP(OP_CLEAR_BUF, p_clear_buf, addr(at), n, value); }
static void op_texture(uint32_t kind, const tex_t *t, const void *buffer) { OP(kind, p_copy_b2t, .src = addr(buffer), .tex = t, .r = all_of(t)); }
static void op_barrier(void) { OP(OP_BARRIER, p_barrier, 0, 0); }

// ---- submissions, fence values and what is called when they are over
static struct { uint64_t of[256]; int n, wrong_thread; uint32_t main; } called;
static void on_over(void *arg) {
    if (called.n < 256) called.of[called.n] = addr(arg);
    called.wrong_thread += plat_thread_id() == called.main;
    __atomic_add_fetch(&called.n, 1, __ATOMIC_RELEASE);
}
static void store_word(void *arg) { *(volatile uint32_t *)arg = 0x5ec0de01; }

static void part_submissions(void) {
    static const op_hdr nothing[2] = {{OP_BEGIN, sizeof(op_hdr)}, {OP_END, sizeof(op_hdr)}};
    const uint64_t two[2] = {addr(nothing), addr(nothing)}, before = gpu->fence_done();
    enum { MOST = 111 };
    called.n = called.wrong_thread = 0, called.main = plat_thread_id();
    for (int i = 1; i <= MOST; i++) {
        const uint64_t value = before + (uint64_t)i;
        vk_completion_add(value, on_over, (void *)(uintptr_t)value);            // asked for before there is a submission
        const uint64_t got = gpu->submit(i % 3 ? two : NULL, i % 3);
        need(got == value, "submission %d has value %llu, not %llu", i, LL(got), LL(value));
        need(gpu->fence_done() <= value && !gpu->fence_wait(value + 1, 0), "a submission counts as over that was never made");
        if (i % 10) continue;
        waits(value);
        need(gpu->fence_done() >= value, "value %llu was waited for, but %llu is the newest that is over", LL(value), LL(gpu->fence_done()));
        need(__atomic_load_n(&called.n, __ATOMIC_ACQUIRE) == i, "%d calls after waiting for submission %d", called.n, i);
    }
    volatile uint32_t *word = (volatile uint32_t *)(heap + 4 * KIB);
    *word = 0;
    vk_completion_add(before + MOST + 1, store_word, (void *)word);
    waits(gpu->submit(NULL, 0));
    need(*word == 0x5ec0de01, "the word that the end of a submission stores is %#x after the wait", *word);
    for (int i = 0; i < 9; i++) gpu->submit(two, 2);
    gpu->finish();
    need(gpu->fence_done() == before + MOST + 10, "%llu is over after finish, not %llu", LL(gpu->fence_done()), LL(before + MOST + 10));
    need(called.n == MOST && !called.wrong_thread, "%d of %d calls, %d of them on the submitting thread", called.n, MOST, called.wrong_thread);
    for (int i = 0; i < MOST; i++) need(called.of[i] == before + 1 + (uint64_t)i, "call %d is that of submission %llu", i, LL(called.of[i]));
    tell("%d submissions, their calls in order", MOST + 10);
}

// ---- a picture on the window
static void part_present(void) {
    pool_t pool;
    tex_t t;
    pool_new(&pool, CPU_POOL, KIB * KIB), tex_new(&t, &pool, 0, KIB * KIB, NVN_FORMAT_RGBA8, 256, 144);
    begin(), op_target(&t, NULL), op_clear(BLUISH), run();
    plat_setenv("TOTK_UPSCALER", "bilinear");           // others may be off by one in an even colour
    plat_setenv("TOTK_MODS_OVERLAY", "0");
    const uint64_t frames = gfx_stats().frames;
    const uint8_t *px;
    int w, h, at[4];
    VkFormat format;
    vk_present_capture(1);
    gpu->present(&t, (const int[4]){0, 0, 256, 144}, 0);
    gpu->finish();
    need(vk_present_captured(&px, &w, &h, &format), "the picture did not come back from the window");
    need(gfx_stats().frames == frames + 1, "%llu frames were counted for one picture", LL(gfx_stats().frames - frames));
    need(format == VK_FORMAT_B8G8R8A8_UNORM || format == VK_FORMAT_R8G8B8A8_UNORM, "the window's format is %d", (int)format);
    uint32_t color = rgba8(BLUISH);
    if (format == VK_FORMAT_B8G8R8A8_UNORM) color = (color & 0xff00ff00) | (color & 0xff) << 16 | (color >> 16 & 0xff);
    gfx_fit_rect(256, 144, w, h, at);                   // black around it
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint32_t is, should = x >= at[0] && x < at[0] + at[2] && y >= at[1] && y < at[1] + at[3] ? color : 0xff000000;
            memcpy(&is, px + ((size_t)y * (size_t)w + (size_t)x) * 4, 4);
            need(is == should, "pixel %d, %d of the window is %08x, not %08x", x, y, is, should);
        }
    vk_present_capture(0);
    gpu->texture_release(&t), gpu->pool_fini(&pool);
    tell("%dx%d exact", w, h);
}

// ---- clears: a whole target, and what a scissor leaves of one
static void part_clears(void) {
    enum { W = 256, H = 144, X = 40, Y = 24, SW = 64, SH = 32 };
    static uint32_t color[W * H];
    static float depth[W * H];
    pool_t pool;
    static tex_t c, d;
    pool_new(&pool, CPU_POOL, 2 * KIB * KIB);
    tex_new(&c, &pool, 0, KIB * KIB, NVN_FORMAT_RGBA8, W, H), tex_new(&d, &pool, KIB * KIB, KIB * KIB, NVN_FORMAT_DEPTH32F, W, H);
    begin(), op_target(&c, &d);
    op_clear(BLUISH), OP(OP_CLEAR_DS, p_clear_ds, 0.5f, 1, 0, 0xff);
    OP(OP_SCISSOR, p_scissor, X, Y, SW, SH);
    op_clear(RED), OP(OP_CLEAR_DS, p_clear_ds, 0.25f, 1, 0, 0xff);
    OP(OP_SCISSOR, p_scissor, 0, 0, 1 << 20, 1 << 20);          // later recordings go on with the last one
    run();
    texels(&c, color), texels(&d, depth);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            const int in = x >= X && x < X + SW && y >= Y && y < Y + SH, i = y * W + x;
            need(color[i] == rgba8(in ? RED : BLUISH), "colour %d, %d is %08x, not %08x", x, y, color[i], rgba8(in ? RED : BLUISH));
            need(depth[i] == (in ? 0.25f : 0.5f), "depth %d, %d is %g", x, y, (double)depth[i]);
        }
    gpu->texture_release(&c), gpu->texture_release(&d), gpu->pool_fini(&pool);
    tell("colour and depth of %dx%d", W, H);
}

// ---- draws and dispatches, with shaders of the game
enum { DW = 256, DH = 144, ATTRIBUTES = 8, STRIDE = ATTRIBUTES * 16, TARGET_ROOM = 256 * KIB };
static struct {
    pool_t pool;
    tex_t color, second;
    uint8_t *vertices, *uniforms, *indices, *arguments, *copied;        // in the pool
    prog_t *drawn, *compute;            // a pair that draws something; the last compute shader
    uint32_t picture[DW * DH];          // what it draws
} d;

static void op_program(prog_t *p, int stages) { p_bind_program b; nvn_bind_program(&b, p, stages), op(OP_BIND_PROGRAM, &b, sizeof b); }
static void op_viewport(float w) { OP(OP_VIEWPORTS, p_viewports, .n = 1, .v = {{0, 0, w, DH, 0, 1}}); }
static void op_triangle(void) { OP(OP_DRAW, p_draw, NVN_DRAW_PRIMITIVE_TRIANGLES, 0, 3, 0, 0); }

// Everything that a draw of the triangle needs, its target cleared
static void begin_draw(prog_t *p) {
    p_bind_vattr attributes = {.n = ATTRIBUTES};
    for (uint32_t i = 0; i < ATTRIBUTES; i++) memcpy(&attributes.st[i], &(va_st){NVN_FORMAT_RGBA32F, 16 * i, 0}, sizeof(va_st));
    begin(), op_target(&d.color, NULL), op_clear(BLUISH), op_viewport(DW), op_program(p, 3);
    op(OP_BIND_VATTR, &attributes, sizeof attributes);
    OP(OP_BIND_VSTREAM, p_bind_vstream, .n = 1, .st = {{STRIDE, 0}});
    OP(OP_BIND_VBUF, p_bind_vbuf, .n = 1, .r = {{addr(d.vertices), 3 * STRIDE}});
    for (int i = 0; i < 8; i++) OP(OP_BIND_UBO, p_bind_buf, i / 4, i % 4, addr(d.uniforms), 4 * KIB);
}

static void draw_open(void) {
    static const float corner[3][2] = {{-0.8f, -0.8f}, {0.8f, -0.8f}, {0.0f, 0.8f}};
    pool_new(&d.pool, CPU_POOL, 768 * KIB);
    uint8_t *at = d.pool.mem + 2 * TARGET_ROOM;
    tex_new(&d.color, &d.pool, 0, TARGET_ROOM, NVN_FORMAT_RGBA8, DW, DH), tex_new(&d.second, &d.pool, TARGET_ROOM, TARGET_ROOM, NVN_FORMAT_RGBA8, DW, DH);
    d.vertices = at, d.uniforms = at + 64 * KIB, d.indices = at + 128 * KIB, d.arguments = at + 132 * KIB, d.copied = at + 136 * KIB;
    float *v = (float *)d.vertices, *u = (float *)d.uniforms;
    for (int i = 0; i < 3 * STRIDE / 4; i++) v[i] = i % 4 == 3 ? 1.0f : 0.5f;
    for (int i = 0; i < 3; i++) v[i * STRIDE / 4] = corner[i][0], v[i * STRIDE / 4 + 1] = corner[i][1], v[i * STRIDE / 4 + 2] = 0;
    for (int i = 0; i < 4096; i++) u[i] = i % 16 % 5 ? 0.0f : 1.0f;     // matrices that change nothing, one behind the other
    memcpy(d.indices, (const uint32_t[3]){0, 1, 2}, 12);
}

static int differs(const uint32_t *px, const uint32_t *from, uint32_t color) {  // from NULL: from an even colour
    int n = 0;
    for (int i = 0; i < DW * DH; i++) n += px[i] != (from ? from[i] : color);
    return n;
}

typedef struct { const CensusShader *s[2]; } Pair;
// Whether the fragment shader of the pair compares with a depth texture (GfxShaderRes type 0x400)
static int compares_depth(const prog_t *p, const CensusShader *fs) {
    uint32_t at[2];                     // its constants and its length (probe_census.c census_program)
    const uint8_t *control = p->sd[1].control, *code = (const uint8_t *)(uintptr_t)p->sd[1].data;
    memcpy(at, control + 0x700, sizeof at);
    const GfxShader *s = gfx_shader_get(fs->stage, control, code, at[1], code + at[0], &(GfxShaderAnswers){0});
    const GfxShaderRes *r = NULL;
    for (int i = s ? gfx_shader_resources(s, GFX_RES_TEX, &r) : 0; i-- > 0;) if (r[i].type & 0x400) return 1;
    return 0;
}

static int find_pairs(const Census *c, Pair *pairs) {           // the shaders of one file that go together
    int n = 0;
    for (int i = 0, end; i < c->n; i = end) {
        int vs = 0, fs = 0;
        for (end = i; end < c->n && c->shader[end].source_len == c->shader[i].source_len &&
                      !memcmp(c->shader[end].source, c->shader[i].source, (size_t)c->shader[i].source_len); end++) vs += c->shader[end].stage == GFX_STAGE_VS;
        const CensusShader *first_vs = NULL;
        for (int k = i; k < end && !first_vs; k++) if (c->shader[k].stage == GFX_STAGE_VS) first_vs = &c->shader[k];
        for (int k = i; k < end && first_vs; k++) if (c->shader[k].stage == GFX_STAGE_FS) pairs[n++] = (Pair){{first_vs + fs++ % vs, &c->shader[k]}};
    }
    return n;
}

static void part_draws(void) {
    static uint32_t other[DW * DH];
    enum { TRIES = 150 };
    Census c;
    need(!vk_pipeline_selftest(), "the self-test of the pipelines");
    need(census_open(&c), "no build/v%d/shaders/jobs.json above the exe (tools/shader_census.py makes it)", rt_game_version);
    Pair *pairs = malloc(sizeof *pairs * (size_t)c.n);
    int n = pairs ? find_pairs(&c, pairs) : 0, tries = 0, changed = 0;
    need(n > 0, "the census has no vertex and fragment shader of one file");
    draw_open();
    for (; tries < TRIES && tries < n && !changed; tries++) {   // many need a texture or a constant to draw anything
        const Pair *p = &pairs[(int64_t)tries * n / (n < TRIES ? n : TRIES)];
        need((d.drawn = census_program(&c, p->s, 2)) != NULL, "the code of shader %.16s or %.16s", p->s[0]->key, p->s[1]->key);
        if (compares_depth(d.drawn, p->s[1])) continue;     // its texture here has colours
        begin_draw(d.drawn), op_triangle(), run();
        texels(&d.color, d.picture), changed = differs(d.picture, NULL, rgba8(BLUISH));
    }
    need(changed, "none of %d pairs of shaders draws anything", tries);
    if (vk_caps.gpl) {                  // descriptor sets laid out for both stages together
        const int was = vk_pipeline_set_indep(0);
        waits(submit()), texels(&d.color, other);
        vk_pipeline_set_indep(was);
        need(!differs(other, d.picture, 0), "%d pixels are others with one layout for both stages", differs(other, d.picture, 0));
    }
    // The counts from a buffer that the GPU itself writes just before
    for (uint32_t count = 3; count != UINT32_MAX; count = count ? 0 : UINT32_MAX) {
        memcpy(d.arguments, (const uint32_t[5]){count, 1}, 20), memset(d.copied, 0, 20);
        begin_draw(d.drawn), op_copy(d.arguments, d.copied, 20), op_barrier();
        OP(OP_DRAW_IDX_IND, p_draw_idx_ind, NVN_DRAW_PRIMITIVE_TRIANGLES, NVN_INDEX_TYPE_UNSIGNED_INT, addr(d.indices), addr(d.copied));
        run(), texels(&d.color, other);
        const int wrong = differs(other, count ? d.picture : NULL, rgba8(BLUISH));
        need(!wrong, "%d pixels are wrong of a draw with %u vertices from a buffer", wrong, count);
    }
    int computes = 0;
    for (int i = 0; i < c.n && computes < 4; i++) {
        const CensusShader *s = &c.shader[(i + computes * (c.n / 4)) % c.n];
        if (s->stage != GFX_STAGE_CS) continue;
        need((d.compute = census_program(&c, &s, 1)) != NULL, "the code of shader %.16s", s->key);
        memcpy(d.arguments, (const uint32_t[3]){1, 1, 1}, 12), memset(d.copied, 0, 12);
        begin(), op_program(d.compute, 1 << 5), OP(OP_DISPATCH, p_dispatch, 1, 1, 1);
        op_copy(d.arguments, d.copied, 12), op_barrier(), OP(OP_DISPATCH_IND, p_dispatch_ind, addr(d.copied));
        run(), computes++;
    }
    need(computes, "the census has no compute shader");
    free(pairs), census_close(&c);
    tell("pair %d of shaders changes %d pixels, also %sfrom a buffer; %d compute shaders", tries, changed, vk_caps.gpl ? "with one layout and " : "", computes);
}

// ---- which pass the GPU is in, for the report of a lost device: two draws, a dispatch, and three into another target
static void is_mark(const VkPassMark *m, const char *name, int kind, uint64_t value, uint32_t step, uint32_t w, uint32_t h) {
    need(m && m->kind == kind && m->fence == value && m->step == step && m->w == w && m->h == h && m->d == 1 && m->first[0],
         "the mark of the %s: kind %d, submission %llu, number %u, %ux%ux%u", name, m ? m->kind : -1, LL(m ? m->fence : 0), m ? m->step : 0,
         m ? m->w : 0, m ? m->h : 0, m ? m->d : 0);
}
static void part_marks(void) {
    uint32_t begun = 0, ended = 0;
    char line[160], report[1024];
    if (!vk_pass_marks_read(&begun, &ended)) { tell("skipped: no VK_AMD_buffer_marker, or TOTK_PASS_CRUMBS=0"); return; }
    begin_draw(d.drawn), op_triangle(), op_triangle();
    op_program(d.compute, 1 << 5), OP(OP_DISPATCH, p_dispatch, 2, 1, 1);
    op_program(d.drawn, 3), op_target(&d.second, NULL), op_triangle(), op_triangle(), op_triangle();
    const uint64_t value = run();
    vk_pass_marks_read(&begun, &ended);
    need(ended && begun == ended, "the submission is over, but mark %u has begun and %u is the last to end", begun, ended);
    const VkPassMark *last = vk_pass_mark_record(ended), *first = vk_pass_mark_record(ended - 2);
    is_mark(last, "last pass", VK_MARK_PASS, value, 1, DW, DH);
    is_mark(vk_pass_mark_record(ended - 1), "dispatch", VK_MARK_DISPATCH, value, 0, 2, 1);
    is_mark(first, "first pass", VK_MARK_PASS, value, 0, DW, DH);
    need(first->draws == 2 && last->draws == 3, "%u and %u draws, not 2 and 3", first->draws, last->draws);
    need(last->ncolor == 1 && last->color[0] == VK_FORMAT_R8G8B8A8_UNORM && !last->depth, "the targets of the last pass");
    for (int i = 0; i < 2; i++) need(last->first[i] && last->first[i] == last->last[i] && last->first[i] == first->first[i], "the shaders of the passes");
    vk_pass_marks_format("VK_AMD_buffer_marker", begun, ended, report, sizeof report);
    snprintf(line, sizeof line, "last finished %u: pass 1 of submission %llu: %dx%d, 1 layer, colour formats %d, ", ended, LL(value), DW, DH, (int)VK_FORMAT_R8G8B8A8_UNORM);
    need(strstr(report, line) && strstr(report, ", 3 draws; first vs "), "the report lacks \"%s\" or the draws:\n%s", line, report);
    tell("the report reads:\n%s", report);
}

// ---- many sets of descriptors at once, in submissions of several parts, while another thread submits as well. A pool
// that is emptied too early is an error of validation, and was a lost device on a GTX 1050 Ti.
static struct { int stop, made; } empties;      // none of the submissions is waited for
static void submits_empties(void *arg) {
    (void)arg;
    for (; !__atomic_load_n(&empties.stop, __ATOMIC_ACQUIRE); empties.made++) vk_sync_submit(NULL, 0), plat_sleep_ns(200000);
}
static void part_sets(void) {
    enum { SUBMISSIONS = 60, PASSES = 4, DRAWS = 6 };
    uint64_t batches, pools, emptied, batches2, pools2, emptied2;
    const long errors = vk_validation_errors_total();
    vkt_counts(&batches, &pools, &emptied);
    const uint64_t parts = vk_exec_split_set(3, 0);
    empties.stop = empties.made = 0;
    PlatThread *t = plat_thread_new(submits_empties, NULL, "probe submits");
    if (t) {
        for (int i = 0; i < SUBMISSIONS * PASSES * DRAWS; i++) {
            if (i % (PASSES * DRAWS) == 0) begin_draw(d.drawn);
            op_viewport((float)(DW - i % 97)), op_triangle();       // another viewport: other constants, so another set
            if (i % DRAWS == DRAWS - 1) op_barrier();
            if (i % (PASSES * DRAWS) == PASSES * DRAWS - 1) op(OP_END, NULL, 0), submit();
        }
        __atomic_store_n(&empties.stop, 1, __ATOMIC_RELEASE);
        plat_thread_join(t);
    }
    gpu->finish();
    const int draws = cfg_int("TOTK_SPLIT_DRAWS"), split = (int)(vk_exec_split_set(draws > 0 ? draws : 0, cfg_int("TOTK_SPLIT_US")) - parts);
    vkt_counts(&batches2, &pools2, &emptied2);
    need(t != NULL, "no thread for the empty submissions");
    need(vk_validation_errors_total() == errors, "%ld validation errors", vk_validation_errors_total() - errors);
    need(pools2 - pools >= SUBMISSIONS && emptied2 > emptied, "%llu pools were taken and %llu emptied", LL(pools2 - pools), LL(emptied2 - emptied));
    if (batches2 == batches) { tell("skipped: no draw takes its sets several at a time (TOTK_BIND_INC)"); return; }
    need(split >= SUBMISSIONS, "%d parts of %d submissions", split, SUBMISSIONS);
    tell("%d draws in %d parts, %llu batches of sets, %d submissions between them", SUBMISSIONS * PASSES * DRAWS, split, LL(batches2 - batches), empties.made);
}
static void draw_close(void) { gpu->texture_release(&d.color), gpu->texture_release(&d.second), gpu->pool_fini(&d.pool); }

// ---- copies between buffers and textures, events and counters
static void part_copies(void) {
    enum { W = 64, BYTES = W * W * 4 };
    static uint32_t px[W * W];
    static tex_t a, b, c;
    static sync_t sync;
    pool_t pool;
    pool_new(&pool, CPU_POOL, KIB * KIB);
    uint8_t *m = pool.mem, *image = m + 8 * KIB, *back = m + 32 * KIB, *back2 = m + 64 * KIB;
    volatile uint32_t *event = (volatile uint32_t *)(m + 96 * KIB);
    NVNcounterData *time = (NVNcounterData *)(m + 100 * KIB), *samples = time + 1;
    tex_new(&a, &pool, 256 * KIB, 128 * KIB, NVN_FORMAT_RGBA8, W, W), tex_new(&b, &pool, 384 * KIB, 128 * KIB, NVN_FORMAT_RGBA8, W, W);
    tex_new(&c, &pool, 512 * KIB, 128 * KIB, NVN_FORMAT_RGBA8, W, W);
    fill(m, 3, 4 * KIB), fill(image, 18, BYTES);
    *event = 0, *time = *samples = (NVNcounterData){99, 0};
    begin(), op_copy(m, m + 4 * KIB, 4 * KIB);
    op_texture(OP_COPY_B2T, &a, image), op_texture(OP_COPY_T2B, &a, back);
    OP(OP_COPY_T2T, p_copy_t2t, .src = &a, .dst = &b, .sr = all_of(&a), .dr = all_of(&b)), op_texture(OP_COPY_T2B, &b, back2);
    OP(OP_CLEAR_TEX, p_clear_tex, .tex = &c, .r = all_of(&c), .mask = 0xf, .c.f = {BLUISH[0], BLUISH[1], BLUISH[2], BLUISH[3]});
    OP(OP_SIGNAL_EVENT, p_signal_event, event, NVN_EVENT_SIGNAL_MODE_WRITE, 7);
    OP(OP_FENCE_SYNC, p_fence_sync, &sync);             // the front end's: the replay goes past it
    OP(OP_SIGNAL_EVENT, p_signal_event, event, NVN_EVENT_SIGNAL_MODE_ADD, 5);
    OP(OP_REPORT_COUNTER, p_report_counter, NVN_COUNTER_TYPE_TIMESTAMP, addr(time));
    OP(OP_RESET_COUNTER, p_reset_counter, NVN_COUNTER_TYPE_SAMPLES_PASSED);
    OP(OP_REPORT_COUNTER, p_report_counter, NVN_COUNTER_TYPE_SAMPLES_PASSED, addr(samples));
    run();
    same_bytes("buffer to buffer", m + 4 * KIB, m, 4 * KIB);
    same_bytes("into a texture and back", back, image, BYTES), same_bytes("from texture to texture", back2, image, BYTES);
    texels(&a, px), same_bytes("texels read by the CPU", px, image, BYTES);
    texels(&c, px);
    for (int i = 0; i < W * W; i++) need(px[i] == rgba8(BLUISH), "texel %d of a cleared texture is %08x", i, px[i]);
    need(*event == 12, "the event is %u after a 7 and 5 more", *event);
    need(!sync.fenced && !sync.fence, "the replay touched a sync object");
    need(!time->counter && time->timestamp, "the time is reported as %llu, %llu", LL(time->counter), LL(time->timestamp));
    need(!samples->counter && samples->timestamp, "no draw, but the samples are %llu, %llu", LL(samples->counter), LL(samples->timestamp));
    gpu->texture_release(&a), gpu->texture_release(&b), gpu->texture_release(&c), gpu->pool_fini(&pool);
    tell("%u bytes", 4 * KIB + 2 * BYTES);
}

// ---- the driver's constant bank, which the CPU fills: tables of buffers, and words of one stage
static void part_bank(void) {
    static p_bind_buf storage[16], uniform[16];
    static uint8_t bank[VK_C0_BYTES];
    struct { uint64_t at; uint32_t size; } e;
    const uint32_t groups[3] = {3, 2, 1};
    float point;
    uint32_t instance;
    storage[1] = (p_bind_buf){5, 1, 0x12340000, 0x400}, uniform[4] = (p_bind_buf){5, 4, 0x55660000, 0x100};
    vk_c0_fill(bank, 5, storage, uniform, groups, 7);
    same_bytes("the groups of a dispatch", bank + 0x200, groups, sizeof groups);
    memcpy(&e, bank + 0x320, 12), need(e.at == 0x12340000 && e.size == 0x400, "storage buffer 1 is at %#llx, %#x", LL(e.at), e.size);
    memcpy(&e, bank + 0x250, 12), need(e.at == 0x55660000 && e.size == 0x100, "uniform buffer 4 is at %#llx, %#x", LL(e.at), e.size);
    all_bytes("a buffer that is not bound", bank + 0x310, 0, 16);
    need(!bank[0x610] && !bank[0x644], "a compute shader has words of a vertex shader");
    vk_c0_fill(bank, 0, storage, uniform, groups, 61);
    memcpy(&point, bank + 0x610, 4), memcpy(&instance, bank + 0x644, 4), memcpy(&e, bank + 0x120, 12);
    need(point == 2047.0f && instance == 61, "the largest point is %g, the first instance %u", (double)point, instance);
    need(e.at == 0x12340000 && !bank[0x200], "storage buffer 1 of a vertex shader is at %#llx", LL(e.at));
}

// ---- memory that only the GPU sees: it begins as zeros, and is filled and copied from
static void part_gpu_memory(void) {
    enum { BYTES = 64 * 64 * 4 };
    static tex_t t;
    pool_t mine, seen;
    pool_new(&mine, GPU_POOL, KIB * KIB), pool_new(&seen, CPU_POOL, KIB * KIB);
    uint8_t *m = seen.mem;
    tex_new(&t, &mine, 0, 256 * KIB, NVN_FORMAT_RGBA8, 64, 64);
    memset(m, 0xab, BYTES), memset(m + 64 * KIB, 0x11, 4 * KIB);
    begin(), op_texture(OP_COPY_T2B, &t, m);
    op_fill(mine.mem + 512 * KIB, 0xa5a5a5a5, 64), op_copy(mine.mem + 512 * KIB, m + 32 * KIB, 64);
    op_fill(m + 64 * KIB, 0xdeadbeef, 64), op_fill(m + 64 * KIB, 0x1234, 4);        // as ReportValue: the later one stays
    run();
    all_bytes("a texture that nothing was written to", m, 0, BYTES), all_bytes("a fill the CPU cannot see", m + 32 * KIB, 0xa5, 64);
    for (int i = 0; i < 16; i++) { uint32_t w; memcpy(&w, m + 64 * KIB + i * 4, 4), need(w == (i ? 0xdeadbeef : 0x1234), "word %d of a fill is %#x", i, w); }
    all_bytes("behind a fill", m + 64 * KIB + 64, 0x11, 4 * KIB - 64);
    gpu->texture_release(&t), gpu->pool_fini(&seen), gpu->pool_fini(&mine);
    tell("TOTK_FIX_ZERO=%s", cfg_value("TOTK_FIX_ZERO"));
}

// ---- half the size, by averages; and the two planes of a depth and stencil texture
static void part_downsample(void) {
    static tex_t big, half, ds;
    pool_t pool;
    pool_new(&pool, CPU_POOL, KIB * KIB);
    uint8_t *in = pool.mem, *out = in + 32 * KIB;
    tex_new(&big, &pool, 256 * KIB, 128 * KIB, NVN_FORMAT_RGBA8, 64, 64), tex_new(&half, &pool, 384 * KIB, 128 * KIB, NVN_FORMAT_RGBA8, 32, 32);
    fill(in, 18, 64 * 64 * 4);
    begin(), op_texture(OP_COPY_B2T, &big, in);
    OP(OP_COPY_T2T, p_copy_t2t, .src = &big, .dst = &half, .sr = all_of(&big), .dr = all_of(&half), .flags = NVN_COPY_FLAGS_LINEAR_FILTER_BIT);
    op_texture(OP_COPY_T2B, &half, out), run();
    for (int i = 0; i < 32 * 32 * 4; i++) {
        const uint8_t *q = in + (i / 128 * 2 * 64 + i / 4 % 32 * 2) * 4 + i % 4;
        const int off = abs(out[i] * 4 - (q[0] + q[4] + q[256] + q[260]));
        need(off <= 6, "byte %d of the half is %u, not %.2f", i, out[i], (q[0] + q[4] + q[256] + q[260]) / 4.0);     // by one and what rounds
    }
    tex_new(&ds, &pool, 512 * KIB, 128 * KIB, NVN_FORMAT_DEPTH24_STENCIL8, 64, 64);
    const VkTexImage *img = vk_texture_get(&ds);
    const VkImageAspectFlags D = VK_IMAGE_ASPECT_DEPTH_BIT, S = VK_IMAGE_ASPECT_STENCIL_BIT;
    need(img && (img->aspect & (D | S)) == (D | S), "the image of a D24S8 texture lacks a plane");
    view_t depth = {.set_dsmode = 1, .dsmode = NVN_TEXTURE_DEPTH_STENCIL_MODE_DEPTH}, stencil = {.set_dsmode = 1, .dsmode = NVN_TEXTURE_DEPTH_STENCIL_MODE_STENCIL};
    need(vk_exec_view_aspect(img, &depth, 1) == D && vk_exec_view_aspect(img, &stencil, 1) == S && vk_exec_view_aspect(img, &stencil, 0) == D, "the planes of the views");
    VkImageViewCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img->image, .viewType = VK_IMAGE_VIEW_TYPE_2D,
                                .format = img->format, .subresourceRange = {S, 0, 1, 0, 1}};
    VkImageView view = VK_NULL_HANDLE;
    need(vkCreateImageView(vk_ctx()->device, &ci, NULL, &view) == VK_SUCCESS, "a view of the stencil");
    vkDestroyImageView(vk_ctx()->device, view, NULL);
    gpu->texture_release(&big), gpu->texture_release(&half), gpu->texture_release(&ds), gpu->pool_fini(&pool);
}

// ---- pools with a copy in video memory (vk_mirror.c)
static uint64_t uploaded_by(uint64_t before) {          // a submission's uploads count from the next one on
    waits(submit());
    return vk_mem_mirror_uploaded() - before;
}
static void part_mirror(void) {
    pool_t pool;
    if (!vk_mirror_on) { tell("skipped: the pools have no copies in this mode"); return; }
    pool_new(&pool, CPU_POOL, KIB * KIB);
    uint8_t *m = pool.mem;
    memset(m, 0xee, 64 * KIB), fill(m, 6, 4 * KIB);
    need(vk_mem_mirror_probe(addr(m), 0), "the pool gets no copy");
    begin(), op_copy(m, m + 4 * KIB, 4 * KIB), op_fill(m + 8 * KIB, 0x5a5a5a5a, 2 * KIB), run();
    same_bytes("copied in the mirror", m + 4 * KIB, m, 4 * KIB);
    all_bytes("filled in the mirror", m + 8 * KIB, 0x5a, 2 * KIB), all_bytes("behind that", m + 10 * KIB, 0xee, 2 * KIB);
    fill(m, 9, 4 * KIB);                // the GPU has to see what the CPU writes from now on
    begin(), op_copy(m, m + 12 * KIB, 4 * KIB), run();
    same_bytes("what the CPU wrote since", m + 12 * KIB, m, 4 * KIB);
    memset(m + 16 * KIB, 0x11, 2 * KIB);        // and the CPU's bytes beside what the GPU writes stay
    begin(), op_fill(m + 18 * KIB, 0x77777777, 2 * KIB), run();
    all_bytes("the CPU's half of a page", m + 16 * KIB, 0x11, 2 * KIB), all_bytes("the GPU's half of it", m + 18 * KIB, 0x77, 2 * KIB);
    // Two pages far from each other go up, not what is between them
    begin(), op_copy(m, m + 12 * KIB, 4 * KIB), run();
    uint64_t before = vk_mem_mirror_uploaded();
    nvn_pool_flushed(&pool, 24 * KIB, 4 * KIB), nvn_pool_flushed(&pool, 960 * KIB, 4 * KIB);
    waits(submit());
    uint64_t bytes = uploaded_by(before);
    need(bytes >= 8 * KIB && bytes < 64 * KIB, "two flushed pages brought %llu KiB up", LL(bytes / KIB));
    gpu->pool_fini(&pool), heap_used = 0;

    if (vk_mem_mirror_lazy()) {         // of a pool only the pieces of 64 KiB that are used
        pool_new(&pool, CPU_POOL, KIB * KIB), m = pool.mem;
        fill(m, 2, 4 * KIB), memset(m + 192 * KIB, 0x21, 4 * KIB);
        need(vk_mem_mirror_probe(addr(m), 4 * KIB), "the pool gets no copy piece by piece");
        before = vk_mem_mirror_uploaded();
        begin(), op_copy(m, m + 8 * KIB, 4 * KIB), run();
        same_bytes("copied in the first piece", m + 8 * KIB, m, 4 * KIB);
        memset(m + 194 * KIB, 0x42, 2 * KIB);           // into a piece that nobody uses yet
        begin(), op_copy(m + 192 * KIB, m + 16 * KIB, 4 * KIB), run();
        all_bytes("a piece used later", m + 16 * KIB, 0x21, 2 * KIB), all_bytes("and what the CPU wrote there", m + 18 * KIB, 0x42, 2 * KIB);
        bytes = uploaded_by(before);
        need(bytes >= 128 * KIB && bytes < 256 * KIB, "two pieces of 64 KiB brought %llu KiB up", LL(bytes / KIB));
        gpu->pool_fini(&pool), heap_used = 0, tell("piece by piece, too");
    }

    // One that there was no room for: used where it is, until it gets its copy, which begins with what the GPU wrote
    pool_new(&pool, CPU_POOL, KIB * KIB), m = pool.mem;
    memset(m, 0, 64 * KIB), fill(m, 5, 4 * KIB);
    const int state = vk_mem_mirror_retry_probe(addr(m), 0);
    if (state) {
        need(state == 1, "the refused pool is in state %d", state);
        begin(), op_fill(m + 4 * KIB, 0x3c3c3c3c, 4 * KIB), op(OP_END, NULL, 0);
        const uint64_t value = submit();
        for (int ms = 0; vk_sync_issued() < value && ms < 5000; ms++) plat_sleep_ms(1);        // recorded, but not over
        need(vk_sync_issued() >= value, "the fill does not get to the GPU");
        need(vk_mem_mirror_retry_probe(addr(m), 1) == 2, "the refused pool gets no copy later");
        begin(), op_copy(m + 4 * KIB, m + 12 * KIB, 4 * KIB), op_copy(m, m + 20 * KIB, 4 * KIB), run();
        all_bytes("the fill of before", m + 12 * KIB, 0x3c, 4 * KIB), same_bytes("the CPU's bytes of before", m + 20 * KIB, m, 4 * KIB);
        tell("%sa refused pool, too", *said ? "; " : "");
    }
    gpu->pool_fini(&pool);
}

// ---- a pool of no bytes at the start of another, as the game makes some: no object of Vulkan, and never found
static void part_empty_pool(void) {
    pool_t pool;
    VkMemSpan inside, start;
    const long errors = vk_validation_errors_total();
    pool_new(&pool, CPU_POOL, KIB * KIB);
    pool_t empty = {.magic = NVN_POOL_MAGIC, .flags = CPU_POOL, .mem = pool.mem, .game_mem = pool.game_mem};
    const uint64_t at = addr(pool.mem);
    need(gpu->pool_init(&empty), "a pool of no bytes is refused");
    need(vk_mem_resolve(at + 16, 16, &inside) && inside.buffer, "the pool around it is not found");
    need(vk_mem_resolve(at, 0, &start) && start.buffer == inside.buffer && start.offset + 16 == inside.offset, "its start is another pool's");
    gpu->pool_fini(&empty);
    need(vk_mem_resolve(at + 16, 16, &start) && start.buffer == inside.buffer, "the pool around it went with it");
    need(vk_validation_errors_total() == errors, "%ld validation errors", vk_validation_errors_total() - errors);
    gpu->pool_fini(&pool);
}

// ----
static const struct { const char *name; void (*run)(void); } parts[] = {
    {"submissions", part_submissions}, {"present", part_present}, {"clears", part_clears}, {"draws", part_draws}, {"marks", part_marks},
    {"sets", part_sets}, {"end of the draws", draw_close}, {"copies", part_copies}, {"constant bank", part_bank}, {"GPU memory", part_gpu_memory},
    {"downsample and planes", part_downsample}, {"mirrors", part_mirror}, {"empty pool", part_empty_pool}};

static int run_part(int i) {
    if (setjmp(part_failed)) { printf("probe-vkexec: in part \"%s\"\n", parts[i].name); return 0; }
    // The draws' pool stays for the parts behind them
    if (parts[i].run != part_marks && parts[i].run != part_sets && parts[i].run != draw_close) heap_used = 0;
    *said = 0;
    parts[i].run();
    if (parts[i].run != draw_close) printf("probe-vkexec: %s passed%s%s\n", parts[i].name, *said ? ": " : "", said);
    fflush(stdout);
    return 1;
}

int probe_vkexec(void) {
    static const struct { int site, times; const char *name; } scarce[] = {
        {RT_OOM_STAGING, 2, "staging buffers"},
        {RT_OOM_IMAGE, 3, "images"},    // at first, after giving memory back, and in the textures' own pool: then it goes elsewhere
        {RT_OOM_CHUNK, 1, "chunks for the data of draws"}};
    uint64_t at = 0;
    vk_hdr_off();                       // the picture is compared in 8 bits
    plat_setenv("TOTK_COLOR_OUTPUT_DEPTH", "8bit");
    if (mem_set_heap_size(16ull << 20, &at) || !at) { printf("probe-vkexec: FAILED: no 16 MiB of guest memory\n"); return 1; }
    heap = (uint8_t *)(uintptr_t)at;
    for (int i = 0; i < 3; i++) rt_oom_force(scarce[i].site, scarce[i].times);  // the parts run into them, and must not notice

    int good = 1;
    for (size_t i = 0; good && i < sizeof parts / sizeof *parts; i++) good = run_part((int)i);
    gpu->finish();
    vk_pipeline_shutdown(), vk_exec_draw_shutdown(), vk_exec_xfer_shutdown(), vk_backend_shutdown();

    const long errors = vk_validation_errors_total();
    char validation[64];
    vk_validation_summary(validation, errors);
    for (int i = 0; good && i < 3; i++) {
        const int left = rt_oom_forced_left(scarce[i].site);
        if (left) good = 0, printf("probe-vkexec: FAILED: %d times without memory for %s never came\n", left, scarce[i].name);
    }
    if (!good || errors) { printf("probe-vkexec: FAILED (%s)\n", validation); return 1; }
    // Last, as it is made once only. Nothing is lost; it must come through on a device in any state.
    printf("probe-vkexec: a report of a lost device follows, as a test\n");
    fflush(stdout);
    vk_device_fault_report(VK_ERROR_DEVICE_LOST);
    printf("probe-vkexec: all parts passed (%s)\n", validation);
    return 0;
}
