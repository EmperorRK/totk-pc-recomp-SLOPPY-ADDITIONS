#include "vk_passreads.h"

#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "vk_color_grade.h"
#include "vk_shader_sel.h"

// The part of an image a texture handle shows.
typedef struct { VkImage image; uint32_t level, level_end, layer, layer_end; } Part;

// Handles come back in every pass, and what they show rarely changes.
enum { PARTS = 2048, SLOTS = 128, DEPTH = 8 };
typedef struct { uint64_t handle, token; Part part; uint32_t gen; } Shown;

// A stage's texture slots against the open pass. An answer stands as long as the slot's handle, the pass and what
// handles stand for do, whichever shader asks.
typedef struct {
    uint32_t pass, gen;
    int graded;                     // vk_color_alias_reading
    uint64_t known[SLOTS / 64];
    uint64_t handle[SLOTS];
    uint16_t seen[SLOTS];
    const GfxShader *sh;            // the last question and its answer, NULL: not to be used again
    uint32_t binds, answer;
} Slots;

struct VkprReads { int keep; Slots slots[2]; Shown shown[PARTS]; };

VkprReads *vkpr_new(int keep) {
    VkprReads *r = calloc(1, sizeof *r);
    if (!r) rt_fatal("vk: out of memory (reads of the pass)");
    r->keep = keep;
    return r;
}

static Part look_up(uint64_t handle) {      // texture lock held
    view_t v;
    int viewed = 0;
    const VkTexImage *i = vk_texture_by_id_locked((int)(handle & 0xfffff), &v, &viewed);
    if (!i) return (Part){0};
    Part p = {.image = i->image, .level_end = i->levels, .layer_end = i->layers};
    if (viewed && v.set_levels) p.level = v.base_level, p.level_end = v.base_level + (v.nlevels ? v.nlevels : i->levels);
    if (viewed && v.set_layers) p.layer = v.min_layer, p.layer_end = v.min_layer + (v.nlayers ? v.nlayers : i->layers);
    return p;
}

static int shows(const Part *p, const VkExecTarget *t, int graded) {
    if (!t->image) return 0;
    // The colour grade may stand in for a target: the game's handle still names the target itself
    if (p->image != t->image && !(graded && t->img && t->img->image == p->image && vk_color_is_alias(t->image))) return 0;
    if (t->level < p->level || t->level >= p->level_end) return 0;
    return t->is3d || (t->base_layer < p->layer_end && p->layer < t->base_layer + t->layers);   // a 3D image has no layers
}

static uint32_t attachments(const VkExec *ex, const Part *p, int graded) {
    if (!p->image) return 0;
    uint32_t m = shows(p, &ex->depth, graded) ? 1u << DEPTH : 0;
    for (uint32_t i = 0; i < ex->pass_ncolor && i < DEPTH; i++)
        if (shows(p, &ex->color[i], graded)) m |= 1u << i;
    return m;
}

typedef struct { VkprReads *r; const VkExec *ex; Slots *s; uint32_t gen; int graded, afresh, locked, moving; } Ask;

static Part part_of(Ask *a, uint64_t handle, int moves) {
    Shown *e = &a->r->shown[handle * 0xd6e8feb86659fd93ull >> 53];
    int keeps = !a->afresh && !moves;
    if (keeps && e->handle == handle && vks_still(&e->gen, e->token, handle, a->gen)) return e->part;
    uint64_t token = vks_token(handle);     // before the lookup, like gen
    if (!a->locked) vk_texture_lock(), a->locked = 1;
    Part p = look_up(handle);
    if (keeps) *e = (Shown){.handle = token ? handle : 0, .token = token, .part = p, .gen = a->gen};
    return p;
}

static uint32_t slot(Ask *a, uint64_t handle, uint32_t i) {
    if (!handle) return 0;
    Slots *s = a->s;
    int moves = vks_moves(a->ex, handle);
    a->moving |= moves;
    uint64_t bit = 1ull << (i & 63), *known = &s->known[i / 64];
    if (!a->afresh && !moves && *known & bit && s->handle[i] == handle) return s->seen[i];
    Part p = part_of(a, handle, moves);
    uint32_t m = attachments(a->ex, &p, a->graded);
    if (a->afresh) return m;
    if (moves) return *known &= ~bit, m;
    s->handle[i] = handle, s->seen[i] = (uint16_t)m, *known |= bit;
    return m;
}

static uint32_t walk(Ask *a, int stage, const GfxShaderRes *res, int n) {
    uint32_t m = 0;
    for (const GfxShaderRes *end = res + n; res < end; res++)
        for (int i = res->slot, last = i + (res->count > 1 ? res->count : 1); i < last; i++)
            if (i >= 0 && i < SLOTS) m |= slot(a, a->ex->tex[stage][i], (uint32_t)i);
    if (a->locked) vk_texture_unlock(), a->locked = 0;
    return m;
}

uint32_t vkpr_sampled(VkprReads *r, const VkExec *ex, int stage, const GfxShader *sh) {
    Slots *s = &r->slots[stage == NVN_STAGE_FS];
    uint32_t binds = stage == NVN_STAGE_FS ? ex->fs_tex_serial : ex->tex_serial;
    Ask a = {r, ex, s, .gen = vk_texture_slots_gen(), .graded = vk_color_alias_reading(), .afresh = !r->keep};     // before any lookup
    if (s->pass != ex->pass_serial || s->gen != a.gen || s->graded != a.graded) {
        s->pass = ex->pass_serial, s->gen = a.gen, s->graded = a.graded;
        s->sh = NULL, memset(s->known, 0, sizeof s->known);
    }
    int same = r->keep && s->sh == sh && s->binds == binds;
    if (same && r->keep == 1) return s->answer;

    const GfxShaderRes *res;
    int n = vks_textures(ex, sh, &res);
    uint32_t m = same ? s->answer : walk(&a, stage, res, n);
    s->sh = a.moving ? NULL : sh, s->binds = binds, s->answer = m;
    if (r->keep == 2 && !ex->chunked) {
        a.afresh = 1;
        uint32_t now = walk(&a, stage, res, n);
        static uint32_t told;
        if (now != m && vk_texture_slots_gen() == a.gen && __atomic_fetch_add(&told, 1, __ATOMIC_RELAXED) < 16)
            rt_log("vk_exec: bind_inc check: sampled attachments: %#x, kept %#x", now, m);
        return now;
    }
    return m;
}

// The full barrier the game asked for was left out for such a pass, and vkpr_order is for sampling fragments only: that
// leaves storage images, and textures of the vertex shader.
int vkpr_unordered(VkprReads *r, const VkExec *ex, const GfxShader *vs, const GfxShader *fs) {
    const GfxShaderRes *res;
    if (gfx_shader_resources(vs, GFX_RES_IMG, &res) || (fs && gfx_shader_resources(fs, GFX_RES_IMG, &res))) return 1;
    return gfx_shader_resources(vs, GFX_RES_TEX, &res) && vkpr_sampled(r, ex, NVN_STAGE_VS, vs);
}

// A draw that reads a target and writes it (blending in the shader, bits added to the G-buffer) reads its own pixel. One
// that only reads it, as blurs, occlusion and lighting do, usually looks at the pixels around as well, and those a
// by-region barrier leaves unordered.
uint32_t vkpr_kept(const VkExec *ex, const VkPipeState *s, uint32_t sampled) {
    uint32_t m = sampled & ex->fb_dirty, writes = (s->ds.dt && s->ds.dw) || s->ds.st ? 1u << DEPTH : 0;
    for (uint32_t left = m & 0xff; left; left &= left - 1) {
        int i = __builtin_ctz(left);
        if ((uint32_t)i < ex->pass_ncolor && vk_pipeline_target_wmask(s, i)) writes |= 1u << i;
    }
    return m & ~writes;
}

// Colour and depth are waited for apart: Hyrule Castle's dining hall has many of these in a frame, and with the depth
// writes in all of them an RTX 5070 took 2.4 ms for them at 3840x2160 instead of 0.9.
void vkpr_order(VkExec *ex, uint32_t attachments) {
    static const struct { uint32_t mask; VkPipelineStageFlags2 stage; VkAccessFlags2 access; } KIND[2] = {
        {0xff, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT},
        {1u << DEPTH, VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
         VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT},
    };
    VkMemoryBarrier2 b = {VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                          .dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT};
    for (int k = 0; k < 2; k++)
        if (attachments & KIND[k].mask) b.srcStageMask |= KIND[k].stage, b.srcAccessMask |= KIND[k].access, ex->fb_dirty &= ~KIND[k].mask;
    VkDependencyInfo d = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT,
                          .memoryBarrierCount = 1, .pMemoryBarriers = &b};
    vkCmdPipelineBarrier2(ex->cb, &d);
    ex->recorded++, ex->fr.fb_barriers++;
}
