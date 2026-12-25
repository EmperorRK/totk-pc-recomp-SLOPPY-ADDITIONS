// Runs runtime/vk_binds.c without a GPU: random binds, pipelines, command buffers and stamp moves. A small command
// buffer model keeps what each set number holds, and at every draw that must be what the bound state gives from scratch.
// Compile with a runtime file's flags: clang <flags> tests/binds_test.c runtime/vk_binds.c -o t && ./t
#include "vk_binds.h"
#include "cfg.h"
#include "host.h"
#include "vk_rec.h"
#include "vk_shader_sel.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { printf("line %d, step %d: %s\n", __LINE__, step, #c); fflush(stdout); _Exit(1); } } while (0)
enum { STEPS = 400000, PIPES = 1500, MOST = 200, SETS = 1 << 16 };
static int step;

static uint64_t seed = 88172645463325252ull;
static uint32_t rnd(uint32_t n) { seed ^= seed << 13, seed ^= seed >> 7, seed ^= seed << 17; return (uint32_t)(seed >> 20) % n; }
static uint64_t mix(uint64_t a, uint64_t b) { a = (a ^ b) * 0x9E3779B97F4A7C15ull; return a ^ a >> 29; }

void rt_log(const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); puts(""); va_end(a); }
void rt_fatal(const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); puts(" (fatal)"); fflush(stdout); _Exit(2); }
static const char *fast = "1";
const char *cfg_get(const char *n) { return !strcmp(n, "TOTK_BIND_FAST") ? fast : NULL; }
int rt_knob(const char *n, const char *d) { return atoi(!strcmp(n, "BIND_FAST") ? fast : d); }
int rt_ab(void) { return 0; }
int vk_mem_counting;
static VkCtx ctx;
VkCtx *vk_ctx(void) { return &ctx; }

// ---- the world descriptors are made from
static VkExec *ex;
static VkbStamps world;
static uint32_t base_instance;
static uint64_t alias, loose, makes;
static int restless;            // making a descriptor moves the stamps this often, in 1000
static int moves;               // in this draw
static uint64_t renamed;        // in a chunk a texture handle may name something else at any draw
static int wrote[64];           // the step a written storage buffer was last made in, by binding
typedef struct { uint64_t d[3]; int step; } Once;
static Once once[6][8][256];    // what a slot's last short-lived descriptor was

static uint64_t bound(const VkbItem *it) {
    int st = it->stage, i = it->slot, uniform;
    switch (it->kind) {
    case VKB_UBO: return mix(ex->ubo[st][i - 3].addr, ex->ubo[st][i - 3].size);
    case VKB_C0: {
        uint64_t h = base_instance;
        for (int k = 0; k < 16; k++) h = mix(mix(h, ex->ssbo[st][k].addr), ex->ssbo[st][k].size);
        return h;
    }
    case VKB_C1: return ex->prog_serial;
    case VKB_STORAGE:
        i = vkb_storage_slot(it->res, st, &uniform);
        return i < 0 ? loose : uniform ? ex->ubo[st][i].addr : mix(ex->ssbo[st][i].addr, ex->ssbo[st][i].size);
    case VKB_TEXTURE: return i >= 0 && i < 128 ? ex->tex[st][i] : 0;
    case VKB_IMAGE: return i >= 0 && i < 32 ? ex->img[st][i] : 0;
    case VKB_SUPPORT: return loose >> 8;
    default: return 0;
    }
}
static int short_lived(const VkbItem *it) { return (it->kind == VKB_UBO || it->kind == VKB_STORAGE) && bound(it) % 23 == 0; }

static VkDescSlot right(const VkbItem *it) {
    uint64_t h = mix(it->kind * 8 + it->stage, bound(it));
    int fixed = it->when == VKB_FIXED;
    if (!fixed && (it->kind == VKB_UBO || it->kind == VKB_C1 || it->kind == VKB_STORAGE))
        for (int i = 0; i < 4; i++) h = mix(h, world.buf[i]);
    if (it->kind == VKB_TEXTURE || it->kind == VKB_IMAGE) {
        if (!fixed) for (int i = 0; i < 4; i++) h = mix(h, world.tex[i]);
        h = mix(mix(h, it->res->type), it->res->format + it->res->separate * 256u);
        if (it->kind == VKB_TEXTURE && it->stage == NVN_STAGE_FS && !fixed && bound(it) % 3 == 0) h = mix(h, alias);
    }
    if (it->kind == VKB_TEXTURE && !fixed) h = mix(h, renamed);
    if (it->kind == VKB_TEXELS) return (VkDescSlot){.w = {h, mix(h, 1), mix(h, 2)}};
    VkDescSlot d = {.w = {7, 8, 9}};     // the change is in one word only
    d.w[it->slot < 0 ? 0 : it->slot % 3] = h;
    return d;
}

static int make(VkExec *e, const VkbItem *it, VkDescSlot *out) {
    CHECK(e == ex && !out->w[0] && !out->w[1] && !out->w[2]);
    makes++;
    if (it->kind == VKB_STORAGE && it->res->flags & 1) wrote[it->res->slot] = step;
    if (it->when == VKB_FIRST && rnd(2)) world.buf[rnd(4)]++;
    *out = right(it);
    int good = 1;
    if (short_lived(it)) {
        out->w[1] = makes, good = 0;
        Once *o = &once[it->stage][it->kind][(uint8_t)it->slot];
        memcpy(o->d, out->w, sizeof o->d), o->step = step;
    }
    if (it->kind != VKB_SUPPORT && rnd(1000) < (uint32_t)restless) moves++, rnd(2) ? world.buf[rnd(4)]++ : world.tex[rnd(4)]++;
    return good;
}
static void stamps(VkExec *e, VkbStamps *out) { (void)e, *out = world; }
static uint64_t fetched;
static void ahead(VkExec *e, const VkbItem *it) { (void)e; CHECK(it->kind == VKB_TEXTURE && it->when == VKB_KEPT); fetched++; }

// ---- the command buffer
typedef struct { VkDescriptorSetLayout layout; int written; uint32_t n; VkDescSlot d[MOST]; } Set;
static Set *sets;
static uint32_t n_sets, cb_no, set_cb[SETS];
static struct { VkPipelineLayout layout; int have[2], pushed[2]; VkDescriptorSetLayout sets[2]; VkDescSlot d[2][MOST]; } cb;
static uint64_t cmds;
static const VkPipeInfo *cur;

static uint32_t count_of(const VkPipeInfo *p, uint32_t set) {
    uint32_t n = 0;
    for (uint32_t i = 0; i < p->n_bindings; i++) if (p->bindings[i].set == set) n += p->bindings[i].count;
    return n;
}
static void command(VkPipelineLayout l, uint32_t set) {
    cmds++;
    CHECK(l == cur->layout);
    // The validation layer crashes otherwise (vk_binds.c settle_all)
    if (ctx.validation && cur->n_sets == 2 && cb.layout != l) CHECK(set == 1 || (!count_of(cur, 1) && cur->push1));
    if (cb.layout != l) cb.layout = l, cb.have[0] = cb.have[1] = 0;
    CHECK(set < 2);
}
// What the set number holds from here on; to put there what it held already is a wasted command
static void holds(uint32_t set, const VkDescSlot *d, int pushed) {
    uint32_t n = count_of(cur, set);
    VkDescriptorSetLayout l = set ? cur->set_layout1 : cur->set_layout;
    CHECK(!n || !cb.have[set] || cb.pushed[set] != pushed || cb.sets[set] != l || memcmp(cb.d[set], d, n * sizeof *d));
    memcpy(cb.d[set], d, n * sizeof *d);
    cb.have[set] = 1, cb.pushed[set] = pushed, cb.sets[set] = l;
}
static VkTransient *transient(VkExec *e) { (void)e; return (VkTransient *)&ctx; }
uint64_t vkt_serial(const VkTransient *t) { (void)t; return 1; }
uint64_t vkt_fence(const VkTransient *t) { (void)t; return 1; }
VkDescriptorSet vkt_set(VkTransient *t, VkDescriptorSetLayout l, int many, VkDescriptorPool *pool) {
    (void)t, (void)many, (void)pool;
    uint32_t i = ++n_sets % SETS;
    sets[i] = (Set){.layout = l}, set_cb[i] = cb_no;
    return (VkDescriptorSet)(uintptr_t)(i + 1);
}
static Set *set_of(VkDescriptorSet s) { return &sets[(uintptr_t)s - 1]; }
static void write_structs(VkDescSlot *d, uint32_t n, const VkWriteDescriptorSet *w, uint32_t set) {
    uint32_t at = 0, k = 0;
    for (uint32_t i = 0; i < cur->n_bindings; i++) {
        const VkPipeBinding *b = &cur->bindings[i];
        if (b->set != set) continue;
        CHECK(k < n && w[k].dstBinding == b->binding && w[k].descriptorCount == b->count && w[k].descriptorType == b->type);
        for (uint32_t c = 0; c < b->count; c++, at++) {
            d[at] = (VkDescSlot){0};
            if (b->type == VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER) d[at].view = w[k].pTexelBufferView[c], d[at].w[1] = mix(d[at].w[0], 1), d[at].w[2] = mix(d[at].w[0], 2);
            else if (b->type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER || b->type == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE) memcpy(&d[at], &w[k].pImageInfo[c], 24);
            else memcpy(&d[at], &w[k].pBufferInfo[c], 24);
        }
        k++;
    }
    CHECK(k == n);
}
void rec_push_tpl(PFN_vkCmdPushDescriptorSetWithTemplateKHR fn, VkCommandBuffer c, VkDescriptorUpdateTemplate t, VkPipelineLayout l, uint32_t set, const void *data, uint32_t bytes) {
    (void)fn, (void)c;
    command(l, set);
    CHECK(t == cur->tpl[set] && bytes == count_of(cur, set) * 24 && (set ? cur->push1 : cur->push));
    holds(set, data, 1);
}
void rec_push(PFN_vkCmdPushDescriptorSetKHR fn, VkCommandBuffer c, VkPipelineBindPoint bp, VkPipelineLayout l, uint32_t set, uint32_t n, const VkWriteDescriptorSet *w) {
    (void)fn, (void)c;
    command(l, set);
    CHECK(!cur->tpl[set] && bp == cur->bind_point && (set ? cur->push1 : cur->push));
    static VkDescSlot d[MOST];
    write_structs(d, n, w, set), holds(set, d, 1);
}
static void write_set(VkDescriptorSet s, const void *data, uint32_t set) {
    Set *x = set_of(s);
    CHECK(!x->written);
    x->n = count_of(cur, set), x->written = 1;
    memcpy(x->d, data, x->n * 24);
}
void rec_set_tpl(PFN_vkUpdateDescriptorSetWithTemplate fn, VkCommandBuffer c, VkDevice v, VkDescriptorSet s, VkDescriptorUpdateTemplate t, const void *data, uint32_t bytes, const RecSetOwner *o) { (void)fn, (void)c, (void)v, (void)s, (void)t, (void)data, (void)bytes, (void)o; CHECK(0); }
static VKAPI_ATTR void VKAPI_CALL update_tpl(VkDevice v, VkDescriptorSet s, VkDescriptorUpdateTemplate t, const void *data) {
    (void)v;
    CHECK(t == cur->tpl[0] || t == cur->tpl[1]);
    write_set(s, data, t == cur->tpl[1]);
}
VKAPI_ATTR void VKAPI_CALL vkUpdateDescriptorSets(VkDevice v, uint32_t n, const VkWriteDescriptorSet *w, uint32_t nc, const VkCopyDescriptorSet *c) {
    (void)v, (void)nc, (void)c;
    uint32_t set = set_of(w[0].dstSet)->layout == cur->set_layout1;
    static VkDescSlot d[MOST];
    for (uint32_t i = 0; i < n; i++) CHECK(w[i].dstSet == w[0].dstSet);
    CHECK(!cur->tpl[set]);
    write_structs(d, n, w, set), write_set(w[0].dstSet, d, set);
}
VKAPI_ATTR void VKAPI_CALL vkCmdBindDescriptorSets(VkCommandBuffer c, VkPipelineBindPoint bp, VkPipelineLayout l, uint32_t set, uint32_t n, const VkDescriptorSet *s, uint32_t nd, const uint32_t *d) {
    (void)c, (void)nd, (void)d;
    command(l, set);
    const Set *x = set_of(*s);
    CHECK(n == 1 && bp == cur->bind_point && x->layout == (set ? cur->set_layout1 : cur->set_layout));
    CHECK(set_cb[(uintptr_t)*s - 1] == cb_no && x->written == (count_of(cur, set) > 0) && !(set ? cur->push1 : cur->push));
    holds(set, x->d, 0);
}
PFN_vkCmdPushDescriptorSetWithTemplateKHR vk_pipeline_push_tpl_fn(void) { return NULL; }
PFN_vkCmdPushDescriptorSetKHR vk_pipeline_push_fn(void) { return NULL; }
PFN_vkUpdateDescriptorSetWithTemplate vk_pipeline_update_tpl_fn(void) { return update_tpl; }

// ---- pipelines
static VkPipeInfo pipe[PIPES];
#define H(t, x) ((t)(uintptr_t)(x))
static void pipe_new(int i) {
    VkPipeInfo *p = &pipe[i];
    int compute = i % 10 == 9, split = !compute && rnd(4), n = (int)rnd(14) + !split, tpl = rnd(8) != 0;
    VkPipeBinding *b = calloc((size_t)n + 1, sizeof *b);
    for (int k = 0; k < n; k++) {
        GfxShaderRes *r = calloc(1, sizeof *r);
        int fs = split ? k >= n / 2 : !compute && rnd(2);
        b[k] = (VkPipeBinding){.binding = (uint16_t)k, .stage = compute ? GFX_STAGE_CS : fs ? GFX_STAGE_FS : GFX_STAGE_VS, .count = 1, .res = r, .set = (uint8_t)(split && fs)};
        int st = compute ? 0x310 : fs ? 0x510 : 0x110;
        r->cbuf_slot = -1, r->count = 1;
        switch (rnd(6)) {
        case 0: b[k].kind = VK_PIPE_SUPPORT, b[k].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, b[k].res = NULL; break;
        case 1: case 2: b[k].kind = GFX_RES_UBO, b[k].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, r->slot = (int16_t)rnd(rnd(3) ? 6 : 24); break;
        case 3:
            b[k].kind = GFX_RES_SSBO, b[k].type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, r->slot = (int16_t)k, r->flags = rnd(6) == 0;
            r->cbuf_slot = rnd(5) ? 0 : 4, r->handle = (uint16_t)((st + 16 * (int)rnd(17)) / 4 - (compute && rnd(2) ? 64 : 0));
            break;
        case 4: b[k].kind = GFX_RES_IMG, b[k].type = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, r->slot = (int16_t)rnd(34), r->type = 3, r->format = (uint8_t)rnd(3); break;
        default:
            b[k].kind = GFX_RES_TEX, b[k].type = rnd(9) ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER;
            r->slot = (int16_t)rnd(rnd(3) ? 10 : 130), r->type = rnd(5) ? 3 : 5, r->separate = rnd(9) == 0;
            b[k].count = r->count = (uint16_t)(rnd(6) ? 1 : 3);
        }
    }
    int family = (int)rnd(6);        // pipelines of one family share their layouts, as those with equal bindings do
    *p = (VkPipeInfo){.bind_point = compute ? VK_PIPELINE_BIND_POINT_COMPUTE : VK_PIPELINE_BIND_POINT_GRAPHICS, .n_bindings = (uint32_t)n, .bindings = b,
                      .n_sets = split ? 2 : 1, .layout = H(VkPipelineLayout, 1000 + i), .set_layout = H(VkDescriptorSetLayout, 100000 + 2 * i),
                      .set_layout1 = split ? H(VkDescriptorSetLayout, 100001 + 2 * i) : VK_NULL_HANDLE, .push = family < 4, .push1 = family == 4 && split,
                      .tpl = {tpl ? H(VkDescriptorUpdateTemplate, 1 + 2 * i) : VK_NULL_HANDLE, tpl && split ? H(VkDescriptorUpdateTemplate, 2 + 2 * i) : VK_NULL_HANDLE}};
    if (!compute && i % 10 > 2 && pipe[i - 1].bindings && pipe[i - 1].bind_point == p->bind_point) {
        // the same bindings with other shaders behind them: sometimes another declared type
        VkPipeInfo q = pipe[i - 1];
        VkPipeBinding *c = calloc(q.n_bindings + 1, sizeof *c);
        memcpy(c, q.bindings, q.n_bindings * sizeof *c);
        for (uint32_t k = 0; k < q.n_bindings; k++)
            if (c[k].kind == GFX_RES_TEX && !rnd(3)) {
                GfxShaderRes *r = malloc(sizeof *r);
                *r = *c[k].res, r->type ^= 6, c[k].res = r;
            }
        q.bindings = c, *p = q;
        if (rnd(3) == 0) p->layout = H(VkPipelineLayout, 1000 + i);     // the sets stay compatible as sets
    }
}

// ---- the check at a draw
static uint64_t compared, lived;
static void verify(const VkPipeInfo *p, int dispatch, const VkbStamps *start) {
    CHECK(cb.layout == p->layout || !p->n_bindings);
    uint32_t at[2] = {0, 0};
    for (uint32_t i = 0; i < p->n_bindings; i++) {
        const VkPipeBinding *b = &p->bindings[i];
        for (int k = 0; k < b->count; k++) {
            int st = b->stage == GFX_STAGE_VS ? NVN_STAGE_VS : b->stage == GFX_STAGE_FS ? NVN_STAGE_FS : NVN_STAGE_CS, uniform;
            const GfxShaderRes *r = b->res;
            VkbItem it = {.res = r, .stage = (uint8_t)st, .slot = (int16_t)(r ? r->slot + k : 0), .when = VKB_KEPT};
            int texels = b->type == VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER;
            if (b->kind == VK_PIPE_SUPPORT) it.kind = VKB_SUPPORT;
            else if (b->kind == GFX_RES_UBO) it.kind = it.slot == 0 ? VKB_C0 : it.slot == 1 ? VKB_C1 : it.slot >= 3 && it.slot < 21 ? VKB_UBO : VKB_ZEROS;
            else if (b->kind == GFX_RES_SSBO) it.kind = VKB_STORAGE, it.slot = (int16_t)vkb_storage_slot(r, st, &uniform);
            else it.kind = texels ? VKB_TEXELS : b->kind == GFX_RES_IMG ? VKB_IMAGE : VKB_TEXTURE;
            if ((it.kind == VKB_TEXTURE && it.slot >= 128) || (it.kind == VKB_IMAGE && it.slot >= 32)) it.when = VKB_FIXED;
            const VkDescSlot *got = &cb.d[b->set][at[b->set]++];
            CHECK(cb.have[b->set]);
            compared++;
            int written = b->kind == GFX_RES_SSBO && r->flags & 1;
            if (written) CHECK(wrote[r->slot] == step);
            if (short_lived(&it)) {
                const Once *o = &once[st][it.kind][(uint8_t)it.slot];
                VkDescSlot w = right(&it);
                CHECK(o->step == step && (written || memcmp(&world, start, sizeof world) || (got->w[0] == w.w[0] && got->w[2] == w.w[2])));
                lived++;
                continue;
            }
            // Made under stamps that moved since. One move in a draw it must have caught up with; in check mode the move
            // may have come after it
            if (written || moves > (strcmp(fast, "check") != 0)) continue;
            VkDescSlot w = right(&it);
            if (memcmp(got, &w, 24)) {
                printf("step %d: %s binding %u (kind %d, stage %d, slot %d) holds %llx %llx %llx\n", step, dispatch ? "dispatch" : "draw", i, it.kind, st, it.slot, (unsigned long long)got->w[0], (unsigned long long)got->w[1], (unsigned long long)got->w[2]);
                fflush(stdout), _Exit(1);
            }
        }
    }
}

static const VkbOps ops = {make, stamps, ahead, transient};

static void bind_something(void) {
    int st = (int[]){NVN_STAGE_VS, NVN_STAGE_FS, NVN_STAGE_CS}[rnd(9) ? rnd(2) : 2];
    uint32_t i;
    p_bind_buf b = {st, 0, rnd(40) * 256, 64 + rnd(3)};
    switch (rnd(5)) {
    case 0: case 1: i = rnd(rnd(3) ? 5 : 18), ex->ubo[st][i] = b, ex->dirt.ubo[st] |= 1u << i; break;
    case 2: i = rnd(16), ex->ssbo[st][i] = b, ex->dirt.ssbo[st] |= 1u << i; break;
    case 3: i = rnd(32), ex->img[st][i] = rnd(50), ex->dirt.img[st] |= 1u << i; break;
    default: i = rnd(rnd(3) ? 12 : 128), ex->tex[st][i] = rnd(50), ex->dirt.tex[st][i >> 6] |= 1ull << (i & 63);
    }
}

static void run(const char *setting, int steps) {
    fast = setting;
    VkBinds *b = vkb_new(&ops);
    uint64_t idle = 0;
    int last = 0, forgot = 1;
    memset(&cb, 0, sizeof cb), cb_no++;
    for (int end = step + steps; step < end; step++) {
        restless = step % 20000 < 3000 ? 60 : 0;
        ctx.validation = step % 50000 > 40000;
        if (rnd(300) == 0) {
            vkb_forget(b), memset(&cb, 0, sizeof cb), cb_no++, forgot = 1;
            if (rnd(2)) {               // the bound state was replaced: no marks
                for (int i = 0; i < 40; i++) bind_something();
                memset(&ex->dirt, 0, sizeof ex->dirt);
            }
            ex->chunked = rnd(8) == 0, renamed = 0;
        }
        if (rnd(40000) == 0) { vkb_forget_pipelines(b), forgot = 1; CHECK(!vkb_fragment_textures(b)); }
        vk_mem_counting = step % 30000 > 29000;
        moves = 0;
        int quiet = rnd(4) == 0, id = quiet ? last : (int)rnd(4) ? last - last % 10 + (int)rnd(10) : (int)rnd(PIPES);
        if (!quiet) {
            for (uint32_t n = rnd(4); n; n--) bind_something();
            if (rnd(12) == 0) world.buf[rnd(4)]++;
            if (rnd(12) == 0) world.tex[rnd(4)]++;
            if (rnd(6) == 0) ex->prog_serial++, ex->dirt.prog = 1;
            if (rnd(20) == 0) base_instance = rnd(4);
            if (rnd(10) == 0) alias = rnd(3);
            if (rnd(5) == 0) loose += rnd(300);
        }
        if (ex->chunked && rnd(2)) renamed++;
        const VkPipeInfo *p = cur = &pipe[id];
        VkbStamps start = world;
        uint64_t m0 = makes, c0 = cmds, r0 = ex->recorded;
        if (p->bind_point == VK_PIPELINE_BIND_POINT_COMPUTE) {
            typeof(cb) was = cb;
            memset(&cb, 0, sizeof cb);
            vkb_dispatch(b, ex, p);
            verify(p, 1, &start), cb = was, forgot |= !quiet;
            CHECK(ex->recorded - r0 == cmds - c0);
            continue;
        }
        vkb_draw(b, ex, p, base_instance, alias);
        if (vk_mem_counting) {          // every use is counted
            uint64_t uses = 0;
            for (uint32_t i = 0; i < p->n_bindings; i++) uses += p->bindings[i].kind == GFX_RES_SSBO || (p->bindings[i].kind == GFX_RES_UBO && p->bindings[i].res->slot < 2);
            CHECK(makes - m0 >= uses);
        }
        verify(p, 0, &start);
        CHECK(ex->recorded - r0 == cmds - c0);
        memset(&ex->dirt, 0, sizeof ex->dirt);
        const uint64_t *tex = vkb_fragment_textures(b);
        for (uint32_t i = 0; i < p->n_bindings; i++) {
            const VkPipeBinding *x = &p->bindings[i];
            for (int k = 0; k < x->count && x->kind == GFX_RES_TEX && x->stage == GFX_STAGE_FS; k++)
                if (x->res->slot + k < 128) CHECK(tex[(x->res->slot + k) >> 6] >> ((x->res->slot + k) & 63) & 1);
        }
        // Nothing changed since the draw before: only what is made for every draw may be made, and nothing recorded
        if (quiet && !forgot && !ex->chunked && !vk_mem_counting && step % 20000 > 3000 && !strcmp(setting, "1")) {
            uint64_t each = 0;
            int other = 0;          // writes move the stamps, a short-lived descriptor is made again
            for (uint32_t i = 0; i < p->n_bindings; i++) {
                const VkPipeBinding *x = &p->bindings[i];
                int st = x->stage == GFX_STAGE_VS ? NVN_STAGE_VS : NVN_STAGE_FS, uniform;
                each += x->kind == VK_PIPE_SUPPORT || (x->kind == GFX_RES_SSBO && vkb_storage_slot(x->res, st, &uniform) < 0);
                other |= x->kind == GFX_RES_SSBO && x->res->flags & 1;
                for (uint32_t j = 0; j < i; j++) {      // one slot in two bindings
                    const VkPipeBinding *y = &p->bindings[j];
                    if (x->kind != y->kind || x->stage != y->stage || !x->res) continue;
                    int a = x->res->slot, c = y->res->slot;
                    other |= x->kind == GFX_RES_SSBO ? x->res->handle == y->res->handle : a < c + y->count && c < a + x->count;
                }
            }
            for (int s = 0; s < 2; s++) for (int k = 0; k < 8; k++) for (int i = 0; i < 256; i++) other |= once[s][k][i].step == step;
            if (!other) { CHECK(makes - m0 == each && cmds == c0); idle++; }
        }
        forgot = 0;
        last = id;
    }
    VkbCounts c = vkb_take_counts(b);
    CHECK(!c.wrong);
    if (!strcmp(setting, "1")) CHECK(idle > (uint64_t)steps / 60);
    if (!strcmp(setting, "check")) CHECK(c.checked > 1000);
    vkb_forget_pipelines(b);
}

static int slot_at(int stage, int byte, int cbuf, int want_uniform) {
    int uniform, s = vkb_storage_slot(&(GfxShaderRes){.handle = (uint16_t)(byte / 4), .cbuf_slot = (int16_t)cbuf}, stage, &uniform);
    CHECK(uniform == want_uniform);
    return s;
}

int main(int argc, char **argv) {
    ex = calloc(1, sizeof *ex), sets = calloc(SETS, sizeof *sets);
    CHECK(slot_at(NVN_STAGE_VS, 0x110, 0, 0) == 0 && slot_at(NVN_STAGE_VS, 0x200, 0, 0) == 15 && slot_at(NVN_STAGE_VS, 0x210, 0, 0) == -1);
    CHECK(slot_at(NVN_STAGE_FS, 0x510, 0, 0) == 0 && slot_at(NVN_STAGE_FS, 0x600, 0, 0) == 15 && slot_at(NVN_STAGE_FS, 0x500, 0, 0) == -1);
    CHECK(slot_at(NVN_STAGE_CS, 0x310, 0, 0) == 0 && slot_at(NVN_STAGE_CS, 0x210, 0, 1) == 0 && slot_at(NVN_STAGE_CS, 0x300, 0, 1) == 15);
    CHECK(slot_at(NVN_STAGE_VS, 0x118, 0, 0) == -1 && slot_at(NVN_STAGE_VS, 0x110, 3, 0) == -1);
    for (int i = 0; i < PIPES; i++) pipe_new(i);
    run(argc > 1 ? argv[1] : "1", STEPS);
    uint64_t kept = makes;
    if (argc < 2 || !strcmp(argv[1], "1")) CHECK(fetched);
    printf("ok: %d steps, %llu descriptors compared, %llu made, %llu short-lived\n", step, (unsigned long long)compared, (unsigned long long)kept, (unsigned long long)lived);
    return 0;
}
