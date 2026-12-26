// Runs runtime/vk_passreads.c against a plain model: textures that are made anew, handles that move, passes on their
// levels and layers. Every answer must be what looking everything up at that moment gives, and a draw like the one
// before must not look anything up. ARG: TOTK_BIND_INC, 1 as it ships, 0, 2 (its own check, which must find nothing).
// Compile with a runtime file's flags: clang <flags> tests/passreads_test.c runtime/vk_passreads.c -o t && ./t 1
#include "vk_passreads.h"
#include "vk_color_grade.h"
#include "vk_shader_sel.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { printf("line %d, step %d: %s\n", __LINE__, step, #c); fflush(stdout); _Exit(1); } } while (0)
enum { STEPS = 1000000, IDS = 300, IMAGES = 24, SHADERS = 12, STAND_IN = 90 };
static int step;
static uint64_t x = 88172645463325252ull;
static uint32_t rnd(uint32_t n) { x ^= x << 13, x ^= x >> 7, x ^= x << 17; return (uint32_t)(x >> 24) % n; }

void rt_fatal(const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); puts(" (fatal)"); fflush(stdout); _Exit(2); }
void rt_log(const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); puts(""); fflush(stdout); _Exit(3); }

// ---- textures
static VkTexImage images[IMAGES];
static struct { int image, viewed; view_t v; uint64_t token; int moves; } ids[IDS];
static uint32_t gen = 1, looked;
static uint64_t tokens = 1;             // never the same one twice
static int locked, grading;
void vk_texture_lock(void) { CHECK(!locked); locked = 1; }
void vk_texture_unlock(void) { CHECK(locked); locked = 0; }
uint32_t vk_texture_slots_gen(void) { return gen; }
uint64_t vk_texture_slot_token(int id) { return ids[id].token; }
int vk_texture_slot_moves(int id) { return ids[id].moves; }
const VkTexImage *vk_texture_by_id_locked(int id, view_t *v, int *viewed) {
    CHECK(locked && id && id < IDS);
    looked++;
    *viewed = ids[id].viewed;
    if (ids[id].viewed) *v = ids[id].v;
    else memset(v, 0x55, sizeof *v);        // says nothing without a view
    return ids[id].image < 0 ? NULL : &images[ids[id].image];
}
int vk_color_alias_reading(void) { return grading; }
int vk_color_is_alias(VkImage i) { return i == (VkImage)(uintptr_t)STAND_IN; }

static void make(int id) {
    ids[id].image = (int)rnd(IMAGES + 1) - 1, ids[id].viewed = (int)rnd(2);
    ids[id].v = (view_t){0};
    ids[id].v.set_levels = rnd(2), ids[id].v.base_level = rnd(3), ids[id].v.nlevels = rnd(3);
    ids[id].v.set_layers = rnd(2), ids[id].v.min_layer = rnd(4), ids[id].v.nlayers = rnd(3);
}

// ---- shaders
static GfxShaderRes res[SHADERS][8];
static int n_res[SHADERS], n_img[SHADERS];
#define SHADER(i) ((const GfxShader *)&res[i])
static int index_of(const GfxShader *s) { return (int)((const GfxShaderRes(*)[8])s - res); }
int gfx_shader_resources(const GfxShader *s, int kind, const GfxShaderRes **r) {
    CHECK(kind == GFX_RES_TEX || kind == GFX_RES_IMG);
    *r = res[index_of(s)];
    return kind == GFX_RES_TEX ? n_res[index_of(s)] : n_img[index_of(s)];
}
int vks_textures(const VkExec *ex, const GfxShader *s, const GfxShaderRes **r) { (void)ex; return gfx_shader_resources(s, GFX_RES_TEX, r); }

static uint32_t targets_written;
uint32_t vk_pipeline_target_wmask(const VkPipeState *s, int i) { (void)s; return targets_written >> i & 1 ? 15 : 0; }
static VkMemoryBarrier2 last;
static int barriers;
void vkCmdPipelineBarrier2(VkCommandBuffer c, const VkDependencyInfo *d) {
    CHECK(c == (VkCommandBuffer)7 && d->memoryBarrierCount == 1 && !d->bufferMemoryBarrierCount && !d->imageMemoryBarrierCount && d->dependencyFlags == VK_DEPENDENCY_BY_REGION_BIT);
    last = d->pMemoryBarriers[0], barriers++;
}

// ---- the model
static VkExec *ex;
static uint32_t reads_of(int stage, int sh) {
    uint32_t m = 0;
    for (int r = 0; r < n_res[sh]; r++)
        for (int k = 0; k < (res[sh][r].count ? res[sh][r].count : 1); k++) {
            int at = res[sh][r].slot + k;
            uint64_t h = at >= 0 && at < 128 ? ex->tex[stage][at] : 0;
            int id = (int)(h & 0xfffff);
            if (!h || ids[id].image < 0) continue;
            const VkTexImage *im = &images[ids[id].image];
            for (int t = 0; t < 9; t++) {
                const VkExecTarget *g = t < 8 ? &ex->color[t] : &ex->depth;
                if (t < 8 && t >= (int)ex->pass_ncolor) continue;
                if (!g->image || (g->image != im->image && !(grading && g->image == (VkImage)(uintptr_t)STAND_IN && g->img && g->img->image == im->image))) continue;
                const view_t *v = &ids[id].v;
                int hit = 0;
                for (uint32_t layer = g->base_layer; layer < g->base_layer + g->layers; layer++) {
                    int in_level = !ids[id].viewed || !v->set_levels ? g->level < im->levels : g->level >= v->base_level && g->level < v->base_level + (v->nlevels ? v->nlevels : im->levels);
                    int in_layer = !ids[id].viewed || !v->set_layers ? layer < im->layers : layer >= v->min_layer && layer < v->min_layer + (v->nlayers ? v->nlayers : im->layers);
                    hit |= in_level && (g->is3d || in_layer);
                }
                if (hit) m |= 1u << t;
            }
        }
    return m;
}

static void target(VkExecTarget *t) {
    *t = (VkExecTarget){0};
    if (rnd(6) == 0) return;
    int i = (int)rnd(IMAGES);
    t->image = images[i].image, t->img = &images[i], t->level = rnd(images[i].levels), t->layers = 1 + rnd(2), t->base_layer = rnd(4), t->is3d = rnd(8) == 0;
    if (rnd(5) == 0) t->image = (VkImage)(uintptr_t)STAND_IN;
    if (rnd(20) == 0) t->img = NULL;
}
static void pass(void) {
    ex->pass_serial++, ex->pass_ncolor = rnd(9);
    for (int i = 0; i < 8; i++) target(&ex->color[i]);
    target(&ex->depth);
}
static void bind(int stage, int at, uint64_t h) {
    if (ex->tex[stage][at] == h) return;
    ex->tex[stage][at] = h, ex->tex_serial++;
    if (stage == NVN_STAGE_FS) ex->fs_tex_serial++;
}

int main(int argc, char **argv) {
    int mode = argc > 1 ? atoi(argv[1]) : 1;
    ex = calloc(1, sizeof *ex), ex->cb = (VkCommandBuffer)7;
    for (int i = 0; i < IMAGES; i++) images[i] = (VkTexImage){.image = (VkImage)(uintptr_t)(i + 1), .levels = 1 + rnd(4), .layers = 1 + rnd(6)};
    for (int i = 1; i < IDS; i++) make(i), ids[i].token = rnd(6) ? 1 : 0;
    for (int s = 0; s < SHADERS; s++) {
        n_res[s] = (int)rnd(9), n_img[s] = s % 5 == 4;
        for (int r = 0; r < n_res[s]; r++) res[s][r].slot = (int16_t)(rnd(20) ? 58 + rnd(12) : 124 + rnd(8)), res[s][r].count = (uint16_t)rnd(4);
        if (n_res[s] && s == 3) res[s][0].slot = -1;
    }
    VkprReads *r = vkpr_new(mode);
    pass();
    uint64_t asked = 0, hits = 0, kept = 0, quiet = 0;
    for (step = 0; step < STEPS; step++) {
        int still = rnd(3) == 0;
        static int stage, sh;
        if (!still) {
            stage = rnd(4) ? NVN_STAGE_FS : NVN_STAGE_VS, sh = (int)rnd(SHADERS);
            if (rnd(12) == 0) pass();
            if (rnd(200) == 0) {            // the next submission: what moved in the last one has a new token
                ex->chunked = !ex->chunked, gen++;
                for (int i = 1; i < IDS; i++) if (ids[i].moves && ids[i].token) ids[i].token = ++tokens;
            }
            if (rnd(200) == 0) grading = !grading;
            for (uint32_t n = rnd(4); n; n--) bind(rnd(3) ? NVN_STAGE_FS : NVN_STAGE_VS, rnd(20) ? 58 + (int)rnd(12) : (int)rnd(128), rnd(8) ? (1 + rnd(IDS - 1)) | (uint64_t)rnd(3) << 20 : 0);
            if (rnd(5) == 0) {              // a texture is made anew: its token first, then the generation
                int id = 1 + (int)rnd(IDS - 1);
                make(id), ids[id].token = rnd(6) ? ++tokens : 0;
                if (rnd(3) == 0) ids[id].moves = !ids[id].moves;
                gen++;
            }
            if (rnd(20) == 0) gen++;        // something no handle shows
        }
        if (ex->chunked)                    // other chunks go on: a handle that moves shows another texture without notice
            for (int i = 0; i < 3; i++) { int id = 1 + (int)rnd(IDS - 1); if (ids[id].moves) make(id); }
        uint32_t before = looked, want = reads_of(stage, sh), got = vkpr_sampled(r, ex, stage, SHADER(sh));
        CHECK(got == want && !locked);
        if (still && mode == 1 && !ex->chunked) { CHECK(looked == before); quiet++; }
        asked++, hits += got != 0, kept += looked == before;

        ex->fb_dirty = rnd(512), targets_written = rnd(256);
        VkPipeState s;
        memset(&s, 0, sizeof s);
        s.ds.dt = rnd(2), s.ds.dw = rnd(2), s.ds.st = rnd(3) == 0;
        uint32_t left = vkpr_kept(ex, &s, got), expect = 0;
        for (uint32_t i = 0; i < 9; i++) {
            int writes = i < 8 ? i < ex->pass_ncolor && targets_written >> i & 1 : (s.ds.dt && s.ds.dw) || s.ds.st;
            if (got >> i & 1 && ex->fb_dirty >> i & 1 && !writes) expect |= 1u << i;
        }
        CHECK(left == expect);
        if (stage == NVN_STAGE_VS) {
            int fs = (int)rnd(SHADERS + 1) - 1;
            CHECK(!vkpr_unordered(r, ex, SHADER(sh), fs < 0 ? NULL : SHADER(fs)) == !(n_img[sh] || (fs >= 0 && n_img[fs]) || want));
        }
        uint32_t order = 1 + rnd(511), dirty = ex->fb_dirty, rec = ex->recorded;
        vkpr_order(ex, order);
        int c = !!(last.srcStageMask & VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT), d = !!(last.srcStageMask & VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT);
        CHECK(c == !!(order & 255) && d == order >> 8 && d == !!(last.srcStageMask & VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT));
        CHECK(!!(last.srcAccessMask & VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT) == c && !!(last.srcAccessMask & VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT) == d);
        CHECK(last.dstStageMask == VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT && last.dstAccessMask == VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        CHECK(ex->fb_dirty == (dirty & ~((c ? 255u : 0) | (d ? 256u : 0))) && ex->recorded == (int)rec + 1 && barriers == step + 1);
    }
    CHECK(quiet > 1000 || mode != 1);
    printf("ok: %llu questions, %llu with an attachment, %llu without a lookup; %u lookups\n", (unsigned long long)asked, (unsigned long long)hits, (unsigned long long)kept, looked);
    return 0;
}
