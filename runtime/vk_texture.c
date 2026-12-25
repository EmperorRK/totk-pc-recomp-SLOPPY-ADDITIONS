// Vulkan textures of the graphics layer: a VkImage cache keyed by storage
// GPU address plus descriptor, uploads again when page write generations (vk_memory.c) show the storage written,
// ReadTexels / WriteTexels, the texture descriptor slots. The kind of image and its
// memory: vk_teximage.c; where texels lie: vk_texcopy.c; moving them: vk_texmove.c; what the GPU drew back into
// memory: vk_texback.c; samplers: vk_sampler.c.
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
#include "vk_texage.h"
#include "vk_texback.h"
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
    VkaItem age;                  // released or not, and its place in line (vk_texage.h); age.bound: submit_epoch of the
                                  // last check from a draw binding
    int uploaded;
    uint32_t rev_epoch, rev_pos;  // the state scan made it live in that submission at that op (vk_texture_revive)
    uint32_t own_epoch, own_pos;  // a chunk made it GPU-owned in that submission at that op (vk_texture_gpu_written)
    uint32_t n_up;                // uploads of this entry (vk_texture_debug)
    int last_ch;                  // last vk_mem_changed result of make_fresh: 1 written, 0 clean, -1 not tracked
    struct Tex *next_at;          // other entries at the same storage address
    uint64_t wr_seq;              // order of the newest GPU write into its image among all entries (gpu_written_seq),
                                  // or of the one whose content alias_copy took; 0: never written by the GPU
    VkbItem back;                 // the GPU's writes, and what the storage lacks of them (vk_texback.h)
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
static uint64_t n_uploads, n_reuploads;
// Re-uploads since the last perf line (tex_lock): all, and those of textures a WriteTexels wrote since their last upload.
// TOTK_TEX_ALIAS (default on; =0: a new image over live storage starts empty): a new descriptor over the storage of a
// live image that the GPU wrote gets that image's content (alias_copy). Counts since the last log line.
static int tex_alias = -1;
static uint64_t n_alias_copied, n_alias_upload, n_alias_uninit;
static uint32_t submit_epoch = 1;   // bumped per queue submit: draw bindings check a texture's storage once per submit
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
static void drop_released(VkaItem *i);
static void tex_init(void *p) {
    (void)p;
    vka_init(drop_released);
    __atomic_store_n(&tex_ready, 1, __ATOMIC_RELEASE);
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
        if (!a || a == e || a->bound_to != e->bound_to || a->back.written != fence || a->back.part >= part || a->f.depth ||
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
    e->age = (VkaItem){.addr = k->addr, .size = t->L.size, .own = im.own != NULL};
    e->pub = (VkTexImage){.image = im.image, .format = s.ci.format, .type = s.ci.imageType, .view_type = s.view, .aspect = s.aspect,
                          .usage = s.usage, .width = s.ci.extent.width, .height = s.ci.extent.height, .depth = s.ci.extent.depth,
                          .levels = s.ci.mipLevels, .layers = s.ci.arrayLayers, .samples = s.ci.samples, .addr = k->addr,
                          .alpha_one = f.alpha_one, .mirrored = (uint8_t)vkx_mirrored(t), .bound = im.pool != NULL,
                          .block_views = s.block_views, .fb_usage = s.loop, .scale = s.scale};
    memcpy(e->pub.chan, f.chan, sizeof f.chan);
    selectors(&t->d, e->pub.swz);
    e->back = (VkbItem){.tex = {&e->pub, &e->t, &e->f}, .addr = k->addr, .size = t->L.size};
    return e;
}

static void destroy_tex(Tex *e) {
    vkb_gone(&e->back);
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
    vka_gone(&e->age);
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
        n++;
        if (!(n & (n - 1)))
            rt_log("vk: texture %#llx freed while the present of frame %llu may still read its image (%llu times)",
                   (unsigned long long)e->key.addr, (unsigned long long)pf, (unsigned long long)n);
    }
    vk_exec_image_gone(e->pub.image);
    vk_defer_image(e->pub.image, e->alloc);
    vk_defer_free(e);
}

static void drop_released(VkaItem *i) { destroy_tex((Tex *)((char *)i - offsetof(Tex, age))); }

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
    VktTex x = e->back.tex;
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
    return !e->age.released && !(e->rev_epoch == submit_epoch && e->rev_pos > pos);
}

// src holds content the storage bytes do not, at op pos of a chunked replay (UINT32_MAX: the state now): the GPU wrote
// it and, for a mirrored texture, it was not written back and the CPU has not rewritten the storage since (the new
// entry's upload then reads the newer bytes). A chunk at a later op that rendered src first does not count: in replay
// order that render comes after the new entry's first use.
static int alias_has_gpu_content(const Tex *src, uint32_t pos) {
    if (!src->pub.gpu_owned || (src->own_epoch == submit_epoch && src->own_pos > pos)) return 0;
    return !src->pub.mirrored || vkb_holds_newest(&src->back);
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
    if (!e->age.released) return;
    vka_back(&e->age);
    tex_gen_bump(e->key.addr);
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
        // released entries of another descriptor at this address are replaced by the new one; a live one holding
        // GPU-written content is the alias source, preferring the one that differs only in swizzle (same_but_swizzle)
        int alias = 0;
        Tex *src = NULL;
        for (Tex *p = nvn_hm_get(&by_addr, &k.addr), *nx; p; p = nx) {
            nx = p->next_at;
            if (p->age.released) { destroy_tex(p); continue; }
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
        vka_made(&e->age);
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

// age.placed changes on creation and on taking a released entry back. A reused address or Vulkan handle
// cannot make a later frame sample another target in place of the one that was recorded.
VkTextureRef vk_texture_ref(const VkTexImage *img) {
    lock();
    VkTextureRef ref = {img->addr, ((const Tex *)img)->age.placed};
    unlock();
    return ref;
}

const VkTexImage *vk_texture_resolve_locked(VkTextureRef ref) {
    if (!ref.use_seq) return NULL;
    for (Tex *e = nvn_hm_get(&by_addr, &ref.addr); e; e = e->next_at)
        if (e->age.placed == ref.use_seq && !e->age.released) return &e->pub;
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
    if (e && e->age.released) {
        e->rev_epoch = submit_epoch, e->rev_pos = pos;
        __atomic_store_n(&arev[agen_idx(k.addr)], submit_epoch, __ATOMIC_RELEASE);
        entry_live(e);
    }
    unlock();
    return e ? &e->pub : NULL;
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
        vkb_drawn(&e->back, e->pub.mirrored);
    }
    unlock();
}

void vk_texture_release(const tex_t *t) {
    if (!t || !t->mem) return;
    TexKey k;
    make_key(t, &k);
    lock_counted();
    Tex *e = nvn_hm_get(&by_key, &k);
    if (e && !e->age.released) {
        tex_gen_bump(k.addr);
        VmaAllocationInfo own = {0};
        if (e->alloc) vmaGetAllocationInfo(vk_ctx()->vma, e->alloc, &own);
        vka_release(&e->age, own.size, e->pub.mirrored && !e->pub.gpu_owned && !e->back.ahead);   // e may be gone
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
        if (f && (!f->uploaded || f->age.bound != submit_epoch)) {
            make_fresh_snap(f);
            f->age.bound = submit_epoch;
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
            if (r && (!r->uploaded || r->age.bound != submit_epoch)) make_fresh_snap(r), r->age.bound = submit_epoch;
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
        if (!e->uploaded || e->age.bound != submit_epoch) {
            make_fresh_snap(e);
            e->age.bound = submit_epoch;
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
    vka_submit(submit_epoch, plat_now_ms());
    if (__atomic_load_n(&rt_oom_req, __ATOMIC_RELAXED) && __atomic_exchange_n(&rt_oom_req, 0, __ATOMIC_ACQUIRE)) {
        vka_out_of_memory();
        vk_headroom_release();
    }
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
    }
    unlock();
}

// ---------------------------------------------------------------- texel reads and writes
// The box out of e's image; waits for the GPU.
static int image_read(const Tex *e, const VkcBox *b, uint8_t *dst) {
    VktTex x = e->back.tex;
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
    VktTex x = e ? e->back.tex : (VktTex){0};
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
    VktTex x = e ? e->back.tex : (VktTex){0};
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

// ---------------------------------------------------------------- texels the GPU wrote, back to the storage (vk_texback.h)
void vk_texture_eager_record(VkCommandBuffer cb, uint64_t fence) { vkb_record(cb, fence); }
void vk_texture_eager_log(void) { vkb_log(); }
int vk_texture_cpu_stale(uint64_t addr, uint64_t size) { return vkb_ahead(addr, size); }
int vk_texture_small_dirty(void) { return vkb_waiting(); }

uint64_t vk_texture_dirty_fence(uint64_t addr, uint64_t size) {
    if (!vkb_ahead(addr, size)) return 0;
    lock();
    uint64_t value = vkb_value(addr, size);
    unlock();
    return value;
}

void vk_texture_write_back(uint64_t addr, uint64_t size) {
    lock();
    vkb_return(addr, size);
    unlock();
}

void vk_texture_write_back_small(uint64_t fence) {
    lock();
    vkb_return_done(fence);
    unlock();
}

uint64_t vk_texture_oneshot(uint64_t lo, uint64_t hi) {
    if (!vkb_waiting()) return 0;
    lock();
    uint64_t value = vkb_oneshot(lo, hi);
    unlock();
    return value;
}

// A shader or a compute pass of the submission being recorded may write the image (vk_texdesc.c binds it as storage, or
// one of our effects writes the scene).
void vk_texture_storage_bound_locked(const VkTexImage *img) { vkb_stored(&((Tex *)img)->back); }   // pub is the first member
void vk_texture_storage_written(const VkTexImage *img) {
    lock();
    vk_texture_storage_bound_locked(img);
    unlock();
}

uint64_t vk_texture_last_write(const tex_t *t) {
    lock();
    Tex *e = entry_of(t);
    uint64_t f = e ? e->back.written : 0;
    unlock();
    return f;
}

size_t vk_texture_texel_span(const tex_t *t, const view_t *v, const NVNcopyRegion *r, uint64_t row, uint64_t img) {
    VkcBox b;
    return vkc_box(&t->d, v, r, row, img, &b) ? (b.n - 1) * b.img + (b.hb - 1) * b.row + b.wb : 0;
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
        if (e->age.released) s->released++, s->own_released += e->alloc != NULL, s->bytes_released += bytes;
        else s->live++, s->own_live += e->alloc != NULL, s->bytes_live += bytes;
    }
    unlock();
}

void vk_texture_released_log(uint64_t frame) {
    lock();
    vka_log(frame);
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
    tslots = NULL, ntslots = 0;
    if (sinfo) memset(sinfo, 0, sizeof *sinfo << 20), memset(sepoch, 0, sizeof *sepoch << 20);   // no slot is registered: tokens 0
    unlock();
}
