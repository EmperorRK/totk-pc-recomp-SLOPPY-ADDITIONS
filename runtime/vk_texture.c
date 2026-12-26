// The game's textures as Vulkan images: which image stands for a texture object, when it needs the storage's texels again,
// and what a slot of the texture pool shows.
//
// A texture is a description of bytes in memory, and several descriptions of the same bytes live side by side: a target and
// its sRGB twin, the targets of one frame on the storage of another's, a map read through other components. Each description
// gets an image. So everything here hangs on the storage address (Place): the images there, and the slots that name a texture
// there. What the bytes would show on the Switch through a description that has no image of its own is worked out among
// them (shown_at, entry_of).
//
// The rest is elsewhere. The kind of image and its memory: vk_teximage.c. Its first moment: vk_texfirst.c. Where texels lie, and
// their way in and out: vk_texcopy.c, vk_texmove.c. What the GPU drew, back into memory: vk_texback.c. Which released
// ones go: vk_texage.c. Samplers: vk_sampler.c. All images stay in VK_IMAGE_LAYOUT_GENERAL. Uploads go into the batch of vk_memory.c,
// which the replay submits before what samples them (vk_upload_flush).
#include <stddef.h>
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
#include "vk_exec.h"
#include "vk_itemtype.h"
#include "vk_matlayer.h"
#include "vk_sampler.h"
#include "vk_texage.h"
#include "vk_texback.h"
#include "vk_texfirst.h"
#include "vk_teximage.h"
#include "vk_texmove.h"
#include "platform/platform.h"

// A place in a chunked replay, whose chunks are recorded at the same time: an op of a submission. NOW: outside of one, or the
// state all chunks agree on.
typedef struct { uint32_t submit, op; } Moment;
#define NOW UINT32_MAX

typedef struct Tex {
    VkTexImage pub;               // first: callers hold &pub
    tex_t t;                      // the newest texture object of this description
    TexVkFormat f;
    VmaAllocation own, pool;      // the image's memory: its own, or the pool's it lies on
    struct Place *place;
    struct Tex *next;             // at the same place, newest first
    int at;                       // in texs
    uint8_t filled;               // it was uploaded once, or got its texels from another image
    uint32_t seen;                // the page generation of the storage it was last compared with
    int change;                   // what that compare said: 1 written, 0 not, -1 not tracked (vk_texture_debug)
    uint32_t fills;
    Moment revived;               // the replay's scan took it back into use there (vk_texture_revive)
    Moment drawn;                 // a chunk drew into it for the first time there
    uint64_t newest;              // order of the last GPU write to its texels among all textures, 0 none
    VkaItem age;                  // released or not; age.bound: the submission of the last look at the storage for a draw
    VkbItem back;                 // the GPU's writes, and whether the storage has them
} Tex;

// An address with textures or slots. Threads read `changed` and `revived` without the lock, some of them by way of a slot that has just
// moved elsewhere: so the memory of a place is used again for another one, but never freed.
typedef struct Place {
    uint64_t addr;
    Tex *tex;
    int slot;                     // the first of the slots that name a texture here, -1 none
    uint32_t revived;             // the last submission whose scan revived a texture here: the answers for its slots depend on the op
    uint64_t changed;             // a new number whenever its slots may show something else
    struct Place *spare;          // the next one not in use
} Place;

// A texture slot of the game's descriptor pool. The answer to a lookup stays with it until something changes at the place.
typedef struct {
    Place *place;                 // NULL: never registered
    Tex *shows;                   // the answer, good as long as the slot's token is
    uint64_t shows_for;           // this one
    view_t shown;                 // the view that goes with it
    uint8_t has_shown, has_view;
    int next, prev;               // slots at the same place, -1 none
    view_t view;                  // as registered
    tex_t t;
} Slot;

// What threads may ask about a slot without the lock. Its token is the larger of two numbers of one series that only goes up: that of
// its last registration and that of the last change at its place. So a change costs the same however many slots are there; the
// game has targets with so many that writing to each took a millisecond of its main thread in every frame.
typedef struct {
    uint64_t registered;          // 0: never
    Place *place;
    uint64_t checked_for;         // the token `checked` goes with
    uint32_t checked;             // the submission in which its texture was compared with the storage
} Says;

enum { SLOTS = 1 << 20, BLOCK = 1024 };
static Slot *blocks[SLOTS / BLOCK];   // slots stay where they are
static int nslots;                    // the highest registered + 1
static Says *says;
static Place *spares;
static uint64_t serial = 1;           // of tokens
static uint64_t own_serial = 1;       // the token of our own images (vk_texture_own_changed)
static uint32_t slots_gen = 1;
static uint32_t submit = 1;           // counts the submissions: a texture's storage is looked at once in each

static nvn_hmap places = {.klen = 8};
static Tex **texs;
static int ntexs, room;
static uint64_t writes;               // Tex.newest
static int take_over = -1;            // TOTK_TEX_ALIAS

static struct { uint64_t uploads, again, looks, taken, filled, empty, saved; } stat;
static _Thread_local uint32_t uploads_here;

// ---------------------------------------------------------------- the lock
static PlatRMutex tex_lock;
static PlatOnce once = PLAT_ONCE_INIT;
static volatile int32_t ready;
static _Thread_local int holds;       // how often this thread has it (entry_of)
static _Thread_local uint32_t let_go; // how often entry_of gave it away on this thread

static void drop_released(VkaItem *i);
static void init(void *p) {
    (void)p;
    vka_init(drop_released);
    __atomic_store_n(&ready, 1, __ATOMIC_RELEASE);
}

static void lock(void) {
    if (!__atomic_load_n(&ready, __ATOMIC_ACQUIRE)) plat_once(&once, init, NULL);
    plat_rmutex_lock(&tex_lock);
    holds++;
}

// For what the game's threads call: how long another thread's upload or GPU wait held them up goes into the `waits:` line.
static void lock_timed(void) {
    if (__atomic_load_n(&ready, __ATOMIC_ACQUIRE) && plat_rmutex_trylock(&tex_lock)) {
        holds++;
        return;
    }
    uint64_t t = plat_now_ns();
    lock();
    vk_wait_note(VKW_TEX, plat_now_ns() - t);
}

static void unlock(void) {
    holds--;
    plat_rmutex_unlock(&tex_lock);
}

void vk_texture_lock(void) { lock(); }
void vk_texture_unlock(void) { unlock(); }

// ---------------------------------------------------------------- places and slots
static Slot *slot_at(int id) {
    if (id < 0 || id >= SLOTS || !blocks[id / BLOCK]) return NULL;
    Slot *s = &blocks[id / BLOCK][id % BLOCK];
    return s->place ? s : NULL;
}

static Place *place_at(uint64_t addr) { return nvn_hm_get(&places, &addr); }

static Place *place_make(uint64_t addr) {
    Place *p = place_at(addr);
    if (p) return p;
    if ((p = spares)) spares = p->spare;
    else if (!(p = calloc(1, sizeof *p))) rt_fatal("vk: out of memory for a texture");
    p->addr = addr, p->tex = NULL, p->slot = -1;
    __atomic_store_n(&p->revived, 0, __ATOMIC_RELAXED);   // `changed` may stay: whatever is registered here gets a later number
    nvn_hm_put(&places, &addr, p);
    return p;
}

static void place_left(Place *p) {
    if (p->tex || p->slot >= 0) return;
    nvn_hm_del(&places, &p->addr);
    p->spare = spares, spares = p;
}

// Whoever keeps an answer (vk_shader_sel.c, vk_texdesc.c) goes by "the generation moved but not the slot's token: still good" and
// notes the new generation. So the tokens go first and the generation after them. The other way round, a reader in between
// kept the old image under the new generation until the next change.
static void announce(void) {
    __atomic_store_n(&slots_gen, slots_gen + 1, __ATOMIC_RELEASE);
    vk_bind_epoch_bump();
}

// A texture came or went at the place, or is in use again or no longer: its slots may show something else.
static void place_changed(Place *p) {
    if (p->slot < 0) return;
    __atomic_store_n(&p->changed, ++serial, __ATOMIC_RELEASE);
    announce();
}

void vk_texture_register(int id, const tex_t *t, const view_t *v) {
    if (id < 0 || id >= SLOTS) rt_fatal("vk: texture slot %d out of range", id);
    lock_timed();
    Slot **b = &blocks[id / BLOCK];
    if (!*b && !(*b = calloc(BLOCK, sizeof **b))) rt_fatal("vk: out of memory for texture slots");
    if (!says) {
        Says *all = calloc(SLOTS, sizeof *all);
        if (!all) rt_fatal("vk: out of memory for texture slots");
        __atomic_store_n(&says, all, __ATOMIC_RELEASE);
    }
    Slot *s = &(*b)[id % BLOCK];
    Place *p = place_make((uintptr_t)t->mem), *was = s->place;
    if (was != p) {
        if (was) {
            if (s->prev >= 0) blocks[s->prev / BLOCK][s->prev % BLOCK].next = s->next;
            else was->slot = s->next;
            if (s->next >= 0) blocks[s->next / BLOCK][s->next % BLOCK].prev = s->prev;
            place_left(was);
        }
        s->prev = -1, s->next = p->slot;
        if (p->slot >= 0) blocks[p->slot / BLOCK][p->slot % BLOCK].prev = id;
        p->slot = id;
        s->place = p;
    }
    s->t = *t;
    s->has_view = v != NULL;
    s->view = v ? *v : (view_t){0};
    if (id >= nslots) nslots = id + 1;
    if (was && was != p) __atomic_store_n(&says[id].registered, ++serial, __ATOMIC_RELEASE);   // token_of notices the move
    __atomic_store_n(&says[id].place, p, __ATOMIC_RELEASE);
    __atomic_store_n(&says[id].registered, ++serial, __ATOMIC_RELEASE);
    announce();
    unlock();
}

uint32_t vk_texture_slots_gen(void) { return __atomic_load_n(&slots_gen, __ATOMIC_ACQUIRE); }
uint32_t vk_texture_epoch(void) { return __atomic_load_n(&submit, __ATOMIC_RELAXED); }

static const Says *says_of(int id) {
    const Says *all = __atomic_load_n(&says, __ATOMIC_ACQUIRE);
    return all && id >= 0 && id < SLOTS ? &all[id] : NULL;
}

// Never less than it was before. The number is read again because the slot may move in between: the old number with the new place,
// which may not have changed for long, would be a token from before the last change at the old one.
static uint64_t token_of(const Says *s) {
    uint64_t own = __atomic_load_n(&s->registered, __ATOMIC_ACQUIRE);
    while (own) {
        uint64_t there = __atomic_load_n(&__atomic_load_n(&s->place, __ATOMIC_ACQUIRE)->changed, __ATOMIC_ACQUIRE);
        uint64_t again = __atomic_load_n(&s->registered, __ATOMIC_ACQUIRE);
        if (again == own) return there > own ? there : own;
        own = again;
    }
    return 0;
}

// An image of ours behind a handle that names no slot (vk_matlayer.h VK_MATL_SUN_ID, VK_MATL_AMB_ID) was made anew.
void vk_texture_own_changed(void) {
    lock();
    __atomic_add_fetch(&own_serial, 1, __ATOMIC_RELEASE);
    announce();
    unlock();
}

uint64_t vk_texture_slot_token(int id) {
    if (id == VK_MATL_SUN_ID || id == VK_MATL_AMB_ID) return __atomic_load_n(&own_serial, __ATOMIC_ACQUIRE);
    const Says *s = says_of(id);
    return s ? token_of(s) : 0;
}

int vk_texture_slot_checked(int id) {
    const Says *s = says_of(id);
    return s && __atomic_load_n(&s->checked, __ATOMIC_ACQUIRE) == vk_texture_epoch() &&
           __atomic_load_n(&s->checked_for, __ATOMIC_RELAXED) == token_of(s);
}

int vk_texture_slot_moves(int id) {
    const Says *s = says_of(id);
    return s && __atomic_load_n(&s->registered, __ATOMIC_ACQUIRE) &&
           __atomic_load_n(&__atomic_load_n(&s->place, __ATOMIC_RELAXED)->revived, __ATOMIC_ACQUIRE) == vk_texture_epoch();
}

// ---------------------------------------------------------------- descriptions
static uint32_t mip(uint32_t v, unsigned lv) { return v >> lv ? v >> lv : 1; }

static int same_layout(const tex_t *a, const tex_t *b) { return a->has_layout == b->has_layout && !memcmp(a->layout, b->layout, sizeof a->layout); }
static int same(const tex_t *a, const tex_t *b) { return !memcmp(&a->d, &b->d, sizeof a->d) && same_layout(a, b); }

// The same but for the order of the components.
static int same_texels(const tex_t *a, const tex_t *b) {
    nvn_texdesc d = a->d;
    d.swizzle_r = b->d.swizzle_r, d.swizzle_g = b->d.swizzle_g, d.swizzle_b = b->d.swizzle_b, d.swizzle_a = b->d.swizzle_a;
    return !memcmp(&d, &b->d, sizeof d) && same_layout(a, b);
}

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

// ---------------------------------------------------------------- uploads
uint32_t vk_texture_uploads_here(void) { return uploads_here; }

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
    vkt_fill(&x, e->filled);
    if (e->filled) stat.again++, perf_count(PERF_CNT_TEX_REUP);
    else stat.uploads++, perf_count(PERF_CNT_TEX_UP);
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
    e->filled = 1;
    e->fills++;
    uploads_here++;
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
    if (!e->pub.content_id && !e->pub.gpu_owned && e->filled) e->pub.content_id = content_id_of(e, &lv, &nb);
    e->pub.item = vk_itemtype_of_id(e->pub.content_id);
    e->pub.item_gen = g;
    return e->pub.item;
}

// ---------------------------------------------------------------- the storage's texels
// The image gets the texels of the storage, on first use and again after the CPU wrote there, until the GPU draws into it:
// from then on the image is the newer one. in_draw: a binding of the submission being replayed. All of those see the memory as one
// look at its start found it (vk_mem_changed_snap), for on the Switch too the GPU reads what the CPU still writes; what the look
// missed the next submission sees.
static void refresh(Tex *e, int in_draw) {
    if (!e->pub.mirrored || e->pub.gpu_owned) return;
    uint64_t size = e->t.L.size;
    uint32_t since = e->filled ? e->seen : 0;
    int change = in_draw ? vk_mem_changed_snap(e->pub.addr, size, since, submit, &e->seen) : vk_mem_changed(e->pub.addr, size, since, &e->seen);
    stat.looks += (uint64_t)in_draw;
    if (e->filled) e->change = change;
    if (!e->filled || change) upload(e);
}

static void refresh_once(Tex *e) {
    if (e->filled && e->age.bound == submit) return;
    refresh(e, 1);
    e->age.bound = submit;
}

int vk_texture_push_base(const VkTexImage *img, uint32_t *wg, uint64_t *addr, uint64_t *size) {
    const Tex *e = (const Tex *)img;
    *wg = e->seen, *addr = img->addr, *size = e->t.L.size;
    if (!img->mirrored || img->gpu_owned) return VK_TEXCHK_NONE;
    return e->filled ? VK_TEXCHK_REGIONS : VK_TEXCHK_PULL;
}

// ---------------------------------------------------------------- textures
static int is_later(Moment m, uint32_t op) { return m.submit == submit && m.op > op; }

// In use at op. The scan is ahead of the chunks: what it took back at a later op is still released for this one. Two 4K targets
// at one address changed places whenever the scan got past the second before a chunk that reads the first had its turn, and
// large parts of the scene flickered.
static int is_live(const Tex *e, uint32_t op) { return !e->age.released && !is_later(e->revived, op); }

static void use_again(Tex *e) {
    if (!e->age.released) return;
    vka_back(&e->age);
    place_changed(e->place);
}

// Without a place, and its image without a first moment.
static Tex *tex_make(const tex_t *t) {
    static volatile int32_t n_unmapped, n_unsupported;
    TexVkFormat f;
    VkxSpec s;
    VkxImage im;
    if (!vk_ctx() || t->d.target == NVN_TEXTURE_TARGET_BUFFER) return NULL;
    if (!tex_vk_format(t->d.format, &f)) {
        vkx_log(&n_unmapped, "texture format %#x has no Vulkan format: %s", t->d.format, f.reason);
        return NULL;
    }
    if (!tex_vk_format_supported(&f)) {
        vkx_log(&n_unsupported, "texture format %#x: VkFormat %d lacks features %#x", t->d.format, (int)f.vk, (unsigned)f.need);
        return NULL;
    }
    if (!vkx_create(t, &f, &s, &im)) return NULL;
    Tex *e = calloc(1, sizeof *e);
    if (!e) rt_fatal("vk: out of memory for a texture");
    uint64_t addr = (uintptr_t)t->mem;
    e->t = *t, e->f = f, e->own = im.own, e->pool = im.pool;
    e->pub = (VkTexImage){
        .image = im.image, .addr = addr, .mirrored = (uint8_t)vkx_mirrored(t), .bound = im.pool != NULL,
        .format = s.ci.format, .type = s.ci.imageType, .view_type = s.view, .aspect = s.aspect, .usage = s.usage,
        .width = s.ci.extent.width, .height = s.ci.extent.height, .depth = s.ci.extent.depth, .scale = s.scale,
        .levels = s.ci.mipLevels, .layers = s.ci.arrayLayers, .samples = s.ci.samples,
        .alpha_one = f.alpha_one, .chan = {f.chan[0], f.chan[1], f.chan[2], f.chan[3]},
        .block_views = s.block_views, .fb_usage = s.loop,
    };
    selectors(&t->d, e->pub.swz);
    e->age = (VkaItem){.addr = addr, .size = t->L.size, .own = im.own != NULL};
    e->back = (VkbItem){.tex = {&e->pub, &e->t, &e->f}, .addr = addr, .size = t->L.size};
    return e;
}

static void tex_drop(Tex *e) {
    static uint64_t in_present;
    uint64_t frame;
    Place *p = e->place;
    // Threads hold &pub longer than the lock: a pass its targets, for one. When the record went here, one of them read a stale handle
    // out of freed memory, made a view of it and kept that. So it goes when the image does, and `gone` keeps its views
    // out of the caches until then.
    e->pub.gone = 1;
    Tex **q = &p->tex;
    while (*q != e) q = &(*q)->next;
    *q = e->next;
    texs[e->at] = texs[--ntexs], texs[e->at]->at = e->at;
    vkb_gone(&e->back);
    vka_gone(&e->age);
    place_changed(p);
    place_left(p);
    // An image a present may still read from: vk_memory.c keeps it until the GPU is past that, but a report on a lost device
    // should say whether the game does this.
    if (vk_present_reads(e->pub.image, &frame) && ++in_present && !(in_present & (in_present - 1)))   // the 1st, 2nd, 4th, 8th...
        rt_log("vk: texture %#llx freed while the present of frame %llu may still read its image (%llu times)", (unsigned long long)e->pub.addr,
               (unsigned long long)frame, (unsigned long long)in_present);
    vk_exec_image_gone(e->pub.image);
    vk_defer_image(e->pub.image, e->own);
    vk_defer_free(e);   // with the image
}

static void drop_released(VkaItem *i) { tex_drop((Tex *)((char *)i - offsetof(Tex, age))); }

static Tex *tex_find(const tex_t *t) {
    const Place *p = place_at((uintptr_t)t->mem);
    for (Tex *e = p ? p->tex : NULL; e; e = e->next)
        if (same(&e->t, t)) return e;
    return NULL;
}

// The storage does not have what this image shows at op. A draw recorded for a later op comes after whatever happens at this one.
static int shows_more(const Tex *e, uint32_t op) {
    if (!e->pub.gpu_owned || is_later(e->drawn, op)) return 0;
    return !e->pub.mirrored || vkb_holds_newest(&e->back);
}

// The first moment of e, new at its place: it shows what the bytes are at op. That may be in another image there, in the memory
// itself, or nowhere.
static void tex_start(Tex *e, uint32_t op) {
    Tex *from = NULL;
    int shared = 0;
    for (Tex *o = e->next, *next; o; o = next) {
        next = o->next;
        if (o->age.released) {   // e takes its place
            tex_drop(o);
            continue;
        }
        shared = 1;
        if (!take_over || !is_live(o, op) || !vkf_alike(&e->back.tex, &o->back.tex) || !shows_more(o, op)) continue;
        if (!from || (same_texels(&o->t, &e->t) && !same_texels(&from->t, &e->t))) from = o;
    }
    if (shared) perf_count(PERF_CNT_TEX_ALIAS);
    if (from && vkf_take(&e->back.tex, &from->back.tex)) {
        stat.taken++;
        e->newest = from->newest;
        if (e->pub.mirrored) e->filled = e->pub.gpu_owned = 1;   // newer than the storage
        return;
    }
    if (shared && e->pub.mirrored) stat.filled++;
    else if (shared) stat.empty++;
    // Images on the same pool memory that an earlier part of the submission drew into (vk_texfirst.h).
    uint64_t value = vk_exec_recording_fence();
    int part = vk_exec_part_mark(), n = 0;
    VktTex *before = NULL;
    if (e->pool && value && part) {
        if (!(before = malloc((size_t)ntexs * sizeof *before))) rt_fatal("vk: out of memory for a texture");
        for (int i = 0; i < ntexs; i++) {
            const Tex *o = texs[i];
            if (o != e && o->pool == e->pool && o->back.written == value && o->back.part < part) before[n++] = o->back.tex;
        }
    }
    stat.saved += (uint64_t)vkf_start(&e->back.tex, before, n);
    free(before);
}

// Whether a new texture's start depends on what is drawn before op.
static int start_depends(const tex_t *t, uint32_t op) {
    const Place *p = place_at((uintptr_t)t->mem);
    for (const Tex *e = p ? p->tex : NULL; e; e = e->next)
        if (is_live(e, op) && !e->f.depth && !e->f.stencil && e->t.L.size == t->L.size) return 1;
    return 0;
}

// The texture of t, in use. NULL: Vulkan has nothing for it.
// A chunk may have to let the lock go, as often as this thread has it: what t starts with can be a draw of a chunk before it that
// is still being recorded elsewhere. Started without it, the image kept the old bytes: on an RX 7800 XT the grass near Link was
// missing in 3 of 29 starts, for a map that is drawn once.
static Tex *entry_of(const tex_t *t) {
    uint32_t op = vk_exec_replay_pos();
    tex_t mine;
    Tex *e = tex_find(t);
    if (!e && op != NOW && take_over && start_depends(t, op) && vk_exec_chunk_behind()) {
        mine = *t, t = &mine;   // a slot's own may change meanwhile
        int n = holds;
        for (int i = 0; i < n; i++) unlock();
        vk_exec_chunk_settle();
        for (int i = 0; i < n; i++) lock();
        let_go++;
        e = tex_find(t);
    }
    if (!e) {
        if (take_over < 0) {
            take_over = cfg_bool("TOTK_TEX_ALIAS");
            rt_log("vk: texture aliases: %s", take_over ? "a new image takes the live image's content" : "a new image starts empty");
        }
        if (!(e = tex_make(t))) return NULL;
        perf_count(PERF_CNT_TEX_NEW);
        if (ntexs == room && !(texs = realloc(texs, (size_t)(room = room ? room * 2 : 1024) * sizeof *texs))) rt_fatal("vk: out of memory for a texture");
        texs[e->at = ntexs++] = e;
        e->place = place_make(e->pub.addr);
        e->next = e->place->tex, e->place->tex = e;
        tex_start(e, op);
        vka_made(&e->age);
        place_changed(e->place);
    }
    use_again(e);
    e->t = *t;
    return e;
}

const VkTexImage *vk_texture_get(const tex_t *t) {
    if (!t || !t->mem) return NULL;
    lock();
    Tex *e = entry_of(t);
    if (e) refresh(e, 0);
    unlock();
    return e ? &e->pub : NULL;
}

// The state scan of a chunked replay asks for a target at op. It gets the texture without its making or its texels, which are for the
// chunk that records the op, but a released one is in use from here on, for the chunks at op and behind.
const VkTexImage *vk_texture_revive(const tex_t *t, uint32_t op) {
    if (!t || !t->mem) return NULL;
    lock();
    Tex *e = tex_find(t);
    if (e && e->age.released) {
        e->revived = (Moment){submit, op};
        __atomic_store_n(&e->place->revived, submit, __ATOMIC_RELEASE);
        use_again(e);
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
        refresh(e, 0);   // what the draw leaves alone
        uint32_t op = vk_exec_replay_pos();
        if (!e->pub.gpu_owned) e->drawn = op == NOW ? (Moment){0, 0} : (Moment){submit, op};
        else if (e->drawn.submit == submit && op < e->drawn.op) e->drawn.op = op;   // the threads record chunks in any order
        e->pub.gpu_owned = 1;
        e->newest = ++writes;
        vkb_drawn(&e->back, e->pub.mirrored);
    }
    unlock();
}

void vk_texture_release(const tex_t *t) {
    if (!t || !t->mem) return;
    lock_timed();
    Tex *e = tex_find(t);
    if (e && !e->age.released) {
        VmaAllocationInfo a = {0};
        if (e->own) vmaGetAllocationInfo(vk_ctx()->vma, e->own, &a);
        place_changed(e->place);
        vka_release(&e->age, a.size, e->pub.mirrored && !e->pub.gpu_owned && !e->back.ahead);   // e may be gone
    }
    unlock();
}

void vk_texture_range_gone(uint64_t lo, uint64_t size, VmaAllocation alloc) {
    lock();
    for (int i = ntexs; i-- > 0;) {   // tex_drop puts the last one, which was looked at, in its place
        Tex *e = texs[i];
        if (e->pub.addr - lo < size || (alloc && e->pool == alloc)) tex_drop(e);
    }
    unlock();
}

// ---------------------------------------------------------------- what a slot shows
// Games finalize a texture and go on sampling its slot, which on the Switch shows whatever the storage holds by then. That is, of the
// images there at op:
//   its own, while in use. Else one in use of the same texel format, for the slot reads the bytes in its format: with another one the
//     quick menu, which samples its 768x432 RGB10A2 picture of the scene, showed the Autobuild thumbnail drawn there since.
//   Of those the one that differs in nothing but the component order: the map screen reads its map as (R,G,B,1), and followed a
//     smaller target at the address.
//   Or else the one drawn last, if later than the slot's own: a monk's last words showed as shuffled blocks when the glow behind
//     them followed an older target of another size.
//   Its own though released, with what was last drawn through it.
static Tex *shown_at(const Place *p, const tex_t *t, uint32_t op) {
    Tex *own = NULL, *last = NULL;
    for (Tex *e = p->tex; e; e = e->next) {
        int is_own = same(&e->t, t);
        if (is_own) own = e;
        if (is_own && is_live(e, op)) return e;
    }
    for (Tex *e = p->tex; e; e = e->next) {
        if (!is_live(e, op) || linear_format(e->t.d.format) != linear_format(t->d.format)) continue;
        if (same_texels(&e->t, t)) return e;
        if (!last || e->newest > last->newest) last = e;
    }
    return last && (!own || last->newest >= own->newest) ? last : own;
}

static Tex *resolve(const Slot *s, uint32_t op, view_t *view, uint8_t *has_view) {
    *view = s->view, *has_view = s->has_view;
    Tex *e = shown_at(s->place, &s->t, op);
    uint8_t order[4];
    selectors(&s->t.d, order);
    if (!e && s->t.mem) e = entry_of(&s->t);   // s may name another texture afterwards
    // Another description's image has the texels, but the slot reads them in its own component order: the UI draws text into RGBA8
    // and samples it as (A,A,A,A), and without this the text had solid boxes behind it.
    if (e && !(*has_view && view->set_swizzle) && memcmp(order, e->pub.swz, sizeof order)) {
        if (!*has_view) *view = (view_t){0};
        memcpy(view->swz, order, sizeof order);
        view->set_swizzle = 1;
        *has_view = 1;
    }
    return e;
}

// The answer is kept, but for a place where the scan of this submission took a texture back into use: there it depends on the op.
// So is the storage's being looked at, once in a submission for all bindings.
const VkTexImage *vk_texture_by_id_locked(int id, view_t *view, int *has_view) {
    Slot *s = slot_at(id);
    if (!s) return NULL;
    uint32_t op = s->place->revived == submit ? vk_exec_replay_pos() : NOW;
    view_t v;
    uint8_t has;
    Tex *e = op == NOW && s->shows_for == token_of(&says[id]) ? s->shows : NULL;
    if (e) {
        if (view) *view = has_view ? s->shown : s->view;
        if (has_view) *has_view = view ? s->has_shown : s->has_view;
        if (says[id].checked == submit && says[id].checked_for == s->shows_for) return &e->pub;
        refresh_once(e);
    } else {
        uint32_t before = let_go;
        e = resolve(s, op, &v, &has);
        if (view) *view = has_view ? v : s->view;
        if (has_view) *has_view = view ? has : s->has_view;
        if (!e) return NULL;
        refresh_once(e);
        if (op != NOW || before != let_go) return &e->pub;   // the slot may be another texture's by now
        s->shows = e, s->shown = v, s->has_shown = has;
        s->shows_for = token_of(&says[id]);
    }
    __atomic_store_n(&says[id].checked_for, s->shows_for, __ATOMIC_RELAXED);
    __atomic_store_n(&says[id].checked, submit, __ATOMIC_RELEASE);
    return &e->pub;
}

const VkTexImage *vk_texture_by_id(int id, view_t *view, int *has_view) {
    lock();
    const VkTexImage *img = vk_texture_by_id_locked(id, view, has_view);
    unlock();
    return img;
}

// The slot through which a replacement shader samples an attachment: one that names the image as it is, for another level, format or
// component order could make marks out of ordinary target data. The caller keeps the answer and looks again when it uses it.
int vk_texture_slot_of_locked(VkImage image) {
    int found = -1;
    for (int i = 0; i < ntexs; i++) {
        if (texs[i]->pub.image != image) continue;
        for (int id = texs[i]->place->slot; id >= 0;) {
            const Slot *s = &blocks[id / BLOCK][id % BLOCK];
            if (!s->has_view && same(&s->t, &texs[i]->t) && (found < 0 || id < found)) found = id;
            id = s->next;
        }
    }
    return found;
}

// ---------------------------------------------------------------- a submission begins
static void perf_line(uint64_t frame) {
    uint64_t looks, queries, untracked;
    vk_mem_snap_stats(&looks, &queries, &untracked);
    rt_log("perf: frame %llu: new textures on storage in use: %llu took an image's texels, %llu the storage's, %llu none; %llu images saved over a "
           "start; storage looks for draws %llu (textures %llu), write-watch queries %llu, untracked %llu", (unsigned long long)frame,
           (unsigned long long)stat.taken, (unsigned long long)stat.filled, (unsigned long long)stat.empty, (unsigned long long)stat.saved,
           (unsigned long long)looks, (unsigned long long)stat.looks, (unsigned long long)queries, (unsigned long long)untracked);
    vkt_fill_log(frame);
    stat.taken = stat.filled = stat.empty = stat.saved = stat.looks = 0;
}

void vk_texture_new_submit(void) {
    static uint64_t second;
    lock();
    __atomic_store_n(&submit, submit + 1 ? submit + 1 : 1, __ATOMIC_RELAXED);
    vks_new_submit();
    vk_bind_epoch_bump();
    vka_submit(submit, plat_now_ms());
    if (__atomic_load_n(&rt_oom_req, __ATOMIC_RELAXED) && plat_xchg32(&rt_oom_req, 0)) {
        vka_out_of_memory();
        vk_headroom_release();
    }
    uint64_t s = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED) / 60;
    if ((rt_trace & RT_TRACE_PERF) && s != second) perf_line((second = s) * 60);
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
        refresh(e, 0);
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
        vkb_edited(&e->back);
        vk_upload_flush(1);
        vmaDestroyBuffer(vk_ctx()->vma, w.buf, w.mem);
    }
    unlock();
}

// The same in two halves, for a replay that lags behind the game (vk_backend.c be_write_texels). The game's thread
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
        vkb_edited(&e->back);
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

// ---------------------------------------------------------------- questions, and the end
int vk_texture_slot_swz(int id, uint8_t swz[4]) {
    lock();
    const Slot *s = slot_at(id);
    if (s) {
        const nvn_texdesc *d = &s->t.d;
        const uint8_t named[4] = {d->swizzle_r, d->swizzle_g, d->swizzle_b, d->swizzle_a};
        memcpy(swz, named, sizeof named);
    }
    unlock();
    return s != NULL;
}

// *pages_written: the storage was written since the last compare (1, 0, or -1 not tracked), which this does not count as one.
void vk_texture_debug(const VkTexImage *img, uint32_t *uploads, int *last_change, int *pages_written) {
    const Tex *e = (const Tex *)img;
    uint32_t now;
    lock();
    *uploads = e->fills, *last_change = e->change;
    *pages_written = img->mirrored && e->filled ? vk_mem_changed(img->addr, e->t.L.size, e->seen, &now) : 0;
    unlock();
}

void vk_texture_stats(uint64_t *images, uint64_t *uploads, uint64_t *reuploads) {
    lock();
    if (images) *images = (uint64_t)ntexs;
    if (uploads) *uploads = stat.uploads;
    if (reuploads) *reuploads = stat.again;
    unlock();
}

void vk_texture_census(VkTexCensus *c) {
    uint64_t n[2] = {0}, own[2] = {0}, bytes[2] = {0};   // in use, released
    lock();
    for (int i = 0; i < ntexs; i++) {
        int k = texs[i]->age.released;
        VmaAllocationInfo a = {0};
        if (texs[i]->own) vmaGetAllocationInfo(vk_ctx()->vma, texs[i]->own, &a);
        n[k]++, own[k] += texs[i]->own != NULL, bytes[k] += a.size;
    }
    unlock();
    *c = (VkTexCensus){.live = n[0], .released = n[1], .own_live = own[0], .own_released = own[1], .bytes_live = bytes[0], .bytes_released = bytes[1]};
}

void vk_texture_released_log(uint64_t frame) {
    lock();
    vka_log(frame);
    unlock();
}

void vk_texture_shutdown(void) {
    lock();
    while (ntexs) tex_drop(texs[ntexs - 1]);
    vks_shutdown();
    for (uint32_t i = 0; i < places.cap; i++) free(places.vals[i]);
    free(places.keys), free(places.vals), free(texs);
    places = (nvn_hmap){.klen = 8};
    texs = NULL, room = 0;
    for (int i = 0; i < SLOTS / BLOCK; i++) free(blocks[i]), blocks[i] = NULL;
    for (int i = 0; i < nslots; i++) says[i] = (Says){0};
    nslots = 0;
    unlock();
}
