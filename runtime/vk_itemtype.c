// Gloss per type of item (vk_itemtype.h): the noted texture files and their content ids, the live values, and the
// G-buffer draws' shader copies, which also mark what gets an outline (vk_outline.h).
#include "vk_itemtype.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <zstd.h>

#include "cfg.h"
#include "fs.h"
#include "gfx.h"
#include "host.h"
#include "platform/platform.h"
#include "vk.h"
#include "vk_exec.h"
#include "vk_itempick.h"
#include "vk_matlayer.h"
#include "vk_pass.h"
#include "vk_shader_sel.h"

static const char *const KEYS[VK_ITEM_TYPES] = {
    [VK_ITEM_ARMOR] = "armor",   [VK_ITEM_WEAPON] = "weapon", [VK_ITEM_ENEMY] = "enemy", [VK_ITEM_PEOPLE] = "people",
    [VK_ITEM_ITEM] = "item",     [VK_ITEM_OBJECT] = "object", [VK_ITEM_METAL] = "metal", [VK_ITEM_WOOD] = "wood",
    [VK_ITEM_CLOTH] = "cloth",   [VK_ITEM_STONE] = "stone",   [VK_ITEM_TERRAIN] = "terrain",
    [VK_ITEM_PLANT] = "plant",
};

const char *vk_itemtype_key(int type) { return type >= 0 && type < VK_ITEM_TYPES ? KEYS[type] : ""; }

int vk_itemtype_key_of(const char *key) {
    for (int t = 0; t < VK_ITEM_TYPES; t++)
        if (!strcasecmp(key, KEYS[t])) return t;
    return -1;
}

// ---- The noted files and the ids of their textures

enum { FILES = 65536, FILES_MAX = 49152, IDS = 65536, IDS_MAX = 49152 };   // tables of a power of two, filled to 3/4
static struct {
    uint32_t at[FILES];          // open addressing by file number: 1 + the place in order
    uint32_t order[FILES_MAX];   // the file numbers as they were first opened
    uint8_t type[FILES_MAX];
    char *name[FILES_MAX];       // the file's name without folder and .txtg; written before the worker reads the file
    uint32_t n, done;
    int worker;                  // the thread was started
    PlatMutex lock;
    PlatCond more;
} F = {.lock = PLAT_MUTEX_INIT};
static struct {
    uint64_t id[IDS];   // written once, after its type
    uint8_t type[IDS];
    const char *name[IDS];
    uint32_t n;
} T;
static uint32_t gen = 1;
static PlatOnce once = PLAT_ONCE_INIT;

static void init(void *unused) {
    (void)unused;
    plat_cond_init(&F.more);
}

uint32_t vk_itemtype_gen(void) { return __atomic_load_n(&gen, __ATOMIC_ACQUIRE); }

static uint32_t id_slot(uint64_t id) { return (uint32_t)(id * 0x9E3779B97F4A7C15ull >> 48); }

static uint32_t row_of(uint64_t id) {   // IDS when no noted file has it
    uint64_t have;
    for (uint32_t i = id_slot(id); id && (have = __atomic_load_n(&T.id[i], __ATOMIC_ACQUIRE)); i = (i + 1) & (IDS - 1))
        if (have == id) return i;
    return IDS;
}

uint8_t vk_itemtype_of_id(uint64_t id) {
    uint32_t i = row_of(id);
    int type = i < IDS ? __atomic_load_n(&T.type[i], __ATOMIC_RELAXED) : VK_ITEM_NONE;
    return (uint8_t)((type < VK_ITEM_TYPES ? type : 15) | vk_itempick_level(id) << 4);
}

int vk_itemtype_name_of_id(uint64_t id, char *out, size_t cap) {
    uint32_t i = row_of(id);
    const char *s = i < IDS ? __atomic_load_n(&T.name[i], __ATOMIC_ACQUIRE) : NULL;
    if (!s) return 0;
    return vk_itemtype_readable(s, __atomic_load_n(&T.type[i], __ATOMIC_RELAXED), out, cap) ? 2 : 1;
}

// The worker only. Two files of one content but different names: the type nearer to a character wins.
static void id_add(uint64_t id, uint8_t type, const char *name) {
    uint32_t i = id_slot(id);
    while (T.id[i] && T.id[i] != id) i = (i + 1) & (IDS - 1);
    if (T.id[i]) {
        if (type < T.type[i]) {
            __atomic_store_n(&T.type[i], type, __ATOMIC_RELAXED);
            __atomic_store_n(&T.name[i], name, __ATOMIC_RELEASE);
        }
        return;
    }
    if (T.n >= IDS_MAX) return;
    T.n++;
    T.type[i] = type, T.name[i] = name;
    __atomic_store_n(&T.id[i], id, __ATOMIC_RELEASE);
}

static uint64_t fnv(uint64_t h, const uint8_t *p, size_t n) {
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 0x100000001b3ull;
    return h;
}

static uint32_t le32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

// The content id of the texture in a .txtg file, by the rules of vk_texture.c content_id_of on the file's own bytes
// (tools/matl_index.py _read_id does the same offline). The file: a header of 0x50 bytes (size, layers and mips from
// byte 8), four bytes per surface (its layer in the low half, its mip in the third byte), eight per surface (the first
// four its packed size), then one zstd frame per surface in the storage's own block layout.
static int txtg_id(void *ctx, PlatFile *f, uint64_t base, uint64_t size) {
    uint64_t *out = ctx;
    uint8_t h[0x50], table[12 * 256];
    if (size < sizeof h || plat_file_pread(f, h, sizeof h, base) != (int64_t)sizeof h || h[0] != 0x50 || h[1] || h[2] != 0x11 ||
        h[3] || memcmp(h + 4, "6PK0", 4))
        return 0;
    uint32_t w = h[8] | h[9] << 8, ht = h[10] | h[11] << 8, layers = h[12] | h[13] << 8, mips = h[14], lv = 0, n = layers * mips;
    if (!w || !ht || !layers || !mips || mips > 16 || n > 256) return 0;
    while (lv + 1 < mips && ((w >> lv) > 64 || (ht >> lv) > 64)) lv++;
    uint32_t mw = w >> lv ? w >> lv : 1, mh = ht >> lv ? ht >> lv : 1;
    if (mips >= 2 && (mw > 64 || mh > 64)) return 0;
    if (plat_file_pread(f, table, 12 * n, base + sizeof h) != (int64_t)(12 * n)) return 0;
    uint64_t at = sizeof h + 12ull * n;
    uint32_t packed = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t len = le32(table + 4 * n + 8 * i);
        if ((le32(table + 4 * i) & 0xffffff) == lv << 16) {
            packed = len;
            break;
        }
        at += len;
    }
    if (!packed || at + packed > size || packed > (32u << 20)) return 0;
    uint8_t *z = malloc(packed), *raw = NULL;
    int ok = 0;
    if (z && plat_file_pread(f, z, packed, base + at) == (int64_t)packed) {
        unsigned long long full = ZSTD_getFrameContentSize(z, packed);
        size_t cap = full == ZSTD_CONTENTSIZE_UNKNOWN || full == ZSTD_CONTENTSIZE_ERROR ? (mips >= 2 ? 64 * 64 * 16 : 0) : (size_t)full;
        raw = cap && cap <= (32u << 20) ? malloc(cap) : NULL;
        size_t got = raw ? ZSTD_decompress(raw, cap, z, packed) : 0;
        if (raw && !ZSTD_isError(got) && got) {
            uint64_t hash = 0xcbf29ce484222325ull, part = got < 4096 ? got : 4096, tail[3] = {mw, mh, part};
            if (mips == 1 && got > 4096)
                for (uint64_t s = 0; s < 64; s++) hash = fnv(hash, raw + s * (got - 64) / 63, 64);
            else hash = fnv(hash, raw, (size_t)part);
            for (int i = 0; i < 3; i++) hash = (hash ^ tail[i]) * 0x100000001b3ull;
            *out = hash ? hash : 1, ok = 1;
        }
    }
    free(raw), free(z);
    return ok;
}

static void worker(void *unused) {
    (void)unused;
    uint32_t read = 0, bad = 0;
    int told = 0;
    plat_mutex_lock(&F.lock);
    for (;;) {
        if (F.done == F.n) {
            if (read) __atomic_add_fetch(&gen, 1, __ATOMIC_RELEASE), read = 0;
            if (!told++) rt_log("vk_itemtype: %u texture files known by their name (%u of them unreadable)", F.n, bad);
            plat_cond_wait(&F.more, &F.lock);
            continue;
        }
        uint32_t file = F.order[F.done];
        uint8_t type = F.type[F.done];
        const char *name = F.name[F.done];
        plat_mutex_unlock(&F.lock);
        uint64_t id = 0;
        if (romfs_with_file(file, txtg_id, &id)) id_add(id, type, name);
        else bad++;
        if (++read == 256) __atomic_add_fetch(&gen, 1, __ATOMIC_RELEASE), read = 0;   // the picture follows in steps
        plat_mutex_lock(&F.lock);
        F.done++;
    }
}

void vk_itemtype_opened(uint64_t index, const char *rel) {
    size_t n = strlen(rel);
    if (strncasecmp(rel, "TexToGo/", 8) || n < 13 || strcasecmp(rel + n - 5, ".txtg") || index >= UINT32_MAX) return;
    int type = vk_itemtype_of_name(rel);
    if (type == VK_ITEM_NONE && strstr(rel, "RBake")) return;   // baked light: 11,000 files, and nobody's surface
    plat_once(&once, init, NULL);
    plat_mutex_lock(&F.lock);
    uint32_t i = (uint32_t)index * 0x9E3779B1u >> 16;
    while (F.at[i] && F.order[F.at[i] - 1] != (uint32_t)index) i = (i + 1) & (FILES - 1);
    if (!F.at[i] && F.n < FILES_MAX) {
        F.order[F.n] = (uint32_t)index, F.type[F.n] = (uint8_t)type;
        const char *base = strrchr(rel, '/') + 1;
        if ((F.name[F.n] = strdup(base))) F.name[F.n][strlen(base) - 5] = 0;
        F.at[i] = ++F.n;
        if (F.worker) plat_cond_signal(&F.more);
    }
    plat_mutex_unlock(&F.lock);
}

// ---- The live values

// The types' values, then those of the picked surfaces' levels (vk_itempick.h).
enum { VALUES = VK_ITEM_TYPES + VK_PICK_LEVELS - 1 };
static struct {
    float gloss[VK_ITEM_TYPES];
    uint8_t line[VK_ITEM_TYPES];   // the mark of a type that gets an outline, 0 for none
    int types_on;   // a type's value or mark is not 0
    int on;         // or a surface is picked
    PlatMutex lock;
    VkImage img;   // VALUES layers of one texel (value, mark / 255, gloss bits for a mark that is there, outline mark / 255)
    VmaAllocation alloc;
    VkImageView view[VALUES];
    int state;   // 0 not made, 1 ready, 2 failed
    int dirty;
} V = {.lock = PLAT_MUTEX_INIT};

float vk_itemtype_gloss(int type) {
    if (type < 0 || type >= VK_ITEM_TYPES) return 0;
    float g;
    __atomic_load(&V.gloss[type], &g, __ATOMIC_RELAXED);
    return g;
}

// V.lock held, after a change; 1 when a type is in use.
static int types_changed(void) {
    V.types_on = 0;
    for (int t = 0; t < VK_ITEM_TYPES; t++) V.types_on |= V.gloss[t] != 0 || V.line[t];
    V.dirty = 1;
    __atomic_store_n(&V.on, V.types_on || vk_itempick_any(), __ATOMIC_RELEASE);
    return V.types_on;
}

void vk_itemtype_set(int type, float g) {
    if (type < 0 || type >= VK_ITEM_TYPES || !(g == g)) return;
    g = g < -1 ? -1 : g > 1 ? 1 : fabsf(g) < 0.004f ? 0 : g;
    plat_once(&once, init, NULL);
    plat_mutex_lock(&V.lock);
    __atomic_store(&V.gloss[type], &g, __ATOMIC_RELAXED);
    int learn = types_changed();
    plat_mutex_unlock(&V.lock);
    if (learn) vk_itemtype_learn();
}

void vk_itemtype_outline(int enemies, int items) {
    plat_once(&once, init, NULL);
    plat_mutex_lock(&V.lock);
    __atomic_store_n(&V.line[VK_ITEM_ENEMY], enemies ? VK_ITEM_LINE_ENEMY : 0, __ATOMIC_RELAXED);
    __atomic_store_n(&V.line[VK_ITEM_ITEM], items ? VK_ITEM_LINE_ITEM : 0, __ATOMIC_RELAXED);
    __atomic_store_n(&V.line[VK_ITEM_WEAPON], items ? VK_ITEM_LINE_ITEM : 0, __ATOMIC_RELAXED);
    int learn = types_changed();
    plat_mutex_unlock(&V.lock);
    if (learn) vk_itemtype_learn();
}

void vk_itemtype_learn(void) {
    plat_once(&once, init, NULL);
    plat_mutex_lock(&F.lock);
    int start = !F.worker;
    F.worker = 1;
    plat_mutex_unlock(&F.lock);
    if (start && !plat_thread_new(worker, NULL, "texture types")) rt_log("vk_itemtype: no thread for the texture types");
}

int vk_itemtype_learned(void) {
    plat_once(&once, init, NULL);
    plat_mutex_lock(&F.lock);
    int all = F.worker && F.done == F.n;
    plat_mutex_unlock(&F.lock);
    return all;
}

void vk_itemtype_picks_changed(void) {
    plat_mutex_lock(&V.lock);
    __atomic_store_n(&V.on, V.types_on || vk_itempick_any(), __ATOMIC_RELEASE);
    plat_mutex_unlock(&V.lock);
    __atomic_add_fetch(&gen, 1, __ATOMIC_RELEASE);   // the textures ask again (vk_texture.c vk_texture_item_locked)
}

int vk_itemtype_on(void) { return __atomic_load_n(&V.on, __ATOMIC_ACQUIRE); }

static uint16_t half_of(float f) {   // f within -8..8; the smallest values become 0
    uint32_t u;
    memcpy(&u, &f, 4);
    int e = (int)(u >> 23 & 255) - 112;
    return (uint16_t)(e <= 0 ? 0 : (u >> 16 & 0x8000) | (uint32_t)e << 10 | (u >> 13 & 0x3ff));
}

// Creates the value textures and copies changed values in. V.lock held.
static void sync_values(void) {
    VkCtx *c = vk_ctx();
    if (!c || V.state == 2) return;
    const VkImageSubresourceRange all = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, VALUES};
    if (!V.state) {
        V.state = 2;
        VkImageCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                                .format = VK_FORMAT_R16G16B16A16_SFLOAT, .extent = {1, 1, 1}, .mipLevels = 1,
                                .arrayLayers = VALUES, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                                .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT};
        VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
        if (vmaCreateImage(c->vma, &ci, &ai, &V.img, &V.alloc, NULL) != VK_SUCCESS) return;
        for (uint32_t t = 0; t < VALUES; t++) {
            VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = V.img,
                                        .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = ci.format,
                                        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, t, 1}};
            if (vkCreateImageView(c->device, &vi, NULL, &V.view[t]) != VK_SUCCESS) return;
        }
        V.state = 1, V.dirty = 1;
    }
    if (!V.dirty) return;
    VkCommandBuffer cb = vk_upload_begin();
    VkBuffer buf;
    uint32_t *dst = vk_staging(8 * VALUES, &buf, NULL);
    if (dst) {
        static const float BITS[VK_PICK_LEVELS] = {0, 4, 6, 7};   // the gloss of a material mark, 1 to 7 (vk_matlayer.h)
        for (int l = 1; l < VK_PICK_LEVELS; l++) {
            int t = VK_ITEM_TYPES + l - 1;
            dst[2 * t] = half_of(vk_itempick_value(l)) | (uint32_t)half_of((float)(VK_ITEM_PICK_MARK + l - 1) / 255.0f) << 16;
            dst[2 * t + 1] = half_of(BITS[l]);
        }
        for (int t = 0; t < VK_ITEM_TYPES; t++) {
            float mark = V.gloss[t] != 0 && t < VK_ITEM_MARKS ? (float)(VK_ITEM_MARK + t) / 255.0f : 0;
            dst[2 * t] = half_of(V.gloss[t]) | (uint32_t)half_of(mark) << 16;
            dst[2 * t + 1] = (uint32_t)half_of((float)V.line[t] / 255.0f) << 16;
        }
        VkImageMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
                                   .srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                                   .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT, .dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                   .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                   .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                   .image = V.img, .subresourceRange = all};
        VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &b};
        vkCmdPipelineBarrier2(cb, &di);
        VkBufferImageCopy r = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, VALUES}, .imageExtent = {1, 1, 1}};
        vkCmdCopyBufferToImage(cb, buf, V.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
        b.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT, b.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        b.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, b.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        vkCmdPipelineBarrier2(cb, &di);
        V.dirty = 0;
    }
    vk_upload_end();
}

int vk_itemtype_own_view(int value, VkImageView *view, VkImage *image) {
    if (value < 0 || value >= VALUES) return 0;
    plat_mutex_lock(&V.lock);
    sync_values();
    int ok = V.state == 1;
    if (ok) *view = V.view[value], *image = V.img;
    plat_mutex_unlock(&V.lock);
    return ok;
}

// ---- The shader copies

enum {
    OP_EXT_INST_IMPORT = 11, OP_EXT_INST = 12, OP_ENTRY_POINT = 15, OP_TYPE_BOOL = 20, OP_TYPE_FLOAT = 22, OP_TYPE_VECTOR = 23,
    OP_TYPE_IMAGE = 25, OP_TYPE_SAMPLED_IMAGE = 27, OP_TYPE_POINTER = 32, OP_CONSTANT = 43, OP_CONSTANT_COMPOSITE = 44,
    OP_FUNCTION = 54, OP_FUNCTION_END = 56, OP_VARIABLE = 59, OP_LOAD = 61, OP_STORE = 62, OP_DECORATE = 71,
    OP_COMPOSITE_EXTRACT = 81, OP_COMPOSITE_INSERT = 82, OP_SAMPLE_EXPLICIT = 88, OP_FADD = 129, OP_FSUB = 131, OP_FMUL = 133,
    OP_LOGICAL_AND = 167, OP_LOGICAL_NOT = 168, OP_SELECT = 169, OP_LESS = 184, OP_RETURN = 253,
    DEC_LOCATION = 30, DEC_COMPONENT = 31, DEC_BINDING = 33, DEC_SET = 34, SC_UNIFORM_CONSTANT = 0, SC_OUTPUT = 3,
    EXEC_FRAGMENT = 4, IMAGE_LOD = 2, EXT_ABS = 4, EXT_FLOOR = 8, EXT_MIN = 37, EXT_MAX = 40,
};

typedef struct { uint32_t *o, next; uint64_t k; } Emit;

// One instruction with a result: returns its new id.
static uint32_t put(Emit *e, uint32_t op, uint32_t type, int n, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    uint32_t arg[4] = {a, b, c, d}, id = e->next++;
    e->o[e->k++] = (uint32_t)(3 + n) << 16 | op, e->o[e->k++] = type, e->o[e->k++] = id;
    for (int i = 0; i < n; i++) e->o[e->k++] = arg[i];
    return id;
}

// w with one change: where the fragment entry point returns, the smoothness in alpha of the output at Location 3 moves by
// the value v in x of a new 1x1 texture at binding nb (set 0), and blue of the output at Location 0 becomes the mark in
// its y on a character pixel that has none, or, where z is above 0, the material mark there takes z as its gloss (the low
// three bits, vk_matlayer.h): a picked part of an outfit keeps its material. The smoothness is bits 2..7 of the 8-bit
// alpha; the two flag bits stay. Where w is above 0 it becomes the alpha at Location 0, the outline's mark, but not on
// Link and what Link wears and holds (class green 253).
//   v > 0: s + v * max(TOP - s, 0), so a shinier surface keeps its shine; v < 0: s * (1 + v); v = 0: s
// TOP is step 58 of 63. A character's step 63 means eyes and nails (cel_off.glsl), and above 0.925 a surface of class
// green 32 counts as still water (water.comp).
// Left alone: hair, skin and eyes (class green 125 or 253 with red 11 to 13) and the sea (red 51). Much of the scenery is
// drawn by shaders without an output at Location 0, which leave the class as it is: only their smoothness moves.
// malloc'd, *out_n words; NULL when the module has no vec4 output at Location 3 or is malformed.
static uint32_t *gloss_spirv(const uint32_t *w, uint64_t n, uint32_t nb, uint64_t *out_n) {
    if (n < 5 || w[0] != 0x07230203u || w[1] > 0x00010300u || w[3] > (1u << 20)) return NULL;
    uint32_t bound = w[3], entry = 0, var[2] = {0}, ptr[2] = {0}, fn = 0, returns = 0, glsl = 0, bool_t = 0, vec2_t = 0, uc_ptr = 0;
    uint32_t img_t = 0, si_t = 0;   // the plain 2D texture types the module has: declaring one again is not allowed
    uint64_t first_fn = 0, first_dec = 0;
    typedef struct { uint32_t loc, comp, pointee; uint8_t count, packed, f32, plain2d, sampled; } Id;
    Id *id = calloc(bound, sizeof *id);
    uint32_t *o = NULL;
    if (!id) return NULL;
    for (uint64_t i = 5; i < n;) {
        uint32_t op = w[i] & 0xffff, len = w[i] >> 16;
        const uint32_t *a = w + i + 1;
        if (!len || i + len > n) goto out;
        if (op == OP_EXT_INST_IMPORT && len >= 3 && !strncmp((const char *)(a + 1), "GLSL.std.450", (len - 2) * 4)) glsl = a[0];
        else if (op == OP_ENTRY_POINT && len >= 3 && a[0] == EXEC_FRAGMENT) entry = a[1];
        else if (op == OP_DECORATE && len >= 3) {
            if (!first_dec) first_dec = i;
            if (a[0] < bound && a[1] == DEC_LOCATION && len >= 4) id[a[0]].loc = a[2] + 1;
            else if (a[0] < bound && a[1] == DEC_COMPONENT) id[a[0]].packed = 1;
            else if (a[1] == DEC_BINDING && len >= 4 && a[2] == nb) goto out;   // taken
        } else if (op == OP_TYPE_BOOL && len >= 2) bool_t = a[0];
        else if (op == OP_TYPE_FLOAT && len >= 3 && a[0] < bound) id[a[0]].f32 = a[1] == 32;
        else if (op == OP_TYPE_VECTOR && len >= 4 && a[0] < bound && a[1] < bound) {
            id[a[0]].comp = a[1], id[a[0]].count = (uint8_t)a[2];
            if (a[2] == 2 && id[a[1]].f32) vec2_t = a[0];
        } else if (op == OP_TYPE_IMAGE && len >= 9 && a[0] < bound && a[1] < bound) {   // 2D, no compare, no array, one sample
            id[a[0]].plain2d = id[a[1]].f32 && a[2] == 1 && !a[3] && !a[4] && !a[5] && a[6] == 1 && !a[7];
            if (id[a[0]].plain2d) img_t = a[0];
        } else if (op == OP_TYPE_SAMPLED_IMAGE && len >= 3 && a[0] < bound && a[1] < bound) {
            id[a[0]].sampled = id[a[1]].plain2d;
            if (id[a[0]].sampled) si_t = a[0];
        } else if (op == OP_TYPE_POINTER && len >= 4 && a[0] < bound && a[2] < bound) {
            id[a[0]].pointee = a[2];
            if (a[1] == SC_UNIFORM_CONSTANT && id[a[2]].sampled) uc_ptr = a[0];
        } else if (op == OP_VARIABLE && len >= 4 && a[1] < bound && a[2] == SC_OUTPUT && !id[a[1]].packed) {
            if (id[a[1]].loc == 1) var[0] = a[1], ptr[0] = a[0];
            if (id[a[1]].loc == 4) var[1] = a[1], ptr[1] = a[0];
        } else if (op == OP_FUNCTION && len >= 5) fn = a[1], first_fn = first_fn ? first_fn : i;
        else if (op == OP_FUNCTION_END) fn = 0;
        else if (op == OP_RETURN && fn && fn == entry) returns++;
        i += len;
    }
    if (!entry || !first_fn || !first_dec || !returns || !glsl || !var[1] || ptr[0] >= bound || ptr[1] >= bound)
        goto out;
    uint32_t vt = id[ptr[1]].pointee, ft = id[vt].comp;
    if ((var[0] && id[ptr[0]].pointee != vt) || id[vt].count != 4 || !id[ft].f32) goto out;
    o = malloc((n + 200 + 500ull * returns) * 4);   // at most 111 words of types and constants, 467 per return
    if (!o) goto out;
    Emit e = {o, bound, first_dec};
    memcpy(o, w, first_dec * 4);
    uint32_t tex = e.next++;
    o[e.k++] = 4u << 16 | OP_DECORATE, o[e.k++] = tex, o[e.k++] = DEC_SET, o[e.k++] = 0;
    o[e.k++] = 4u << 16 | OP_DECORATE, o[e.k++] = tex, o[e.k++] = DEC_BINDING, o[e.k++] = nb;
    memcpy(o + e.k, w + first_dec, (first_fn - first_dec) * 4), e.k += first_fn - first_dec;
    if (!bool_t) bool_t = e.next++, o[e.k++] = 2u << 16 | OP_TYPE_BOOL, o[e.k++] = bool_t;
    if (!vec2_t) vec2_t = e.next++, o[e.k++] = 4u << 16 | OP_TYPE_VECTOR, o[e.k++] = vec2_t, o[e.k++] = ft, o[e.k++] = 2;
    if (!img_t) {
        img_t = e.next++, o[e.k++] = 9u << 16 | OP_TYPE_IMAGE, o[e.k++] = img_t, o[e.k++] = ft, o[e.k++] = 1;
        o[e.k++] = 0, o[e.k++] = 0, o[e.k++] = 0, o[e.k++] = 1, o[e.k++] = 0;
    }
    if (!si_t) si_t = e.next++, o[e.k++] = 3u << 16 | OP_TYPE_SAMPLED_IMAGE, o[e.k++] = si_t, o[e.k++] = img_t;
    if (!uc_ptr) {
        uc_ptr = e.next++, o[e.k++] = 4u << 16 | OP_TYPE_POINTER, o[e.k++] = uc_ptr, o[e.k++] = SC_UNIFORM_CONSTANT, o[e.k++] = si_t;
    } else {
        si_t = id[uc_ptr].pointee;
    }
    enum { ZERO, HALF, ONE, QUARTER, FOUR, C255, INV63, C63, INV255, TOP, G1, G2, HUMAN, REACH, SEA, KINDS, EIGHT, INV8, N_CONST };
    static const float CV[N_CONST] = {0, 0.5f, 1, 0.25f, 4, 255, 1.0f / 63, 63, 1.0f / 255, 58.0f / 63, 125, 253, 12, 1.5f, 51, 143.5f, 8, 0.125f};
    uint32_t c[N_CONST];
    for (int i = 0; i < N_CONST; i++) {
        c[i] = e.next++, o[e.k++] = 4u << 16 | OP_CONSTANT, o[e.k++] = ft, o[e.k++] = c[i];
        memcpy(&o[e.k++], &CV[i], 4);
    }
    uint32_t mid = put(&e, OP_CONSTANT_COMPOSITE, vec2_t, 2, c[HALF], c[HALF], 0, 0);
    o[e.k++] = 4u << 16 | OP_VARIABLE, o[e.k++] = uc_ptr, o[e.k++] = tex, o[e.k++] = SC_UNIFORM_CONSTANT;
    fn = 0;
    for (uint64_t i = first_fn; i < n;) {
        uint32_t op = w[i] & 0xffff, len = w[i] >> 16;
        if (op == OP_FUNCTION) fn = w[i + 2];
        else if (op == OP_FUNCTION_END) fn = 0;
        else if (op == OP_RETURN && fn == entry) {
#define OP1(op, a) put(&e, op, ft, 1, a, 0, 0, 0)
#define OP2(op, a, b) put(&e, op, ft, 2, a, b, 0, 0)
#define EXT1(f, a) put(&e, OP_EXT_INST, ft, 3, glsl, f, a, 0)
#define EXT2(f, a, b) put(&e, OP_EXT_INST, ft, 4, glsl, f, a, b)
#define LESS(a, b) put(&e, OP_LESS, bool_t, 2, a, b, 0, 0)
#define AND(a, b) put(&e, OP_LOGICAL_AND, bool_t, 2, a, b, 0, 0)
#define NOT(a) put(&e, OP_LOGICAL_NOT, bool_t, 1, a, 0, 0, 0)
#define PICK(q, a, b) put(&e, OP_SELECT, ft, 3, q, a, b, 0)
#define PART(v, i) put(&e, OP_COMPOSITE_EXTRACT, ft, 2, v, i, 0, 0)
#define NEAR(a, b, d) LESS(EXT1(EXT_ABS, OP2(OP_FSUB, a, b)), d)
            uint32_t c3 = put(&e, OP_LOAD, vt, 1, var[1], 0, 0, 0), im = put(&e, OP_LOAD, si_t, 1, tex, 0, 0, 0);
            uint32_t t = put(&e, OP_SAMPLE_EXPLICIT, vt, 4, im, mid, IMAGE_LOD, c[ZERO]);
            uint32_t v = PART(t, 0), alpha = PART(c3, 3);
            uint32_t bits = EXT1(EXT_FLOOR, OP2(OP_FADD, OP2(OP_FMUL, alpha, c[C255]), c[HALF]));
            uint32_t step = EXT1(EXT_FLOOR, OP2(OP_FMUL, bits, c[QUARTER]));
            uint32_t flags = OP2(OP_FSUB, bits, OP2(OP_FMUL, step, c[FOUR])), s = OP2(OP_FMUL, step, c[INV63]);
            uint32_t up = OP2(OP_FADD, s, OP2(OP_FMUL, v, EXT2(EXT_MAX, OP2(OP_FSUB, c[TOP], s), c[ZERO])));
            uint32_t down = OP2(OP_FMUL, s, OP2(OP_FADD, c[ONE], v)), to = PICK(LESS(v, c[ZERO]), down, up);
            uint32_t q = EXT1(EXT_FLOOR, OP2(OP_FADD, OP2(OP_FMUL, to, c[C63]), c[HALF]));
            uint32_t a2 = OP2(OP_FMUL, OP2(OP_FADD, OP2(OP_FMUL, q, c[FOUR]), flags), c[INV255]);
            if (var[0]) {
                uint32_t c0 = put(&e, OP_LOAD, vt, 1, var[0], 0, 0, 0), mark = PART(t, 1), blue = PART(c0, 2);
                uint32_t red = OP2(OP_FMUL, PART(c0, 0), c[C255]), green = OP2(OP_FMUL, PART(c0, 1), c[C255]);
                uint32_t off = EXT2(EXT_MIN, EXT1(EXT_ABS, OP2(OP_FSUB, green, c[G1])), EXT1(EXT_ABS, OP2(OP_FSUB, green, c[G2])));
                uint32_t person = LESS(off, c[HALF]), body = AND(person, NEAR(red, c[HUMAN], c[REACH]));
                uint32_t ours = AND(NOT(body), NOT(NEAR(red, c[SEA], c[HALF])));
                uint32_t bare = AND(AND(person, ours), LESS(blue, OP2(OP_FMUL, c[HALF], c[INV255])));
                // marks from 144 are the item types' own and finer skin, which are no kind with a gloss
                uint32_t have = EXT1(EXT_FLOOR, OP2(OP_FADD, OP2(OP_FMUL, blue, c[C255]), c[HALF])), z = PART(t, 2);
                uint32_t kind = OP2(OP_FMUL, EXT1(EXT_FLOOR, OP2(OP_FMUL, have, c[INV8])), c[EIGHT]);
                uint32_t marked = AND(AND(person, ours), AND(LESS(c[HALF], have), LESS(have, c[KINDS])));
                uint32_t kept = PICK(AND(marked, LESS(c[ZERO], z)), OP2(OP_FMUL, OP2(OP_FADD, kind, z), c[INV255]), blue);
                uint32_t r0 = put(&e, OP_COMPOSITE_INSERT, vt, 3, PICK(bare, mark, kept), c0, 2, 0);
                uint32_t line = PART(t, 3), lined = AND(LESS(c[ZERO], line), NOT(NEAR(green, c[G2], c[HALF])));
                r0 = put(&e, OP_COMPOSITE_INSERT, vt, 3, PICK(lined, line, PART(c0, 3)), r0, 3, 0);
                o[e.k++] = 3u << 16 | OP_STORE, o[e.k++] = var[0], o[e.k++] = r0;
                a2 = PICK(ours, a2, alpha);
            }
            uint32_t r3 = put(&e, OP_COMPOSITE_INSERT, vt, 3, a2, c3, 3, 0);
            o[e.k++] = 3u << 16 | OP_STORE, o[e.k++] = var[1], o[e.k++] = r3;
        }
        memcpy(o + e.k, w + i, len * 4ull), e.k += len, i += len;
    }
    o[3] = e.next;
    *out_n = e.k;
out:
    free(id);
    return o;
}

enum { SLOT = 30, HANDLE = 68 };   // the value's fragment texture slot and the handle that names it (gfx_reflect.c slot_of)

// The copy of fs, made once and kept; NULL when fs cannot be patched (its surfaces then stay as the game has them).
static const GfxShader *copy_of(const GfxShader *fs) {
    enum { VN = 8192 };
    static struct { const GfxShader *fs, *v; } tab[VN];
    static PlatMutex lock = PLAT_MUTEX_INIT;
    static int used, failed;
    uint32_t i = (uint32_t)((uintptr_t)fs * 0x9E3779B97F4A7C15ull >> 51);
    const GfxShader *k;
    while ((k = __atomic_load_n(&tab[i].fs, __ATOMIC_ACQUIRE)) && k != fs) i = (i + 1) & (VN - 1);
    if (k) return tab[i].v;
    plat_mutex_lock(&lock);
    while (tab[i].fs && tab[i].fs != fs) i = (i + 1) & (VN - 1);
    if (!tab[i].fs && used < VN / 2) {
        uint64_t n = 0, pn = 0;
        const uint32_t *w = gfx_shader_spirv(fs, &n);
        const char *res = gfx_shader_reflection(fs);
        const GfxShaderRes *r;
        uint32_t nb = 0;
        int taken = 0;
        for (int kind = 0; kind < GFX_RES_KINDS; kind++)
            for (int j = 0, c = gfx_shader_resources(fs, kind, &r); j < c; j++) {
                if (r[j].binding + 1u > nb) nb = r[j].binding + 1u;
                taken |= kind == GFX_RES_TEX && r[j].slot == SLOT;
            }
        char *mres = w && res && !taken ? vk_matlayer_reflection(res, nb, HANDLE) : NULL;
        uint32_t *p = mres ? gloss_spirv(w, n, nb, &pn) : NULL;
        const GfxShader *v = p ? gfx_shader_own(p, pn, mres) : NULL;
        free(p), free(mres);
        if (!v && !failed++) rt_log("vk_itemtype: a surface shader cannot carry the gloss of its type");
        tab[i].v = v, used++;
        __atomic_store_n(&tab[i].fs, fs, __ATOMIC_RELEASE);
    }
    const GfxShader *v = tab[i].fs == fs ? tab[i].v : NULL;
    plat_mutex_unlock(&lock);
    return v;
}

// The fragment texture slots that tell what a draw is made of: 15 to 23 hold a surface's own maps, its colour first
// (vk_matlayer.c slots_of), the ones above also the terrain's arrays. The ground near the camera has those arrays below 15,
// at 13 and 14, so there the slots of 2D arrays count.
enum { OWN_MAPS = 15 };
typedef struct { const GfxShader *fs; uint8_t n, slot[32]; } Slots;
static const Slots *slots_of(const GfxShader *fs) {
    static _Thread_local Slots memo[1024];
    Slots *m = &memo[(uint32_t)((uintptr_t)fs * 0x9E3779B97F4A7C15ull >> 54)];
    if (m->fs == fs) return m;
    const GfxShaderRes *r;
    int n = gfx_shader_resources(fs, GFX_RES_TEX, &r);
    m->fs = fs, m->n = 0;
    for (int s = 0; s < 32; s++)
        for (int k = 0; k < n; k++)
            if (!r[k].separate && r[k].slot == s && (s >= OWN_MAPS || (r[k].type & 0x50f) == 0x103)) {   // 2D array, no shadow
                m->slot[m->n++] = (uint8_t)s;
                break;
            }
    return m;
}

int vk_itemtype_can(const GfxShader *fs) { return copy_of(fs) != NULL; }

// What the bound draw is made of. A picked texture decides first; its level goes into *level. For the type, a texture of a
// kind of actor decides alone (an enemy's straps share a cloth texture with the scenery); else the first texture that
// tells a type does. *at: a slot with a texture, for its sampler. id (NULL: not asked for): the first texture that comes
// from a noted file, which is the surface's colour as a rule, else the first with an id at all.
typedef struct {
    // The first lookup each submission refreshes texels even when the slot token is unchanged.
    uint32_t epoch;
    uint64_t handle, token, content_id;
    uint32_t slots_gen, item_gen;
    uint8_t code, is_ground, valid;
} ItemSlotCache;

static int draw_type(VkExec *ex, const Slots *m, int *at, int *level, uint64_t *id) {
    enum { GROUND_LAYERS = 64 };   // the terrain's arrays have 121 layers, nothing else in a G-buffer draw is near that
    static _Thread_local ItemSlotCache cache[4096];
    uint32_t epoch = vk_texture_epoch();
    int type = VK_ITEM_NONE, locked = 0;
    uint32_t sgen = vk_texture_slots_gen(), igen = vk_itemtype_gen();
    *at = -1, *level = VK_PICK_NONE;
    if (id) *id = 0;
    for (int i = 0; i < m->n; i++) {
        uint64_t h = ex->tex[1][m->slot[i]];   // 1: NVN's fragment stage (vk_exec_draw.c NVN_STAGE_FS)
        int tid = (int)(h & 0xfffff);
        if (!h || tid >= VK_MATL_OWN_ID) continue;
        ItemSlotCache *c = &cache[tid & 4095];
        uint8_t is_ground, code;
        uint64_t cid;
        if (c->valid && c->epoch == epoch && c->handle == h && c->item_gen == igen && !vks_moves(ex, h) && vks_still(&c->slots_gen, c->token, h, sgen)) {
            is_ground = c->is_ground, code = c->code, cid = c->content_id;
        } else {
            uint64_t token = vks_moves(ex, h) ? 0 : vks_token(h);
            if (!locked) vk_texture_lock(), locked = 1;
            const VkTexImage *img = vk_texture_by_id_locked(tid, NULL, NULL);
            if (!img) continue;
            is_ground = img->layers >= GROUND_LAYERS;
            code = is_ground ? 15 : vk_texture_item_locked(img);
            cid = img->content_id;
            if (token) *c = (ItemSlotCache){epoch, h, token, cid, sgen, igen, code, is_ground, 1};
        }
        if (is_ground) {
            type = VK_ITEM_TERRAIN, *level = VK_PICK_NONE, *at = m->slot[i];
            if (id) *id = 0;
            break;
        }
        if (m->slot[i] < OWN_MAPS) continue;
        if (*at < 0) *at = m->slot[i];
        int sc = m->slot[i] < 24 ? code : 15, t = (sc & 15) < VK_ITEM_TYPES ? sc & 15 : VK_ITEM_NONE;
        if (sc >> 4 && !*level) *level = sc >> 4;
        if (id && m->slot[i] < 24 && (!*id || (row_of(*id) == IDS && row_of(cid) < IDS))) *id = cid;
        if (t < VK_ITEM_OBJECT ? t < type : type == VK_ITEM_NONE) type = t;
    }
    if (locked) vk_texture_unlock();
    return type;
}

int vk_itemtype_draw(VkExec *ex, VkFxDraw *d) {
    int on = vk_itemtype_on(), armed = vk_itempick_armed();
    if (!(on || armed) || vk_matlayer_survey() || !d->has_fs || !d->fs || ex->pass_ncolor < 4) return 0;
    VkPassGbuf g;
    if (!vk_pass_gbuffer(ex, &g) || !g.obj_id || !g.albedo || !g.normal) return 0;
    // A draw that blends into the classes or the normals uses the alpha it writes as a weight, and one that does not
    // write the smoothness has nothing to change.
    if (ex->pipe.color.blend_en & 9 || !(ex->pipe.chmask.mask >> 15 & 1)) return 0;
    const Slots *m = slots_of(d->fs);
    int at = -1, level = VK_PICK_NONE, type = VK_ITEM_NONE;
    uint64_t id = 0;
    if (m->n) type = draw_type(ex, m, &at, &level, armed ? &id : NULL);
    if (armed) ex->pick_note = vk_itempick_note(ex, id, type, d->fs);
    int gloss = level || (type != VK_ITEM_NONE && vk_itemtype_gloss(type) != 0);
    // a picked surface has its own gloss, but no outline: its value has no room for both
    if (at < 0 || !(gloss || (type != VK_ITEM_NONE && __atomic_load_n(&V.line[type], __ATOMIC_RELAXED)))) return 0;
    const GfxShader *v = copy_of(d->fs);
    if (!v) return 0;
    // Weapons, enemies and what people wear are shaded as characters, where the material view paints a gloss without a material.
    if (gloss && type <= VK_ITEM_PEOPLE) vk_matlayer_debug_gloss();
    d->fs_meanwhile = d->fs;
    d->fs = v;
    d->texture_slot2 = SLOT;
    uint32_t own = (uint32_t)(level ? VK_MATL_PICK_ID + level - 1 : VK_MATL_TYPE_ID + type);
    d->texture2 = (ex->tex[1][at] & ~0xfffffull) | own;   // the texture's sampler
    return 0;
}
