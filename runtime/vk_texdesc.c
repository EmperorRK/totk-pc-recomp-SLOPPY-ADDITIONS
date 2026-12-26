#include "vk_texdesc.h"
#include <stdlib.h>
#include <string.h>
#include "cfg.h"
#include "host.h"
#include "vk_color_grade.h"
#include "vk_matlayer.h"
#include "vk_shader_sel.h"
#include "vk_twin.h"
#include "vk_views.h"

// A texture's bytes in guest memory are looked at once in every submission that binds it (vk_texture_by_id_locked), and
// uploaded again if the game wrote them. A kept descriptor may leave that out when it can tell nothing was written:
//   NEVER     there is nothing to look at (the GPU owns the image)
//   WATCHED   the write watch stamped no page of the texture's 2 MiB regions since the last look
// but not for LIVENESS submissions in a row: a texture nobody looks at counts as unused in vk_texture.c.
enum { ALWAYS, WATCHED, NEVER };
enum { ENTRIES = 8192, REGION_BITS = 21, LIVENESS = 64 };

typedef struct {
    uint64_t handle, token;         // handle 0: empty
    VkImage image;
    VkImageView view;
    VkSampler sampler;
    uint32_t slots, samplers;       // the generations it was made or last found valid under
    uint32_t seen;                  // the submission that used it last
    uint32_t written;               // WATCHED: the generation of the last look
    uint32_t region;
    uint16_t type;
    uint16_t more_regions : 2, look : 2, separate : 1, age : 7;     // age: of the last look when it was `seen`
} Entry;
_Static_assert(sizeof(Entry) == 64, "an entry is a cache line");

struct VktdTable { _Alignas(64) Entry e[ENTRIES]; };

static struct { uint64_t due, left_out, compared, missed, late; } counts;

int vktd_keeps(void) {
    static int mode = -1;
    if (mode < 0) {
        const char *v = cfg_value("TOTK_TEX_MEMO");
        mode = !strcmp(v, "check") ? 2 : strcmp(v, "0") != 0;
    }
    return mode;
}

// TOTK_TEXCHK_PUSH: 0 looks at the bytes in every submission, 2 also where a look was left out, to report what it finds
static int leaves_out(const VkExec *ex) {
    static int mode = -1;
    if (mode < 0) {
        const char *v = cfg_value("TOTK_TEXCHK_PUSH");
        mode = !strcmp(v, "check") ? 2 : strcmp(v, "0") != 0;
    }
    return ex->chunked ? 0 : mode;
}

VktdTable *vktd_new(void) {
    uint8_t *p = calloc(1, sizeof(VktdTable) + 63);     // for the life of the context, as long as the program
    if (!p) rt_fatal("vk: out of memory (texture descriptors)");
    return (VktdTable *)(p + (-(uintptr_t)p & 63));
}

static uint32_t place(uint64_t handle, const GfxShaderRes *r) {
    return (uint32_t)((handle ^ (uint64_t)r->type << 40 ^ (uint64_t)!!r->separate << 52) * 0xd6e8feb86659fd93ull >> 51);
}

void vktd_prefetch(const VktdTable *t, const GfxShaderRes *res, uint64_t handle) {
    if (handle && vktd_keeps()) __builtin_prefetch(&t->e[place(handle, res)]);
}

// The texture behind a handle, looked up at most once per descriptor. The texture lock is held from then on.
typedef struct {
    int id, sampler, locked, known, has_view;
    const VkTexImage *img;
    view_t view;
} Bound;

static void hold(Bound *b) {
    if (!b->locked) vk_texture_lock(), b->locked = 1;
}

static const VkTexImage *texture(Bound *b) {
    hold(b);
    if (!b->known) b->img = vk_texture_by_id_locked(b->id, &b->view, &b->has_view), b->known = 1;
    return b->img;
}

static VkImageLayout layout_of(const VkExec *ex, VkImage image) {
    for (int i = 0; image && i < ex->nfbl; i++)
        if (ex->fbl_img[i] == image) return VK_IMAGE_LAYOUT_ATTACHMENT_FEEDBACK_LOOP_OPTIMAL_EXT;
    return VK_IMAGE_LAYOUT_GENERAL;
}

static VkSampler sampler_of(Bound *b, uint16_t type) {
    // Without a comparison the Switch reads one texel of a depth texture, whatever the filter. Blended depths would put
    // the positions a shader rebuilds from them in mid-air at every edge.
    const VkTexImage *img = b->img;
    int nearest = img && img->aspect & VK_IMAGE_ASPECT_DEPTH_BIT && !(type & 0x400) &&
                  vk_exec_view_aspect(img, &b->view, b->has_view) != VK_IMAGE_ASPECT_STENCIL_BIT;
    return nearest ? vk_sampler_point_by_id_locked(b->sampler) : vk_sampler_by_id_locked(b->sampler);
}

typedef struct { VkImage image; VkImageView view; VkSampler sampler; } Made;

static Made look_up(Bound *b, const VktdAsk *a) {
    const GfxShaderRes *r = a->res;
    Made m = {0};
    int ours = b->id >= VK_MATL_OWN_ID, samples = !a->storage && !r->separate;
    if (a->handle && ours) {
        if (!a->storage) hold(b), vk_matlayer_own_view(b->id, &m.view, &m.image);
        if (m.view && samples) m.sampler = vk_sampler_by_id_locked(b->sampler);
    } else if (a->handle) {
        const VkTexImage *img = texture(b);
        if (img) m.image = img->image, m.view = vkv_shader(img, &b->view, b->has_view, r->type, a->storage);
        if (img && a->storage) vk_texture_storage_bound_locked(img);
        if (samples) m.sampler = sampler_of(b, r->type);
    }
    if (!m.view) m.view = vkv_no_image(r->type, a->storage, r->format);
    if (!m.sampler && samples) m.sampler = r->type & 0x400 ? vkv_nothing.compare : vkv_nothing.sampler;
    return m;
}

// After a look at the bytes: when the next one is due.
static void looked(Entry *e, const VkExec *ex, const VkTexImage *img) {
    uint32_t gen = 0;
    uint64_t addr = 0, size = 0;
    int says = img && leaves_out(ex) ? vk_texture_push_base(img, &gen, &addr, &size) : VK_TEXCHK_PULL;
    e->age = 0, e->look = ALWAYS;
    if (says == VK_TEXCHK_NONE || (says == VK_TEXCHK_REGIONS && !size)) e->look = NEVER;
    else if (says == VK_TEXCHK_REGIONS) {
        uint64_t first = addr >> REGION_BITS, last = (addr + size - 1) >> REGION_BITS;
        if (addr + size > RT_ADDRESS_LIMIT || last - first > 3) return;
        e->look = WATCHED, e->written = gen, e->region = (uint32_t)first, e->more_regions = (uint16_t)(last - first);
    }
}

static int look_due(const Entry *e, uint32_t now) {
    uint32_t gap = now - e->seen;
    if (e->look == ALWAYS || gap >= LIVENESS || e->age + gap >= LIVENESS) return 1;
    return e->look == WATCHED && vk_mem_snap_clean(e->region, e->more_regions + 1u, e->written, now) != VK_SNAP_CLEAN;
}

// TOTK_TEXCHK_PUSH=check: the look that was left out. gen: the newest write generation before that was decided. Bytes
// written after it are late, not missed: looking at that moment would not have seen them either.
static void compare_look(Bound *b, const Entry *e, uint32_t gen) {
    counts.compared++;
    if (vk_texture_slot_checked(b->id)) return;
    hold(b);
    uint32_t before = vk_texture_uploads_here(), written;
    const VkTexImage *img = texture(b);
    if (!img || vk_texture_uploads_here() == before) return;
    uint64_t addr, size;
    vk_texture_push_base(img, &written, &addr, &size);
    int late = vk_mem_newest(addr, size) > gen;
    if ((late ? counts.late++ : counts.missed++) < 8)
        rt_log("texchk check: %s: the %ux%u texture at %#llx was uploaded although its look was left out (%s, generation %u, "
               "age %u)", late ? "late" : "MISSED", img->width, img->height, (unsigned long long)addr,
               e->look == NEVER ? "nothing to look at" : "not written", e->written, e->age);
}

// A kept descriptor's first use in submission `now`.
static void keep_fresh(Entry *e, const VkExec *ex, Bound *b, uint32_t now) {
    int mode = leaves_out(ex);
    uint32_t gen = mode == 2 ? vk_mem_gen_now() : 0;
    counts.due += !ex->chunked;
    if (mode && !look_due(e, now)) {
        counts.left_out++;
        if (mode == 2) compare_look(b, e, gen);
        e->age += now - e->seen;
    } else if (vk_texture_slot_checked(b->id)) {    // by another descriptor of the same texture
        e->age = 0;
    } else {
        looked(e, ex, texture(b));
    }
    e->seen = now;
}

static Made kept(VktdTable *t, const VkExec *ex, Bound *b, const VktdAsk *a) {
    const GfxShaderRes *r = a->res;
    if (!vktd_keeps() || !a->handle || a->storage || b->id >= VK_MATL_OWN_ID || vks_moves(ex, a->handle)) return look_up(b, a);
    Entry *e = &t->e[place(a->handle, r)];
    // Read before the lookup they stand for.
    uint32_t slots = vk_texture_slots_gen(), now = vk_texture_epoch(), samplers = vk_sampler_gen();
    if (e->handle == a->handle && e->type == r->type && e->separate == !!r->separate && e->samplers == samplers &&
        vks_still(&e->slots, e->token, a->handle, slots)) {
        if (e->seen != now) keep_fresh(e, ex, b, now);
        Made m = {e->image, e->view, e->sampler};
        if (vktd_keeps() == 2) {
            Made again = look_up(b, a);
            if (memcmp(&m, &again, sizeof m))
                rt_fatal("vk: the kept descriptor of texture handle %#llx, type %#x, is not what a lookup gives",
                         (unsigned long long)a->handle, r->type);
        }
        return m;
    }
    uint64_t token = vks_token(a->handle);
    Made m = look_up(b, a);
    *e = (Entry){.handle = a->handle, .token = token, .image = m.image, .view = m.view, .sampler = m.sampler, .slots = slots,
                 .samplers = samplers, .seen = now, .type = r->type, .separate = !!r->separate};
    looked(e, ex, b->img);
    return m;
}

// ---- what takes a texture's place, by precedence. 0: does not apply

// A compute shader that compares against a colour image.
static int depth_twin(VkExec *ex, Bound *b, const VktdAsk *a, VkDescriptorImageInfo *out) {
    if (!a->dispatch || a->res->separate || !(a->res->type & 0x400)) return 0;
    VkImageViewType type = vkv_type(a->res->type);
    if (type != VK_IMAGE_VIEW_TYPE_2D && type != VK_IMAGE_VIEW_TYPE_2D_ARRAY) return 0;
    const VkTexImage *img = texture(b);
    VkImageView view = img ? vktw_view(ex, img, type == VK_IMAGE_VIEW_TYPE_2D_ARRAY, a->dispatch) : VK_NULL_HANDLE;
    if (view) out->imageView = view, out->imageLayout = VK_IMAGE_LAYOUT_GENERAL;
    return view != VK_NULL_HANDLE;
}

// The copy of a target that the draw both samples and writes.
static int snapshot(VkExec *ex, Bound *b, const VktdAsk *a, VkImage image, VkDescriptorImageInfo *out) {
    const VkTexImage *copy = a->stage == NVN_STAGE_FS ? vk_exec_snapshot_of(ex, image) : NULL;
    if (!copy || !texture(b)) return 0;
    VkImageView view = vkv_shader(copy, &b->view, b->has_view, a->res->type, 0);
    if (view) out->imageView = view, out->imageLayout = VK_IMAGE_LAYOUT_GENERAL;
    return view != VK_NULL_HANDLE;
}

// DLSS's output for the scene, in the passes that come after it.
static int scaled_scene(const VkExec *ex, VkImage image, VkDescriptorImageInfo *out) {
    const VkTexImage *scene = vk_dlaa_swap_img;
    if (!scene || !ex->in_pass || ex->pass_w <= scene->width + 1 || scene->image != image) return 0;
    out->imageView = vk_dlaa_swap_view, out->imageLayout = VK_IMAGE_LAYOUT_GENERAL;
    return 1;
}

// The colour grade's own picture of the scene.
static int graded_scene(const VkExec *ex, Bound *b, const VktdAsk *a, VkImage image, VkDescriptorImageInfo *out) {
    const VkTexImage *scene = NULL;
    VkImageView whole = VK_NULL_HANDLE;
    VkImage graded = VK_NULL_HANDLE;
    vk_color_alias_get_active(&scene, &whole, &graded);
    if (!scene || !whole || scene->image != image || texture(b) != scene) return 0;
    uint8_t swizzle[4];
    vkv_swizzle(scene, &b->view, b->has_view, swizzle);
    VkImageView view = vk_color_alias_sample_view(vkv_type(a->res->type), swizzle);
    out->imageView = view ? view : whole, out->imageLayout = layout_of(ex, graded);
    return 1;
}

void vktd_make(VktdTable *t, VkExec *ex, const VktdAsk *a, VkDescriptorImageInfo *out) {
    Bound b = {.id = (int)(a->handle & 0xfffff), .sampler = (int)(a->handle >> 20 & 0xfff)};
    Made m = kept(t, ex, &b, a);
    *out = (VkDescriptorImageInfo){m.sampler, m.view, a->storage ? VK_IMAGE_LAYOUT_GENERAL : layout_of(ex, m.image)};
    if (m.image && !a->storage && b.id < VK_MATL_OWN_ID)
        (void)(depth_twin(ex, &b, a, out) || snapshot(ex, &b, a, m.image, out) || scaled_scene(ex, m.image, out) ||
               graded_scene(ex, &b, a, m.image, out));
    if (b.locked) vk_texture_unlock();
}

void vktd_perf_line(uint64_t frame, double frames) {
    rt_log("perf: frame %llu: texture bytes: %.1f looks due a frame, %.1f left out; check: %llu compared, %llu missed, %llu late",
           (unsigned long long)frame, counts.due / frames, counts.left_out / frames, (unsigned long long)counts.compared,
           (unsigned long long)counts.missed, (unsigned long long)counts.late);
    counts.due = counts.left_out = 0;
}
