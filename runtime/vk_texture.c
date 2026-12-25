// Vulkan textures of the graphics layer: a VkImage cache keyed by storage
// GPU address plus descriptor, uploads again when page write generations (vk_memory.c) show the storage written,
// ReadTexels / WriteTexels, the write-back of rendered textures, the texture descriptor slots. The kind of image and its
// memory: vk_teximage.c; where texels lie: vk_texcopy.c; moving them: vk_texmove.c; samplers: vk_sampler.c.
//
// Behaviour ported from MacNativeGames games/totk/third_party/d2r_gfx/gfx/nvn @ b75be8cf (MIT, Copyright (c) 2026
// jhaizhou; origin d2r-mobile): which textures mirror their pool memory (nvn_mtl.m tex_mirrored, 3347-3362), the
// "GPU-owned" rule that stops re-uploads once the GPU rendered into a mirrored texture (nvn_mtl.m tex_mtl, 3366-3372),
// and the live texture at a storage address that a slot of a finalized texture follows (hle_nvn.c:373-393).
//
// Every image lives in VK_IMAGE_LAYOUT_GENERAL. Uploads are recorded into the upload batch of vk_memory.c; the replay
// submits it (vk_upload_flush) before a submission that samples the textures.
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "gfx.h"
#include "host.h"
#include "nvn_api.h"
#include "nvn_hmap.h"
#include "nvn_tex.h"
#include "tex.h"
#include "vk.h"
#include "vk_itemtype.h"
#include "vk_matlayer.h"
#include "vk_sampler.h"
#include "vk_teximage.h"
#include "vk_texmove.h"
#include "vk_exec.h"
#include "platform/platform.h"

typedef struct {
    uint64_t addr;
    nvn_texdesc d;
    uint8_t has_layout, layout[8], pad[7];
} TexKey;

typedef struct Tex {
    VkTexImage pub;               // first: vk_texture_get hands out &pub
    TexKey key;
    tex_t t;                      // the newest texture object seen with this key
    TexVkFormat f;
    VmaAllocation alloc;          // own memory; NULL when bound into pool memory
    VmaAllocation bound_to;       // the pool memory it is bound into
    uint32_t wgen;                // page generation of the last upload check
    uint32_t checked;             // submit_epoch of the last check from a draw binding
    int uploaded, released;
    uint32_t rev_epoch, rev_pos;  // the state scan made it live in that submission at that op (vk_texture_revive)
    uint32_t own_epoch, own_pos;  // a chunk made it GPU-owned in that submission at that op (vk_texture_gpu_written)
    uint32_t n_up;                // uploads of this entry (vk_texture_debug)
    int last_ch;                  // last vk_mem_changed result of make_fresh: 1 written, 0 clean, -1 not tracked
    struct Tex *next_at;          // other entries at the same storage address
    uint8_t gpu_dirty;            // mirrored, and the GPU wrote the image after the last write-back to the storage
    uint32_t gpu_gen;             // page generation when the GPU write that set gpu_dirty was recorded
    uint64_t gpu_seq;             // order of that GPU write among all of them (gpu_writes)
    uint64_t gpu_fence;           // fence of the submission that made that write (0: not recorded in one)
    uint64_t run_frame;           // mirrored: the frame of the newest GPU write
    uint8_t run;                  // frames in a row up to run_frame with a GPU write, counted up to WB_RUN
    int wr_part;                  // vk_exec_part_mark of the first write of submission wr_fence (keep_shared)
    uint64_t wr_fence;            // any entry: newest submission recorded to write its image (render, copy, clear,
                                  // storage binding); ReadTexels waits for it instead of draining the replay queue
    uint64_t wr_seq;              // order of the newest GPU write into its image among all entries (gpu_written_seq),
                                  // or of the one whose content alias_copy took; 0: never written by the GPU
    uint8_t listed;               // in owned[]
    uint8_t eager_cand;           // in eager_c[]: rendered by the value being recorded, snapshot not taken yet
    struct EagerSnap *eager;      // wb_eager: the staging copy of the image that value eager->value ended with
    struct EagerSnap *previous;   // grass cut map: the preceding frame's copy while the next one is in flight
    uint64_t wb_last;             // wb_eager: gpu_fence of the newest render a write-back took (0: never written back)
    uint8_t *snap;                // a texture that fills no page: its storage bytes when the GPU write was recorded
    struct Tex *rel_prev, *rel_next;   // while released: the list of released entries, oldest first
    uint64_t rel_ms;              // while released: when (coarse_ms)
    uint64_t rel_bytes;           // while released: its own memory, counted in rel_bytes_total
    uint64_t use_seq;             // order of the last creation or take-back among all entries
    uint64_t rel_seq;             // while released: use_seq of the newest entry placed before this release; an entry
                                  // with a later use_seq on overlapping storage replaced this one's bytes
} Tex;

// A slot keeps what vk_texture_by_id resolved for it, so a draw binding skips the key lookup and the address chain: the
// entry (ce), valid while the generation of its address (agen) is still cgen, the view and has_view handed out with it,
// and the submit_epoch of the last freshness check through the slot (cepoch). Hot fields first: a lookup that hits
// touches one or two cache lines.
typedef struct {
    struct Tex *ce;               // NULL: nothing cached (registered since, or never resolved)
    uint32_t cgen;                // agen of the slot's address when ce was resolved
    uint32_t cepoch;
    view_t cview;
    uint8_t chas_view, used, has_view;
    view_t v;
    tex_t t;
} TexSlot;
static PlatRMutex tex_lock;
static PlatOnce tex_once = PLAT_ONCE_INIT;
static nvn_hmap by_key = {.klen = sizeof(TexKey)};
static nvn_hmap by_addr = {.klen = 8};
static TexSlot *tslots;
static int ntslots;
static int nreleased;
static uint64_t rel_bytes_total;   // own memory of the released entries
static Tex *rel_head, *rel_tail;   // released entries in release order (sweep_released drops from the head)
static uint64_t n_uploads, n_reuploads;
// Re-uploads since the last perf line (tex_lock): all, and those of textures a WriteTexels wrote since their last upload.
// TOTK_TEX_ALIAS (default on; =0: a new image over live storage starts empty): a new descriptor over the storage of a
// live image that the GPU wrote gets that image's content (alias_copy). Counts since the last log line.
static int tex_alias = -1;
static uint64_t n_alias_copied, n_alias_upload, n_alias_uninit;
static uint32_t submit_epoch = 1;   // bumped per queue submit: draw bindings check a texture's storage once per submit
// Mirrored textures the GPU wrote into, sorted by address (vk_texture_cpu_stale, vk_texture_write_back). Changed under
// tex_lock and owned_lock; read under either.
static PlatMutex owned_lock = PLAT_MUTEX_INIT;
static Tex **owned;
static int nowned, cowned;
static uint64_t max_owned;   // largest storage size in owned[]
static uint64_t gpu_writes;  // GPU writes into mirrored textures so far: Tex.gpu_seq
static uint64_t gpu_written_seq;   // GPU writes into any texture so far: Tex.wr_seq
// Bumped whenever the entry a slot resolves to can change: an entry created or destroyed, released or taken back into
// use (the slot lookup and the follow of a finalized slot read only by_key, by_addr and the released flags).
static uint32_t tex_gen = 1;
// Bumped with tex_gen and whenever a slot is registered: what vk_texture_by_id returns for any slot may have changed.
static uint32_t slots_gen = 1;
static uint64_t n_checks;    // draw-binding storage checks (make_fresh_snap) since the last perf line
// tex_gen per storage address (hashed): a slot resolves through the entries at its own address only (slot_resolve), so
// a slot's resolution stays valid while its address's generation does. TotK finalizes and initializes transient
// textures every frame: about 90 tex_gen and 160 slots_gen bumps per frame in the monsters fight, one every 16 draws,
// which emptied every cache keyed on the global generations.
#define AGEN_N 4096
static uint32_t agen[AGEN_N];
static uint32_t arev[AGEN_N];   // per storage address (hashed): the submit_epoch of the state scan's last revival there
// Per slot id, for vk_texture_slot_token without the lock: the registration serial (bits 16-47; 0: never registered)
// and the address generation index (bits 0-15), one word so a reader gets a consistent pair. Fixed-size (slot ids are
// 20 bits), unlike tslots, which moves when it grows.
static uint64_t *sinfo;
static uint32_t *sepoch;   // per slot: the submit_epoch its entry was checked in (vk_texture_slot_checked), 0 none
static uint32_t reg_serial;

static uint32_t agen_idx(uint64_t addr) { return (uint32_t)(addr * 0x9E3779B97F4A7C15ull >> 52); }

// slots_gen is read without the lock (vk_texture_slots_gen), and the replay's per-slot memos (vk_exec_draw.c
// slot_still) take "generation moved, slot token unchanged" as "this slot still resolves the same" and stamp the new
// generation into the memo. So a writer publishes the slot token parts it changes (sinfo, agen) first and the generation
// last, with release order: a reader that loads the new generation (acquire) also sees the new token. Bumped the other
// way round, a reader between the two stores saw the new generation with the old token, stamped its stale answer (a
// view of the slot's old texture, an old texture type) as current, and kept it until the next bump, across
// submissions too. Callers hold tex_lock, the only writer.
static void slots_gen_publish(void) { __atomic_store_n(&slots_gen, slots_gen + 1, __ATOMIC_RELEASE); }

static void tex_gen_bump(uint64_t addr) {
    if (!++tex_gen) tex_gen = 1;
    uint32_t *g = &agen[agen_idx(addr)];
    __atomic_store_n(g, *g + 1, __ATOMIC_RELEASE);
    slots_gen_publish();   // after agen: see slots_gen_publish
    vk_bind_epoch_bump();   // after the generation it covers
}

static volatile int32_t tex_ready;
static void tex_init(void *p) {
    (void)p;
    __atomic_store_n(&tex_ready, 1, __ATOMIC_RELEASE);
    return;
}
static _Thread_local int tex_depth;   // how often this thread holds tex_lock (entry_of releases it for a wait)
static _Thread_local uint32_t tex_settles;   // entry_of waits of this thread (vk_texture_by_id_locked)
static void lock(void) {
    if (!__atomic_load_n(&tex_ready, __ATOMIC_ACQUIRE)) plat_once(&tex_once, tex_init, NULL);
    plat_rmutex_lock(&tex_lock);
    tex_depth++;
}
static void unlock(void) {
    tex_depth--;
    plat_rmutex_unlock(&tex_lock);
}
// vk_texture_register and vk_texture_release, which game threads reach from nvnTexturePoolRegisterTexture,
// nvnTextureFinalize and a re-initialize: a lock another thread holds (through an upload or a GPU wait) is timed for the
// `waits:` line (VKW_TEX). An uncontended take costs what lock() does.
static void lock_counted(void) {
    if (!__atomic_load_n(&tex_ready, __ATOMIC_ACQUIRE)) plat_once(&tex_once, tex_init, NULL);
    if (!plat_rmutex_trylock(&tex_lock)) {
        uint64_t t0 = plat_now_ns();
        plat_rmutex_lock(&tex_lock);
        vk_wait_note(VKW_TEX, plat_now_ns() - t0);
    }
    tex_depth++;
}

static uint32_t umax(uint32_t a, uint32_t b) { return a > b ? a : b; }
static uint32_t mip(uint32_t v, unsigned lv) { return umax(v >> lv, 1); }

static void make_key(const tex_t *t, TexKey *k) {
    memset(k, 0, sizeof *k);
    k->addr = (uintptr_t)t->mem;
    k->d = t->d;
    k->has_layout = t->has_layout;
    memcpy(k->layout, t->layout, 8);
}

// Keys equal apart from the descriptor's swizzle selectors: the same storage, format and geometry.
// The colour format without its sRGB decode: a target and its sRGB view share one texel layout (slot_resolve).
static int linear_format(int f) {
    switch (f) {
    case NVN_FORMAT_RGBA8_SRGB: return NVN_FORMAT_RGBA8;
    case NVN_FORMAT_RGBX8_SRGB: return NVN_FORMAT_RGBX8;
    case NVN_FORMAT_BGRA8_SRGB: return NVN_FORMAT_BGRA8;
    case NVN_FORMAT_BGRX8_SRGB: return NVN_FORMAT_BGRX8;
    default: return f;
    }
}

// The component order of a descriptor; one built without NVN's defaults names none and means the usual.
static void selectors(const nvn_texdesc *d, uint8_t out[4]) {
    static const uint8_t usual[4] = {NVN_TEXTURE_SWIZZLE_R, NVN_TEXTURE_SWIZZLE_G, NVN_TEXTURE_SWIZZLE_B, NVN_TEXTURE_SWIZZLE_A};
    const uint8_t named[4] = {(uint8_t)d->swizzle_r, (uint8_t)d->swizzle_g, (uint8_t)d->swizzle_b, (uint8_t)d->swizzle_a};
    memcpy(out, named[0] | named[1] | named[2] | named[3] ? named : usual, 4);
}

static int same_but_swizzle(const TexKey *a, const TexKey *b) {
    TexKey x = *a, y = *b;
    x.d.swizzle_r = x.d.swizzle_g = x.d.swizzle_b = x.d.swizzle_a = 0;
    y.d.swizzle_r = y.d.swizzle_g = y.d.swizzle_b = y.d.swizzle_a = 0;
    return !memcmp(&x, &y, sizeof x);
}

static VktTex texels_of(const Tex *e) { return (VktTex){&e->pub, &e->t, &e->f}; }

// ---------------------------------------------------------------- images
// UNDEFINED -> GENERAL; new depth / stencil images start cleared (LAS textures.c: the game copies depth
// without stencil, and the stencil of those images must not be whatever the memory held).
// The transition (with the depth clear after it) runs in the upload batch, ahead of the submission being recorded, and
// first waits for all earlier work on the queue: the new image's memory may be pool memory other targets share, or
// memory a released image had, and earlier passes may still use it. With no source stage, NVIDIA drivers ran it while
// those passes were still on the GPU, and the targets they left for later passes came back as tile-sized blocks of
// garbage: when Ascend starts or the ability wheel closes, new targets are made, and the half-size lighting buffer
// flashed the scene purple and white for a frame or two.
static void init_image(Tex *e, VkCommandBuffer cb) {
    VkImageMemoryBarrier2 ib = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                                .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                .srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT,
                                .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                                .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                .image = e->pub.image, .subresourceRange = {e->pub.aspect, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS}};
    VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &ib};
    vkCmdPipelineBarrier2(cb, &di);
    if (e->f.depth || e->f.stencil) {
        VkClearDepthStencilValue zero = {0.0f, 0};
        VkImageSubresourceRange rg = {e->pub.aspect, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS};
        vkCmdClearDepthStencilImage(cb, e->pub.image, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &rg);
        vkt_wait(cb, VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VKT_ANY);
    } else if (vk_fix_zero() && !e->bound_to && !e->pub.mirrored && !vkx_block_format(e->f.vk)) {
        // GPU-only storage that got memory of its own starts at zero, as the pool it stands for (vk_memory.c
        // alloc_physical). Images aliasing pool memory are not cleared: that would erase what other textures rendered
        // there; mirrored images are uploaded from their storage on first use.
        VkClearColorValue zero = {0};
        VkImageSubresourceRange rg = {e->pub.aspect, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS};
        vkCmdClearColorImage(cb, e->pub.image, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &rg);
        vkt_wait(cb, VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VKT_ANY);
    }
}

// A one-stream replay split into parts (vk_exec.c maybe_split) submits the upload batch ahead of the part being
// recorded, but after the parts of the same submission already on the queue. A new image's first transition there
// lands after what those parts rendered, not ahead of the whole submission as without parts: a new depth image is
// cleared to zero there (init_image), and some drivers initialise compression metadata in the transition itself (AMD's
// Windows driver zeroed 97% of a live RGBA16F 800x448 image that way). Both wipe the images sharing the new image's
// pool memory. On a GTX 1080 Ti a half-resolution RGBA16F target rendered in one part and read in the next came back
// with black blocks (issue #168); with no parts, or with that target in its own memory, it never did. At New Serenne
// Stable with a part every 8 draws, an RTX 4090 saw 130 of 400 such images changed, the bytes zeroed.
// So the transition keeps the content of the colour images at the same pool memory that the submission wrote: they
// are copied out before it and back after it, in the same batch, which leaves them as the submission without parts
// had them (its transition came before those writes). Images only earlier submissions wrote lose their content in
// both cases, as before.
enum { KEEP_MAX = 8 };
typedef struct { VkImage img; VkBuffer buf; VkBufferImageCopy *g; uint32_t n; } Kept;
static uint64_t n_kept_imgs, n_kept_imgs_bytes;
static volatile int32_t n_kept_logged;

// Copies of the first levels and layers of a colour image, one behind the other in a buffer of *bytes. NULL: the
// image's format stands in for another one, and its blocks have no size to go by.
static VkBufferImageCopy *whole_copies(const Tex *e, uint32_t levels, uint32_t layers, uint64_t *bytes) {
    VkcForm f;
    if (!vkc_form(e->t.d.format, &e->f, &f) || f.stands_in) return NULL;
    VkcShape s = {e->pub.width, e->pub.height, e->pub.depth, levels, layers};
    uint32_t n = levels * layers;
    VkcPart *p = malloc(n * sizeof *p);
    VkBufferImageCopy *g = malloc(n * sizeof *g);
    if (!p || !g) rt_fatal("vk: out of memory for the copies of an image");
    *bytes = vkc_parts(&s, f.image, 1, p);
    for (uint32_t i = 0; i < n; i++) g[i] = vkc_copy(&p[i], f.image, VK_IMAGE_ASPECT_COLOR_BIT);
    free(p);
    return g;
}

static int keep_shared(Tex *e, VkCommandBuffer cb, Kept *kept) {
    uint64_t fence = vk_exec_recording_fence();
    int part = vk_exec_part_mark();
    if (!e->bound_to || !fence || !part) return 0;
    VkDevice dev = vk_ctx()->device;
    VkMemoryRequirements rq;
    vkGetImageMemoryRequirements(dev, e->pub.image, &rq);
    uint64_t lo = e->pub.addr, hi = lo + rq.size, bytes = 0;
    int n = 0;
    const Tex *first = NULL;
    for (uint32_t i = 0; i < by_key.cap && n < KEEP_MAX; i++) {
        Tex *a = by_key.vals[i];
        // first written in a part already on the queue: one first written in this part has that write after the
        // batch, and may not have had its first transition yet when it was made in this part (alias_copy records it
        // inline)
        if (!a || a == e || a->bound_to != e->bound_to || a->wr_fence != fence || a->wr_part >= part || a->f.depth ||
            a->f.stencil || a->pub.samples > 1)
            continue;
        VkMemoryRequirements ar;
        vkGetImageMemoryRequirements(dev, a->pub.image, &ar);
        if (a->pub.addr >= hi || a->pub.addr + ar.size <= lo) continue;
        Kept k = {.img = a->pub.image, .n = a->pub.levels * a->pub.layers};
        uint64_t total;
        if (!(k.g = whole_copies(a, a->pub.levels, a->pub.layers, &total))) continue;
        if (!(k.buf = vk_exec_inline_buffer(total))) {   // goes with the submission
            free(k.g);
            continue;
        }
        if (!n) first = a, vkt_wait(cb, VKT_ANY, VKT_COPY_READ);
        vkCmdCopyImageToBuffer(cb, k.img, VK_IMAGE_LAYOUT_GENERAL, k.buf, k.n, k.g);
        kept[n++] = k;
        bytes += total;
    }
    if (n) {
        n_kept_imgs += (uint64_t)n, n_kept_imgs_bytes += bytes;
        const Tex *a = first;
        vkx_log(&n_kept_logged, "texture %#llx (%ux%u fmt %#x) made after a part of its submission was submitted: "
                    "kept %d images at its memory (%.2f MiB), the first %#llx (%ux%u fmt %#x)", (unsigned long long)e->pub.addr,
                    e->pub.width, e->pub.height, e->t.d.format, n, bytes / 1048576.0, (unsigned long long)a->pub.addr,
                    a->pub.width, a->pub.height, a->t.d.format);
    }
    return n;
}

static void keep_restore(VkCommandBuffer cb, Kept *kept, int n) {
    if (!n) return;
    vkt_wait(cb, VKT_ANY, VKT_COPY_WRITE);
    for (Kept *k = kept; k < kept + n; k++) {
        vkCmdCopyBufferToImage(cb, k->buf, k->img, VK_IMAGE_LAYOUT_GENERAL, k->n, k->g);
        free(k->g);
    }
    vkt_wait(cb, VKT_COPY_WRITE, VKT_ANY);
}

// The first transition of a new image, in the upload batch, which runs ahead of the submission being recorded. A chunk
// of a chunked replay records it into its own command buffer at its op instead when the image is bound into pool
// memory: the chunks before it may be on the GPU already, and a clear of the new image (its depth) there would land on
// what they rendered into the same storage for the chunks after them to read. The inventory and the quick weapon menu
// render the items' icons into new targets at the storage the frame's other targets share, and a black strip showed
// right of the quick menu for a frame where its new depth targets were cleared.
static void init_new(Tex *e) {
    int reopen = 0;
    VkCommandBuffer cb = e->bound_to && vk_exec_replay_pos() != UINT32_MAX ? vk_exec_inline_begin(&reopen) : VK_NULL_HANDLE;
    if (cb) {
        init_image(e, cb);
        vk_exec_inline_end(reopen);
        return;
    }
    cb = vk_upload_begin();
    Kept kept[KEEP_MAX];
    int n = keep_shared(e, cb, kept);
    init_image(e, cb);   // its first barrier waits for the copies out
    keep_restore(cb, kept, n);
    vk_upload_end();
}

// The entry for texture t and its image, whose first transition is still to be recorded (init_new, alias_copy).
static Tex *create_tex(const tex_t *t, const TexKey *k) {
    static volatile int32_t n_unmapped, n_unsupported;
    TexVkFormat f;
    if (!vk_ctx() || t->d.target == NVN_TEXTURE_TARGET_BUFFER) return NULL;
    if (!tex_vk_format(t->d.format, &f)) {
        vkx_log(&n_unmapped, "texture format %#x has no Vulkan format: %s", t->d.format, f.reason);
        return NULL;
    }
    if (!tex_vk_format_supported(&f)) {
        vkx_log(&n_unsupported, "texture format %#x: VkFormat %d lacks features %#x", t->d.format, (int)f.vk, (unsigned)f.need);
        return NULL;
    }
    VkxSpec s;
    VkxImage im;
    if (!vkx_create(t, &f, &s, &im)) return NULL;
    Tex *e = calloc(1, sizeof *e);
    if (!e) rt_fatal("vk: out of memory for a texture");
    e->key = *k, e->t = *t, e->f = f;
    e->alloc = im.own, e->bound_to = im.pool;
    e->pub = (VkTexImage){.image = im.image, .format = s.ci.format, .type = s.ci.imageType, .view_type = s.view, .aspect = s.aspect,
                          .usage = s.usage, .width = s.ci.extent.width, .height = s.ci.extent.height, .depth = s.ci.extent.depth,
                          .levels = s.ci.mipLevels, .layers = s.ci.arrayLayers, .samples = s.ci.samples, .addr = k->addr,
                          .alpha_one = f.alpha_one, .mirrored = (uint8_t)vkx_mirrored(t), .bound = im.pool != NULL,
                          .block_views = s.block_views, .fb_usage = s.loop, .scale = s.scale};
    memcpy(e->pub.chan, f.chan, sizeof f.chan);
    selectors(&t->d, e->pub.swz);
    return e;
}

static int owned_lower(uint64_t a) {
    int lo = 0, hi = nowned;
    while (lo < hi) {
        int m = (lo + hi) / 2;
        if (owned[m]->pub.addr < a) lo = m + 1;
        else hi = m;
    }
    return lo;
}

static void own_add(Tex *e) {
    if (e->listed) return;
    plat_mutex_lock(&owned_lock);
    if (nowned == cowned) {
        cowned = cowned ? 2 * cowned : 256;
        if (!(owned = realloc(owned, sizeof *owned * (size_t)cowned))) rt_fatal("vk: out of memory for the owned-texture list");
    }
    int i = owned_lower(e->pub.addr);
    memmove(owned + i + 1, owned + i, sizeof *owned * (size_t)(nowned - i));
    owned[i] = e;
    __atomic_store_n(&nowned, nowned + 1, __ATOMIC_RELEASE);
    if (e->t.L.size > max_owned) max_owned = e->t.L.size;
    e->listed = 1;
    plat_mutex_unlock(&owned_lock);
}

static void own_remove(Tex *e) {
    if (!e->listed) return;
    plat_mutex_lock(&owned_lock);
    for (int i = owned_lower(e->pub.addr); i < nowned && owned[i]->pub.addr == e->pub.addr; i++)
        if (owned[i] == e) {
            memmove(owned + i, owned + i + 1, sizeof *owned * (size_t)(nowned - i - 1));
            __atomic_store_n(&nowned, nowned - 1, __ATOMIC_RELEASE);
            break;
        }
    e->listed = 0;
    plat_mutex_unlock(&owned_lock);
}

static uint64_t own_bytes(const Tex *e);

static void rel_append(Tex *e) {
    e->rel_bytes = own_bytes(e);
    rel_bytes_total += e->rel_bytes;
    e->rel_next = NULL;
    e->rel_prev = rel_tail;
    if (rel_tail) rel_tail->rel_next = e;
    else rel_head = e;
    rel_tail = e;
}

static void rel_unlink(Tex *e) {
    rel_bytes_total -= e->rel_bytes;
    e->rel_bytes = 0;
    if (e->rel_prev) e->rel_prev->rel_next = e->rel_next;
    else rel_head = e->rel_next;
    if (e->rel_next) e->rel_next->rel_prev = e->rel_prev;
    else rel_tail = e->rel_prev;
    e->rel_prev = e->rel_next = NULL;
}

// A clock read per submit, for stamps on paths that run many times a frame.
static uint64_t coarse_ms;
static uint64_t use_counter;

// How long released entries wait until the game takes them back, split into those holding GPU-written content and the
// others (TOTK_TRACE=perf, vk_texture_released_log): where transient textures end and the tail that can go begins.
enum { AGE_1S, AGE_5S, AGE_30S, AGE_120S, AGE_LONG, AGE_N };
static const char *const age_name[AGE_N] = {"<1s", "<5s", "<30s", "<120s", ">=120s"};
static uint64_t takeback_n[2][AGE_N];
static int age_bucket(uint64_t ms) {
    return ms < 1000 ? AGE_1S : ms < 5000 ? AGE_5S : ms < 30000 ? AGE_30S : ms < 120000 ? AGE_120S : AGE_LONG;
}

// Keys of entries the pressure path dropped, to count the ones the game asks for again soon after: a drop that buys
// nothing and, for GPU-written content, loses it. Direct-mapped, a lost record only undercounts.
#define DROPPED_SLOTS 4096u
static struct { uint64_t hash, ms; } dropped[DROPPED_SLOTS];
static uint64_t n_recreated[2], n_recreated_written[2];   // index: within 10 s, later
static uint64_t key_hash(const TexKey *k) {
    uint64_t h = 0xcbf29ce484222325ull;
    const uint8_t *b = (const uint8_t *)k;
    for (size_t i = 0; i < sizeof *k; i++) h = (h ^ b[i]) * 0x100000001b3ull;
    return h | 1;
}
static void dropped_note(const Tex *e) {
    uint64_t h = key_hash(&e->key);
    dropped[h >> 3 & (DROPPED_SLOTS - 1)].hash = h ^ (uint64_t)(e->pub.gpu_owned != 0) << 1;
    dropped[h >> 3 & (DROPPED_SLOTS - 1)].ms = coarse_ms;
}
static void dropped_check(const TexKey *k) {
    uint64_t h = key_hash(k);
    unsigned i = h >> 3 & (DROPPED_SLOTS - 1);
    uint64_t was = dropped[i].hash;
    if (!was || (was & ~2ull) != (h & ~2ull)) return;
    int later = coarse_ms - dropped[i].ms >= 10000;
    n_recreated[later]++;
    if (was != h) n_recreated_written[later]++;
    dropped[i].hash = 0;
}

static void eager_forget(Tex *e);

static void destroy_tex(Tex *e) {
    eager_forget(e);
    own_remove(e);
    tex_gen_bump(e->key.addr);
    nvn_hm_del(&by_key, &e->key);
    Tex *head = nvn_hm_get(&by_addr, &e->key.addr);
    if (head == e) {
        if (e->next_at) nvn_hm_put(&by_addr, &e->key.addr, e->next_at);
        else nvn_hm_del(&by_addr, &e->key.addr);
    } else {
        for (Tex *p = head; p; p = p->next_at)
            if (p->next_at == e) { p->next_at = e->next_at; break; }
    }
    if (e->released) nreleased--, rel_unlink(e);
    // Another thread may hold &e->pub, taken under the lock and used after it (vk_texture_get, vk_texture_by_id: render
    // targets for a whole pass, vk_exec.c resolve_target, vk_texture_storage_bound_locked writes through it). Freed
    // here, that thread read a stale VkImage from freed memory, made views of it and cached them by that handle. The
    // record goes with the image, once the submission being recorded is done; gone keeps views of it out of the caches.
    e->pub.gone = 1;
    // The image of a present whose blit may still run: deferred frees cover it (vk_memory.c defer stamps at least the
    // value after the blit), logged so a device loss report shows whether the game does this
    uint64_t pf;
    if (vk_present_reads(e->pub.image, &pf)) {
        static uint64_t n;   // (under the texture lock) logged the 1st, 2nd, 4th, 8th... time
        if (!(++n & (n - 1)))
            rt_log("vk: texture %#llx freed while the present of frame %llu may still read its image (%llu times)",
                   (unsigned long long)e->key.addr, (unsigned long long)pf, (unsigned long long)n);
    }
    vk_exec_image_gone(e->pub.image);
    vk_defer_image(e->pub.image, e->alloc);
    free(e->snap);
    e->snap = NULL;
    vk_defer_free(e);
}

// TOTK_TEX_VRAM_PRESSURE (percent of the device-local budget, default 90; 0 = off): above it, each budget query drops up
// to PRESSURE_STEP released entries, oldest first, until the use is back under the line; a few at a time, for the reason
// above. Two kinds come back without loss:
//
// Overwritten: the game placed another texture on the entry's storage after releasing it, so on the Switch its bytes are
// gone too, and it has waited DEAD_AGE_MS. Transient render targets are taken back within a second or two (a stand-still
// field window: about 19000 take-backs under 1 s, 2 later than that, none after 30 s), while their leftovers at
// addresses the game's allocator moved on from stay released for good: 1.9 GiB of 2.0 GiB, nearly all of it render targets
// no storage can refill. Not bound through a finalized slot for DEAD_QUIET_SUBMITS either: such a slot still samples the
// entry (slot_resolve).
//
// Clean: mirrored ones the GPU never wrote, re-uploaded from their storage, at the cost of the upload, so after
// CLEAN_AGE_MS: without the wait a fight re-created about 500 of them per 10 s. Any other render target lives only in its
// image: dropping one that was merely old brought the texture back empty (black flashes in a Depths boss fight, ~170
// "left uninitialised" aliases a minute).
//
// TOTK_TEX_RELEASED_MIB (default 256; 0 = no cap): the same drops run while the released entries hold more own memory than
// that, under pressure or not. A 10-minute field run on the RX 9070 kept 818 MiB of them, 730 MiB with their storage
// taken by a later texture, while 23579 of 23660 take-backs came within a second and none after 120 s. With the
// cap the same route ended with 216 MiB of them, 1.1 GB less process commit and 1 GB less in VMA blocks; 15 dropped
// textures were created again, and the slow frames stayed the same.
#define PRESSURE_STEP 32
#define CLEAN_AGE_MS 5000u
#define DEAD_AGE_MS 30000u
#define DEAD_QUIET_SUBMITS 600u
#define DEAD_RETRY_QUERIES 8   // budget queries to skip after a search that found nothing
static int vram_pressure = -1;
static uint64_t released_cap;
static uint64_t n_pressure_drops, n_pressure_overwritten;

static int tex_by_addr(const void *a, const void *b) {
    const Tex *x = *(Tex *const *)a, *y = *(Tex *const *)b;
    return x->pub.addr < y->pub.addr ? -1 : x->pub.addr > y->pub.addr;
}

// All entries sorted by storage address, with the highest storage end up to each one: the input of storage_taken.
typedef struct { Tex **e; uint64_t *end; int n; } AddrIndex;

static int addr_index(AddrIndex *x) {
    x->n = 0;
    x->e = malloc(sizeof *x->e * (size_t)(by_key.n + 1));
    x->end = malloc(sizeof *x->end * (size_t)(by_key.n + 1));
    if (!x->e || !x->end) { free(x->e), free(x->end); return 0; }
    for (uint32_t i = 0; i < by_key.cap; i++)
        if (by_key.vals[i]) x->e[x->n++] = by_key.vals[i];
    qsort(x->e, (size_t)x->n, sizeof *x->e, tex_by_addr);
    uint64_t top = 0;
    for (int i = 0; i < x->n; i++) {
        uint64_t end = x->e[i]->pub.addr + x->e[i]->t.L.size;
        x->end[i] = top = end > top ? end : top;
    }
    return 1;
}

static void addr_index_free(AddrIndex *x) { free(x->e), free(x->end); }

// A texture placed after the release of x->e[i] overlaps its storage.
static int storage_taken(const AddrIndex *x, int i) {
    const Tex *e = x->e[i];
    for (int j = i; --j >= 0 && x->end[j] > e->pub.addr;)
        if (x->e[j]->pub.addr + x->e[j]->t.L.size > e->pub.addr && x->e[j]->use_seq > e->rel_seq) return 1;
    for (int j = i; ++j < x->n && x->e[j]->pub.addr < e->pub.addr + e->t.L.size;)
        if (x->e[j]->use_seq > e->rel_seq) return 1;
    return 0;
}

static uint64_t own_bytes(const Tex *e) {
    VkCtx *c = vk_ctx();
    if (!e->alloc || !c) return 0;
    VmaAllocationInfo ai;
    vmaGetAllocationInfo(c->vma, e->alloc, &ai);
    return ai.size;
}

static int dead_candidate(const Tex *e) {
    return e->alloc && (!e->checked || submit_epoch - e->checked >= DEAD_QUIET_SUBMITS);
}

// Drops overwritten entries until `need` bytes are free or the step is used up. The sort runs only under pressure, while
// an old enough entry exists, and rests for a while when it finds nothing to drop. Returns the bytes freed.
static uint64_t pressure_search_ns;   // longest search since the last mem: released line
// step: PRESSURE_STEP, or OOM_STEP from oom_release, which neither waits out nor starts the rest.
#define OOM_STEP 256
static uint64_t drop_overwritten(uint64_t need, int *dropped, int step) {
    static int rest;
    int urgent = step > PRESSURE_STEP;
    if (rest > 0 && !urgent) { rest--; return 0; }
    if (!rel_head || coarse_ms - rel_head->rel_ms < DEAD_AGE_MS) return 0;
    uint64_t t0 = plat_now_ns(), freed = 0;
    AddrIndex x;
    if (!addr_index(&x)) return 0;
    Tex *cand[OOM_STEP];
    int nc = 0;
    for (Tex *e = rel_head; e && nc < step && coarse_ms - e->rel_ms >= DEAD_AGE_MS; e = e->rel_next) {
        if (!dead_candidate(e)) continue;
        int lo = 0, hi = x.n;   // the first entry at e's address, then e among those
        while (lo < hi) {
            int m = (lo + hi) / 2;
            if (x.e[m]->pub.addr < e->pub.addr) lo = m + 1;
            else hi = m;
        }
        while (lo < x.n && x.e[lo] != e) lo++;
        if (lo < x.n && storage_taken(&x, lo)) cand[nc++] = e;
    }
    addr_index_free(&x);
    for (int i = 0; i < nc && freed < need; i++) {
        freed += own_bytes(cand[i]);
        dropped_note(cand[i]);
        destroy_tex(cand[i]);
        (*dropped)++, n_pressure_drops++, n_pressure_overwritten++;
    }
    if (!nc && !urgent) rest = DEAD_RETRY_QUERIES;
    uint64_t ns = plat_now_ns() - t0;
    if (ns > pressure_search_ns) pressure_search_ns = ns;
    return freed;
}

// Clean released entries, oldest first: mirrored ones the GPU never wrote, which come back from their storage.
static uint64_t drop_clean(uint64_t need, uint64_t freed, int *dropped, int step) {
    for (Tex *e = rel_head, *next; e && freed < need && *dropped < step && coarse_ms - e->rel_ms >= CLEAN_AGE_MS; e = next) {
        next = e->rel_next;
        if (!e->pub.mirrored || e->pub.gpu_owned || e->gpu_dirty) continue;
        freed += own_bytes(e);
        dropped_note(e);
        destroy_tex(e);
        (*dropped)++, n_pressure_drops++;
    }
    return freed;
}

// Released entries with another descriptor at the same address are replaced. TotK finalizes and initializes transient
// textures every frame, so a released entry is mostly taken back within frames; the rest are held to a number. Past
// RELEASED_MAX the ones that come back without loss go (drop_clean, drop_overwritten), looked for once per
// RELEASED_STEP releases, as each search walks the list. A render target whose only copy is its image stays, up to
// RELEASED_HARD: the oldest entry used to go whatever it was, and such a target came back empty. Never all at once:
// dropping everything when the count passed 4096 destroyed thousands of images in one frame, 333-422 ms frames every
// 40-50 s on a GTX 1050 Ti, then the textures still in use were created and uploaded again.
#define RELEASED_MAX 2048
#define RELEASED_HARD 3072
#define RELEASED_STEP 64
static void sweep_released(void) {
    static int wait;
    int over = nreleased - RELEASED_MAX;
    if (over <= 0) return;
    if (--wait <= 0) {
        int dropped = 0;
        wait = RELEASED_STEP;
        drop_clean(UINT64_MAX, 0, &dropped, over < RELEASED_STEP ? RELEASED_STEP : over);
        if (dropped < over) drop_overwritten(UINT64_MAX, &dropped, PRESSURE_STEP);
    }
    while (nreleased > RELEASED_HARD && rel_head) destroy_tex(rel_head);
}

static void sweep_pressure(void) {   // tex_lock held
    if (vram_pressure < 0) {
        const char *s = cfg_get("TOTK_TEX_VRAM_PRESSURE");
        vram_pressure = s && *s ? atoi(s) : 90;
        if (vram_pressure < 0 || vram_pressure > 100) vram_pressure = 90;
        const char *m = cfg_get("TOTK_TEX_RELEASED_MIB");
        released_cap = (m && *m ? strtoull(m, NULL, 10) : 256) << 20;
        rt_log("vk: released textures under VRAM pressure: %s%d%%; above %llu MiB of them: %s (TOTK_TEX_RELEASED_MIB)",
               vram_pressure ? "dropped above " : "off", vram_pressure, (unsigned long long)(released_cap >> 20),
               released_cap ? "dropped" : "no cap");
    }
    if (!rel_head || submit_epoch & 7) return;   // the budget query every 8 submits
    uint64_t need = released_cap && rel_bytes_total > released_cap ? rel_bytes_total - released_cap : 0;
    uint64_t used, budget;
    int exact;
    if (vram_pressure && vk_mem_vram(&used, &budget, &exact)) {
        uint64_t line = budget / 100 * (uint64_t)vram_pressure;
        if (used > line && used - line > need) need = used - line;
    }
    if (!need) return;
    int dropped = 0;
    uint64_t freed = drop_overwritten(need, &dropped, PRESSURE_STEP);
    drop_clean(need, freed, &dropped, PRESSURE_STEP);
}

// rt_oom_request (an allocation failed somewhere, oom.c): the same two kinds as sweep_pressure, as many as OOM_STEP
// whatever the budget says, and the headroom blocks. Never GPU-written content that lives only in its image. The memory
// comes back once the submission being recorded is done (destroy_tex defers the images). Texture lock held.
static void oom_release(void) {
    int dropped = 0;
    uint64_t freed = drop_overwritten(UINT64_MAX, &dropped, OOM_STEP);
    int overwritten = dropped;
    freed = drop_clean(UINT64_MAX, freed, &dropped, OOM_STEP);
    vk_headroom_release();
    static volatile int32_t n_logged;
    vkx_log(&n_logged, "out of memory: %d released textures dropped (%d overwritten, %d clean), %.0f MiB, %d kept",
                dropped, overwritten, dropped - overwritten, freed / 1048576.0, nreleased);
}

// ---------------------------------------------------------------- uploads
// Uploads made by this thread (vk_texture_uploads_here): TOTK_TEXCHK_PUSH=check tells whether a storage check it ran
// uploaded.
static _Thread_local uint32_t tex_uploads_here;
uint32_t vk_texture_uploads_here(void) { return tex_uploads_here; }

// The content id of a texture the game loaded from a file (VkTexImage.content_id): a hash of one small mip as its bytes
// lie in the texture's storage, with that mip's size. The storage address, by which the rest of this file knows a
// texture, changes from run to run; the id does not, so a list of surfaces kept between runs (the material layer's)
// can name a texture by it. The mip is the first one that fits 64x64: a few KiB, in every texture pack's copy of the
// same file a mip of its own, and the index of the game's files (vk_matlayer.c) hashes the same mip of each file.
// 0 for a linear or 3D texture, a multisampled one, or a mipped texture whose smallest mip is larger than 64x64.
// Single-mip block-linear 2D textures (common in modded armor TexToGo files) sample 64 evenly-spaced 64-byte slices
// (4096 bytes) across mip 0 so unrelated textures with solid border padding never collide.
static uint64_t content_id_of(const Tex *e, unsigned *level, uint32_t *bytes) {
    const tex_t *t = &e->t;
    const nvn_texdesc *d = &t->d;
    int bw, bh;
    if (!t->mem || !nvn_fmt_bpb(d->format, &bw, &bh) || nvn_tex_is_linear(d) || d->target == NVN_TEXTURE_TARGET_3D ||
        d->levels < 1 || d->samples > 1)
        return 0;
    unsigned lv = 0;
    while (lv + 1 < d->levels && (mip(d->width, lv) > 64 || mip(d->height, lv) > 64)) lv++;
    uint32_t w = mip(d->width, lv), h = mip(d->height, lv);
    if (d->levels >= 2 && (w > 64 || h > 64)) return 0;
    uint64_t off = nvn_tex_level_offset(d, lv), end = lv + 1 < d->levels ? nvn_tex_level_offset(d, lv + 1) : t->L.layer_size;
    if (end <= off || end > t->L.size) return 0;
    uint64_t total = end - off, n = total < 4096 ? total : 4096, hsh = 0xcbf29ce484222325ull;
    const uint8_t *p = (const uint8_t *)t->mem + off;
    if (d->levels == 1 && total > 4096) {
        for (uint64_t s = 0; s < 64; s++) {
            uint64_t base = (s * (total - 64)) / 63;
            for (uint64_t i = 0; i < 64; i++) hsh = (hsh ^ p[base + i]) * 0x100000001b3ull;
        }
    } else {
        for (uint64_t i = 0; i < n; i++) hsh = (hsh ^ p[i]) * 0x100000001b3ull;
    }
    hsh = (hsh ^ w) * 0x100000001b3ull, hsh = (hsh ^ h) * 0x100000001b3ull, hsh = (hsh ^ n) * 0x100000001b3ull;
    if (level) *level = lv;
    if (bytes) *bytes = (uint32_t)n;
    return hsh ? hsh : 1;
}

static void upload(Tex *e) {
    const tex_t *t = &e->t;
    const nvn_texdesc *d = &t->d;
    if (!nvn_fmt_bpb(d->format, NULL, NULL) || !t->mem) return;
    uint64_t p0 = perf_begin();
    VktTex x = texels_of(e);
    vkt_fill(&x, e->uploaded);
    if (e->uploaded) n_reuploads++, perf_count(PERF_CNT_TEX_REUP);
    else n_uploads++, perf_count(PERF_CNT_TEX_UP);
    {
        static int idlog = -1;   // TOTK_TEXID_LOG=1 (test): every upload's content id, to check it against the files
        if (idlog < 0) idlog = rt_knob("TEXID_LOG", "0");
        unsigned lv = 0;
        uint32_t nb = 0;
        e->pub.content_id = idlog || vk_matlayer_on() ? content_id_of(e, &lv, &nb) : 0;
        e->pub.matl_mark = e->pub.content_id ? vk_matlayer_mark(e->pub.content_id) : 0;
        e->pub.matl_map = e->pub.content_id ? vk_matlayer_map(e->pub.content_id) : 0;
        e->pub.item_gen = 0;
        if (idlog && e->pub.content_id) {
            const uint8_t *p = (const uint8_t *)t->mem + nvn_tex_level_offset(d, lv);
            rt_log("texid: %016llx fmt %#x %ux%u levels %u layers %u: level %u, %u bytes, first %02x%02x%02x%02x%02x%02x%02x%02x",
                   (unsigned long long)e->pub.content_id, d->format, d->width, d->height, d->levels, e->pub.layers, lv, nb,
                   p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7]);
        }
    }
    e->uploaded = 1;
    e->n_up++;
    tex_uploads_here++;
    perf_end(PERF_TEX, p0);
}

// The id is made here when the upload left it out (nothing asked for ids then). The answer is looked up again after more
// of the opened files are known.
uint8_t vk_texture_item_locked(const VkTexImage *img) {
    Tex *e = (Tex *)img;   // pub is its first member
    uint32_t g = vk_itemtype_gen();
    if (e->pub.item_gen == g) return e->pub.item;
    unsigned lv;
    uint32_t nb;
    if (!e->pub.content_id && !e->pub.gpu_owned && e->uploaded) e->pub.content_id = content_id_of(e, &lv, &nb);
    e->pub.item = vk_itemtype_of_id(e->pub.content_id);
    e->pub.item_gen = g;
    return e->pub.item;
}

// Whether e's storage fills no 4 KiB page of its own, so the write tracking can only see writes to pages it shares.
static int fills_no_page(const Tex *e) {
    return ((e->pub.addr + e->t.L.size) & ~0xfffull) <= ((e->pub.addr + 0xfff) & ~0xfffull);
}

// A texture that fills no page keeps a copy of its storage bytes from when a GPU write to it was recorded
// (vk_texture_gpu_written), up to SNAP_MAX bytes; wb_exact (TOTK_WB_EXACT, default on) enables it.
enum { SNAP_MAX = 4096 };
static int wb_exact = -1;
static volatile int32_t n_kept;

// vk_mem_changed over the pages wholly inside e's storage (all of its pages when it fills none): a neighbour that shares
// the first or last page does not count as a write to e. A texture that fills no page shares all of its pages, so
// there a page write counts only when e's own bytes differ from the copy taken at the GPU write. TotK's Purah Pad
// camera renders the ID, screen rect and depth of what is under the reticle into 4x4 targets of 512 bytes, two
// slots used in turn, and the CPU reads them a frame later. One slot's rect target shares its page with data the CPU
// writes every frame: without the copy its renders were never written back, the game read a zero rect every other
// frame and the target's name label blinked. TOTK_WB_EXACT=0 restores the page-only decision.
static int storage_rewritten(const Tex *e, uint32_t since, uint32_t *now) {
    uint64_t lo = (e->pub.addr + 0xfff) & ~0xfffull, hi = (e->pub.addr + e->t.L.size) & ~0xfffull;
    if (hi <= lo) lo = e->pub.addr, hi = e->pub.addr + e->t.L.size;
    int ch = vk_mem_changed(lo, hi - lo, since, now);
    if (ch != 1 || !since || !e->snap || memcmp(e->snap, (const void *)(uintptr_t)e->pub.addr, e->t.L.size)) return ch == 1;
    vkx_log(&n_kept, "write-back of %#llx kept: fmt %#x %ux%u, %llu bytes; a neighbour wrote its page",
                (unsigned long long)e->pub.addr, e->t.d.format, e->t.d.width, e->t.d.height,
                (unsigned long long)e->t.L.size);
    return 0;
}

// A mirrored texture is uploaded on first use and again when its storage pages carry a newer write generation.
static void make_fresh(Tex *e) {
    if (!e->pub.mirrored || e->pub.gpu_owned) return;
    uint64_t size = e->t.L.size;
    if (!e->uploaded) {
        vk_mem_changed(e->pub.addr, size, 0, &e->wgen);   // resets the write bits before the storage is read
        upload(e);
        return;
    }
    uint32_t now;
    int ch = vk_mem_changed(e->pub.addr, size, e->wgen, &now);
    e->wgen = now;
    e->last_ch = ch;
    if (ch) upload(e);   // 1 written, -1 not tracked: both upload again
}

// make_fresh for draw bindings: the page check answers from this submission's write-watch snapshot (vk_memory.c
// vk_mem_changed_snap) instead of a system call per texture. A write the snapshot of the texture's region missed (made
// after it, during this replay) keeps its write-watch bit and is caught by the next submission's snapshot.
static void make_fresh_snap(Tex *e) {
    if (!e->pub.mirrored || e->pub.gpu_owned) return;
    uint32_t now;
    n_checks++;
    int ch = vk_mem_changed_snap(e->pub.addr, e->t.L.size, e->uploaded ? e->wgen : 0, submit_epoch, &now);
    e->wgen = now;
    if (!e->uploaded) { upload(e); return; }
    e->last_ch = ch;
    if (ch) upload(e);
}

// ---------------------------------------------------------------- aliases (TOTK_TEX_ALIAS)
// The new entry e can take src's content texel for texel: colour, one sample, the same shape and storage layout, and
// image formats of one block size.
static int alias_compatible(const Tex *e, const Tex *src) {
    const VkTexImage *p = &e->pub, *q = &src->pub;
    if (e->f.depth || e->f.stencil || src->f.depth || src->f.stencil || p->samples > 1 || q->samples > 1) return 0;
    if (p->type != q->type || p->width != q->width || p->height != q->height || p->depth != q->depth) return 0;
    if (e->t.L.size != src->t.L.size || nvn_tex_is_linear(&e->t.d) != nvn_tex_is_linear(&src->t.d)) return 0;
    VkcForm a, b;
    return vkc_form(e->t.d.format, &e->f, &a) && vkc_form(src->t.d.format, &src->f, &b) && !a.stands_in && !b.stands_in &&
           !memcmp(&a.image, &b.image, sizeof a.image);
}

// Whether e is live at op pos of a chunked replay: the state scan is ahead of the chunks, and an entry it revived at a
// later op is still released for this one. Two 4K targets at one address, RGBA8 and R8 with memory of their own, were
// swapped whenever the scan got past the second's SET_RT before a chunk sampling the storage got its turn, and large
// parts of the scene flickered. UINT32_MAX: the state now.
static int live_at(const Tex *e, uint32_t pos) {
    return !e->released && !(e->rev_epoch == submit_epoch && e->rev_pos > pos);
}

// src holds content the storage bytes do not, at op pos of a chunked replay (UINT32_MAX: the state now): the GPU wrote
// it and, for a mirrored texture, it was not written back and the CPU has not rewritten the storage since (the new
// entry's upload then reads the newer bytes). A chunk at a later op that rendered src first does not count: in replay
// order that render comes after the new entry's first use.
static int alias_has_gpu_content(const Tex *src, uint32_t pos) {
    if (!src->pub.gpu_owned || (src->own_epoch == submit_epoch && src->own_pos > pos)) return 0;
    if (!src->pub.mirrored) return 1;
    uint32_t now;
    return src->gpu_dirty && !storage_rewritten(src, src->gpu_gen, &now);
}

// Maxwell reads the same bytes through both descriptors: src's content goes into the new image e at the replay's
// current position, before any later command of the submission uses e. Through a buffer, since bound images share
// their memory and image copies may not overlap; e leaves UNDEFINED between the two halves, so its first transition
// cannot clobber src's bytes before they are read. 0 when no replay is recording (e is then not initialised yet).
static int alias_copy(Tex *e, const Tex *src) {
    uint32_t levels = e->pub.levels < src->pub.levels ? e->pub.levels : src->pub.levels;
    uint32_t layers = e->pub.layers < src->pub.layers ? e->pub.layers : src->pub.layers, n = levels * layers;
    int reopen;
    VkCommandBuffer cb = vk_exec_inline_begin(&reopen);
    if (!cb) return 0;
    uint64_t total;
    VkBufferImageCopy *rg = whole_copies(e, levels, layers, &total);
    VkBuffer buf = rg ? vk_exec_inline_buffer(total) : VK_NULL_HANDLE;
    if (!buf) {
        free(rg);
        vk_exec_inline_end(reopen);
        return 0;
    }
    vkt_wait(cb, VKT_ANY, VKT_COPY_READ);
    vkCmdCopyImageToBuffer(cb, src->pub.image, VK_IMAGE_LAYOUT_GENERAL, buf, n, rg);
    VkMemoryBarrier2 mb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
                           .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT, .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
                           .dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT};
    VkImageMemoryBarrier2 ib = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
                                .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT, .dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                .image = e->pub.image,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS}};
    VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &mb,
                           .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &ib};
    vkCmdPipelineBarrier2(cb, &di);
    vkCmdCopyBufferToImage(cb, buf, e->pub.image, VK_IMAGE_LAYOUT_GENERAL, n, rg);
    vkt_wait(cb, VKT_COPY_WRITE, VKT_ANY);
    vk_exec_inline_end(reopen);
    free(rg);
    return 1;
}

static void entry_live(Tex *e) {
    if (!e->released) return;
    takeback_n[e->pub.gpu_owned != 0][age_bucket(coarse_ms - e->rel_ms)]++;
    e->use_seq = ++use_counter;
    e->released = 0, nreleased--, rel_unlink(e), tex_gen_bump(e->key.addr);
}

// A live colour entry at e's storage of e's size, as of op pos: the new entry may take its content (alias_copy).
static int alias_candidate(const TexKey *k, const tex_t *t, uint32_t pos) {
    for (const Tex *p = nvn_hm_get(&by_addr, &k->addr); p; p = p->next_at)
        if (live_at(p, pos) && !p->f.depth && !p->f.stencil && p->t.L.size == t->L.size) return 1;
    return 0;
}

static Tex *entry_of(const tex_t *t) {
    TexKey k;
    make_key(t, &k);
    Tex *e = nvn_hm_get(&by_key, &k);
    uint32_t pos = vk_exec_replay_pos();
    // A chunk of a chunked replay makes the entry as of its own op: whether it takes the content of a texture at its
    // storage (alias_copy) depends on what the chunks before it render there, and those may still be recording on
    // other threads. Taken from a render they had not recorded yet, the new image got the storage's old bytes instead:
    // on an RX 7800 XT the grass near Link was missing in 3 of 29 launches with 4 threads (a map texture drawn once
    // per tile, kept from then on). With a live colour texture of its size at the storage, the chunk waits until the
    // chunks before it are recorded, the texture lock released for the wait (as often as this thread holds it).
    if (!e && pos != UINT32_MAX && tex_alias != 0 && alias_candidate(&k, t, pos) && vk_exec_chunk_behind()) {
        tex_t own = *t;   // t may point into tslots, which a registration moves while the lock is released
        t = &own;
        int d = tex_depth;
        for (int i = 0; i < d; i++) unlock();
        vk_exec_chunk_settle();
        for (int i = 0; i < d; i++) lock();
        tex_settles++;
        if ((e = nvn_hm_get(&by_key, &k))) {   // another chunk made it meanwhile
            entry_live(e);
            e->t = *t;
            return e;
        }
    }
    if (!e) {
        if (tex_alias < 0) {
            tex_alias = cfg_bool("TOTK_TEX_ALIAS");
            rt_log("vk: texture aliases: %s", tex_alias ? "a new image takes the live image's content" : "a new image starts empty");
        }
        if (!(e = create_tex(t, &k))) return NULL;
        perf_count(PERF_CNT_TEX_NEW);
        dropped_check(&k);
        e->use_seq = ++use_counter;
        // released entries of another descriptor at this address are replaced by the new one; a live one holding
        // GPU-written content is the alias source, preferring the one that differs only in swizzle (same_but_swizzle)
        int alias = 0;
        Tex *src = NULL;
        for (Tex *p = nvn_hm_get(&by_addr, &k.addr), *nx; p; p = nx) {
            nx = p->next_at;
            if (p->released) { destroy_tex(p); continue; }
            alias = 1;
            if (!live_at(p, pos)) continue;   // the scan revives it at a later op: released at this chunk's
            if (tex_alias && (!src || (same_but_swizzle(&p->key, &k) && !same_but_swizzle(&src->key, &k))) &&
                alias_compatible(e, p) && alias_has_gpu_content(p, pos))
                src = p;
        }
        if (alias) perf_count(PERF_CNT_TEX_ALIAS);
        if (src && alias_copy(e, src)) {
            n_alias_copied++;
            e->wr_seq = src->wr_seq;
            if (e->pub.mirrored) {   // the content is src's GPU render, newer than the storage bytes
                vk_mem_changed(e->pub.addr, e->t.L.size, 0, &e->wgen);
                e->uploaded = 1;
                e->pub.gpu_owned = 1;
            }
        } else {
            init_new(e);
            if (alias && e->pub.mirrored) n_alias_upload++;
            else if (alias) n_alias_uninit++;
        }
        e->next_at = nvn_hm_get(&by_addr, &k.addr);
        nvn_hm_put(&by_addr, &k.addr, e);
        nvn_hm_put(&by_key, &k, e);
        tex_gen_bump(k.addr);
    }
    entry_live(e);
    e->t = *t;
    return e;
}

// vk_dump: upload bookkeeping of an image vk_texture_get / vk_texture_by_id returned. pages_written: whether its
// storage pages were written since the last check (1, 0, -1 not tracked); the query leaves that check's state alone.
void vk_texture_debug(const VkTexImage *img, uint32_t *uploads, int *last_change, int *pages_written) {
    lock();
    const Tex *e = (const Tex *)img;   // pub is the first member
    uint32_t now;
    *uploads = e->n_up;
    *last_change = e->last_ch;
    *pages_written = e->pub.mirrored && e->uploaded ? vk_mem_changed(e->pub.addr, e->t.L.size, e->wgen, &now) : 0;
    unlock();
}

// use_seq changes on creation and on taking a released entry back. A reused address or Vulkan handle
// cannot make a later frame sample another target in place of the one that was recorded.
VkTextureRef vk_texture_ref(const VkTexImage *img) {
    lock();
    VkTextureRef ref = {img->addr, ((const Tex *)img)->use_seq};
    unlock();
    return ref;
}

const VkTexImage *vk_texture_resolve_locked(VkTextureRef ref) {
    if (!ref.use_seq) return NULL;
    for (Tex *e = nvn_hm_get(&by_addr, &ref.addr); e; e = e->next_at)
        if (e->use_seq == ref.use_seq && !e->released) return &e->pub;
    return NULL;
}

const VkTexImage *vk_texture_get(const tex_t *t) {
    if (!t || !t->mem) return NULL;
    lock();
    Tex *e = entry_of(t);
    if (e) make_fresh(e);
    unlock();
    return e ? &e->pub : NULL;
}

// The replay's state scan (vk_exec.c): the entry vk_texture_get would return, neither created nor made current; the
// recording does that. It is revived here, in replay order, and remembers the op it happened at: a chunk may bind a
// finalized target's slot before the chunk that renders it reached its SET_RT, or long after the scan went past a later
// target at the same storage, and slot_resolve has to answer as the replay would at the chunk's own op (live_at).
const VkTexImage *vk_texture_revive(const tex_t *t, uint32_t pos) {
    if (!t || !t->mem) return NULL;
    TexKey k;
    make_key(t, &k);
    lock();
    Tex *e = nvn_hm_get(&by_key, &k);
    if (e && e->released) {
        e->rev_epoch = submit_epoch, e->rev_pos = pos;
        __atomic_store_n(&arev[agen_idx(k.addr)], submit_epoch, __ATOMIC_RELEASE);
        entry_live(e);
    }
    unlock();
    return e ? &e->pub : NULL;
}

// Render targets the CPU reads without NVN's invalidate (vk_texture_write_back_small); small_pending: one may be dirty.
// wb_limit: targets up to this size (bytes) always go back when the CPU waits for a fence, TOTK_WB_FENCE_LIMIT, read
// once. A larger one goes back unless the GPU wrote it in each of the last WB_RUN frames (wb_wanted). wb_trace:
// TOTK_TRACE=gfx, read together with it.
enum { WB_SMALL_DEFAULT = 64 << 10, WB_RUN = 16 };
static int small_pending;
static uint64_t wb_limit = WB_SMALL_DEFAULT;
static int wb_trace;
static int wb_cfg_read;
static uint32_t grass_cut_px = 128;   // res_grass_cut_px, read with the rest (grass_cut_map)

static void wb_cfg_init(void) {
    if (wb_cfg_read) return;
    int v = cfg_int("TOTK_WB_FENCE_LIMIT");
    wb_limit = v < 0 ? 0 : (uint64_t)v;
    wb_trace = (rt_trace & RT_TRACE_GFX) != 0;
    grass_cut_px = res_grass_cut_px();
    wb_cfg_read = 1;
    if (wb_limit != WB_SMALL_DEFAULT) rt_log("vk: fence write-back limit %llu bytes", (unsigned long long)wb_limit);
}

// Whether the fence write-back takes a dirty target. A target the GPU draws every frame is scratch the CPU does not
// read: in Hyrule Field three 256x256 RGBA8 targets and a 256x256 RG8 one, which cost 2.7 ms a frame to write back.
// TotK's 260x260 RG8 grass maps, which its fire spread reads after a fence wait (#132), are drawn once per change, or
// up to 9 frames in a row while a tile loads.
// The grass cut map (comment above vk_texture_small_dirty) is the exception: drawn every frame and read by the CPU.
// At the game's 128x128 RGBA8 it is 64 KiB and passes wb_limit. grass_range above 112 grows it (res_grass_cut_px:
// 192x192, 144 KiB, at 150; 256x256, 256 KiB, at 200); without this rule it would never go back, the CPU would keep
// reading the map from before the first cut, and cut grass would react to every swing again (#1653). The rule takes
// linear RGBA8 render targets of exactly that square. At 188 to 212 it also takes the game's other linear 256x256
// RGBA8 target (one more 256 KiB copy a frame); that one does not change size with grass_range.
static int grass_cut_map(const Tex *e) {
    return e->t.d.width == grass_cut_px && e->t.d.height == grass_cut_px &&
           e->t.d.format == NVN_FORMAT_RGBA8 && (e->t.d.flags & NVN_TEXTURE_FLAGS_LINEAR_RENDER_TARGET);
}
static int wb_wanted(const Tex *e) {
    return e->t.L.size <= wb_limit || e->run < WB_RUN || (grass_cut_px > 128 && grass_cut_map(e));
}

// TOTK_WB_EAGER (wb_eager; 0 or 1, default 1). The fence write-back (write_back_n) read a target's image through
// a staging copy submitted at that moment, which queued behind the frame already on the GPU and held the game thread
// for 4.5 to 7 ms about every 9th frame. With wb_eager the copy is instead recorded at the end of the value that rendered
// the target (vk_texture_eager_record), so when that value has passed the bytes are already in host-visible staging and
// the write-back only copies them into the target's storage.
// Only frame-ahead (sync_ahead on and not refused, nvn_sync_ahead_on) makes the game thread stall on these copies in a
// way that costs frame time, so with it off wb_eager stays EAGER_OFF: no candidates, no staging, one branch per use.
// A target is snapshotted only while it is being written back: one whose last write-back (wb_last) lies more than
// EAGER_WINDOW timeline values behind the value being recorded gets none, and its first write-back takes the blocking
// path.
enum { EAGER_OFF, EAGER_ON, EAGER_WINDOW = 64 };
static int wb_eager = -1;
static int wb_grass_lag;   // wb_grass_lag (TOTK_WB_GRASS_LAG)=0 keeps only the newest copy for comparison
static Tex **eager_c;   // candidates for the value being recorded (tex_lock)
static int neager_c, ceager_c;
static int neager_c_seen;   // neager_c, readable without tex_lock
static uint64_t eager_allocs, eager_snapshots, eager_taken, eager_fallback;   // tex_lock
static uint64_t grass_previous_taken;
// Why a write-back did not use a snapshot (eager_state), counted in write_back_n.
enum { EB_READY, EB_NONE, EB_OTHER_VALUE, EB_WR_FENCE, EB_NOT_DONE, EB_N };
static uint64_t eager_why[EB_N];   // tex_lock
static uint64_t eager_logged;      // fallbacks logged one by one, up to EAGER_LOG_MAX
// Fence write-backs that waited for a staging copy (vk_upload_flush(1) in write_back_n) and the time they waited, the
// stall wb_eager removes; counted with wb_eager = 0 too while frame-ahead is in effect, so both settings compare (tex_lock).
static uint64_t wb_block_n, wb_block_ns, wb_block_max_ns;
static int wb_count_blocks;   // frame-ahead in effect: the exit line is written whatever wb_eager is
enum { EAGER_LOG_MAX = 20 };

static void eager_release(Tex *e);

static void wb_eager_init(void) {
    const char *v = cfg_get("TOTK_WB_EAGER");
    int want = v && !strcmp(v, "0") ? EAGER_OFF : EAGER_ON;
    wb_count_blocks = nvn_sync_ahead_on();
    wb_eager = want != EAGER_OFF && !wb_count_blocks ? EAGER_OFF : want;
    wb_grass_lag = rt_knob("WB_GRASS_LAG", "1");
    if (want != EAGER_OFF && wb_eager == EAGER_OFF)
        rt_log("vk: wb_eager: off, frame-ahead (sync_ahead) is not in effect");
}

// tex_lock held, in vk_texture_gpu_written: e was rendered by the value being recorded and will be written back.
static void eager_candidate(Tex *e) {
    if (wb_eager < 0) wb_eager_init();
    if (wb_eager == EAGER_OFF || e->eager_cand || !e->gpu_fence) return;
    if (!e->wb_last || e->gpu_fence > e->wb_last + EAGER_WINDOW) {   // not written back lately: no snapshot, free the old
        eager_release(e);
        return;
    }
    if (neager_c == ceager_c) {
        ceager_c = ceager_c ? 2 * ceager_c : 32;
        if (!(eager_c = realloc(eager_c, sizeof *eager_c * (size_t)ceager_c))) rt_fatal("vk: out of memory for the eager write-back list");
    }
    eager_c[neager_c++] = e;
    e->eager_cand = 1;
    __atomic_store_n(&neager_c_seen, neager_c, __ATOMIC_RELEASE);
}

void vk_texture_gpu_written(const tex_t *t) {
    if (!t || !t->mem) return;
    vk_exec_frame_written(t);
    lock();
    Tex *e = entry_of(t);
    if (e) {
        make_fresh(e);   // a partial render keeps what the storage held before
        if (!e->pub.gpu_owned) {   // entry_of's alias choice of a chunk at an earlier op leaves this render out
            uint32_t pos = vk_exec_replay_pos();
            e->own_epoch = pos == UINT32_MAX ? 0 : submit_epoch, e->own_pos = pos;
        }
        e->pub.gpu_owned = 1;
        e->wr_seq = ++gpu_written_seq;
        uint64_t f = vk_exec_recording_fence();
        if (f > e->wr_fence) e->wr_fence = f, e->wr_part = vk_exec_part_mark();
        if (e->pub.mirrored) {
            e->gpu_dirty = 1;
            storage_rewritten(e, 0, &e->gpu_gen);   // CPU writes up to here are older than this render
            if (wb_exact < 0) wb_exact = cfg_bool("TOTK_WB_EXACT");
            if (wb_exact && !e->snap && e->t.L.size <= SNAP_MAX && fills_no_page(e) && !(e->snap = malloc(SNAP_MAX)))
                rt_fatal("vk: out of memory for a texture's storage copy");
            if (e->snap) memcpy(e->snap, (const void *)(uintptr_t)e->pub.addr, e->t.L.size);
            e->gpu_seq = ++gpu_writes;
            e->gpu_fence = vk_exec_recording_fence();
            uint64_t fr = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
            if (fr != e->run_frame || !e->run) {
                e->run = fr == e->run_frame + 1 && e->run ? (uint8_t)(e->run < WB_RUN ? e->run + 1 : WB_RUN) : 1;
                e->run_frame = fr;
            }
            wb_cfg_init();
            if (wb_wanted(e)) {
                __atomic_store_n(&small_pending, 1, __ATOMIC_RELEASE);
                eager_candidate(e);
            } else if (wb_eager > EAGER_OFF) eager_release(e);   // no longer written back at fence waits
            own_add(e);
        }
    }
    unlock();
}

void vk_texture_release(const tex_t *t) {
    if (!t || !t->mem) return;
    TexKey k;
    make_key(t, &k);
    lock_counted();
    Tex *e = nvn_hm_get(&by_key, &k);
    if (e && !e->released) {
        e->released = 1;
        eager_forget(e);   // a released target is not written back at fence waits: its staging goes
        e->rel_ms = coarse_ms;
        e->rel_seq = use_counter;
        nreleased++;
        rel_append(e);
        tex_gen_bump(k.addr);
        sweep_released();
    }
    unlock();
}

void vk_texture_range_gone(uint64_t lo, uint64_t size, VmaAllocation alloc) {
    lock();
    Tex **list = malloc(sizeof *list * (size_t)(by_key.n + 1));
    int n = 0;
    for (uint32_t i = 0; i < by_key.cap; i++) {
        Tex *e = by_key.vals[i];
        if (e && ((e->key.addr >= lo && e->key.addr - lo < size) || (alloc && e->bound_to == alloc))) list[n++] = e;
    }
    for (int i = 0; i < n; i++) destroy_tex(list[i]);
    free(list);
    unlock();
}

// ---------------------------------------------------------------- descriptor slots
void vk_texture_register(int id, const tex_t *t, const view_t *v) {
    if (id < 0 || id >= (1 << 20)) rt_fatal("vk: texture slot %d out of range", id);
    lock_counted();
    if (id >= ntslots) {
        int n = ntslots ? ntslots : 1024;
        while (n <= id) n *= 2;
        TexSlot *s = realloc(tslots, sizeof *s * (size_t)n);
        if (!s) rt_fatal("vk: out of memory for texture slots");
        memset(s + ntslots, 0, sizeof *s * (size_t)(n - ntslots));
        tslots = s, ntslots = n;
    }
    if (!sinfo) {
        uint64_t *p = calloc(1 << 20, sizeof *p);
        uint32_t *q = calloc(1 << 20, sizeof *q);
        if (!p || !q) rt_fatal("vk: out of memory for texture slot tokens");
        __atomic_store_n(&sepoch, q, __ATOMIC_RELEASE);
        __atomic_store_n(&sinfo, p, __ATOMIC_RELEASE);
    }
    TexSlot *s = &tslots[id];
    s->t = *t;
    s->used = 1;
    s->ce = NULL;
    if (!++reg_serial) reg_serial = 1;
    __atomic_store_n(&sinfo[id], (uint64_t)reg_serial << 16 | agen_idx((uintptr_t)t->mem), __ATOMIC_RELEASE);
    s->has_view = v != NULL;
    if (v) s->v = *v;
    else memset(&s->v, 0, sizeof s->v);
    slots_gen_publish();   // after the slot's token (sinfo): see slots_gen_publish
    vk_bind_epoch_bump();   // after the generation it covers
    unlock();
}

// The entry slot s resolves to at op pos, and the view and has_view a caller gets with it (the slot's, with the
// descriptor's swizzle when the entry is another descriptor at the same storage). NULL when the slot names no texture.
static Tex *slot_resolve(TexSlot *s, view_t *view, int *has_view, uint32_t pos) {
    *view = s->v;
    *has_view = s->has_view;
    TexKey k;
    make_key(&s->t, &k);
    Tex *e = nvn_hm_get(&by_key, &k);
    if (!e || !live_at(e, pos)) {   // MNG hle_nvn.c: a finalized slot follows the live texture at its storage
        // Prefer the live entry that differs from the slot descriptor only in its swizzle: transient render targets
        // share storage, and the newest one at the address is usually another size. The map screen samples its
        // 2250x1080 map target through an (R,G,B,1) descriptor and followed a 960x60 target at the same address.
        // Only an entry of the slot's texel format follows (sRGB aside): Maxwell reads the storage through the slot
        // descriptor's format, and an entry of another format holds another texture's texels. The quick menu samples
        // its 768x432 RGB10A2 scene capture through a slot whose entry was released; after a fuse the Autobuild
        // thumbnail of the fused object, RGBA8 at the same storage, was the live entry, and the menu drew it behind
        // the wheel (the object's silhouette, or garbled colours). Without such an entry the released one keeps the
        // slot: its image holds what was last written through that descriptor.
        // Another live entry of the format takes the slot only when the GPU wrote it after the released one (wr_seq),
        // the newest written of them: the storage holds what was written last. A shrine monk's message box renders the
        // glow of each phrase into a 435x113 R8 target and finalizes it, and before the last phrase another UI filter
        // left a live 386x71 R8 target at the same storage; the glow slot followed it, and the 386x71 image read the
        // 435x113 render in its own block layout: rectangles of shuffled 64x64 blocks around the monk's last words.
        Tex *own = e, *any = NULL;
        e = NULL;
        for (Tex *p = nvn_hm_get(&by_addr, &k.addr); p; p = p->next_at) {
            if (!live_at(p, pos) || linear_format(p->key.d.format) != linear_format(k.d.format)) continue;
            if (same_but_swizzle(&p->key, &k)) { e = p; break; }
            if (!any || p->wr_seq > any->wr_seq) any = p;
        }
        if (!e) e = any && (!own || any->wr_seq >= own->wr_seq) ? any : own;
    }
    TexSlot copy;   // entry_of may release the lock (a chunk's wait), and a registration then moves tslots
    if (!e && s->t.mem) copy = *s, s = &copy, e = entry_of(&s->t);
    // A followed texture is another descriptor at the same storage: its image holds the content, but sampling takes the
    // slot descriptor's swizzle. The UI renders text into RGBA8 and samples it through a (A,A,A,A) descriptor; with the
    // render target's RGBA swizzle the text blur saw R = 1 everywhere and drew solid boxes behind tips and labels.
    if (e && !(s->has_view && s->v.set_swizzle)) {
        uint8_t sw[4];
        selectors(&s->t.d, sw);
        if (memcmp(sw, e->pub.swz, 4)) {
            if (!s->has_view) memset(view, 0, sizeof *view);
            memcpy(view->swz, sw, 4);
            view->set_swizzle = 1;
            *has_view = 1;
        }
    }
    return e;
}

void vk_texture_lock(void) { lock(); }
void vk_texture_unlock(void) { unlock(); }
uint32_t vk_texture_slots_gen(void) { return __atomic_load_n(&slots_gen, __ATOMIC_ACQUIRE); }   // slots_gen_publish

// An image of ours behind a handle that names no pool slot (vk_matlayer.h VK_MATL_SUN_ID) was made anew: its token and
// the generation change, so every memo looks it up again.
static uint64_t own_serial = 1;
void vk_texture_own_changed(void) {
    lock();
    __atomic_add_fetch(&own_serial, 1, __ATOMIC_RELEASE);
    slots_gen_publish();
    unlock();
}

uint64_t vk_texture_slot_token(int id) {
    if (id == VK_MATL_SUN_ID) return __atomic_load_n(&own_serial, __ATOMIC_ACQUIRE);
    const uint64_t *si = __atomic_load_n(&sinfo, __ATOMIC_ACQUIRE);
    if (!si || id < 0 || id >= (1 << 20)) return 0;
    uint64_t v = __atomic_load_n(&si[id], __ATOMIC_ACQUIRE);
    return v ? (v >> 16) << 32 | __atomic_load_n(&agen[v & 0xffff], __ATOMIC_ACQUIRE) : 0;
}

const VkTexImage *vk_texture_by_id(int id, view_t *view, int *has_view) {
    lock();
    const VkTexImage *r = vk_texture_by_id_locked(id, view, has_view);
    unlock();
    return r;
}

// Find the pool slot for an attachment being sampled by a replacement shader. Only the image's own view
// qualifies. A different mip, format or swizzle could turn ordinary target data into spurious material marks.
// The caller holds the texture lock and caches the result, checking again on reuse.
int vk_texture_slot_of_locked(VkImage image) {
    for (int id = 0; id < ntslots; id++) {
        if (!tslots[id].used || tslots[id].has_view) continue;
        TexKey k;
        make_key(&tslots[id].t, &k);
        Tex *e = nvn_hm_get(&by_key, &k);
        if (e && e->pub.image == image) return id;
    }
    return -1;
}

const VkTexImage *vk_texture_by_id_locked(int id, view_t *view, int *has_view) {
    if (id < 0 || id >= ntslots || !tslots[id].used) return NULL;
    TexSlot *s = &tslots[id];
    uint32_t idx = sinfo[id] & 0xffff, g = agen[idx];
    uint32_t pos = arev[idx] == submit_epoch ? vk_exec_replay_pos() : UINT32_MAX;
    if (pos != UINT32_MAX) {   // what the storage holds depends on the op: chunks at other ops share no answer in s
        view_t v;
        int hv;
        Tex *f = slot_resolve(s, &v, &hv, pos);
        s = &tslots[id];   // slot_resolve may have released the lock
        if (f && (!f->uploaded || f->checked != submit_epoch)) {
            make_fresh_snap(f);
            f->checked = submit_epoch;
        }
        if (view) *view = has_view ? v : s->v;
        if (has_view) *has_view = view ? hv : s->has_view;
        return f ? &f->pub : NULL;
    }
    if (!s->ce || s->cgen != g) {   // resolved again: an entry at its address was created, dropped or released, or the
        view_t v;                   // slot registered (s->ce cleared); an empty result is not kept: image creation may
        int hv;                     // succeed later
        uint32_t settles = tex_settles;
        Tex *r = slot_resolve(s, &v, &hv, UINT32_MAX);   // entry_of may create an entry and bump g: g read before it
        s = &tslots[id];
        if (settles != tex_settles) {   // the lock was released for a wait: the slot may be another texture by now
            if (r && (!r->uploaded || r->checked != submit_epoch)) make_fresh_snap(r), r->checked = submit_epoch;
            if (view) *view = has_view ? v : s->v;
            if (has_view) *has_view = view ? hv : s->has_view;
            return r ? &r->pub : NULL;
        }
        s->ce = r;
        s->cview = v, s->chas_view = (uint8_t)hv;
        s->cgen = g;
        s->cepoch = 0;
        __atomic_store_n(&sepoch[id], 0, __ATOMIC_RELAXED);
    }
    Tex *e = s->ce;
    // Bindings of one submit share one check, answered from the submit's write-watch snapshot (guest writes during a
    // replay race the GPU read on hardware too). After one check an entry is either uploaded or never uploads (not
    // mirrored, GPU-owned or no CPU layout), so a slot that checked its entry in this submit has nothing left to do.
    if (e && s->cepoch != submit_epoch) {
        if (!e->uploaded || e->checked != submit_epoch) {
            make_fresh_snap(e);
            e->checked = submit_epoch;
        }
        s->cepoch = submit_epoch;
        __atomic_store_n(&sepoch[id], submit_epoch, __ATOMIC_RELEASE);
    }
    if (view) *view = has_view ? s->cview : s->v;
    if (has_view) *has_view = view ? s->chas_view : s->has_view;
    return e ? &e->pub : NULL;
}

// vk_dump: the swizzle selectors of the descriptor registered in slot id; 0 when the slot is empty.
int vk_texture_slot_swz(int id, uint8_t swz[4]) {
    lock();
    int ok = id >= 0 && id < ntslots && tslots[id].used;
    if (ok) {
        const nvn_texdesc *d = &tslots[id].t.d;
        swz[0] = (uint8_t)d->swizzle_r, swz[1] = (uint8_t)d->swizzle_g, swz[2] = (uint8_t)d->swizzle_b;
        swz[3] = (uint8_t)d->swizzle_a;
    }
    unlock();
    return ok;
}

uint32_t vk_texture_epoch(void) { return __atomic_load_n(&submit_epoch, __ATOMIC_RELAXED); }

int vk_texture_slot_moves(int id) {
    const uint64_t *si = __atomic_load_n(&sinfo, __ATOMIC_ACQUIRE);
    if (!si || id < 0 || id >= (1 << 20)) return 0;
    uint64_t v = __atomic_load_n(&si[id], __ATOMIC_RELAXED);
    return __atomic_load_n(&arev[v & 0xffff], __ATOMIC_ACQUIRE) == __atomic_load_n(&submit_epoch, __ATOMIC_RELAXED);
}

int vk_texture_push_base(const VkTexImage *img, uint32_t *wg, uint64_t *addr, uint64_t *size) {
    const Tex *e = (const Tex *)img;   // pub is the first member
    *wg = e->wgen, *addr = e->pub.addr, *size = e->t.L.size;
    if (!e->pub.mirrored || e->pub.gpu_owned) return VK_TEXCHK_NONE;   // make_fresh and make_fresh_snap return at once
    return e->uploaded ? VK_TEXCHK_REGIONS : VK_TEXCHK_PULL;
}

int vk_texture_slot_checked(int id) {
    const uint32_t *e = __atomic_load_n(&sepoch, __ATOMIC_ACQUIRE);
    return e && id >= 0 && id < (1 << 20) &&
           __atomic_load_n(&e[id], __ATOMIC_ACQUIRE) == __atomic_load_n(&submit_epoch, __ATOMIC_RELAXED);
}

void vk_texture_new_submit(void) {
    lock();
    if (!++submit_epoch) submit_epoch = 1;
    vks_new_submit();
    vk_bind_epoch_bump();
    coarse_ms = plat_now_ms();
    sweep_pressure();
    if (__atomic_load_n(&rt_oom_req, __ATOMIC_RELAXED) && __atomic_exchange_n(&rt_oom_req, 0, __ATOMIC_ACQUIRE))
        oom_release();
    static uint64_t log_at;
    uint64_t f = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED) / 60;
    if ((rt_trace & RT_TRACE_PERF) && f != log_at && tex_alias > 0) {
        log_at = f;
        rt_log("perf: frame %llu: texture aliases: content copied %llu, filled from storage %llu, left uninitialised %llu; "
               "images kept over a new image's first transition after a part %llu (%.2f MiB)",
               (unsigned long long)f * 60, (unsigned long long)n_alias_copied, (unsigned long long)n_alias_upload,
               (unsigned long long)n_alias_uninit, (unsigned long long)n_kept_imgs, n_kept_imgs_bytes / 1048576.0);
        n_alias_copied = n_alias_upload = n_alias_uninit = n_kept_imgs = n_kept_imgs_bytes = 0;
        vkt_fill_log(f * 60);
        uint64_t ck, calls, untr;
        vk_mem_snap_stats(&ck, &calls, &untr);
        rt_log("perf: frame %llu: binding storage checks %llu (texture %llu), write-watch snapshot queries %llu, untracked %llu",
               (unsigned long long)f * 60, (unsigned long long)ck, (unsigned long long)n_checks, (unsigned long long)calls,
               (unsigned long long)untr);
        n_checks = 0;
        rt_log("perf: frame %llu: released textures kept %d (%.0f MiB), dropped under VRAM pressure or the cap %llu "
               "(%llu overwritten)", (unsigned long long)f * 60, nreleased, rel_bytes_total / 1048576.0,
               (unsigned long long)n_pressure_drops,
               (unsigned long long)n_pressure_overwritten);
        n_pressure_drops = n_pressure_overwritten = 0;
    }
    unlock();
}

// ---------------------------------------------------------------- texel reads and writes
// The box out of e's image; waits for the GPU.
static int image_read(const Tex *e, const VkcBox *b, uint8_t *dst) {
    VktTex x = texels_of(e);
    VktRead r;
    if (!vkt_read_record(&x, b, &r)) return 0;
    vk_upload_flush(1);
    vkt_read_rows(&r, dst);
    vkt_read_free(&r);
    return 1;
}

// The storage is the content of a mirrored texture until the GPU renders into it. in_storage: read it there then.
static int read_texels(const tex_t *t, const VkcBox *b, uint8_t *dst, int in_storage) {
    lock();
    Tex *e = entry_of(t);
    int ok = 0;
    if (e && in_storage && e->pub.mirrored && !e->pub.gpu_owned) {
        ok = vkc_box_store(t, b, dst, b->row, b->img, 0, 0);
    } else if (e) {
        make_fresh(e);
        ok = image_read(e, b, dst);
    }
    unlock();
    if (!ok) vkc_box_zero(b, dst);
    return ok;
}

int vk_texture_read_image(const tex_t *t, const view_t *v, const NVNcopyRegion *r, uint8_t *dst, uint64_t row, uint64_t img) {
    VkcBox b;
    return t && vkc_box(&t->d, v, r, row, img, &b) && read_texels(t, &b, dst, 0);
}

static int box_of(const char *what, const tex_t *t, const view_t *v, const NVNcopyRegion *r, uint64_t row, uint64_t img, VkcBox *b) {
    static volatile int32_t n_bad;
    int other = v && v->set_format && v->format != t->d.format && what[0] == 'W';
    if (!other && vkc_box(&t->d, v, r, row, img, b)) return 1;
    vkx_log(&n_bad, "%s: invalid region %d,%d,%d %dx%dx%d%s (format %#x)", what, r->xoffset, r->yoffset, r->zoffset, r->width, r->height,
            r->depth, other ? " or view format" : "", t->d.format);
    return 0;
}

void vk_read_texels(const tex_t *t, const view_t *v, const NVNcopyRegion *r, uint8_t *dst, uint64_t row, uint64_t img) {
    VkcBox b;
    if (box_of("ReadTexels", t, v, r, row, img, &b)) read_texels(t, &b, dst, 1);
}

// WriteTexels, texture lock held: the entry of t, whose storage has the box now if the texture is mirrored.
static Tex *write_storage(const tex_t *t, const VkcBox *b, const uint8_t *src) {
    static volatile int32_t n_out;
    Tex *e = entry_of(t);
    if (!e || !e->pub.mirrored) return e;
    if (!vkc_box_store(t, b, (uint8_t *)src, b->row, b->img, 1, 0))
        vkx_log(&n_out, "WriteTexels: region outside level %u of texture %#llx", b->level, (unsigned long long)e->pub.addr);
    vk_guest_written((uintptr_t)t->mem, t->L.size);
    return e;
}

// An image that is only a copy of its storage gets the box with the next upload.
static int image_takes(const Tex *e) { return e && (!e->pub.mirrored || e->pub.gpu_owned); }

void vk_write_texels(const tex_t *t, const view_t *v, const NVNcopyRegion *r, const uint8_t *src, uint64_t row, uint64_t img) {
    VkcBox b;
    VkTexWrite w;
    if (!box_of("WriteTexels", t, v, r, row, img, &b)) return;
    lock();
    Tex *e = write_storage(t, &b, src);
    VktTex x = e ? texels_of(e) : (VktTex){0};
    if (image_takes(e) && vkt_write_plan(&x, &b, &w)) {
        vkt_write_stage(&w, src);
        vkt_write_record(&e->pub, &w);
        vk_upload_flush(1);
        vmaDestroyBuffer(vk_ctx()->vma, w.buf, w.mem);
    }
    unlock();
}

// The same in two halves, for a replay that lags behind the game (vk_backend.c vk_be_write_texels). The game's thread
// writes the storage and stages the image's texels; the replay records them when the submissions queued before the
// write are done. The texels are staged for a mirrored texture too: a render still in the queue may make its image
// the content. NULL: the image takes none; else *bytes are held until the second half.
VkTexWrite *vk_write_texels_begin(const tex_t *t, const view_t *v, const NVNcopyRegion *r, const uint8_t *src,
                                  uint64_t row, uint64_t img, uint64_t *bytes) {
    VkcBox b;
    if (!box_of("WriteTexels", t, v, r, row, img, &b)) return NULL;
    VkTexWrite *w = malloc(sizeof *w);
    if (!w) rt_fatal("vk: out of memory (replay queue)");
    lock();
    Tex *e = write_storage(t, &b, src);
    VktTex x = e ? texels_of(e) : (VktTex){0};
    int ok = e && vkt_write_plan(&x, &b, w);
    unlock();
    if (!ok) {
        free(w);
        return NULL;
    }
    vkt_write_stage(w, src);
    *bytes = w->bytes;
    return w;
}

void vk_write_texels_queued(VkTexWrite *w) {
    lock();
    Tex *e = entry_of(&w->t);   // the texture may have a new one since
    int used = image_takes(e) && w->box.level < e->pub.levels;
    if (used) {
        vkt_write_record(&e->pub, w);
        vk_defer_buffer(w->buf, w->mem);   // with the batch, which is still open: tex_lock is held
    }
    unlock();
    if (!used) vmaDestroyBuffer(vk_ctx()->vma, w->buf, w->mem);
    free(w);
}

// ---------------------------------------------------------------- CPU reads of GPU-written storage
// A mirrored texture the GPU rendered into holds its texels in its image only; its storage keeps what the CPU last put
// there. The game may still read that storage with the CPU: TotK moves its generated grass maps between pools with
// memcpy once the GPU is done, and the copy then carried zeros. Such a read writes the image back first.
//
// One level and layer on its way back.
typedef struct {
    Tex *e;
    VktRead r;
    uint8_t kept;   // r's buffer belongs to e's snapshot
} Back;

static VkcShape stored_shape(const Tex *e) { return vkc_shape(&e->t.d, e->pub.levels, e->pub.layers); }

// wb_eager: the staging copy of the image at the end of value `value`, one read per level and layer. The buffers belong
// to the snapshot; the GPU writes them with the copies recorded in `value`. p has room for levels * layers reads, np
// of them are in use.
struct EagerSnap {
    uint64_t value;
    uint64_t frame;
    uint32_t gen;   // storage generation at the render, advanced past our own write-back of the preceding frame
    uint32_t levels, layers;
    int np;
    VktRead *p;
};

// Frees a snapshot's buffers once the GPU has passed its value: the copies may still be running.
static void eager_free_snap(struct EagerSnap *z) {
    if (!z) return;
    for (int i = 0; i < z->np; i++) vk_defer_buffer_until(z->p[i].buf, z->p[i].mem, z->value);
    free(z->p);
    free(z);
}

// tex_lock held: frees e's snapshot, if any, through the deferred path.
static void eager_release(Tex *e) {
    eager_free_snap(e->eager);
    eager_free_snap(e->previous);
    e->eager = e->previous = NULL;
}

// tex_lock held, from destroy_tex and vk_texture_release.
static void eager_forget(Tex *e) {
    if (e->eager_cand) {
        for (int i = 0; i < neager_c; i++)
            if (eager_c[i] == e) {
                eager_c[i] = eager_c[--neager_c];
                break;
            }
        __atomic_store_n(&neager_c_seen, neager_c, __ATOMIC_RELEASE);
        e->eager_cand = 0;
    }
    eager_release(e);
}

// Whether e's write-back can take its texels from the snapshot (EB_READY), else the first reason it cannot: no snapshot,
// one of a value other than the one that last rendered e, a write to its image recorded since (wr_fence: a storage
// binding, a copy), or the GPU has not finished the snapshot's value.
static int eager_state(const Tex *e) {
    const struct EagerSnap *z = e->eager;
    if (!z) return EB_NONE;
    if (z->value != e->gpu_fence) return EB_OTHER_VALUE;
    if (z->value != e->wr_fence) return EB_WR_FENCE;
    return vk_sync_fence_done() >= z->value ? EB_READY : EB_NOT_DONE;
}

// tex_lock held, from vk_texture_write_back_small once per fence wait: frees the snapshots that will not be used soon,
// those of targets no longer written back at fence waits (wb_wanted) and those with no pending write-back whose last
// one is more than EAGER_WINDOW values behind `now`. A target a candidate list still holds keeps its snapshot: the one
// being recorded replaces it. owned[] cannot change while tex_lock is held.
static void eager_sweep(uint64_t now) {
    for (int i = 0; i < nowned; i++) {
        Tex *e = owned[i];
        if (!e->eager || e->eager_cand) continue;
        if (!wb_wanted(e) || (!e->gpu_dirty && now > e->wb_last + EAGER_WINDOW)) eager_release(e);
    }
}

// The game reads the grass cut map every frame. Keep the last render across the next one so that a wait for
// frame N-1 can return N-1 even if replay already recorded N. Reuse the older slot under the usual fence check.
static void eager_rotate_grass(Tex *e) {
    if (wb_eager != EAGER_ON || !vk_ahead_g.oneshot || !e->eager || e->run < 2 ||
        e->eager->frame + 1 != e->run_frame || !grass_cut_map(e) || !RT_KNOB_ON(wb_grass_lag)) return;
    struct EagerSnap *old = e->previous;
    e->previous = e->eager;
    e->eager = old;
}

// tex_lock held, cb the recorder's command buffer of the value `fence` with no render pass open: copies e's image
// into staging buffers. *open: the barrier before the copies is already in cb. When e's previous snapshot has the same
// level and layer counts and the GPU is done with it (its value has passed on the timeline, so no copy still writes
// its buffers and no read of them is pending), the snapshot is reused in place and each part keeps its staging buffer
// if the size matches. A snapshot still in flight is not reused: it is freed after its value and a new one is made.
static void eager_snapshot(VkCommandBuffer cb, Tex *e, uint64_t fence, int *open) {
    VktTex x = texels_of(e);
    VkcShape s = stored_shape(e);
    eager_rotate_grass(e);
    struct EagerSnap *z = e->eager;
    if (z && (z->levels != s.levels || z->layers != s.layers || z->value > vk_sync_fence_done())) {
        eager_free_snap(z);
        z = NULL;
    }
    int had = z ? z->np : 0;
    if (!z) {
        z = calloc(1, sizeof *z);
        if (!z || !(z->p = calloc((size_t)s.levels * s.layers, sizeof *z->p))) rt_fatal("vk: out of memory for a write-back snapshot");
        z->levels = s.levels, z->layers = s.layers;
        e->eager = z;
    }
    z->value = fence;
    z->frame = e->run_frame;
    z->gen = e->wr_fence == fence ? e->gpu_gen : 0;
    z->np = 0;
    for (uint32_t i = 0; i < s.levels * s.layers; i++) {
        VkcBox b;
        VktRead r;
        vkc_box_whole(&e->t.d, i / s.layers, i % s.layers, &b);
        if (!vkt_read_plan(&x, &b, &r)) continue;
        VktRead *old = &z->p[z->np++];
        if (z->np <= had && old->bytes == r.bytes) {
            r.buf = old->buf, r.mem = old->mem, r.map = old->map;   // the GPU is done with it
        } else {
            if (z->np <= had) vk_defer_buffer(old->buf, old->mem);
            vkt_read_stage(&r);
            eager_allocs++;
        }
        *old = r;
    }
    for (int i = z->np; i < had; i++) vk_defer_buffer(z->p[i].buf, z->p[i].mem);
    if (!z->np) {
        eager_release(e);
        return;
    }
    if (!*open) vkt_wait(cb, VKT_ANY, VKT_COPY_READ), *open = 1;
    for (int i = 0; i < z->np; i++) vkt_read_copy(cb, e->pub.image, &z->p[i]);
    eager_snapshots++;
}

void vk_texture_eager_record(VkCommandBuffer cb, uint64_t fence) {
    if (!__atomic_load_n(&neager_c_seen, __ATOMIC_ACQUIRE)) return;
    lock();
    int k = 0, open = 0;
    for (int i = 0; i < neager_c; i++) {
        Tex *e = eager_c[i];
        if (e->gpu_fence > fence) {   // rendered by a value that is not recorded yet
            eager_c[k++] = e;
            continue;
        }
        e->eager_cand = 0;
        if (cb && e->gpu_fence == fence && e->gpu_dirty) eager_snapshot(cb, e, fence, &open);
    }
    neager_c = k;
    __atomic_store_n(&neager_c_seen, k, __ATOMIC_RELEASE);
    if (open) vkt_wait(cb, VKT_COPY_WRITE, VKT_HOST_READ);
    unlock();
}

void vk_texture_eager_log(void) {
    static int32_t done;
    if (!wb_count_blocks || plat_xchg32(&done, 1)) return;
    rt_log("vk: fence write-backs waited for the GPU %llu times, %.1f ms in all, longest %.2f ms (wb_eager %s)",
           (unsigned long long)wb_block_n, (double)wb_block_ns / 1e6, (double)wb_block_max_ns / 1e6,
           wb_eager == EAGER_ON ? "1" : "0");
    if (wb_eager <= EAGER_OFF) return;
    if (grass_previous_taken)
        rt_log("vk: grass cut map returned from the previous frame %llu times", (unsigned long long)grass_previous_taken);
    rt_log("vk: wb_eager: %llu snapshots, %llu taken without a wait, %llu fell back to the blocking path (%llu staging buffers allocated)",
           (unsigned long long)eager_snapshots, (unsigned long long)eager_taken, (unsigned long long)eager_fallback,
           (unsigned long long)eager_allocs);
    rt_log("vk: wb_eager: fell back because of: no snapshot %llu, snapshot of another value %llu, wr_fence differs %llu, "
           "value not done %llu", (unsigned long long)eager_why[EB_NONE], (unsigned long long)eager_why[EB_OTHER_VALUE],
           (unsigned long long)eager_why[EB_WR_FENCE], (unsigned long long)eager_why[EB_NOT_DONE]);
}

// Counts a write-back without a snapshot when it was to have one.
static void eager_missed(const Tex *e, int why) {
    static const char *const text[EB_N] = {"", "no snapshot", "snapshot of another value", "wr_fence differs", "value not done"};
    eager_fallback++, eager_why[why]++;
    if (eager_logged++ < EAGER_LOG_MAX)
        rt_log("vk: wb_eager: blocking write-back of %#llx size %llu fmt %#x: %s", (unsigned long long)e->pub.addr,
               (unsigned long long)e->t.L.size, e->t.d.format, text[why]);
}

// A read that is done, into the storage it is of.
static void put_back(const Back *q, int whole_gobs) {
    const VkcBox *b = &q->r.box;
    if (!q->r.form.comp) {   // the buffer holds the storage's own rows
        vkc_box_store(&q->e->t, b, (uint8_t *)vkt_read_done(&q->r), q->r.row, q->r.slice, 1, whole_gobs);
        return;
    }
    uint8_t *rows = rt_realloc_wait(NULL, b->img * b->n, "vk: texture write-back buffer");
    if (!rows) rt_fatal("vk: out of memory for a texture write-back");
    vkt_read_rows(&q->r, rows);
    vkc_box_store(&q->e->t, b, rows, b->row, b->img, 1, whole_gobs);
    free(rows);
}

// The images of v into their storage, texture lock held. All reads that the GPU still has to make go into one batch
// with one wait: a wait for each took 0.1 ms, and a grass map has 9 levels. The storage is written in the order of
// v, so where two textures share it the later one stays.
static void write_back_n(Tex **v, int n) {
    static int whole_gobs = -1;
    if (whole_gobs < 0) whole_gobs = cfg_bool("TOTK_WB_FAST");
    size_t room = 0, np = 0;
    int waits = 0;
    for (int i = 0; i < n; i++) {
        VkcShape s = stored_shape(v[i]);
        room += (size_t)s.levels * s.layers;
    }
    Back *p = malloc((room ? room : 1) * sizeof *p);
    if (!p) rt_fatal("vk: out of memory for a texture write-back");
    for (int i = 0; i < n; i++) {
        Tex *e = v[i];
        int why = wb_eager > EAGER_OFF ? eager_state(e) : EB_NONE;
        if (why == EB_READY) {   // of e's shape: a key has one
            for (int k = 0; k < e->eager->np; k++) p[np++] = (Back){e, e->eager->p[k], 1};
            eager_taken++;
            continue;
        }
        if (wb_eager > EAGER_OFF) eager_missed(e, why);
        VktTex x = texels_of(e);
        VkcShape s = stored_shape(e);
        for (uint32_t k = 0; k < s.levels * s.layers; k++) {
            VkcBox b;
            vkc_box_whole(&e->t.d, k / s.layers, k % s.layers, &b);
            p[np] = (Back){.e = e};
            if (vkt_read_record(&x, &b, &p[np].r)) np++, waits = 1;
        }
    }
    if (waits) {
        uint64_t t0 = wb_count_blocks ? plat_now_ns() : 0;
        vk_upload_flush(1);
        if (wb_count_blocks) {
            uint64_t ns = plat_now_ns() - t0;
            wb_block_n++, wb_block_ns += ns;
            if (ns > wb_block_max_ns) wb_block_max_ns = ns;
        }
    }
    for (Back *q = p; q < p + np; q++) {
        put_back(q, whole_gobs);
        if (!q->kept) vkt_read_free(&q->r);
    }
    free(p);
    for (int i = 0; i < n; i++) {
        v[i]->gpu_dirty = 0;
        if (wb_eager > EAGER_OFF && v[i]->gpu_fence > v[i]->wb_last) v[i]->wb_last = v[i]->gpu_fence;   // eager_candidate's window
    }
}

// Mirrored textures overlapping [addr, addr+size) that the GPU wrote since their last write-back.
static int owned_dirty(uint64_t addr, uint64_t size, Tex **hit) {
    int n = 0;
    for (int i = owned_lower(addr > max_owned ? addr - max_owned : 0); i < nowned && owned[i]->pub.addr < addr + size; i++) {
        Tex *e = owned[i];
        if (__atomic_load_n(&e->gpu_dirty, __ATOMIC_RELAXED) && e->pub.addr + e->t.L.size > addr) {
            if (!hit) return 1;
            hit[n++] = e;
        }
    }
    return n;
}

// A storage image may be written by the shaders of the submission being recorded (texture lock held,
// vk_texdesc.c). Its storage is not marked GPU-owned: only the write fence for ReadTexels.
void vk_texture_storage_bound_locked(const VkTexImage *img) {
    Tex *e = (Tex *)img;   // pub is the first member
    uint64_t f = vk_exec_recording_fence();
    // A storage write between renders would make the saved render stale even after the next draw advances wr_fence.
    if (e->eager && e->eager->value < f) e->eager->gen = 0;
    if (f > e->wr_fence) e->wr_fence = f, e->wr_part = vk_exec_part_mark();
}

// The same for a caller that does not hold the texture lock (vk_contact.c vk_contact_exec: a compute pass writes the
// scene colour). The lock is recursive.
void vk_texture_storage_written(const VkTexImage *img) {
    lock();
    vk_texture_storage_bound_locked(img);
    unlock();
}

uint64_t vk_texture_last_write(const tex_t *t) {
    lock();
    Tex *e = entry_of(t);
    uint64_t f = e ? e->wr_fence : 0;
    unlock();
    return f;
}

size_t vk_texture_texel_span(const tex_t *t, const view_t *v, const NVNcopyRegion *r, uint64_t row, uint64_t img) {
    VkcBox b;
    return vkc_box(&t->d, v, r, row, img, &b) ? (b.n - 1) * b.img + (b.hb - 1) * b.row + b.wb : 0;
}

int vk_texture_cpu_stale(uint64_t addr, uint64_t size) {
    if (!size || !__atomic_load_n(&nowned, __ATOMIC_ACQUIRE)) return 0;
    plat_mutex_lock_shared(&owned_lock);
    int dirty = owned_dirty(addr, size, NULL);
    plat_mutex_unlock_shared(&owned_lock);
    return dirty;
}

// The newest submission recorded to write a GPU-written mirrored texture overlapping [addr, addr+size); 0: none.
uint64_t vk_texture_dirty_fence(uint64_t addr, uint64_t size) {
    if (!size || !__atomic_load_n(&nowned, __ATOMIC_ACQUIRE)) return 0;
    lock();
    uint64_t f = 0;
    for (int i = owned_lower(addr > max_owned ? addr - max_owned : 0); i < nowned && owned[i]->pub.addr < addr + size; i++) {
        const Tex *e = owned[i];
        if (!e->gpu_dirty || e->pub.addr + e->t.L.size <= addr) continue;
        if (e->gpu_fence > f) f = e->gpu_fence;
        if (e->wr_fence > f) f = e->wr_fence;
    }
    unlock();
    return f;
}

// TOTK_SYNC_AHEAD=1 in place: the small targets written back lately, with the frame of the write-back. A target not in
// the table within ONEOFF_FRAMES is a one-off read (a photo, a pick), which the frame wait waits for up to the value
// that rendered it (vk_texture_oneshot); a target read back every frame or in turns gets the frame before. Adapted from
// Savage Wind Recomp runtime/nvn/vulkan/exec.c readback_schedule (https://github.com/Revivedx/SavageWindRecomp @
// bf6146c14c37fee8781a601e5a544b93dff6d75e, MIT, Copyright (c) 2026 Revivedx and the Savage Wind Recomp contributors,
// Copyright (c) 2026 Peiikai). tex_lock.
#define ONEOFF_N 64
#define ONEOFF_FRAMES 16
static struct { uint64_t addr, frame; } oneoff_last[ONEOFF_N];

static int oneoff_streaming(uint64_t addr, uint64_t fr, int note) {
    int k = 0;
    while (k < ONEOFF_N - 1 && oneoff_last[k].addr && oneoff_last[k].addr != addr) k++;
    int streaming = oneoff_last[k].addr == addr && oneoff_last[k].frame + ONEOFF_FRAMES >= fr;
    if (note) oneoff_last[k].addr = addr, oneoff_last[k].frame = fr;
    return streaming;
}

uint64_t vk_texture_oneshot(uint64_t lo, uint64_t hi) {
    if (!__atomic_load_n(&small_pending, __ATOMIC_ACQUIRE)) return 0;   // nothing dirty left for a later value
    uint64_t fr = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED), v = 0;
    lock();
    wb_cfg_init();
    plat_mutex_lock_shared(&owned_lock);
    for (int i = 0; i < nowned; i++) {
        const Tex *e = owned[i];
        if (e->gpu_dirty && e->gpu_fence > lo && e->gpu_fence <= hi && e->gpu_fence > v && wb_wanted(e) &&
            !oneoff_streaming(e->pub.addr, fr, 0))
            v = e->gpu_fence;
    }
    plat_mutex_unlock_shared(&owned_lock);
    unlock();
    return v;
}

// The image is the newest content only while nothing wrote the storage since the GPU render: TotK finalizes grass maps,
// reuses their storage for new data and memcpys that data on, and writing the old image back first handed the copy
// a stale map or stale resource bytes (wrong textures in the distance). Every hit is checked before any is written
// back, since a write-back is itself a CPU write to storage another hit may share; the hits then go back oldest render
// first, so where two descriptors share storage the newer render wins.
void vk_texture_write_back(uint64_t addr, uint64_t size) {
    lock();
    Tex **hit = malloc(sizeof *hit * (size_t)(nowned + 1));
    if (!hit) rt_fatal("vk: out of memory for a texture write-back");
    int n = owned_dirty(addr, size, hit), k = 0;   // owned[] cannot change while tex_lock is held
    for (int i = 0; i < n; i++) {
        uint32_t now;
        if (storage_rewritten(hit[i], hit[i]->gpu_gen, &now) == 1) hit[i]->gpu_dirty = 0;
        else hit[k++] = hit[i];
    }
    for (int i = 1; i < k; i++)
        for (int j = i; j > 0 && hit[j - 1]->gpu_seq > hit[j]->gpu_seq; j--) {
            Tex *x = hit[j];
            hit[j] = hit[j - 1], hit[j - 1] = x;
        }
    write_back_n(hit, k);
    for (int i = 0; i < k; i++) perf_count(PERF_CNT_WB);
    if (vk_ahead_g.oneshot) {
        uint64_t fr = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
        for (int i = 0; i < k; i++) oneoff_streaming(hit[i]->pub.addr, fr, 1);
    }
    for (int i = k; i < n; i++) perf_count(PERF_CNT_WB_SKIP);
    free(hit);
    unlock();
}

// TotK's grass system renders a 128x128 RGBA8 map of cut and trampled grass into a CPU-cached pool every frame and its
// CPU code reads the pool bytes without nvnMemoryPoolInvalidateMappedRange (cut reactions: blades, insects, the cut
// itself). On the Switch the bytes are there once the frame's fence has passed. So when the
// CPU waits for a fence, mirrored targets rendered by work up to that fence go back to their storage (wb_wanted:
// targets over wb_limit only when not drawn every frame), unless the CPU rewrote it since. Targets drawn every frame
// still go back on an invalidate, memcpy or ReadTexels.
int vk_texture_small_dirty(void) { return __atomic_load_n(&small_pending, __ATOMIC_ACQUIRE); }

// TOTK_TRACE=gfx: a dirty target the fence write-back leaves alone because it is over the limit and drawn every frame
// (what a CPU read after the wait would miss), or sends back although it is over the default limit (grass-cut-map:
// only because grass_cut_map holds). One line per target address and outcome; a full table stops logging.
enum { WBN_OVER, WBN_SKIPPED, WBN_GRASS, WBN_N };
static void wb_note(const Tex *e, int kind) {
    static uint64_t seen[WBN_N][64];
    static int n_seen[WBN_N];
    static const char *const what[WBN_N] = {"over-default", "skipped-drawn-every-frame", "grass-cut-map"};
    for (int i = 0; i < n_seen[kind]; i++)
        if (seen[kind][i] == e->pub.addr) return;
    if (n_seen[kind] == 64) return;
    seen[kind][n_seen[kind]++] = e->pub.addr;
    const pool_t *p = e->t.pool;
    unsigned fl = p ? p->flags : 0;
    rt_log("vk: fence write-back %s %#llx %ux%u fmt %#x size %llu pool %s (limit %llu)",
           what[kind], (unsigned long long)e->pub.addr, e->t.d.width, e->t.d.height,
           e->t.d.format, (unsigned long long)e->t.L.size,
           !p ? "none" : (fl & NVN_MEMORY_POOL_FLAGS_CPU_CACHED) ? "cpu-cached" : (fl & NVN_MEMORY_POOL_FLAGS_CPU_UNCACHED) ? "cpu-uncached" : "other",
           (unsigned long long)wb_limit);
}

// A newer render keeps gpu_dirty set. Without the completed copy the map would miss every lagged wait until
// oneoff_streaming expires and forces a full wait. Count only real writes, so a gap still gets an exact wait.
// Both texture locks are held. Leave ambiguous storage and the current image to the normal write-back path.
static void write_previous_grass(Tex *e, uint64_t fence) {
    const struct EagerSnap *z = e->previous;
    if (!z || !z->gen || z->value <= e->wb_last || z->value > fence || z->frame + 1 != e->run_frame ||
        !e->eager || e->eager->value != e->gpu_fence || e->wr_fence != e->gpu_fence ||
        e->gpu_fence > nvn_sync_ahead_guard() || z->value > vk_sync_fence_done() || z->np != 1) return;
    const VktRead *p = z->p;
    if (p->form.comp || p->box.n != 1) return;
    uint64_t addr = e->pub.addr, size = e->t.L.size;
    for (int i = owned_lower(addr > max_owned ? addr - max_owned : 0); i < nowned && owned[i]->pub.addr < addr + size; i++) {
        const Tex *other = owned[i];
        if (other != e && other->pub.addr + other->t.L.size > addr) return;
    }
    uint32_t now;
    if (vk_mem_changed(addr, size, z->gen, &now) != 0) return;
    if (vmaInvalidateAllocation(vk_ctx()->vma, p->mem, 0, VK_WHOLE_SIZE) != VK_SUCCESS) return;
    if (!vkc_box_store(&e->t, &p->box, (uint8_t *)p->map, p->row, p->slice, 1, 0)) return;
    // Write-watch sees this copy too. It must not discard the still pending render as a CPU rewrite.
    vk_mem_changed(addr, size, 0, &e->gpu_gen);
    e->eager->gen = e->gpu_gen;
    e->wb_last = z->value;
    oneoff_streaming(addr, __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED), 1);
    grass_previous_taken++;
    perf_count(PERF_CNT_WB);
}

void vk_texture_write_back_small(uint64_t fence) {
    lock();
    wb_cfg_init();
    __atomic_store_n(&small_pending, 0, __ATOMIC_RELAXED);
    plat_mutex_lock_shared(&owned_lock);
    int n = 0, later = 0;
    for (int i = 0; i < nowned; i++) n += owned[i]->gpu_dirty && wb_wanted(owned[i]);
    Tex **hit = n ? malloc(sizeof *hit * (size_t)n) : NULL;
    if (n && !hit) rt_fatal("vk: out of memory for a texture write-back");
    n = 0;
    for (int i = 0; i < nowned; i++) {
        Tex *e = owned[i];
        if (!e->gpu_dirty) continue;
        if (!wb_wanted(e)) {
            if (wb_trace && e->gpu_fence <= fence) {
                wb_note(e, WBN_SKIPPED);
                perf_count(PERF_CNT_WB_SKIP);
            }
            continue;
        }
        if (e->gpu_fence > fence) {
            later = 1;
            if (e->previous) write_previous_grass(e, fence);
        } else {
            if (wb_trace && e->t.L.size > WB_SMALL_DEFAULT)
                wb_note(e, e->t.L.size > wb_limit && e->run >= WB_RUN ? WBN_GRASS : WBN_OVER);
            hit[n++] = e;
        }
    }
    plat_mutex_unlock_shared(&owned_lock);
    if (wb_eager > EAGER_OFF) eager_sweep(fence);
    if (later) __atomic_store_n(&small_pending, 1, __ATOMIC_RELEASE);
    int k = 0;
    for (int i = 0; i < n; i++) {
        uint32_t now;
        if (storage_rewritten(hit[i], hit[i]->gpu_gen, &now) == 1) hit[i]->gpu_dirty = 0;
        else hit[k++] = hit[i];
    }
    for (int i = 1; i < k; i++)
        for (int j = i; j > 0 && hit[j - 1]->gpu_seq > hit[j]->gpu_seq; j--) {
            Tex *x = hit[j];
            hit[j] = hit[j - 1], hit[j - 1] = x;
        }
    write_back_n(hit, k);
    for (int i = 0; i < k; i++) perf_count(PERF_CNT_WB);
    if (vk_ahead_g.oneshot) {
        uint64_t fr = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
        for (int i = 0; i < k; i++) oneoff_streaming(hit[i]->pub.addr, fr, 1);
    }
    if (vk_ahead_on)
        for (int i = 0; i < k; i++) vk_ahead_small(hit[i]->pub.addr, hit[i]->gpu_fence);
    for (int i = k; i < n; i++) perf_count(PERF_CNT_WB_SKIP);
    free(hit);
    unlock();
}

// ---------------------------------------------------------------- statistics and shutdown
void vk_texture_stats(uint64_t *images, uint64_t *uploads, uint64_t *reuploads) {
    lock();
    if (images) *images = by_key.n;
    if (uploads) *uploads = n_uploads;
    if (reuploads) *reuploads = n_reuploads;
    unlock();
}

void vk_texture_census(VkTexCensus *s) {
    VkCtx *c = vk_ctx();
    memset(s, 0, sizeof *s);
    lock();
    for (uint32_t i = 0; i < by_key.cap; i++) {
        const Tex *e = by_key.vals[i];
        if (!e) continue;
        uint64_t bytes = 0;
        if (e->alloc && c) {
            VmaAllocationInfo ai;
            vmaGetAllocationInfo(c->vma, e->alloc, &ai);
            bytes = ai.size;
        }
        if (e->released) s->released++, s->own_released += e->alloc != NULL, s->bytes_released += bytes;
        else s->live++, s->own_live += e->alloc != NULL, s->bytes_live += bytes;
    }
    unlock();
}

// TOTK_TRACE=perf, with mem: vram: what the released entries in own memory hold and how long they waited.
void vk_texture_released_log(uint64_t frame) {
    VkCtx *c = vk_ctx();
    if (!c) return;
    enum { CL_CLEAN, CL_BACKED, CL_DIRTY, CL_POOLS, CL_N };
    uint64_t cl_n[CL_N] = {0}, cl_b[CL_N] = {0}, age_b[AGE_N] = {0}, dead_n = 0, dead_b = 0, dead_dirty_b = 0;
    uint64_t bound_n = 0, bound_b = 0, ded_n = 0, ded_b = 0;
    typedef struct { uint32_t w, h, fmt, n; uint64_t b; } Group;
    Group gr[256];
    int ng = 0;
    lock();
    AddrIndex x = {0};
    int indexed = addr_index(&x);
    for (int i = 0; indexed && i < x.n; i++) {
        Tex *e = x.e[i];
        if (!e->released || !e->alloc) continue;
        VmaAllocationInfo2 ai2;
        vmaGetAllocationInfo2(c->vma, e->alloc, &ai2);
        const VmaAllocationInfo ai = ai2.allocationInfo;
        if (ai2.dedicatedMemory) ded_n++, ded_b += ai.size;
        int cl = !e->pub.mirrored ? CL_POOLS : e->gpu_dirty ? CL_DIRTY : e->pub.gpu_owned ? CL_BACKED : CL_CLEAN;
        cl_n[cl]++, cl_b[cl] += ai.size;
        if (cl != CL_CLEAN) age_b[age_bucket(coarse_ms - e->rel_ms)] += ai.size;
        if (e->checked && submit_epoch - e->checked < 600) bound_n++, bound_b += ai.size;
        if (storage_taken(&x, i)) dead_n++, dead_b += ai.size, dead_dirty_b += cl != CL_CLEAN ? ai.size : 0;
        int g = 0;
        while (g < ng && (gr[g].w != e->t.d.width || gr[g].h != e->t.d.height || gr[g].fmt != (uint32_t)e->t.d.format)) g++;
        if (g == ng && ng < 256) gr[ng++] = (Group){e->t.d.width, e->t.d.height, (uint32_t)e->t.d.format, 0, 0};
        if (g < ng) gr[g].n++, gr[g].b += ai.size;
    }
    if (indexed) addr_index_free(&x);
    const double M = 1048576.0;
    rt_log("mem: released frame %llu: own memory: clean %llu %.0f MiB, GPU-written with storage current %llu %.0f MiB, "
           "GPU-written image only %llu %.0f MiB, not mirrored %llu %.0f MiB; all but clean by age <1s %.0f <5s %.0f <30s %.0f "
           "<120s %.0f older %.0f MiB; storage taken by a later texture %llu %.0f MiB (%.0f not clean); bound through a slot "
           "in the last 600 submits %llu %.0f MiB; in dedicated memory, returned to the driver when dropped, %llu %.0f MiB; "
           "longest search %.2f ms",
           (unsigned long long)frame, (unsigned long long)cl_n[CL_CLEAN], cl_b[CL_CLEAN] / M, (unsigned long long)cl_n[CL_BACKED],
           cl_b[CL_BACKED] / M, (unsigned long long)cl_n[CL_DIRTY], cl_b[CL_DIRTY] / M, (unsigned long long)cl_n[CL_POOLS],
           cl_b[CL_POOLS] / M, age_b[AGE_1S] / M, age_b[AGE_5S] / M, age_b[AGE_30S] / M, age_b[AGE_120S] / M,
           age_b[AGE_LONG] / M, (unsigned long long)dead_n, dead_b / M, dead_dirty_b / M, (unsigned long long)bound_n,
           bound_b / M, (unsigned long long)ded_n, ded_b / M, pressure_search_ns / 1e6);
    pressure_search_ns = 0;
    for (int k = 0; k < 2; k++) {
        char line[256];
        size_t o = 0;
        for (int a = 0; a < AGE_N; a++) {
            o += (size_t)snprintf(line + o, sizeof line - o, " %s %llu", age_name[a], (unsigned long long)takeback_n[k][a]);
            takeback_n[k][a] = 0;
        }
        rt_log("mem: released frame %llu: taken back after,%s:%s", (unsigned long long)frame, k ? " GPU-written" : " others", line);
    }
    rt_log("mem: released frame %llu: dropped under pressure and created again: within 10 s %llu (%llu GPU-written), later %llu (%llu)",
           (unsigned long long)frame, (unsigned long long)n_recreated[0], (unsigned long long)n_recreated_written[0],
           (unsigned long long)n_recreated[1], (unsigned long long)n_recreated_written[1]);
    n_recreated[0] = n_recreated[1] = n_recreated_written[0] = n_recreated_written[1] = 0;
    for (int top = 0; top < 4; top++) {
        int best = -1;
        for (int g = 0; g < ng; g++)
            if (gr[g].n && (best < 0 || gr[g].b > gr[best].b)) best = g;
        if (best < 0) break;
        rt_log("mem: released frame %llu: largest %d: %ux%u fmt %#x: %u entries %.0f MiB", (unsigned long long)frame, top + 1,
               gr[best].w, gr[best].h, gr[best].fmt, gr[best].n, gr[best].b / M);
        gr[best].n = 0;
    }
    unlock();
}

void vk_texture_shutdown(void) {
    lock();
    Tex **list = malloc(sizeof *list * (size_t)(by_key.n + 1));
    int n = 0;
    for (uint32_t i = 0; i < by_key.cap; i++)
        if (by_key.vals[i]) list[n++] = by_key.vals[i];
    for (int i = 0; i < n; i++) destroy_tex(list[i]);
    free(list);
    vks_shutdown();
    free(by_key.keys), free(by_key.vals), free(by_addr.keys), free(by_addr.vals);
    by_key = (nvn_hmap){.klen = sizeof(TexKey)};
    by_addr = (nvn_hmap){.klen = 8};
    free(tslots);
    tslots = NULL, ntslots = 0, nreleased = 0, rel_bytes_total = 0;
    rel_head = rel_tail = NULL;
    if (sinfo) memset(sinfo, 0, sizeof *sinfo << 20), memset(sepoch, 0, sizeof *sepoch << 20);   // no slot is registered: tokens 0
    unlock();
}
