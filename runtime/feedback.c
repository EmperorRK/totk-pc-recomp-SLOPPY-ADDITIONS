// What becomes of a draw that samples a target of its own pass (docs/maxwell.md 1.9). Characters, ground and decals of the
// G-buffer do it: they read the albedo, normal or linear depth that the draws before left at their pixel, and mix with it.
// Without care the ground had dark blocks aligned to the screen on an RX 9070, and Tulin's spirit was not there.
//
// If something in the pass wrote the target since the last barrier (VkExec.fb_dirty), there are two ways (VkCtx.feedback):
// - VK_FEEDBACK_LAYOUT. Vulkan has a layout for this, in which a barrier inside the pass is enough. The image has to be in
//   it when the pass begins: the first time costs a new pass, and the image is remembered (VkTexImage.fb_learned).
// - VK_FEEDBACK_RESTART, for GPUs without it: a new pass every time. That comes with a full barrier.
//
// R32F linear depth needs a snapshot when the draw also writes it. A barrier orders earlier draws, but cannot order
// samples against writes of other fragments of this draw. On the RTX 3070, captures of the shrine's soft material
// blend point to those new depths selecting an empty G-buffer, producing flickering black blocks. Keep the normal
// blend and sample the depth before this draw instead. This path handles single-level, single-layer 2D colour
// images; other feedback attachments keep the existing layout/barrier handling.
// The copies are of the context that records whole submissions; a chunk has none.
#include "feedback.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "cfg.h"
#include "host.h"
#include "nvn_api.h"
#include "nvn_hmap.h"
#include "vk_msaa.h"
#include "vk_pass.h"
#include "vk_shader_sel.h"
#include "vk_views.h"

#define FB_COPIES 8
typedef struct { VkTexImage img; VmaAllocation alloc; uint64_t used, gen, view_id; } FeedbackCopy;
static FeedbackCopy feedback_copies[FB_COPIES];
static struct { VkImage source; FeedbackCopy *copy; } feedback_reads[8];
static uint32_t feedback_nreads;
static uint64_t feedback_clock, feedback_gen, feedback_view_id;
static struct {
    uint64_t pairs[8][2], key;
    uint32_t count;
} feedback_bindings;
// Reuse the first hazardous draw's snapshot while the frame and attachment set match. This approximates soft
// materials blending against an earlier opaque scene, avoiding a copy and render pass restart for every mesh.
// Writes by draws that read the snapshot themselves are left out of it; mode 2 copies before every draw. A write by
// any other draw or a clear drops it (feedback_snap_written, TOTK_FEEDBACK_SNAP_WRITES): the scene it holds is then
// out of date. Without that, an eligible draw earlier in the frame could snapshot linear depth before the terrain was
// drawn, and the field geoglyphs (fragment shader a3f389d1ef445d5c), which rebuild their position from that depth
// and discard outside their box, vanished in every frame with such a decal before them.
// Measured: game 1.2.1, Hyrule Field near geoglyph 04, frame dump pass 104.
static struct { uint64_t sig, gen; VkImage image; FeedbackCopy *copy; } feedback_pass_snap;
static nvn_hmap feedback_cutouts;

// Compare the actual source-to-view mapping. Copying new pixels into the same view keeps the binding valid.
// Keep the last nonempty mapping so empty draws can use key zero without invalidating a reusable key.
static void feedback_record_bindings(void) {
    uint64_t pairs[8][2];
    for (uint32_t i = 0; i < feedback_nreads; i++) {
        pairs[i][0] = (uint64_t)(uintptr_t)feedback_reads[i].source;
        pairs[i][1] = feedback_reads[i].copy->view_id;
    }
    size_t bytes = feedback_nreads * sizeof pairs[0];
    if (feedback_bindings.count != feedback_nreads || memcmp(feedback_bindings.pairs, pairs, bytes)) {
        memcpy(feedback_bindings.pairs, pairs, bytes);
        feedback_bindings.count = feedback_nreads;
        feedback_bindings.key++;
    }
}

uint64_t feedback_binding_key(const VkExec *ex) {
    return !ex->chunked && feedback_nreads ? feedback_bindings.key : 0;
}

// The first shrine capture implicated a cutout material draw. Classify by fragment termination rather than a
// particular game's shader bytecode hash; self-reading and blended materials are checked separately below.
// FEEDBACK_R32_COPY=2 retains the old all-material snapshot path for comparison.
static int feedback_is_cutout(const GfxShader *fs) {
    if (!feedback_cutouts.klen) nvn_hm_init(&feedback_cutouts, sizeof fs);
    uintptr_t cached = (uintptr_t)nvn_hm_get(&feedback_cutouts, &fs);
    if (cached) return (int)cached - 1;
    uint64_t words;
    const uint32_t *w = gfx_shader_spirv(fs, &words);
    int cutout = 0;
    for (uint64_t i = 5; i < words;) {
        uint32_t n = w[i] >> 16, op = w[i] & 0xffff;
        if (!n || i + n > words) { cutout = 1; break; }
        // OpKill, OpTerminateInvocation, OpDemoteToHelperInvocation (SPIR-V).
        if (op == 252 || op == 4416 || op == 5380) { cutout = 1; break; }
        i += n;
    }
    nvn_hm_put(&feedback_cutouts, &fs, (void *)(uintptr_t)(cutout + 1));
    return cutout;
}

// A wrong linear-depth read only shows up when the draw mixes its result with the G-buffer instead of replacing it.
// TotK does that two ways: fixed-function blending on the target, or a shader that samples a colour target it also
// writes and blends in the shader. The second way has blend_en = 0 and no discard, so neither the cutout test nor a
// blend test sees it; a shrine whose floor is drawn that way kept flickering. Both ways write what they sample, which
// is the hazard itself, so such a draw gets a snapshot. The linear-depth attachment is left out of that test: every
// eligible draw samples and writes it, and that alone does not colour the floor.
static int feedback_blended(const VkPipeState *s, uint32_t mask) {
    for (int i = 0; i < 8; i++)
        if (!(mask >> i & 1) && (s->color.blend_en >> i & 1) && vk_pipeline_target_wmask(s, i)) return 1;
    return 0;
}

// The captured self-blending shrine material reads and writes two G-buffer colours as well as linear depth.
// A single self-read colour also occurs in the field and is insufficient to identify this material.
static int feedback_reads_own_colour(const VkExec *ex, uint32_t mask, uint32_t wmask) {
    uint32_t colours = mask & wmask & 0xff;
    if (!(colours & (colours - 1))) return 0;
    uint32_t count = 0;
    for (; colours; colours &= colours - 1) {
        uint32_t i = (uint32_t)__builtin_ctz(colours);
        const VkTexImage *src = ex->color[i].img;
        if (src && src->format != VK_FORMAT_R32_SFLOAT && ++count == 2) return 1;
    }
    return 0;
}

// The present's frame counter and current attachment images. This is a reuse heuristic, not a content version:
// clears and writes to unchanged attachments do not change it. Snapshot-induced pass restarts keep the signature.
static uint64_t feedback_pass_sig(const VkExec *ex) {
    uint64_t h = 0xcbf29ce484222325ull ^ (uint64_t)__atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    h = (h ^ ex->pass_ncolor) * 0x100000001b3ull;
    for (uint32_t i = 0; i < 8; i++)
        h = (h ^ (uint64_t)(uintptr_t)(i < ex->pass_ncolor ? ex->color[i].image : VK_NULL_HANDLE)) * 0x100000001b3ull;
    return (h ^ (uint64_t)(uintptr_t)ex->depth.image) * 0x100000001b3ull;
}

// TOTK_FEEDBACK_DEBUG=1: one line per distinct shader/attachment/decision at its first sighting,
// plus a running summary. A player's run then says which feedback draws the snapshot covers and what copying every
// eligible material would cost there.
static struct {
    uint64_t draws, eligible, copied, cutout, blended, own, skipped, stale, last[8];
    struct { const GfxShader *fs; uint32_t mask, wmask, blend_en; uint8_t ncolor, cut, blend, copied; } seen[48];
    int nseen;
} fb_stat;

static int feedback_debug(void) {
    static int on = -1;
    if (on < 0) {
        const char *v = cfg_get("TOTK_FEEDBACK_DEBUG");
        on = v && *v && strcmp(v, "0");
    }
    return on;
}

static uint64_t feedback_spv_hash(const GfxShader *fs) {
    uint64_t words, h = 0xcbf29ce484222325ull;
    const uint32_t *w = gfx_shader_spirv(fs, &words);
    for (uint64_t i = 5; i < words; i++) h = (h ^ w[i]) * 0x100000001b3ull;
    return h;
}

static void feedback_note(const VkPipeState *s, const GfxShader *fs, uint32_t mask, uint32_t wmask,
                          int cut, int blend, int copied) {
    for (int i = 0; i < fb_stat.nseen; i++)
        if (fb_stat.seen[i].fs == fs && fb_stat.seen[i].mask == mask && fb_stat.seen[i].wmask == wmask &&
            fb_stat.seen[i].blend_en == s->color.blend_en && fb_stat.seen[i].copied == copied) return;
    if (fb_stat.nseen >= 48) return;
    uint8_t ncolor = 0;
    for (int i = 0; i < 8; i++) if (s->color_fmt[i]) ncolor = (uint8_t)(i + 1);
    fb_stat.seen[fb_stat.nseen++] = (typeof(fb_stat.seen[0])){fs, mask, wmask, s->color.blend_en, ncolor,
                                                              (uint8_t)cut, (uint8_t)blend, (uint8_t)copied};
    rt_log("vk_exec: feedback draw spv=%016llx ncolor=%u cutout=%d blend=%d mask=%#x wmask=%#x blend_en=%#x "
           "fmt=%d,%d,%d,%d,%d,%d,%d,%d copied=%#x", (unsigned long long)feedback_spv_hash(fs), ncolor, cut, blend,
           mask, wmask, s->color.blend_en, s->color_fmt[0], s->color_fmt[1], s->color_fmt[2], s->color_fmt[3],
           s->color_fmt[4], s->color_fmt[5], s->color_fmt[6], s->color_fmt[7], copied);
}

static void feedback_window(void) {
    static uint64_t calls;
    if (++calls & 4095 || !feedback_debug()) return;
    rt_log("vk_exec: feedback window: %llu feedback draws, %llu eligible attachments, %llu snapshots taken, "
           "%llu skipped (not cutout, blended or self-readable), %llu cutout shaders, %llu blended draws, "
           "%llu draws reading their own colour, %llu reusable snapshots dropped by a later write",
           (unsigned long long)(fb_stat.draws - fb_stat.last[0]), (unsigned long long)(fb_stat.eligible - fb_stat.last[1]),
           (unsigned long long)(fb_stat.copied - fb_stat.last[2]), (unsigned long long)(fb_stat.skipped - fb_stat.last[6]),
           (unsigned long long)(fb_stat.cutout - fb_stat.last[3]),
           (unsigned long long)(fb_stat.blended - fb_stat.last[4]), (unsigned long long)(fb_stat.own - fb_stat.last[5]),
           (unsigned long long)(fb_stat.stale - fb_stat.last[7]));
    fb_stat.last[7] = fb_stat.stale;
    fb_stat.last[0] = fb_stat.draws, fb_stat.last[1] = fb_stat.eligible, fb_stat.last[2] = fb_stat.copied;
    fb_stat.last[3] = fb_stat.cutout, fb_stat.last[4] = fb_stat.blended, fb_stat.last[5] = fb_stat.own;
    fb_stat.last[6] = fb_stat.skipped;
}

// TOTK_FEEDBACK_SNAP_WRITES: 1 (the default) drops the reusable snapshot at a write by another draw or a clear of
// its source; 0 keeps it for the rest of the frame, as before.
static int feedback_snap_writes(void) {
    static int on = -1;
    if (on < 0) on = cfg_int("TOTK_FEEDBACK_SNAP_WRITES");
    return on;
}

// The reusable snapshot (feedback_pass_snap) no longer matches its source: the next eligible draw copies again.
static void feedback_snap_written(void) {
    feedback_pass_snap.copy = NULL;
    if (feedback_debug()) fb_stat.stale++;
}

// A clear of colour attachment slot of the open pass (vk_passes.c clear) changes what a snapshot of it holds.
void vk_exec_feedback_cleared(const VkExec *ex, uint32_t slot) {
    if (!ex->chunked && feedback_pass_snap.copy && slot < 8 && ex->color[slot].image == feedback_pass_snap.image &&
        feedback_snap_writes())
        feedback_snap_written();
}

typedef struct { VkImage image; VmaAllocation alloc; VkvImage *views; } FeedbackRetired;
static void feedback_retired_free(void *arg) {
    FeedbackRetired *r = arg;
    VkCtx *c = vk_ctx();
    vkv_free(r->views);
    vmaDestroyImage(c->vma, r->image, r->alloc);
    free(r);
}

// Remove cached views now, but keep their handles and the image until the submission being recorded has finished.
static void feedback_copy_release(FeedbackCopy *f, uint64_t fence) {
    if (!f->img.image) return;
    FeedbackRetired *r = malloc(sizeof *r);
    if (!r) rt_fatal("vk: out of memory");
    *r = (FeedbackRetired){f->img.image, f->alloc, NULL};
    vk_texture_lock();
    r->views = vkv_take(r->image);
    vk_texture_unlock();
    if (fence) vk_completion_add(fence, feedback_retired_free, r);
    else feedback_retired_free(r);
    memset(f, 0, sizeof *f);
}

void feedback_copies_release(VkCtx *c) {
    (void)c;
    for (int i = 0; i < FB_COPIES; i++) feedback_copy_release(&feedback_copies[i], 0);
    feedback_nreads = 0;
    memset(&feedback_pass_snap, 0, sizeof feedback_pass_snap);
    nvn_hm_clear(&feedback_cutouts, NULL);
}

static FeedbackCopy *feedback_copy_get(VkExec *ex, const VkTexImage *src) {
    FeedbackCopy *best = NULL;
    for (int i = 0; i < FB_COPIES; i++) {
        FeedbackCopy *f = &feedback_copies[i];
        if (f->used == feedback_clock) continue;   // another attachment of this draw already uses it
        if (f->img.image && f->img.width == src->width && f->img.height == src->height) { best = f; break; }
        if (!best || f->used < best->used) best = f;
    }
    if (!best) rt_fatal("vk: too many linear-depth feedback attachments");
    if (!best->img.image || best->img.width != src->width || best->img.height != src->height) {
        feedback_copy_release(best, ex->fence);
        VkImageCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
            .format = VK_FORMAT_R32_SFLOAT, .extent = {src->width, src->height, 1}, .mipLevels = 1, .arrayLayers = 1,
            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
            .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT};
        VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
        if (vmaCreateImage(vk_ctx()->vma, &ci, &ai, &best->img.image, &best->alloc, NULL) != VK_SUCCESS)
            rt_fatal("vk: linear-depth feedback snapshot allocation failed");
        rt_log("vk_exec: linear-depth feedback snapshot %ux%u", src->width, src->height);
    }
    // A recreated VkImage can get a recycled handle. A changed swizzle or view type can select a different view
    // even on a reused image, so renew the binding identity independently of the copied contents.
    if (!best->view_id || best->img.view_type != src->view_type || best->img.aspect != src->aspect ||
        best->img.alpha_one != src->alpha_one || memcmp(best->img.chan, src->chan, sizeof src->chan) ||
        memcmp(best->img.swz, src->swz, sizeof src->swz)) best->view_id = ++feedback_view_id;
    VkImage image = best->img.image;
    best->img = *src;   // preserve the texture's swizzle and sampled-view metadata
    best->img.image = image;
    best->img.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    best->used = feedback_clock;
    return best;
}

static int feedback_copy_mode(void) {
    static int on = -1;
    if (on < 0) on = cfg_int("TOTK_FEEDBACK_R32_COPY");
    return on;
}

// Whether feedback_snapshot could act on a draw of the current pass: a cheap test before the texture scan. The debug
// counters cover every pass.
static int feedback_snapshot_possible(const VkExec *ex) {
    if (!feedback_copy_mode()) return 0;
    if (feedback_debug()) return 1;
    for (uint32_t i = 0; i < ex->pass_ncolor; i++)
        if (ex->color[i].img && ex->color[i].img->format == VK_FORMAT_R32_SFLOAT) return 1;
    return 0;
}

static uint32_t feedback_snapshot(VkExec *ex, const GfxShader *fs, uint32_t mask) {
    if (!mask) return 0;
    int on = feedback_copy_mode();
    if (!on) return 0;
    VkPipeState s = ex->pipe;
    s.fs = fs;
    uint32_t wmask = 0, elig = 0;
    for (uint32_t i = 0; i < ex->pass_ncolor; i++) {
        const VkExecTarget *t = &ex->color[i];
        const VkTexImage *src = t->img;
        if (vk_pipeline_target_wmask(&s, (int)i)) wmask |= 1u << i;
        if (!(mask >> i & 1) || !(wmask >> i & 1) || !src || src->format != VK_FORMAT_R32_SFLOAT ||
            src->type != VK_IMAGE_TYPE_2D || src->levels != 1 || src->layers != 1 || src->samples != 1 ||
            src->image != t->image || !(src->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) continue;
        elig |= 1u << i;
    }
    int debug = feedback_debug();
    if (!elig && !debug) return 0;
    int cut = feedback_is_cutout(fs);
    int blend = feedback_blended(&s, mask);
    int own = feedback_reads_own_colour(ex, mask, wmask);
    int skip = on == 1 && !cut && !blend && !own;
    if (debug) {
        uint64_t n = (uint64_t)__builtin_popcount(elig);
        fb_stat.draws++, fb_stat.cutout += (uint64_t)cut, fb_stat.blended += (uint64_t)blend;
        fb_stat.own += (uint64_t)own;
        fb_stat.eligible += n;
        if (skip) fb_stat.skipped += n;
        if (!elig || skip) feedback_note(&s, fs, mask, wmask, cut, blend, 0);
    }
    if (!elig || skip) return 0;
    feedback_clock++;
    uint32_t copied = 0;
    uint64_t sig = on == 1 ? feedback_pass_sig(ex) : 0;
    typeof(feedback_pass_snap) cached = feedback_pass_snap;
    if (on == 1 && cached.copy && cached.sig == sig && cached.copy->gen == cached.gen && cached.copy->img.image)
        for (uint32_t i = 0; i < 8; i++)
            if ((elig >> i & 1) && cached.image == ex->color[i].img->image) {
                // Reserve before allocating any other attachment, including lower-numbered ones.
                cached.copy->used = feedback_clock;
                break;
            }
    for (uint32_t i = 0; i < 8; i++) {
        if (!(elig >> i & 1)) continue;
        const VkTexImage *src = ex->color[i].img;
        copied |= 1u << i;
        // Two attachment slots may name the same image: one snapshot serves both.
        int found = 0;
        for (uint32_t k = 0; k < feedback_nreads; k++) if (feedback_reads[k].source == src->image) found = 1;
        if (found) continue;
        // Bind the cached snapshot without another copy. Reserve it so another attachment cannot overwrite it.
        if (on == 1 && cached.copy && cached.sig == sig && cached.image == src->image &&
            cached.copy->gen == cached.gen && cached.copy->img.image) {
            feedback_reads[feedback_nreads++] = (typeof(feedback_reads[0])){src->image, cached.copy};
            continue;
        }
        FeedbackCopy *f = feedback_copy_get(ex, src);
        f->gen = ++feedback_gen;
        vk_exec_barrier(ex);   // end rendering and put the source in GENERAL before the copy
        VkImageMemoryBarrier2 ib = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
            .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
            .srcAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT, .dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = f->img.image, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &ib};
        vkCmdPipelineBarrier2(ex->cb, &di);
        VkImageCopy region = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
            .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .extent = {src->width, src->height, 1}};
        vkCmdCopyImage(ex->cb, src->image, VK_IMAGE_LAYOUT_GENERAL, f->img.image, VK_IMAGE_LAYOUT_GENERAL, 1, &region);
        ex->recorded += 2;
        if (debug) fb_stat.copied++;
        feedback_reads[feedback_nreads++] = (typeof(feedback_reads[0])){src->image, f};
        if (on == 1) feedback_pass_snap = (typeof(feedback_pass_snap)){sig, f->gen, src->image, f};
    }
    if (debug) feedback_note(&s, fs, mask, wmask, cut, blend, (int)copied);
    feedback_record_bindings();
    if (!ex->in_pass) vk_exec_pass_begin(ex);   // the full barrier makes new copies visible to fragment sampling
    return copied;
}

// A new pass, behind a full barrier
static void begin_again(VkExec *ex) {
    vk_exec_pass_end(ex);
    if (ex->pass_samples > 1) vk_msaa_flush(ex);
    vk_exec_pass_begin(ex);
    ex->fr.fb_restarts++;
}

static void remember(const VkExec *ex, uint32_t attachments) {
    for (; attachments; attachments &= attachments - 1) {
        int i = __builtin_ctz(attachments);
        VkTexImage *img = (VkTexImage *)(i == 8 ? &ex->depth : &ex->color[i])->img;
        if (img && img->fb_usage) img->fb_learned = 1;
    }
}

uint32_t feedback_prepare(VkExec *ex, VkprReads *reads, const GfxShader *fs) {
    const int mode = vk_ctx()->feedback, layout = mode == VK_FEEDBACK_LAYOUT;
    // The copies are of the one context that records whole submissions. Chunks are recorded at the same time, and each begins
    // the pass it lands in anew.
    const int copies = !ex->chunked;
    if (copies) feedback_window(), feedback_nreads = 0;
    if (mode == VK_FEEDBACK_OFF || !fs || !ex->in_pass) return 0;
    // Usually nothing was written and nothing is in the layout. A draw that itself writes what it samples needs its copy
    // even then.
    if (!(ex->fb_dirty | ex->fbl_mask) && !(copies && feedback_snapshot_possible(ex))) return 0;
    uint32_t sampled = vkpr_sampled(reads, ex, NVN_STAGE_FS, fs);
    if (copies) sampled &= ~feedback_snapshot(ex, fs, sampled);
    const uint32_t stale = sampled & ex->fb_dirty;
    ex->fr.fb_draws += stale != 0;
    if (ex->pass_samples > 1) {
        // What is drawn into are images with more samples, and what is sampled are the game's. Nothing goes in a circle, but
        // the game's have to be brought up to date.
        if (stale) begin_again(ex);
        return 0;
    }
    if (stale & ~(layout ? ex->fbl_mask : 0)) {
        if (layout) remember(ex, stale);
        begin_again(ex);
    }
    return layout ? sampled & ex->fbl_mask : 0;
}

// The draw writes the target the pass's copy was made of, without sampling the copy: it is out of date.
static void copy_outdated(const VkExec *ex, const VkPipeState *s) {
    if (ex->chunked || !feedback_pass_snap.copy || !feedback_snap_writes()) return;
    for (uint32_t k = 0; k < feedback_nreads; k++)
        if (feedback_reads[k].copy == feedback_pass_snap.copy) return;
    for (uint32_t i = 0; i < ex->pass_ncolor; i++)
        if (ex->color[i].image == feedback_pass_snap.image && vk_pipeline_target_wmask(s, (int)i)) {
            feedback_snap_written();
            return;
        }
}

uint32_t feedback_written(VkExec *ex, const VkPipeState *s, uint32_t sampled) {
    if (vk_ctx()->feedback == VK_FEEDBACK_OFF) return 0;
    copy_outdated(ex, s);
    if (ex->depth.image && (s->ds.st || (s->ds.dt && s->ds.dw))) ex->fb_dirty |= 1u << 8;
    // All of them only for a draw that may be cut into runs. The rest is done with those not marked yet: finding out which
    // channels a state writes is the dear part.
    uint32_t colors = 0;
    for (uint32_t left = ((1u << ex->pass_ncolor) - 1) & (sampled ? ~0u : ~ex->fb_dirty); left; left &= left - 1) {
        int i = __builtin_ctz(left);
        if (ex->color[i].image && vk_pipeline_target_wmask(s, i)) colors |= 1u << i;
    }
    ex->fb_dirty |= colors;
    return sampled ? colors : 0;
}

// ---- feedback within one draw
// TotK's G-buffer decals (Hyrule Castle's floors: fragment shaders eca3008f8dd6b919, 9227b162aca00d33,
// adcdc043c21ff486) blend in the shader: each fragment samples the albedo and normal targets at its own pixel and
// writes them back with blending off, depth test LEQUAL and no depth writes. A decal mesh is several pieces in one
// indexed draw, and pieces overlap: where they do, the later piece has to read what the earlier one wrote, as with
// blending. Vulkan orders such a read only behind a barrier, so on an RTX 5070 the later piece read the earlier one's
// result in some 16x16 pixel tiles and the floor under it in others: tile and dirt swapping in screen-aligned squares
// that changed from frame to frame.
//
// Some depth-writing draws blend the same way: the foot of a lava fall (FldObj_DeathMtLavaFall_B_06, fragment shader
// d924b49c451e7047) mixes albedo, normal and glow with what it reads, and its three overlapping pieces swapped in
// squares. Such a draw is split when it has at most FB_SPLIT_DEPTH_TRIS triangles in at most FB_SPLIT_DEPTH_RUNS runs.
// Cave and terrain meshes (shader 7952156a8ff8a724, up to 900 runs a draw and 6,000-7,200 barriers a frame) write
// depth too and are recorded whole for that cost. While a draw writes depth, a nearer piece covers a
// farther one that it never meets in 3D, so every run gets a barrier.
//
// feedback_split records such a draw as runs of pieces in draw order, a piece being the triangles joined through
// shared vertex indices, with a vkpr_order between runs. With the depth test on and LESS, LEQUAL or EQUAL a
// fragment survives only at the surface already in the depth buffer, so two pieces meet at a pixel only where they
// meet in 3D: the runs are then grouped into batches, and a barrier goes in only before a run whose position bounds
// meet those of an earlier run of another piece in its batch (boxes_meet). Pieces that share positions but not
// indices, such as dirt laid over a tile with the same corners, stay different pieces and get their barrier. Without
// that depth test, or when the positions cannot be read, every run gets a barrier. The result is cached per recording
// context (VkExecDraw.FBS) while write-watch sees no writes to the index or position buffers.
//
// The bounds tolerance eps is the draw's largest extent over FB_SPLIT_EPS_DIV, so it means the same for positions in
// floats and in 16-bit integers. In Hyrule Castle's dining hall (3840x2160, RTX 5070) the largest decal draw has 23,924
// triangles in 12,298 runs, mostly two-triangle quads, which batch into 1,545 with this eps (1,427 with none, 8,255
// with an eps of a 64th); the frame records 282 feedback barriers on average, 3,102 at most.
//
// Limits keep the CPU work of a draw bounded: a batch holds at most FB_SPLIT_SCAN runs, so the bounds test of each run
// looks at no more than that many before it; a draw of more than FB_SPLIT_TRIS triangles or FB_SPLIT_MAX batches is
// recorded whole, as is one of more than FB_SPLIT_UNWATCHED_TRIS triangles whose indices are not write-watched (it
// would be split again at every draw); positions that are not write-watched over that size give a barrier per run.
enum {
    FB_SPLIT_MAX = 4096, FB_SPLIT_SCAN = 256, FB_SPLIT_TRIS = 1 << 16, FB_SPLIT_UNWATCHED_TRIS = 1 << 12,
    FB_SPLIT_EPS_DIV = 4096, FB_SPLIT_DEPTH_TRIS = 1 << 10, FB_SPLIT_DEPTH_RUNS = 8
};

static uint32_t find_root(uint32_t *par, uint32_t a) {
    while (par[a] != a) a = par[a] = par[par[a]];
    return a;
}

// The slot of key v among 2^(64 - shift) open-addressing slots: the top bits of a 64-bit multiplicative hash, which
// every bit of the key reaches.
static inline uint32_t hash_slot(uint32_t v, int shift) {
    return (uint32_t)((uint64_t)v * 0x9E3779B97F4A7C15ull >> shift);
}

static inline uint32_t read_index(const void *ib, int itype, uint32_t i) {
    return itype == NVN_INDEX_TYPE_UNSIGNED_BYTE    ? ((const uint8_t *)ib)[i]
           : itype == NVN_INDEX_TYPE_UNSIGNED_SHORT ? ((const uint16_t *)ib)[i]
                                                    : ((const uint32_t *)ib)[i];
}

// The pieces of the triangle list whose 3 * ntri indices of type itype are at ib, as runs of one piece in draw order:
// the triangle after each run into end[] and its piece into comp[], each with room for ntri. Returns the number of
// runs, 0 when memory runs out.
static uint32_t piece_runs(const void *ib, int itype, uint32_t ntri, uint32_t *end, uint32_t *comp) {
    uint32_t n = 3 * ntri, hn = 1;
    while (hn < 2 * n) hn <<= 1;
    int shift = 64 - __builtin_ctz(hn);
    uint32_t *key = malloc(sizeof *key * hn), *node = malloc(sizeof *node * hn), *par = malloc(sizeof *par * n),
             *tri = malloc(sizeof *tri * n);
    uint32_t runs = 0;
    if (key && node && par && tri) {
        memset(node, 0xff, sizeof *node * hn);
        uint32_t nodes = 0;
        for (uint32_t i = 0; i < n; i++) {   // vertex index -> union-find node, by open addressing
            uint32_t v = read_index(ib, itype, i), h = hash_slot(v, shift);
            while (node[h] != UINT32_MAX && key[h] != v) h = (h + 1) & (hn - 1);
            if (node[h] == UINT32_MAX) key[h] = v, node[h] = nodes, par[nodes] = nodes, nodes++;
            tri[i] = node[h];
        }
        for (uint32_t t = 0; t < ntri; t++)
            for (int k = 1; k < 3; k++) {
                uint32_t a = find_root(par, tri[3 * t]), b = find_root(par, tri[3 * t + k]);
                if (a != b) par[b] = a;
            }
        for (uint32_t t = 1; t <= ntri; t++) {
            uint32_t c = find_root(par, tri[3 * t - 3]);
            if (t < ntri && find_root(par, tri[3 * t]) == c) continue;
            comp[runs] = c, end[runs++] = t;
        }
    }
    free(key), free(node), free(par), free(tri);
    return runs;
}

static float half_to_float(uint16_t h) {
    uint32_t s = (uint32_t)(h >> 15) << 31, e = (h >> 10) & 31, m = h & 1023;
    if (e == 0) return m ? (s ? -1.0f : 1.0f) * (float)m * (1.0f / 16777216.0f) : 0.0f;
    uint32_t u = e == 31 ? (s | (255u << 23) | (m << 13)) : (s | ((e + 112) << 23) | (m << 13));
    float f;
    memcpy(&f, &u, sizeof f);
    return f;
}

static uint32_t pos_attr_bytes(uint32_t fmt) {
    switch (fmt) {
    case 0x22: case 0x2e: return 12;
    case 0x1d: case 0x29: case 0x1e: case 0x2a: case 0x20: case 0x2c: case 0x1f: case 0x2b: case 0x21: case 0x2d:
        return 6;
    default: return 0;
    }
}

static int decode_pos3(const uint8_t *p, uint32_t fmt, float out[3]) {
    switch (fmt) {
    case 0x22: case 0x2e:
        memcpy(out, p, 12);
        break;
    case 0x1d: case 0x29: {
        uint16_t h[3];
        memcpy(h, p, 6);
        out[0] = half_to_float(h[0]), out[1] = half_to_float(h[1]), out[2] = half_to_float(h[2]);
        break;
    }
    case 0x1e: case 0x2a: case 0x20: case 0x2c: {
        uint16_t u[3];
        memcpy(u, p, 6);
        out[0] = (float)u[0], out[1] = (float)u[1], out[2] = (float)u[2];
        break;
    }
    case 0x1f: case 0x2b: case 0x21: case 0x2d: {
        int16_t s[3];
        memcpy(s, p, 6);
        out[0] = (float)s[0], out[1] = (float)s[1], out[2] = (float)s[2];
        break;
    }
    default:
        return 0;
    }
    for (int c = 0; c < 3; c++)
        if (!(out[c] == out[c]) || out[c] > 1e30f || out[c] < -1e30f) return 0;
    return 1;
}

// The position bounds of each of the draw's nruns runs (they end at end[]) from vertex attribute 0, which the vertex
// shader reads as a position (VkExecDraw.fb_pos): min x, y, z then max x, y, z in box[], and the largest extent of the
// whole draw in *ext. Returns 0 when the attribute cannot be read on the host, or is not write-watched and the draw
// has more than FB_SPLIT_UNWATCHED_TRIS triangles; else the range read goes to *vb_lo and *vb_len and its write-watch
// generation to *vb_gen (*vb_tracked 0: not write-watched).
static int run_boxes(const VkExec *ex, const p_draw_idx *d, uint32_t nruns, const uint32_t *end, float (*box)[6],
                     float *ext, uint32_t ep, uint64_t *vb_lo, uint64_t *vb_len, uint32_t *vb_gen, int *vb_tracked) {
    va_st va;
    memcpy(&va, &ex->pipe.vattr[0], sizeof va);
    uint32_t need = pos_attr_bytes(va.fmt);
    if (!need || va.stream >= 16) return 0;
    uint32_t stride = ex->pipe.vstream[va.stream].stride;
    if (!stride || ex->pipe.vstream[va.stream].divisor) return 0;
    const NVNbufferRange *r = &ex->vbuf[va.stream];
    if (!r->address) return 0;
    const void *ib = (const void *)(uintptr_t)d->ibuf;
    uint32_t n = 3 * end[nruns - 1];
    int64_t min_v = INT64_MAX, max_v = INT64_MIN;
    for (uint32_t i = 0; i < n; i++) {
        int64_t vi = (int64_t)read_index(ib, d->itype, i) + d->base_vertex;
        if (vi < min_v) min_v = vi;
        if (vi > max_v) max_v = vi;
    }
    if (min_v < 0) return 0;
    uint64_t off_lo = (uint64_t)min_v * stride + va.offset, off_hi = (uint64_t)max_v * stride + va.offset + need;
    if (off_hi > r->size || off_hi < off_lo) return 0;
    uint64_t lo = r->address + off_lo, len = off_hi - off_lo;
    VkMemSpan sp;
    if (!vk_mem_resolve(lo, len, &sp) || sp.alloc) return 0;
    uint32_t gen = 0;
    int tracked = vk_mem_changed_snap(lo, len, 0, ep, &gen) >= 0;
    if (!tracked && n / 3 > FB_SPLIT_UNWATCHED_TRIS) return 0;
    float all[6] = {1e30f, 1e30f, 1e30f, -1e30f, -1e30f, -1e30f};
    for (uint32_t rr = 0, i = 0; rr < nruns; rr++) {
        float *b = box[rr];
        b[0] = b[1] = b[2] = 1e30f, b[3] = b[4] = b[5] = -1e30f;
        for (; i < 3 * end[rr]; i++) {
            int64_t vi = (int64_t)read_index(ib, d->itype, i) + d->base_vertex;
            float p[3];
            if (!decode_pos3((const uint8_t *)(uintptr_t)(r->address + (uint64_t)vi * stride + va.offset), va.fmt, p))
                return 0;
            for (int c = 0; c < 3; c++) {
                if (p[c] < b[c]) b[c] = p[c];
                if (p[c] > b[3 + c]) b[3 + c] = p[c];
            }
        }
        for (int c = 0; c < 3; c++) {
            if (b[c] < all[c]) all[c] = b[c];
            if (b[3 + c] > all[3 + c]) all[3 + c] = b[3 + c];
        }
    }
    *ext = fmaxf(all[3] - all[0], fmaxf(all[4] - all[1], all[5] - all[2]));
    *vb_lo = lo, *vb_len = len, *vb_gen = gen, *vb_tracked = tracked;
    return 1;
}

// Whether the boxes a and b (min x, y, z then max x, y, z) may hold a point of both pieces: on an axis along which
// either piece is flat (its extent at most eps) their ranges come within eps; on any other axis their ranges overlap
// by more than a point, since two pieces whose ranges only touch there meet at most on the plane between them, along
// an edge that the rasterizer gives to one of them.
static int boxes_meet(const float *a, const float *b, float eps) {
    for (int c = 0; c < 3; c++) {
        if (a[3 + c] - a[c] <= eps || b[3 + c] - b[c] <= eps) {
            if (a[c] > b[3 + c] + eps || b[c] > a[3 + c] + eps) return 0;
        } else if (a[c] >= b[3 + c] || b[c] >= a[3 + c]) {
            return 0;
        }
    }
    return 1;
}

// Groups the nruns runs that end at end[] into batches in draw order: a run starts a new batch when its box comes
// within eps of the box of an earlier run of another piece in the batch, or when the batch holds FB_SPLIT_SCAN runs.
// Writes the triangle after each batch over end[] and returns their number.
static uint32_t batch_runs(uint32_t nruns, uint32_t *end, const uint32_t *comp, float (*box)[6], float eps) {
    uint32_t nbatch = 0, bstart = 0;
    for (uint32_t rr = 1; rr < nruns; rr++) {
        if (rr - bstart == FB_SPLIT_SCAN) {
            end[nbatch++] = end[rr - 1], bstart = rr;
            continue;
        }
        for (uint32_t q = bstart; q < rr; q++) {
            if (comp[q] != comp[rr] && boxes_meet(box[rr], box[q], eps)) {
                end[nbatch++] = end[rr - 1], bstart = rr;
                break;
            }
        }
    }
    end[nbatch++] = end[nruns - 1];
    return nbatch;
}

// TOTK_FEEDBACK_SPLIT (feedback_split = auto|0|1): how many barriers a frame the split may add. 0 splits nothing, 1
// splits every eligible draw. auto splits every eligible draw except on AMD, where it stops at FB_SPLIT_AMD_BUDGET
// barriers a frame and records the frame's later decal draws whole. On AMD an in-pass barrier waits for the whole GPU
// to drain: the Lightning Temple entrance (game 1.2.1, scene 2496x1404) records 3,844 barriers a frame, and its
// G-buffer pass took 44.1 ms with them and 30.3 ms without on the Radeon iGPU of a Ryzen 7000 (Vulkan 1.4.315); an
// RTX 4090 spends 0.12 ms on 650 of them outside Nachoyah Shrine. On a Radeon RX 6600 at
// 2496x1404 a frame with the same draws took 14 ms of GPU time on 1.4.1, before the split, and 40-48 ms with it (issue
// #195, the Zonai walls by Nachoyah Shrine). Hyrule Castle's dining hall, the scene the split was made for, records
// 282 barriers a frame on average.
enum { FB_SPLIT_AMD_BUDGET = 256 };

static uint32_t feedback_split_cap(void) {   // barriers a frame; UINT32_MAX without a limit, 0 off
    static int64_t cap = -1;
    if (cap < 0) {
        const char *e = cfg_get("TOTK_FEEDBACK_SPLIT");
        cap = e && !strcmp(e, "0") ? 0
              : (e && !strcmp(e, "1")) || !vk_caps.amd ? UINT32_MAX : FB_SPLIT_AMD_BUDGET;
        rt_log("vk_exec: decal draws split for feedback: %s (feedback_split = %s)",
               !cap ? "off" : cap == UINT32_MAX ? "every one" : "up to 256 barriers a frame (AMD)", e && *e ? e : "auto");
    }
    return (uint32_t)cap;
}

// Takes need barriers of the frame's budget; 0 when they do not fit, and the draw is recorded whole. The contexts of a
// chunked replay record on several threads, so the count is atomic; the frame is gfx_counters.frames.
static int feedback_split_budget(uint32_t need) {
    static uint64_t frame;
    static uint32_t used;
    uint32_t cap = feedback_split_cap();
    if (cap == UINT32_MAX) return 1;
    if (need > cap) return 0;
    uint64_t f = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED), was = __atomic_load_n(&frame, __ATOMIC_RELAXED);
    if (was != f && __atomic_compare_exchange_n(&frame, &was, f, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED))
        __atomic_store_n(&used, 0, __ATOMIC_RELAXED);
    if (__atomic_add_fetch(&used, need, __ATOMIC_RELAXED) <= cap) return 1;
    __atomic_sub_fetch(&used, need, __ATOMIC_RELAXED);
    return 0;
}

// feedback_split's per-context 2-way cache (keyed by index and position buffers; kept while write-watch sees no writes).
enum { FB_SPLIT_SETS = 256, FB_SPLIT_WAYS = 2 };
typedef struct {
    uint64_t ibuf, vb_addr, vb_size, vb_lo, vb_len, pool_gen;
    uint32_t count, itype, vattr0, vb_stride, ib_gen, vb_gen, epoch, nbatch, batched;
    int32_t base_vertex;
    uint32_t *ends;
} FbSplitEnt;
struct FbSplits {
    FbSplitEnt e[FB_SPLIT_SETS][FB_SPLIT_WAYS];
    uint8_t rr[FB_SPLIT_SETS];
};

void feedback_forget_splits(FbSplits **kept) {
    if (!*kept) return;
    for (int s = 0; s < FB_SPLIT_SETS; s++)
        for (int w = 0; w < FB_SPLIT_WAYS; w++) free((*kept)->e[s][w].ends);
    free(*kept), *kept = NULL;
}

// The indexed draw being recorded (op_draw_idx), its indices bound: when its fragment shader samples a colour target
// it writes (loop->self), and it is a list of triangles whose indices the CPU can read, with depth writes off (decal
// draws) or few pieces, records it as runs of pieces with a vkpr_order between them, as the comment above says.
// Returns 0 when it does not, and the caller records the draw whole.
int feedback_split(VkExec *ex, FbSplits **kept, const FbDraw *loop, const VkPipeState *st, const p_draw_idx *d, int host_readable) {
    if (!loop->self || !feedback_split_cap() || d->prim != NVN_DRAW_PRIMITIVE_TRIANGLES ||
        d->instances > 1 || !host_readable || d->count < 6 || (uint32_t)d->count / 3 > FB_SPLIT_TRIS)
        return 0;
    if (!*kept && !(*kept = calloc(1, sizeof **kept))) return 0;
    static const uint32_t isize[3] = {1, 2, 4};
    uint32_t ntri = (uint32_t)d->count / 3;
    int dw = st->ds.dt && st->ds.dw;
    if (dw && ntri > FB_SPLIT_DEPTH_TRIS) return 0;
    uint64_t ib_bytes = (uint64_t)d->count * isize[d->itype];
    int df = st->ds.df;
    uint32_t batched = !dw && loop->position && ex->depth.image && st->ds.dt &&
                       (df == NVN_DEPTH_FUNC_LESS || df == NVN_DEPTH_FUNC_EQUAL || df == NVN_DEPTH_FUNC_LEQUAL);
    va_st va;
    memcpy(&va, &ex->pipe.vattr[0], sizeof va);
    uint32_t vb_stride = va.stream < 16 && !ex->pipe.vstream[va.stream].divisor ? ex->pipe.vstream[va.stream].stride : 0;
    uint64_t vb_addr = va.fmt && va.stream < 16 && vb_stride ? ex->vbuf[va.stream].address : 0;
    uint64_t vb_size = vb_addr ? ex->vbuf[va.stream].size : 0;
    uint32_t ep = vk_texture_epoch();
    uint64_t pgen = vk_mem_pool_gen();
    uint64_t kh = d->ibuf * 0x9E3779B97F4A7C15ull ^ vb_addr * 0xBF58476D1CE4E5B9ull ^
                  ((uint64_t)(uint32_t)d->count << 32) ^ ((uint64_t)ex->pipe.vattr[0] << 16) ^
                  ((uint64_t)vb_stride << 8) ^ (uint64_t)(uint32_t)d->base_vertex ^ (uint64_t)d->itype ^ batched << 4;
    uint32_t set = (uint32_t)((kh ^ (kh >> 32)) & (FB_SPLIT_SETS - 1));
    FbSplitEnt *e = NULL;
    int hit = 0;
    for (int w = 0; w < FB_SPLIT_WAYS; w++) {
        FbSplitEnt *cand = &(*kept)->e[set][w];
        if (cand->ibuf == d->ibuf && cand->vb_addr == vb_addr && cand->vb_size == vb_size &&
            cand->count == (uint32_t)d->count && cand->itype == (uint32_t)d->itype &&
            cand->base_vertex == d->base_vertex && cand->vattr0 == ex->pipe.vattr[0] &&
            cand->vb_stride == vb_stride && cand->pool_gen == pgen && cand->batched == batched) {
            e = cand, hit = 1;
            break;
        }
    }
    if (hit && e->epoch != ep) {
        uint32_t ib_now = 0, vb_now = 0;
        int ok = vk_mem_changed_snap(e->ibuf, ib_bytes, e->ib_gen, ep, &ib_now) == 0;
        if (ok && e->vb_len) ok = vk_mem_changed_snap(e->vb_lo, e->vb_len, e->vb_gen, ep, &vb_now) == 0;
        if (ok) e->ib_gen = ib_now, e->vb_gen = vb_now, e->epoch = ep;
        else hit = 0;
    }
    const uint32_t *ends = NULL;
    uint32_t nbatch = 0;
    uint32_t *tmp_end = NULL;
    if (hit) {
        nbatch = e->nbatch, ends = e->ends;
    } else {
        uint32_t ib_gen = 0;
        int ib_tracked = vk_mem_changed_snap(d->ibuf, ib_bytes, 0, ep, &ib_gen) >= 0;
        if (!ib_tracked && ntri > FB_SPLIT_UNWATCHED_TRIS) return 0;
        tmp_end = malloc(sizeof *tmp_end * ntri);
        uint32_t *comp = malloc(sizeof *comp * ntri);
        if (!tmp_end || !comp) return free(tmp_end), free(comp), 0;
        nbatch = piece_runs((const void *)(uintptr_t)d->ibuf, d->itype, ntri, tmp_end, comp);
        uint64_t vb_lo = 0, vb_len = 0;
        uint32_t vb_gen = 0;
        int vb_tracked = 1;
        if (nbatch >= 2 && batched) {
            float (*box)[6] = malloc(sizeof *box * nbatch);
            float ext = 0;
            if (box && run_boxes(ex, d, nbatch, tmp_end, box, &ext, ep, &vb_lo, &vb_len, &vb_gen, &vb_tracked))
                nbatch = batch_runs(nbatch, tmp_end, comp, box, ext / FB_SPLIT_EPS_DIV);
            else
                vb_lo = 0, vb_len = 0, vb_gen = 0, vb_tracked = 1;
            free(box);
        }
        free(comp);
        if (ib_tracked && vb_tracked) {
            if (!e) {
                int w = (*kept)->rr[set]++ & (FB_SPLIT_WAYS - 1);
                for (int k = 0; k < FB_SPLIT_WAYS; k++)
                    if (!(*kept)->e[set][k].ibuf) { w = k; break; }
                e = &(*kept)->e[set][w];
            }
            free(e->ends);
            e->ends = nbatch >= 2 && nbatch <= FB_SPLIT_MAX ? malloc(sizeof *e->ends * nbatch) : NULL;
            if (e->ends) memcpy(e->ends, tmp_end, sizeof *e->ends * nbatch);
            e->ibuf = d->ibuf, e->vb_addr = vb_addr, e->vb_size = vb_size, e->vb_lo = vb_lo, e->vb_len = vb_len;
            e->pool_gen = pgen, e->count = (uint32_t)d->count, e->itype = (uint32_t)d->itype;
            e->base_vertex = d->base_vertex, e->vattr0 = ex->pipe.vattr[0], e->vb_stride = vb_stride;
            e->ib_gen = ib_gen, e->vb_gen = vb_gen, e->epoch = ep, e->nbatch = nbatch, e->batched = batched;
            ends = e->ends;
            free(tmp_end), tmp_end = NULL;
        } else {
            ends = tmp_end;
        }
    }
    if (nbatch < 2 || nbatch > (dw ? FB_SPLIT_DEPTH_RUNS : FB_SPLIT_MAX) || !ends ||
        !feedback_split_budget(nbatch - 1))
        return free(tmp_end), 0;
    for (uint32_t r = 0, start = 0; r < nbatch; start = ends[r++]) {
        if (r) vkpr_order(ex, loop->self);
        vkCmdDrawIndexed(ex->cb, 3 * (ends[r] - start), 1, 3 * start, d->base_vertex, (uint32_t)d->base_instance);
        ex->recorded++;
    }
    free(tmp_end);
    ex->fb_dirty |= loop->written;   // the last batch wrote them after the barrier before it
    ex->fr.fb_splits++;
    return 1;
}

// The copy of a target that the draw being prepared samples in its place (feedback_prepare).
const VkTexImage *vk_exec_snapshot_of(const VkExec *ex, VkImage image) {
    for (uint32_t i = 0; !ex->chunked && i < feedback_nreads; i++)
        if (feedback_reads[i].source == image) return &feedback_reads[i].copy->img;
    return NULL;
}
