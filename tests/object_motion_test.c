// Runs runtime/object_motion.c without a GPU. Random draws of a made-up scene: shaders that move their object or not,
// blocks that were the same a frame ago, moved, were another object's or are not known, state that changes between draws.
// For every draw the test works out for itself, from the state alone, whether and with what it must be drawn again. A model
// of the command buffer keeps what the commands leave bound, and at every vkCmdDrawIndexed that must be the next of those.
#include "object_motion.h"
#include "cfg.h"
#include "host.h"
#include "last_block.h"
#include "platform/platform.h"
#include "vk_dlaa.h"
#include "vk_drawstate.h"
#include "vk_rec.h"
#include "vk_shader_sel.h"
#include "vk_transient.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) ((c) ? (void)0 : wrong(__LINE__, #c))
enum { FRAMES = 4000, SHADERS = 40, ADDRESSES = 500, STATES = 9, LAST = 15, CAM = 4 };
static int frame;
static void wrong(int line, const char *what) { printf("line %d, frame %d: %s\n", line, frame, what), fflush(stdout), _Exit(1); }
static uint64_t seed = 88172645463325252ull;
static uint32_t rnd(uint32_t n) { seed ^= seed << 13, seed ^= seed >> 7, seed ^= seed << 17; return (uint32_t)(seed >> 20) % n; }
static uint64_t mix(uint64_t a, uint64_t b) { a = (a ^ b) * 0x9E3779B97F4A7C15ull; return a ^ a >> 29; }
static uint64_t of(const void *p, size_t n) {
    uint64_t h = n, w;
    for (size_t i = 0; i < n; i += 8) w = 0, memcpy(&w, (const char *)p + i, n - i < 8 ? n - i : 8), h = mix(h, w);
    return h;
}

void rt_log(const char *f, ...) { (void)f; }
void rt_fatal(const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); puts(" (fatal)"); fflush(stdout); _Exit(2); }
static const char *only_banks;
const char *cfg_get(const char *n) { return !strcmp(n, "TOTK_MVOBJ_ONLY") ? only_banks : NULL; }
int rt_knob(const char *n, const char *d) { (void)n; return atoi(d); }
int rt_ab(void) { return 0; }
uint64_t kern_now_ns(void) { return 0; }
GfxStats gfx_counters;
static int held, locks;
void plat_mutex_lock(PlatMutex *m) { (void)m; CHECK(!held); held = 1, locks++; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; CHECK(held); held = 0; }

// ---- shaders: pairs of a game's and its variant with last frame's position
struct GfxShader { int reads_n, waits, writes_images; uint32_t reads, banks, outputs; const struct GfxShader *variant; GfxShaderRes res[17]; int location; };
static struct GfxShader game[SHADERS], variant[SHADERS], other_fs, difference[32];
int gfx_shader_resources(const GfxShader *s, int kind, const GfxShaderRes **r) {
    *r = s->res;
    return kind == GFX_RES_UBO ? s->reads_n : kind == GFX_RES_IMG ? s->writes_images : 0;
}
uint32_t gfx_shader_outputs(const GfxShader *s, GfxShaderIo io[32]) { (void)io; return s->outputs; }
uint32_t gfx_shader_mvprev_banks(const GfxShader *s) { return s->banks; }
const GfxShader *gfx_shader_own(const uint32_t *code, uint64_t words, const char *about) {
    CHECK(words > 100 && strstr(about, "\"slot\":3"));
    int at = 0, n = 0;
    for (uint64_t i = 5; i + 3 < words; i += code[i] >> 16) {       // OpDecorate, Location: of the only input
        CHECK(code[i] >> 16);
        if ((code[i] & 0xffff) == 71 && code[i + 2] == 30 && code[i + 3]) at = (int)code[i + 3], n++;
    }
    CHECK(n == 1 && at < 32);
    difference[at].location = at;
    return &difference[at];
}
static VkExec *ex;
static VkPipeState now;             // what the draw just recorded had
const GfxShader *vks_shader(VkExec *e, int st, int how, int last, int *present, int *pending) {
    CHECK(e == ex && st == NVN_STAGE_VS && how == VKS_LATER && last == 1);
    struct GfxShader *g = &game[now.vs - game];
    *present = 1;
    if (g->waits) return g->waits--, *pending = 1, g->waits & 1 ? NULL : g->variant;
    return g->variant;
}
static uint32_t wanted;
void vk_mvprev_want(uint32_t m) { wanted |= m; }

// ---- blocks. An address says what became of it since the last frame.
enum { SAME, SELF, MOVED, NEARER, STRANGER, UNKNOWN, NO_COPY, FATES };
static int fate(uint64_t a) { return (int)(mix(a, (uint64_t)frame / 3) % FATES); }
static VkDescriptorBufferInfo where(uint64_t a, uint64_t n) { return (VkDescriptorBufferInfo){(VkBuffer)(uintptr_t)(mix(a, frame) | 1), a & 0xff00, n}; }
static const uint8_t *content(uint64_t a, int before) {
    static _Alignas(16) float room[2][16384];
    float *f = room[before];
    for (int i = 0; i < 16384; i++) f[i] = (float)(a / 256 % 100) + (float)(i % 1000);
    if (before && fate(a) == MOVED) f[3] += 500, f[0] += 0.5f;
    if (before && fate(a) == NEARER) f[7] += 0.7f;
    if (before && fate(a) == STRANGER) f[3] += 5000;
    return (const uint8_t *)f;
}
static const int HOW[FATES] = {MVPREV_SIDE, MVPREV_SELF, MVPREV_SIDE, MVPREV_NEARER, MVPREV_SIDE, 0, MVPREV_SIDE};
int vk_mvprev_on(void) { return 1; }
int vk_mvprev_checking(void) { return 0; }
int vk_mvprev_find(int index, uint64_t a, uint64_t size, uint64_t *prev, int *how) {
    CHECK(index != CAM - 3 && a && size);
    if (fate(a) == UNKNOWN) return 0;
    return *how = HOW[fate(a)], *prev = fate(a) == SELF ? a : a + (1ull << 40), 1;
}
int vk_usnap_find(uint64_t a, uint64_t n, uint64_t at, uint64_t align, VkDescriptorBufferInfo *out, uint64_t *hits) {
    CHECK(fate(a) == SELF && at == UINT32_MAX && align == 64 && !hits);
    return *out = where(a, n), 1;
}
int vk_usnap_prev(uint64_t a, uint64_t n, uint64_t align, VkDescriptorBufferInfo *out, const uint8_t **bytes) {
    CHECK(a >> 40 && align == 64);
    if (fate(a - (1ull << 40)) == NO_COPY) return 0;
    return *out = where(a, n), *bytes = content(a - (1ull << 40), 1), 1;
}
const uint8_t *vk_usnap_bytes(uint64_t a, uint64_t n) { (void)n; return content(a, 0); }
static int noted_blocks;
void vk_mvprev_draw(VkExec *e) { CHECK(e == ex && held == e->chunked), noted_blocks++; }
static const VkbfLimits limits = {65536, 64, 1 << 27, 16};
const VkbfLimits *vkbf_limits(void) { return &limits; }
static VkDescriptorBufferInfo game_block(int stage, int slot) {
    if (stage == NVN_STAGE_VS && slot >= 3 && slot < 17) return where(ex->ubo[0][slot - 3].addr ^ 0x7000000000ull, ex->ubo[0][slot - 3].size);
    return (VkDescriptorBufferInfo){(VkBuffer)(uintptr_t)(1000 + stage * 100 + slot), 0, 64};
}
VkDescriptorBufferInfo vkbf_uniform(VkbfTable *t, VkExec *e, int stage, int slot, int *lasting) { CHECK(t == (void *)11 && e == ex && lasting); return game_block(stage, slot); }
VkDescriptorBufferInfo vkbf_storage(VkbfTable *t, VkExec *e, int stage, const GfxShaderRes *r, int written, int *lasting) {
    CHECK(t == (void *)11 && e == ex && lasting && !written);
    return (VkDescriptorBufferInfo){(VkBuffer)(uintptr_t)(2000 + stage * 100 + r->slot), 0, 77};
}
static VkDescriptorImageInfo picture(uint64_t handle, int stage) { return (VkDescriptorImageInfo){(VkSampler)(uintptr_t)(handle + 1), (VkImageView)(uintptr_t)(handle * 4 + (uint64_t)stage + 3), VK_IMAGE_LAYOUT_GENERAL}; }
void vktd_make(VktdTable *t, VkExec *e, const VktdAsk *a, VkDescriptorImageInfo *out) {
    CHECK(t == (void *)12 && e == ex);
    *out = picture(a->handle, a->stage);
}
static uint64_t support_now;
VkDescriptorBufferInfo sup_block(VkSupport *s, VkExec *e) { CHECK(s == (void *)13 && e == ex); return (VkDescriptorBufferInfo){(VkBuffer)(uintptr_t)support_now, 0, sizeof(SupBlock)}; }
static VkDescriptorBufferInfo camera_before;
static float shift[2];
static int camera_known;
int vk_dlaa_prev_camera(VkDescriptorBufferInfo *b, float s[2]) { return *b = camera_before, s[0] = shift[0], s[1] = shift[1], camera_known; }

// ---- transients
static struct { float at[4]; } scratch[1 << 16];
static uint32_t scratches, sets;
VkTransient *vk_exec_transient(VkExec *e) { CHECK(e == ex); return (VkTransient *)14; }
uint8_t *vkt_alloc(VkTransient *t, uint64_t n, VkBuffer *b, VkDeviceSize *o) {
    CHECK(t == (void *)14 && n == 16 && scratches < 1 << 16);
    *b = (VkBuffer)(uintptr_t)(0x100000 + scratches), *o = 0;
    return (uint8_t *)&scratch[scratches++];
}
enum { BINDINGS = 48 };
typedef struct { VkDescriptorSetLayout layout; VkDescSlot d[BINDINGS]; uint32_t has[2]; } Set;
static Set made[1 << 15];
VkDescriptorSet vkt_set(VkTransient *t, VkDescriptorSetLayout l, int many, VkDescriptorPool *p) {
    CHECK(t == (void *)14 && !many && !p && sets < 1 << 15);
    memset(&made[sets], 0, sizeof made[0]), made[sets].layout = l;
    return (VkDescriptorSet)(uintptr_t)(++sets);
}
static void put(Set *s, uint32_t n, const VkWriteDescriptorSet *w) {
    for (; n--; w++)
        for (uint32_t k = 0; k < w->descriptorCount; k++) {
            uint32_t b = w->dstBinding + k * 20;    // arrays: the test has them of 2
            CHECK(b < BINDINGS && !!w->pImageInfo == (w->descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER));
            memset(&s->d[b], 0, sizeof s->d[b]);
            if (w->pImageInfo) s->d[b].image = w->pImageInfo[k];
            else s->d[b].buffer = w->pBufferInfo[k];
            s->has[b / 32] |= 1u << b % 32;
        }
}
static VkCtx ctx;
VkCtx *vk_ctx(void) { return &ctx; }
VKAPI_ATTR void VKAPI_CALL vkUpdateDescriptorSets(VkDevice d, uint32_t n, const VkWriteDescriptorSet *w, uint32_t c, const VkCopyDescriptorSet *cp) {
    (void)d, (void)c, (void)cp;
    put(&made[(uintptr_t)w->dstSet - 1], n, w);
}

// ---- pipelines
typedef struct { VkPipeState s; VkPipeInfo info; VkPipeBinding b[8]; GfxShaderRes r[8]; int used, waits; } Pipe;
static Pipe pipes[1 << 14];
static uint32_t pipe_n = 1;
static int shape_of(const VkPipeState *s) { return (int)(s->vs - variant) % 6; }
static Pipe *pipe_of(const VkPipeState *s) {
    Pipe *p = &pipes[of(s, sizeof *s) % (1 << 14)];
    while (p->used && memcmp(&p->s, s, sizeof *s)) p = p == &pipes[(1 << 14) - 1] ? pipes : p + 1;
    if (p->used) return p;
    p->used = 1, p->s = *s, p->waits = !(pipe_n % 5);
    // Six kinds: one set or two, pushed or made, with what binds nothing here (a written buffer, a buffer texture)
    int shape = shape_of(s), two = shape != 0;
    static const struct { uint8_t stage, kind; int16_t slot; uint8_t count; } B[] = {
        {GFX_STAGE_VS, VK_PIPE_SUPPORT, 0, 0}, {GFX_STAGE_VS, GFX_RES_UBO, 5, 1}, {GFX_STAGE_VS, GFX_RES_UBO, 5 + LAST, 1}, {GFX_STAGE_VS, GFX_RES_UBO, 6 + LAST, 2},
        {GFX_STAGE_VS, GFX_RES_UBO, CAM + LAST, 1}, {GFX_STAGE_VS, GFX_RES_SSBO, 2, 1}, {GFX_STAGE_VS, GFX_RES_TEX, 9, 1}, {GFX_STAGE_FS, GFX_RES_UBO, 3, 1}};
    for (uint32_t i = 0; i < 8; i++) {
        int image = B[i].kind == GFX_RES_TEX;
        p->r[i] = (GfxShaderRes){.slot = B[i].slot, .flags = shape == 4 && B[i].kind == GFX_RES_SSBO};
        p->b[i] = (VkPipeBinding){.binding = (uint16_t)(i + 1), .stage = B[i].stage, .kind = B[i].kind, .count = B[i].count, .set = two && i == 7, .res = B[i].kind == VK_PIPE_SUPPORT ? NULL : &p->r[i],
            .type = image ? shape == 5 ? VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : B[i].kind == GFX_RES_SSBO ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER};
    }
    p->info = (VkPipeInfo){.pipeline = (VkPipeline)(uintptr_t)pipe_n, .layout = (VkPipelineLayout)(uintptr_t)(50 + shape), .set_layout = (void *)(uintptr_t)(60 + shape), .set_layout1 = (void *)(uintptr_t)(70 + (shape > 2)),
        .push = shape == 1, .push1 = shape == 2, .n_sets = two ? 2 : shape_of(s), .n_bindings = 8, .bindings = p->b};
    pipe_n++;
    return p;
}
VkPipeline vk_pipeline_graphics_async(const VkPipeState *s, const GfxShader *key_fs, const VkPipeInfo **info, int *pending, uint32_t wait) {
    Pipe *p = pipe_of(s);
    CHECK(!key_fs && !wait);
    if (p->waits) return p->waits--, *pending = 1, VK_NULL_HANDLE;
    return *info = &p->info, p->info.pipeline;
}
static int fixed_strides;
int vk_pipeline_vertex_input_dynamic(void) { return !fixed_strides; }

// ---- the command buffer
static struct {
    VkPipeline pipeline; VkPipeState dynamic; VkStreamSet s; VkViewport view; VkRect2D area; float bias[3];
    VkBuffer index; VkDeviceSize index_at; VkIndexType index_type;
    VkPipelineLayout layout[2]; Set set[2]; int stands[2]; VkDescriptorSet bound[2];
} cb;
static int rendering, passes, redundant;
#define CMD(name, ...) VKAPI_ATTR void VKAPI_CALL name(VkCommandBuffer c, __VA_ARGS__)
CMD(vkCmdBindPipeline, VkPipelineBindPoint bp, VkPipeline p) { (void)c, (void)bp, redundant += cb.pipeline == p, cb.pipeline = p; }
uint32_t vk_pipeline_set_dynamic(VkCommandBuffer c, const VkPipeState *s) { (void)c, cb.dynamic = *s; return 0; }
CMD(vkCmdSetViewportWithCount, uint32_t n, const VkViewport *v) { (void)c, CHECK(n == 1), cb.view = *v; }
CMD(vkCmdSetScissorWithCount, uint32_t n, const VkRect2D *v) { (void)c, CHECK(n == 1), cb.area = *v; }
CMD(vkCmdSetDepthBias, float a, float b, float f) { (void)c, cb.bias[0] = a, cb.bias[1] = b, cb.bias[2] = f; }
CMD(vkCmdBindVertexBuffers2, uint32_t lo, uint32_t n, const VkBuffer *b, const VkDeviceSize *o, const VkDeviceSize *z, const VkDeviceSize *t) {
    (void)c;
    CHECK(!lo && n == VST_N && !!t == fixed_strides);
    memcpy(cb.s.buffer, b, sizeof cb.s.buffer), memcpy(cb.s.offset, o, sizeof cb.s.offset), memcpy(cb.s.size, z, sizeof cb.s.size);
    if (t) memcpy(cb.s.stride, t, sizeof cb.s.stride);
}
CMD(vkCmdBindIndexBuffer, VkBuffer b, VkDeviceSize o, VkIndexType t) { (void)c, cb.index = b, cb.index_at = o, cb.index_type = t; }
// Binding a set with another layout: the other set is lost if the layouts differ in it, which they always do here
static void lay(VkPipelineLayout l, uint32_t set, int pushed) {
    for (uint32_t s = 0; s < 2; s++)
        if (cb.stands[s] && cb.layout[s] != l) cb.stands[s] = 0;
    if (!cb.stands[set] || !pushed) memset(&cb.set[set], 0, sizeof cb.set[set]);
    cb.layout[set] = l, cb.stands[set] = 1;
}
CMD(vkCmdBindDescriptorSets, VkPipelineBindPoint bp, VkPipelineLayout l, uint32_t first, uint32_t n, const VkDescriptorSet *s, uint32_t dn, const uint32_t *d) {
    (void)c, (void)bp, (void)d;
    CHECK(n == 1 && !dn);
    redundant += cb.stands[first] && cb.layout[first] == l && cb.bound[first] == *s, lay(l, first, 0), cb.bound[first] = *s, cb.set[first] = made[(uintptr_t)*s - 1];
}
static VKAPI_ATTR void VKAPI_CALL push(VkCommandBuffer c, VkPipelineBindPoint bp, VkPipelineLayout l, uint32_t set, uint32_t n, const VkWriteDescriptorSet *w) { (void)c, (void)bp, lay(l, set, 1), cb.bound[set] = VK_NULL_HANDLE, cb.set[set].layout = VK_NULL_HANDLE, put(&cb.set[set], n, w); }
PFN_vkCmdPushDescriptorSetKHR vk_pipeline_push_fn(void) { return push; }
void rec_push(PFN_vkCmdPushDescriptorSetKHR f, VkCommandBuffer c, VkPipelineBindPoint bp, VkPipelineLayout l, uint32_t set, uint32_t n, const VkWriteDescriptorSet *w) { f(c, bp, l, set, n, w); }
CMD(vkCmdBeginRendering, const VkRenderingInfo *r) {
    (void)c;
    CHECK(!rendering && r->colorAttachmentCount == 1 && r->pColorAttachments->imageView == (void *)21 && r->pDepthAttachment->imageView == (void *)22 && r->renderArea.extent.width == 1600);
    CHECK(r->pColorAttachments->loadOp == VK_ATTACHMENT_LOAD_OP_LOAD && r->pDepthAttachment->loadOp == VK_ATTACHMENT_LOAD_OP_LOAD);
    rendering = 1, passes++;
}
VKAPI_ATTR void VKAPI_CALL vkCmdEndRendering(VkCommandBuffer c) { (void)c; CHECK(rendering); rendering = 0; }
static int forgotten;
void vk_exec_draw_new_cb(VkExec *e) { CHECK(e == ex), forgotten++; }

// ---- what must come out
typedef struct {
    VkPipeState s; VkPipeline pipeline; const VkPipeInfo *info; Set set[2]; float size[4];
    VkStreamSet streams; VkViewport view; VkRect2D area; float bias[3]; VkBuffer index; VkDeviceSize at; VkIndexType type; VkDrawIndexedIndirectCommand cmd;
    uint64_t camera; uint32_t pos;
} Want;
static Want want[4000];
static int wants, next, drawn;
static VkStreamSet streams_bound;
static VkViewport view_now;
const VkStreamSet *vst_bound(const VkStreams *v) { CHECK(v == (void *)15); return &streams_bound; }
VkViewport vkd_viewport(VkExec *e) { CHECK(e == ex); return view_now; }
VkRect2D vk_exec_scissor(const VkExec *e) { return (VkRect2D){{e->scissor.x, e->scissor.y}, {9, 9}}; }

static void passed_over(void) { while (next < wants && (want[next].camera != 0x4000 || (ex->chunked && want[next].pos > ex->pos))) next++; }
CMD(vkCmdDrawIndexed, uint32_t n, uint32_t in, uint32_t first, int32_t vo, uint32_t fi) {
    (void)c;
    passed_over();
    CHECK(rendering && next < wants);
    const Want *w = &want[next++];
    const VkDrawIndexedIndirectCommand cmd = {n, in, first, vo, fi};
    CHECK(!memcmp(&cmd, &w->cmd, sizeof cmd) && cb.pipeline == w->pipeline && !memcmp(&cb.dynamic, &w->s, sizeof w->s));
    CHECK(!memcmp(&cb.view, &w->view, sizeof w->view) && !memcmp(&cb.area, &w->area, sizeof w->area) && !memcmp(cb.bias, w->bias, sizeof w->bias));
    CHECK(cb.index == w->index && cb.index_at == w->at && cb.index_type == w->type);
    CHECK(!memcmp(cb.s.buffer, w->streams.buffer, sizeof cb.s.buffer) && !memcmp(cb.s.offset, w->streams.offset, sizeof cb.s.offset) && !memcmp(cb.s.size, w->streams.size, sizeof cb.s.size));
    CHECK(!fixed_strides || !memcmp(cb.s.stride, w->streams.stride, sizeof cb.s.stride));
    for (uint32_t s = 0; s < (w->info->n_sets == 2 ? 2 : 1); s++) {
        Set have = cb.set[s];
        CHECK(cb.stands[s] && cb.layout[s] == w->info->layout);
        CHECK(!have.layout || have.layout == (s ? w->info->set_layout1 : w->info->set_layout));
        CHECK(!memcmp(have.has, w->set[s].has, sizeof have.has));
        uint32_t size_at = w->info->n_sets == 2 ? 1 : 0;
        if (s == size_at) {     // this frame's size block: by what is in it
            VkDescSlot *z = &have.d[8];
            CHECK((uintptr_t)z->buffer.buffer >= 0x100000 && z->buffer.range == 16 && !memcmp(&scratch[(uintptr_t)z->buffer.buffer - 0x100000], w->size, 16));
            memset(z, 0, sizeof *z);
        }
        CHECK(!memcmp(have.d, w->set[s].d, sizeof have.d));
    }
    drawn++;
}

static void expect(int solid, const VkDrawIndexedIndirectCommand *cmd, VkIndexType type) {
    int g = (int)(now.vs - game);
    const struct GfxShader *v = &variant[g];
    uint32_t banks = v->banks & 0x1fff8;
    static int asked[SHADERS];
    if (!solid) return;
    if (!(game[g].reads & 0x1fff8 & ~(1u << CAM))) return;
    if (asked[g] < game[g].location) { asked[g]++; return; }        // still being translated
    if (!(banks >> CAM & 1) || !(banks & 0xe0) || v->writes_images || v->outputs == game[g].outputs) return;
    if (!camera_known) return;
    VkDescriptorBufferInfo before[32];
    int moved = 0;
    for (int b = 3; b < 17; b++) {
        const p_bind_buf *u = &ex->ubo[0][b - 3];
        before[b] = game_block(NVN_STAGE_VS, b);
        if (!(banks >> b & 1) || b == CAM || b == 9 || b == 11 || !u->addr || !u->size) continue;
        uint64_t n = u->size < 65536 ? u->size : 65536, was = u->addr + (1ull << 40);
        int f = fate(u->addr), matrix = b == 5 || b == 7;
        if (f == UNKNOWN || f == NO_COPY || (f == STRANGER && 1) || (f == MOVED && !matrix)) continue;
        // NEARER changes word 7 by 0.7; a stranger's place is 5000 away, a moved one's 500, which only a matrix may be
        before[b] = f == SELF ? where(u->addr, n) : where(was, n);
        moved |= f == MOVED || f == NEARER;
    }
    if (!moved) return;
    Want w;
    memset(&w, 0, sizeof w);
    w.s = now, w.s.vs = v, w.s.fs = &difference[game[g].location % 7 + 9], w.s.feedback = 0;
    w.s.fs = &difference[31 - __builtin_clz(v->outputs & ~game[g].outputs)];
    memset(w.s.color_fmt, 0, sizeof w.s.color_fmt), w.s.color_fmt[0] = NVN_FORMAT_RG16F;
    w.s.color.blend_en = 0, w.s.color.logic_op = 0, w.s.chmask.mask = 3, w.s.ms.a2c = 0, w.s.ds.dt = 1, w.s.ds.dw = 0, w.s.ds.st = 0;
    int df = now.ds.df;
    w.s.ds.df = df == NVN_DEPTH_FUNC_LESS || df == NVN_DEPTH_FUNC_LEQUAL ? NVN_DEPTH_FUNC_LEQUAL : df == NVN_DEPTH_FUNC_GREATER || df == NVN_DEPTH_FUNC_GEQUAL ? NVN_DEPTH_FUNC_GEQUAL : NVN_DEPTH_FUNC_EQUAL;
    Pipe *p = pipe_of(&w.s);
    if (p->waits || shape_of(&w.s) >= 4) return;
    w.info = &p->info, w.pipeline = p->info.pipeline;
    int fs_set = p->info.n_sets == 2;
    VkDescSlot *d = w.set[0].d;
    d[1].buffer = (VkDescriptorBufferInfo){(VkBuffer)(uintptr_t)support_now, 0, sizeof(SupBlock)};
    d[2].buffer = game_block(NVN_STAGE_VS, 5), d[3].buffer = before[5], d[4].buffer = before[6], d[24].buffer = before[7], d[5].buffer = camera_before;
    d[6].buffer = (VkDescriptorBufferInfo){(VkBuffer)2002, 0, 77}, d[7].image = picture(ex->tex[0][9], 0);
    w.set[0].has[0] = 0x10000feu, w.set[fs_set].has[0] |= 0x100;
    w.size[0] = (float)ex->depth.width, w.size[1] = (float)ex->depth.height, w.size[2] = shift[0], w.size[3] = shift[1];
    w.streams = streams_bound, w.view = view_now, w.area = vk_exec_scissor(ex);
    w.bias[0] = ex->poly_offset.units, w.bias[1] = ex->poly_offset.clamp, w.bias[2] = ex->poly_offset.factor;
    w.index = (VkBuffer)31, w.at = 32, w.type = type, w.cmd = *cmd, w.camera = ex->ubo[0][CAM - 3].addr, w.pos = ex->pos;
    CHECK(wants < 4000);
    want[wants++] = w;
}

static VkPipeState states[STATES];
static void setup(void) {
    for (int i = 0; i < SHADERS; i++) {
        struct GfxShader *g = &game[i], *v = &variant[i];
        g->variant = v, v->variant = v;
        g->outputs = 0xf, v->outputs = i % 13 == 12 ? 0xf : 0xf | 1u << (4 + i % 20);
        g->reads = i % 11 == 10 ? 1u << CAM | 3 : (0xf0u | (rnd(0x1fff8))) & 0x1fff8;
        v->banks = i % 11 == 10 ? 1u << CAM : ((i % 9 == 8 ? 0 : 1u << CAM) | (rnd(4) ? rnd(0x20000) & ~(1u << CAM) : 0xe0)) | 7;
        v->writes_images = i % 17 == 16;
        g->waits = g->location = i % 4;     // location: how often it is not ready
        for (int b = 0; b < 17; b++) if (g->reads >> b & 1) g->res[g->reads_n++].slot = (int16_t)b;
    }
    for (int i = 0; i < STATES; i++) {
        VkPipeState *s = &states[i];
        memset(s, 0, sizeof *s);
        s->fs = &other_fs, s->samples = 1, s->color_fmt[0] = 5, s->color_fmt[1] = 6, s->ds.dt = 1, s->ds.dw = 1, s->ds.st = 1;
        s->ds.df = (const int[]){NVN_DEPTH_FUNC_LESS, NVN_DEPTH_FUNC_LEQUAL, NVN_DEPTH_FUNC_GREATER, NVN_DEPTH_FUNC_GEQUAL, NVN_DEPTH_FUNC_EQUAL, NVN_DEPTH_FUNC_ALWAYS}[i % 6];
        s->color.blend_en = 3, s->color.logic_op = 1, s->chmask.mask = 0xffff, s->ms.a2c = 1, s->feedback = 1;
        if (i == 6) s->ds.dw = 0;
        if (i == 7) s->raster_discard = 1;
        if (i == 8) s->samples = 4;
    }
}

int main(void) {
    ex = calloc(1, sizeof *ex);
    setup();
    uint64_t address[ADDRESSES];
    for (int i = 0; i < ADDRESSES; i++) address[i] = 0x10000 + (uint64_t)i * 256 + ((uint64_t)rnd(1 << 18) << 20);     // some share a slot
    int listed = 0, notes = 0;
    for (frame = 1; frame <= FRAMES; frame++) {
        gfx_counters.frames = (uint64_t)frame, ex->fence = (uint64_t)frame * 2, ex->chunked = frame % 3 == 0, ex->pos = 100;
        // the settings above leave strides to the pipeline in some of the run
        fixed_strides = frame > FRAMES / 2;
        wants = next = 0, scratches = sets = 0;
        shift[0] = (float)rnd(9) / 9, camera_known = rnd(20) != 0, camera_before = where((uint64_t)frame << 8, 512);
        ex->depth = (VkExecTarget){.image = (VkImage)8, .width = 1600, .height = 900, .format = VK_FORMAT_D32_SFLOAT};
        support_now = 90;
        int n = (int)rnd(60);
        for (int i = 0; i < n; i++) {
            if (!i || !rnd(3)) now = states[rnd(3) ? rnd(2) : rnd(STATES)], now.vs = &game[rnd(4) ? rnd(SHADERS) : 0];
            for (int k = (int)rnd(4); k--;) {
                p_bind_buf *u = &ex->ubo[0][rnd(3) ? 2 + rnd(3) : rnd(14)];
                if (u != &ex->ubo[0][CAM - 3]) u->addr = rnd(30) ? address[rnd(ADDRESSES)] : 0, u->size = rnd(30) ? 256 * (1 + rnd(3)) : rnd(2) ? 70000 : 0;
            }
            ex->ubo[0][CAM - 3].addr = rnd(8) ? 0x4000 : 0x5000, ex->ubo[0][CAM - 3].size = 512;
            if (!rnd(6)) streams_bound.buffer[rnd(17)] = (VkBuffer)(uintptr_t)rnd(9), streams_bound.stride[rnd(17)] = rnd(5), streams_bound.offset[rnd(17)] = rnd(5);
            if (!rnd(9)) view_now.x = (float)rnd(5);
            if (!rnd(9)) ex->scissor.x = (int)rnd(5);
            if (!rnd(9)) ex->poly_offset.units = (float)rnd(3), ex->poly_offset.clamp = (float)rnd(3), ex->poly_offset.factor = (float)rnd(3);
            if (!rnd(9)) support_now = 90 + rnd(3);
            if (!rnd(9)) ex->tex[0][9] = rnd(5);
            if (!rnd(9)) shift[1] = (float)rnd(3);
            if (!rnd(40)) ex->depth.width = rnd(2) ? 256 : 1600;
            if (!rnd(40)) ex->depth.format = rnd(2) ? VK_FORMAT_D16_UNORM : VK_FORMAT_D32_SFLOAT;
            ex->pos = ex->chunked ? 100 + rnd(4) * 10 : ex->pos + 1;
            if (!rnd(300)) ex->fence++, wants = 0;      // a second submission in the frame: a list of its own
            const VkDrawIndexedIndirectCommand cmd = {3 + rnd(9), 1 + rnd(3), rnd(5), (int32_t)rnd(5) - 2, rnd(4)};
            const VkIndexType type = rnd(2) ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
            const OmvDraw d = {&now, (void *)15, (void *)12, (void *)11, (void *)13};
            int solid = ex->depth.width >= 320 && ex->depth.format == VK_FORMAT_D32_SFLOAT && now.samples <= 1 && !now.raster_discard && now.ds.dw;
            int waits = game[now.vs - game].waits;
            (void)waits;
            expect(solid, &cmd, type);
            omv_note_blocks(ex), notes++;
            omv_note_draw(ex, &d, &cmd, (VkBuffer)31, 32, type);
            CHECK(!held);
        }
        ex->pos = ex->chunked ? 100 + rnd(4) * 10 : 200, ex->dirty = 0, ex->recorded = 0;
        memset(&cb, 0, sizeof cb);
        int f = forgotten, p = passes, before = drawn;
        if (frame % 50 == 7) gfx_counters.frames++, wants = 0;      // the scene came late: not this frame's list any more
        int drew = omv_draw_noted(ex, 0x4000, (VkImageView)21, (VkImageView)22, 1600, 900);
        passed_over();
        CHECK(next == wants && !rendering && !held && drew == (drawn > before) && forgotten - f == drew && passes - p == drew);
        CHECK(!drew || (ex->dirty == VK_EXEC_DIRTY_ALL && ex->recorded >= drawn - before + 2));
        CHECK(!drew || strstr(omv_drawn(), "/0x"));
        listed += drew;
        CHECK(!omv_draw_noted(ex, 0x4000, (VkImageView)21, (VkImageView)22, 1600, 900));     // once
        if (frame % 1000 == 0) omv_forget_pipelines(), memset(pipes, 0, sizeof pipes);    // a new device
    }
    CHECK(noted_blocks == notes && drawn > 10000 && listed > 1000 && locks > 1000 && !redundant && !(wanted & (1u << 6 | 1u << 8 | 1u << 1)) && wanted >> 2 & 7);
    printf("object motion: %d draws in %d frames drawn again as they must\n", drawn, listed);
    return 0;
}
