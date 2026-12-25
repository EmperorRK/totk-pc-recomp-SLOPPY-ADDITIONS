// The passes of the replay: see vk_passes.h.
//
// Every image stays in VK_IMAGE_LAYOUT_GENERAL, but for targets a draw of their own pass reads (feedback, below). One full
// barrier stands before each pass, clear, copy and dispatch, and none where nothing was recorded since the last.
#include "vk_passes.h"

#include <stdio.h>
#include <string.h>

#include "cfg.h"
#include "coop_core.h"
#include "host.h"
#include "vk_color_grade.h"
#include "vk_dlaa.h"
#include "vk_drawn.h"
#include "vk_hwrt.h"
#include "vk_msaa.h"
#include "vk_pass.h"
#include "vk_prof.h"
#include "vk_scene.h"
#include "vk_standin.h"
#include "vk_target.h"

#define ALL_STAGES VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT
#define WRITES VK_ACCESS_2_MEMORY_WRITE_BIT
#define READS_WRITES (VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT)
#define FEEDBACK VK_IMAGE_LAYOUT_ATTACHMENT_FEEDBACK_LOOP_OPTIMAL_EXT

static int icon_wait, merging;

int vk_exec_barrier_merge_on(void) { return merging; }

void passes_open(void) {
    icon_wait = cfg_bool("TOTK_PIPE_ICON_WAIT");
    merging = cfg_bool("TOTK_BARRIER_MERGE");
}

// Target 0..7 a colour, 8 the depth. Those a pass has are the ones with an image.
static VkExecTarget *target(VkExec *ex, int i) { return i < 8 ? &ex->color[i] : &ex->depth; }

// ---- targets

int passes_set(VkExec *ex, const p_set_rt *targets) {
    if (!memcmp(&ex->rt, targets, sizeof ex->rt)) return 0;
    ex->rt = *targets;
    ex->rt_resolved = 0;
    return 1;
}

int passes_resolve(VkExec *ex, int scan) {
    if (ex->rt_resolved) return 0;
    ex->rt_resolved = 1;
    const p_set_rt *r = &ex->rt;
    int makes = 0, slots = r->n > 8 ? 8 : r->n > 0 ? r->n : 0;
    for (int i = 0; i < 9; i++) {
        const tex_t *t = i == 8 ? r->depth : i < slots ? r->color[i] : NULL;
        const view_t *v = i == 8 ? (r->has_dview ? &r->dview : NULL) : r->has_cview[i] ? &r->cview[i] : NULL;
        // The scan is ahead of the recording: it only makes the texture the live one at its place (vk_texture_revive).
        const VkTexImage *img = !t ? NULL : scan ? vk_texture_revive(t, ex->pos) : vk_texture_get(t);
        makes |= target_of(t, v, img, i == 8, scan, target(ex, i));
        if (i == 0 && !scan) vk_color_alias_rt(&ex->color[0]);   // the colour grade's own picture in place of the scene
    }
    target_pass(ex, (uint32_t)slots);
    return makes;
}

static VkImageView attachment(const VkExecTarget *t) {
    VkImageView own = vk_color_alias_view(t->image);
    if (own) return own;
    if (t->stand_in) return t->stand_in;
    return vk_exec_target_view(t->img, t->format, t->view_type, t->aspect, t->level, t->base_layer, t->layers, t->blocks);
}

static uint64_t this_frame(void) { return __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED) + 1; }

int vk_exec_targets_recent(VkExec *ex, int any) {
    passes_resolve(ex, 0);
    uint64_t now = this_frame();
    int n = 0, old = 0, color = 0, depth = 0, fresh = 0;   // old: not in the last frame; fresh: a colour never drawn before
    for (int i = 0; i < 9; i++) {
        const VkExecTarget *t = target(ex, i);
        if (!t->image) continue;
        uint64_t f = drawn_before(t->image, t->level, t->base_layer, now);
        n++;
        if (f != now - 1) old++, fresh |= i < 8 && !f;
        else if (i < 8) color = 1;
        else depth = 1;
    }
    if (!any) return n && !old;
    if (color) return 1;
    if (!depth || fresh) return 0;
    // The pictures of items are drawn one after the other into colours an earlier item had, with one depth: what a draw
    // leaves out stays missing in the picture the game saves. They are square, with two colours or more; the faces of a
    // cube, which come back every frame, have one.
    int icon = n >= 3 && ex->pass_w == ex->pass_h && ex->pass_depth == VK_FORMAT_D32_SFLOAT;
    return !icon || !icon_wait;
}

void vk_exec_targets_describe(VkExec *ex, char *buf, size_t cap) {
    passes_resolve(ex, 0);
    uint64_t now = this_frame();
    size_t at = 0;
    snprintf(buf, cap, "no targets");
    for (int i = 0; i < 9 && at < cap; i++) {
        const VkExecTarget *t = target(ex, i);
        if (!t->image) continue;
        int n = snprintf(buf + at, cap - at, "%s%s %d format %d %ux%u slice %u, last drawn in frame %llu of %llu", at ? "; " : "",
                         i < 8 ? "colour" : "depth", i & 7, (int)t->format, t->width, t->height, t->base_layer,
                         (unsigned long long)drawn_before(t->image, t->level, t->base_layer, now), (unsigned long long)now);
        at += n > 0 ? (size_t)n : cap;
    }
}

// ---- barriers

// Images in the layout for feedback: a draw that samples a target of its own pass needs it (vk_exec_draw.c,
// feedback_prepare). A target seen to be read that way (fb_learned) goes into it with the barrier of each pass it is in,
// and out of it with the next barrier that has no pass wanting it.
typedef struct { VkImage image[9]; VkImageAspectFlags aspect[9]; int n; } Loops;

static int among(const VkImage *list, int n, VkImage image) {
    while (n > 0 && list[n - 1] != image) n--;
    return n > 0;
}

static VkImageMemoryBarrier2 move_to(VkImage image, VkImageAspectFlags aspect, int feedback) {
    return (VkImageMemoryBarrier2){
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2, .srcStageMask = ALL_STAGES, .srcAccessMask = WRITES,
        .dstStageMask = ALL_STAGES, .dstAccessMask = READS_WRITES,
        .oldLayout = feedback ? VK_IMAGE_LAYOUT_GENERAL : FEEDBACK, .newLayout = feedback ? FEEDBACK : VK_IMAGE_LAYOUT_GENERAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = image,
        .subresourceRange = {aspect, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS}};
}

static void barrier(VkExec *ex, const Loops *want) {
    vk_exec_pass_end(ex);
    ex->pass_storage = ex->pass_merged = 0;
    vk_exec_ub_flush(ex);   // uniform updates kept back during the pass are written now, in front of the barrier

    VkImageMemoryBarrier2 moves[18];
    uint32_t n = 0;
    for (int i = 0; i < ex->nfbl; i++)
        if (!among(want->image, want->n, ex->fbl_img[i])) moves[n++] = move_to(ex->fbl_img[i], ex->fbl_aspect[i], 0);
    for (int i = 0; i < want->n; i++)
        if (!among(ex->fbl_img, ex->nfbl, want->image[i])) moves[n++] = move_to(want->image[i], want->aspect[i], 1);
    if (n) {
        memcpy(ex->fbl_img, want->image, sizeof ex->fbl_img), memcpy(ex->fbl_aspect, want->aspect, sizeof ex->fbl_aspect);
        ex->nfbl = want->n;
        ex->fbl_serial++;
        ex->fr.fb_layouts += n;
    } else if (ex->barrier_at == ex->recorded) {
        return;
    }
    VkMemoryBarrier2 all = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = ALL_STAGES, .srcAccessMask = WRITES,
                            .dstStageMask = ALL_STAGES, .dstAccessMask = READS_WRITES};
    vkCmdPipelineBarrier2(ex->cb, &(VkDependencyInfo){.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1,
                                                      .pMemoryBarriers = &all, .imageMemoryBarrierCount = n,
                                                      .pImageMemoryBarriers = moves});
    ex->barrier_at = ++ex->recorded;
}

void vk_exec_barrier(VkExec *ex) { barrier(ex, &(Loops){.n = 0}); }

// The game's Barrier, about 1,200 a frame in water and decals: the next draw reads what the last one drew. A full barrier
// there ends the pass and moves every target. All that such a barrier asks for (NVN_BARRIER_ORDER_FRAGMENTS_BIT with or
// without INVALIDATE_TEXTURE) a draw that samples a target it writes brings with it: a barrier by region, inside the pass
// (vk_exec_draw.c, feedback_prepare). So the pass goes on. It cannot where
// - a draw of it may have written a storage buffer or image, which only a full barrier makes seen,
// - the barrier asks for more, or the layout for feedback is not in use,
// - a target is another image than its texture's: a stand-in's picture goes to the texture at the end of the pass.
// Reads a barrier by region does not order end the pass at the draw that makes them (vk_passreads.c, vkpr_unordered and
// vkpr_kept). What is left are draws that read the target they write. NVN orders them for every pixel and the region only
// for the pixel itself; a draw that read a neighbour would lean on the driver taking the whole target as the region, which
// desktop drivers do. Passes a frame in a shrine on RDNA2: 581 before, 128 with this; at a waterfall on RADV 1,105 and 117,
// and 8.3 and 4.1 ms of GPU time.
static int goes_on(const VkExec *ex, int bits) {
    enum { ORDER_FRAGMENTS = 0x10, INVALIDATE_TEXTURE = 0x02 };
    if (!ex->in_pass || !ex->bmerge || ex->pass_storage || vk_ctx()->feedback != VK_FEEDBACK_LAYOUT) return 0;
    if ((bits | INVALIDATE_TEXTURE) != (ORDER_FRAGMENTS | INVALIDATE_TEXTURE)) return 0;
    for (int i = 0; i < 8; i++)
        if (ex->color[i].img && ex->color[i].image != ex->color[i].img->image) return 0;
    return 1;
}

void passes_barrier(VkExec *ex, int bits) {
    if (goes_on(ex, bits)) {
        ex->pass_merged = 1;
        ex->fr.barrier_merged++;
        return;
    }
    ex->fr.pass_end_barrier += ex->in_pass != 0;
    if (rt_trace & RT_TRACE_GFX)
        for (int i = 0; i < 8; i++) ex->fr.barrier_bit[i] += (uint32_t)bits >> i & 1;
    vk_exec_barrier(ex);
}

// ---- a pass

// The GPU profiler's label for a pass (TOTK_PROF, vk_prof.c): the scene stage it belongs to, from its targets.
static VkProfScope prof_pass_scope(const VkExec *ex) {
    if (vk_scene_after_tonemap(NULL, NULL)) return PROF_GAME_HUD;
    VkScenePassKind k = vk_scene_classify_pass(ex);
    if (k == SCENE_PASS_GBUF) return PROF_GAME_GBUF;
    if (k == SCENE_PASS_SHADOW) return PROF_GAME_SHADOW;
    if (k == SCENE_PASS_LIGHTING) return PROF_GAME_LIGHT;
    if (k == SCENE_PASS_COMPOSITE) return PROF_GAME_COMP;
    if (!ex->pass_noatt && ex->depth.image && ex->depth.format == VK_FORMAT_D32_SFLOAT) {
        if (ex->pass_ncolor >= 6 && ex->color[0].format == VK_FORMAT_R8G8B8A8_UNORM &&
            ex->color[1].format == VK_FORMAT_R8G8B8A8_SRGB && ex->color[3].format == VK_FORMAT_R8G8B8A8_UNORM &&
            ex->color[5].format == VK_FORMAT_B10G11R11_UFLOAT_PACK32)
            return PROF_GAME_GBUF;
        if (ex->pass_ncolor == 1 && ex->color[0].format == VK_FORMAT_R32_SFLOAT)
            return PROF_GAME_DEPTH;
        if (ex->pass_ncolor == 2 && ex->pass_w >= 640 &&
            ex->color[0].format == VK_FORMAT_R8G8B8A8_SRGB && ex->color[1].format == VK_FORMAT_R8G8B8A8_UNORM)
            return PROF_GAME_DECAL;
        if (ex->pass_ncolor == 1 && ex->pass_w >= 640 && ex->color[0].format == VK_FORMAT_B10G11R11_UFLOAT_PACK32)
            return PROF_GAME_FWD;
        if (ex->pass_ncolor == 1 && ex->pass_w >= 640 && ex->color[0].format == VK_FORMAT_R16G16B16A16_SFLOAT)
            return PROF_GAME_TONEMAP;
    }
    if (!ex->pass_noatt && !ex->depth.image && ex->pass_ncolor >= 1 &&
        ex->color[0].format == VK_FORMAT_B10G11R11_UFLOAT_PACK32) {
        if (ex->pass_w <= 640 && ex->pass_w >= 20) return PROF_GAME_BLOOM;
        if (ex->pass_w <= 64) return PROF_GAME_PREPASS;
    }
    if (!ex->pass_noatt && ex->pass_w <= 256 && ex->pass_h <= 256) return PROF_GAME_PREPASS;
    return PROF_GAME_OTHER;
}

static VkRenderingAttachmentInfo keep(const VkExecTarget *t, int feedback) {
    return (VkRenderingAttachmentInfo){.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = attachment(t),
                                       .imageLayout = feedback ? FEEDBACK : VK_IMAGE_LAYOUT_GENERAL,
                                       .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD, .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
}

// The colours of the pass. A slot without a target has no image either, unless the driver needs one there (vk_standin.h);
// after the last target it never does, the pipelines end there too (vk_pipeline.c, target_count).
static void color_attachments(const VkExec *ex, VkRenderingAttachmentInfo out[8]) {
    int filled = 0;
    VkImageView none = VK_NULL_HANDLE;
    for (int i = (int)ex->pass_ncolor - 1; i >= 0; i--) {
        if (ex->color[i].image) {
            out[i] = keep(&ex->color[i], ex->fbl_mask >> i & 1);
            filled = 1;
            continue;
        }
        out[i] = (VkRenderingAttachmentInfo){.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        if (!filled || !vk_caps.null_attach) continue;
        if (!none) none = standin_empty(ex->pass_w, ex->pass_h, ex->pass_layers, ex->pass_samples);
        out[i].imageView = none, out[i].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
        out[i].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, out[i].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    }
}

// The pass's entry in the crash and timing marks. Its two marks stand outside the pass, right before and after it.
static void mark_begin(VkExec *ex) {
    VkPassMark *m = ex->mark = vk_pass_mark_begin(ex->cb, VK_MARK_PASS, ex->fence);
    if (!m) return;
    m->step = ex->mark_passes++;
    m->w = ex->pass_w, m->h = ex->pass_h, m->d = ex->pass_layers;
    m->ncolor = (uint8_t)ex->pass_ncolor;
    memcpy(m->color, ex->pass_color, sizeof m->color[0] * ex->pass_ncolor);
    m->depth = ex->pass_depth ? ex->pass_depth : ex->pass_stencil;
    // The shaders bound now, for a first draw that keeps them; one that does not puts its own here (vk_exec_draw.c).
    vk_exec_draw_shaders(ex, &m->first[0], &m->first[1]);
    ex->mark_draws0 = ex->fr.draws;
}

static uint32_t draws_since(const VkExec *ex, uint64_t start) {   // the counter starts anew at the end of a submission
    return (uint32_t)(ex->fr.draws - (ex->fr.draws >= start ? start : 0));
}

static void mark_end(VkExec *ex) {
    VkPassMark *m = ex->mark;
    if (!m) return;
    ex->mark = NULL;
    if ((m->draws = draws_since(ex, ex->mark_draws0))) vk_exec_draw_shaders(ex, &m->last[0], &m->last[1]);
    vk_pass_mark_end(ex->cb, m);
}

void vk_exec_pass_begin(VkExec *ex) {
    if (ex->in_pass) return;
    // What others have to do between the passes comes first; each of these may record passes and barriers of its own.
    coop_view_pass(ex);
    passes_resolve(ex, 0);
    vk_msaa_pre_pass(ex);
    vk_fx_pass_begin(ex);

    Loops want = {.n = 0};
    uint32_t feedback = 0;   // bit i: target i
    for (int i = 0, msaa = vk_msaa_will_attach(ex); i < 9 && !msaa; i++) {
        const VkExecTarget *t = target(ex, i);
        if (!t->image || !t->img || !t->img->fb_learned) continue;
        feedback |= 1u << i;
        if (among(want.image, want.n, t->image)) continue;   // two slices of one image
        want.image[want.n] = t->image;
        want.aspect[want.n++] = i < 8 ? VK_IMAGE_ASPECT_COLOR_BIT : t->img->aspect;
    }
    barrier(ex, &want);
    ex->fbl_mask = feedback, ex->fb_dirty = 0;
    ex->pass_serial++;
    ex->hwrt_pass_cap = (uint8_t)vk_hwrt_pass_prepare(ex);   // does ray tracing take this pass's triangles?
    ex->hwrt_xfb_active = 0;

    VkRenderingAttachmentInfo color[8], depth = {0}, stencil;
    color_attachments(ex, color);
    if (ex->depth.image) depth = keep(&ex->depth, feedback >> 8 & 1);
    stencil = depth;
    vk_msaa_attach(ex, color, &depth);   // with MSAA the pass draws into images with more samples
    mark_begin(ex);
    ex->prof_span = vk_prof_begin(ex->cb, prof_pass_scope(ex));
    ex->prof_draws0 = ex->fr.draws;
    vkCmdBeginRendering(ex->cb, &(VkRenderingInfo){.sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
                                                   .renderArea.extent = {ex->pass_w, ex->pass_h}, .layerCount = ex->pass_layers,
                                                   .colorAttachmentCount = ex->pass_ncolor, .pColorAttachments = color,
                                                   .pDepthAttachment = ex->pass_depth ? &depth : NULL,
                                                   .pStencilAttachment = ex->pass_stencil ? &stencil : NULL});
    ex->in_pass = 1;
    ex->recorded++, ex->fr.passes++;
}

// A stand-in was drawn into: what it holds goes to the texture it stands for.
static void bring_back(VkExec *ex, const VkExecTarget *t) {
    if (t->stand_in) ex->recorded += standin_return(ex->cb, t->image, t->base_layer, t->layers);
}

void vk_exec_pass_end(VkExec *ex) {
    if (!ex->in_pass) return;
    vk_hwrt_pass_end(ex);
    vk_exec_oq_pass_end(ex);
    vkCmdEndRendering(ex->cb);
    ex->in_pass = 0, ex->recorded++;
    if (ex->prof_span.slot >= 0) {
        vk_prof_end(ex->cb, &ex->prof_span, draws_since(ex, ex->prof_draws0));
        ex->prof_span.slot = -1;
    }
    mark_end(ex);
    for (int i = 0; i < 8; i++) bring_back(ex, &ex->color[i]);
    if (vk_dump_armed) vk_dump_pass_end(ex);
    uint64_t now = this_frame();
    for (int i = 0; i < 9; i++) {
        const VkExecTarget *t = target(ex, i);
        if (!t->image) continue;
        vk_texture_gpu_written(t->tex);
        drawn_note(t->image, t->level, t->base_layer, now);
    }
    vk_fx_pass_end(ex);
}

// Scissor 0, as large as the targets are scaled, inside the pass.
VkRect2D vk_exec_scissor(const VkExec *ex) {
    VkRect2D r = {{0, 0}, {ex->pass_w, ex->pass_h}};
    if (!ex->has_scissor) return r;
    int64_t scale = ex->pass_scale > 1 ? ex->pass_scale : 1;
    int64_t lo[2] = {ex->scissor.x * scale, ex->scissor.y * scale};
    int64_t hi[2] = {lo[0] + ex->scissor.w * scale, lo[1] + ex->scissor.h * scale};
    int64_t end[2] = {ex->pass_w, ex->pass_h};
    for (int i = 0; i < 2; i++) {
        if (lo[i] < 0) lo[i] = 0;
        if (hi[i] > end[i]) hi[i] = end[i];
        if (hi[i] <= lo[i]) return (VkRect2D){{0, 0}, {0, 0}};
    }
    return (VkRect2D){{(int32_t)lo[0], (int32_t)lo[1]}, {(uint32_t)(hi[0] - lo[0]), (uint32_t)(hi[1] - lo[1])}};
}

// ---- clears

// Without an open pass a clear of all of a target needs none. Vulkan can clear neither single slices of a volume nor the
// blocks of a compressed image that way. The scissor counts as the game set it, so a target with more texels than the
// game knows of is cleared in a pass.
static int clear_alone(const VkExec *ex, const VkExecTarget *t) {
    if (ex->in_pass || t->is3d || t->blocks || t->width != ex->pass_w || t->height != ex->pass_h) return 0;
    const p_scissor *s = &ex->scissor;
    return !ex->has_scissor || (s->x <= 0 && s->y <= 0 && (int64_t)s->x + s->w >= t->width && (int64_t)s->y + s->h >= t->height);
}

static void clear(VkExec *ex, const VkExecTarget *t, VkImageAspectFlags what, uint32_t slot, const VkClearValue *to) {
    int color = what == VK_IMAGE_ASPECT_COLOR_BIT;
    if (clear_alone(ex, t)) {
        vk_fx_before_clear(ex);
        vk_exec_barrier(ex);
        VkImageSubresourceRange part = {what, t->level, 1, t->base_layer, t->layers};
        if (color) vkCmdClearColorImage(ex->cb, t->image, VK_IMAGE_LAYOUT_GENERAL, &to->color, 1, &part);
        else vkCmdClearDepthStencilImage(ex->cb, t->image, VK_IMAGE_LAYOUT_GENERAL, &to->depthStencil, 1, &part);
        ex->recorded++;
        bring_back(ex, t);
        vk_texture_gpu_written(t->tex);
        return;
    }
    vk_exec_pass_begin(ex);
    VkClearRect where = {vk_exec_scissor(ex), 0, ex->pass_layers};
    if (!where.rect.extent.width) return;
    vkCmdClearAttachments(ex->cb, 1, &(VkClearAttachment){what, color ? slot : 0, *to}, 1, &where);
    ex->recorded++;
    ex->fb_dirty |= 1u << slot;
    if (color) vk_exec_feedback_cleared(ex, slot);
}

void passes_clear_color(VkExec *ex, const p_clear_color *c) {
    ex->fr.clears++;
    if (ex->render_disabled) return;
    passes_resolve(ex, 0);
    if (c->index < 0 || c->index > 7 || !ex->color[c->index].image) {
        SAY_ONCE("a clear of colour %d, where nothing can be drawn: left out", c->index);
        return;
    }
    if ((c->mask & 0xf) != 0xf) {   // Vulkan clears all channels; no clear of the game leaves some out
        if (c->mask & 0xf) SAY_ONCE("a clear of some channels only (%#x): left out", c->mask & 0xf);
        return;
    }
    const VkExecTarget *t = &ex->color[c->index];
    VkClearValue to;
    memcpy(&to.color, c->rgba, sizeof to.color);   // the game's bits, whatever the target counts in
    if (vk_color_is_alias(t->image)) to.color.float32[3] = 1.0f;   // the grade's picture is never transparent
    vk_msaa_capture_clear_color(t, &to.color);
    clear(ex, t, VK_IMAGE_ASPECT_COLOR_BIT, (uint32_t)c->index, &to);
}

void passes_clear_depth(VkExec *ex, const p_clear_ds *c) {
    if (ex->render_disabled) return;
    passes_resolve(ex, 0);
    const VkExecTarget *t = &ex->depth;
    if (!t->image) return;
    uint32_t bits = (uint32_t)c->stencil_mask & 0xff;
    VkImageAspectFlags what = (c->depth_mask ? VK_IMAGE_ASPECT_DEPTH_BIT : 0) | (bits == 0xff ? VK_IMAGE_ASPECT_STENCIL_BIT : 0);
    if (bits && bits != 0xff && t->aspect & VK_IMAGE_ASPECT_STENCIL_BIT)
        SAY_ONCE("a clear of some stencil bits only (%#x): left out", bits);
    if (!(what &= t->aspect)) return;
    VkClearValue to = {.depthStencil = {c->depth > 1.0f ? 1.0f : c->depth > 0.0f ? c->depth : 0.0f, (uint32_t)c->stencil & 0xff}};
    vk_msaa_capture_clear_ds(t, &to.depthStencil);
    clear(ex, t, what, 8, &to);
}
