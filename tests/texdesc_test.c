// Runs runtime/vk_texdesc.c without a device, against a game that binds, replaces and writes textures at random. Every
// descriptor is compared with what the handle means at that moment, and every texture a submission binds must have had
// the bytes that were written before it. ARG: 0 as it ships, 1 with its own checks on, 2 nothing left out, 3 nothing kept.
// Compile with a runtime file's flags: clang <flags> tests/texdesc_test.c runtime/vk_texdesc.c -o t && ./t 0
#include "vk_texdesc.h"
#include "host.h"
#include "platform/platform.h"
#include "vk_matlayer.h"
#include "vk_shader_sel.h"
#include "vk_views.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { printf("line %d, step %d: %s\n", __LINE__, step, #c); fflush(stdout); _Exit(1); } } while (0)
enum { STEPS = 4000000, SLOTS = 300, TEXTURES = 90, REGIONS = 64, SAMPLERS = 20 };
static int step, mode;

static uint64_t x = 88172645463325252ull;
static uint32_t rnd(uint32_t n) { x ^= x << 13, x ^= x >> 7, x ^= x << 17; return (uint32_t)(x >> 24) % n; }

void rt_fatal(const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); puts(" (fatal)"); fflush(stdout); _Exit(2); }
static char said[1000];
void rt_log(const char *f, ...) { va_list a; va_start(a, f); vsnprintf(said, sizeof said, f, a); if (strstr(said, "MISSED")) puts(said), fflush(stdout), _Exit(1); }
const char *cfg_value(const char *n) { return !strcmp(n, "TOTK_TEX_MEMO") ? (mode == 1 ? "check" : mode == 3 ? "0" : "1") : mode == 1 ? "check" : mode == 2 ? "0" : "1"; }

// ---- the game's textures and the memory under them
typedef struct {
    VkTexImage pub;
    int mirrored, gpu, uploaded;
    uint64_t size;
    uint32_t wgen;                      // the generation of the last look
    uint64_t now, sent, due;            // the version of its bytes, the one uploaded, the one this submission must have
} T;
static T tex[TEXTURES];
typedef struct { int id, tex, has_view, checked_at, moves; view_t view; uint64_t token; } S;
static S slot[SLOTS];
static uint32_t slots_gen = 1, sampler_gen = 1, epoch = 1, gen = 1;
static uint32_t stamp[REGIONS], snapped[REGIONS];
static uint8_t pending[REGIONS], untracked[REGIONS];
static int sampler_made[SAMPLERS];
static int locks, held, uploads, looks, storage_bound;

static S *slot_of(int id) { CHECK(id % 3001 == 1 && id / 3001 < SLOTS); return &slot[id / 3001]; }
static void snap(uint32_t r) {
    if (snapped[r] == epoch) return;
    snapped[r] = epoch;
    if (pending[r]) stamp[r] = ++gen, pending[r] = 0;
}
static uint32_t first_region(const T *t) { return (uint32_t)(t->pub.addr >> 21); }
static uint32_t last_region(const T *t) { return (uint32_t)((t->pub.addr + (t->size ? t->size : 1) - 1) >> 21); }

void vk_texture_lock(void) { CHECK(!held); held = 1, locks++; }
void vk_texture_unlock(void) { CHECK(held); held = 0; }
const VkTexImage *vk_texture_by_id_locked(int id, view_t *v, int *hv) {
    CHECK(held);
    S *s = slot_of(id);
    if (hv) *hv = s->has_view, *v = s->view;
    if (s->tex < 0) return NULL;
    T *t = &tex[s->tex];
    if (s->checked_at != (int)epoch) {
        s->checked_at = (int)epoch, looks++;
        if (t->mirrored && !t->gpu) {
            int changed = !t->uploaded;
            for (uint32_t r = first_region(t); t->size && r <= last_region(t); r++) snap(r), changed |= stamp[r] > t->wgen || untracked[r];
            t->wgen = gen;
            if (changed) t->uploaded = 1, t->sent = t->now, uploads++;
        }
    }
    return &t->pub;
}
int vk_texture_slot_checked(int id) { return slot_of(id)->checked_at == (int)epoch; }
uint32_t vk_texture_uploads_here(void) { return (uint32_t)uploads; }
int vk_texture_push_base(const VkTexImage *i, uint32_t *wg, uint64_t *a, uint64_t *n) {
    const T *t = (const T *)i;
    CHECK(held);
    *wg = t->wgen, *a = t->pub.addr, *n = t->size;
    return !t->mirrored || t->gpu ? VK_TEXCHK_NONE : t->uploaded ? VK_TEXCHK_REGIONS : VK_TEXCHK_PULL;
}
int vk_mem_snap_clean(uint32_t r0, uint32_t n, uint32_t since, uint32_t e) {
    CHECK(e == epoch && n >= 1 && n <= 4);
    for (uint32_t r = r0; r < r0 + n; r++) {
        if (snapped[r] != epoch) return VK_SNAP_UNSNAPPED;
        if (untracked[r]) return VK_SNAP_UNTRACKED;
        if (stamp[r] > since) return VK_SNAP_WRITTEN;
    }
    return VK_SNAP_CLEAN;
}
uint32_t vk_mem_gen_now(void) { return gen; }
uint32_t vk_mem_newest(uint64_t a, uint64_t n) { uint32_t m = 0; for (uint64_t r = a >> 21; r <= (a + n - 1) >> 21; r++) if (stamp[r] > m) m = stamp[r]; return m; }
uint32_t vk_texture_slots_gen(void) { return slots_gen; }
uint32_t vk_texture_epoch(void) { return epoch; }
uint32_t vk_sampler_gen(void) { return sampler_gen; }
uint64_t vk_texture_slot_token(int id) { return slot_of(id)->token; }
int vk_texture_slot_moves(int id) { return slot_of(id)->moves; }
void vk_texture_storage_bound_locked(const VkTexImage *i) { CHECK(held && i); storage_bound++; }

// ---- made-up handles that say what they are of
static VkSampler smp(int id, int point) { return sampler_made[id] ? (VkSampler)(uintptr_t)(0x100000 + sampler_made[id] * 2 + point) : VK_NULL_HANDLE; }
VkSampler vk_sampler_by_id_locked(int id) { CHECK(held); return smp(id, 0); }
VkSampler vk_sampler_point_by_id_locked(int id) { CHECK(held); return smp(id, 1); }
VkImageAspectFlags vk_exec_view_aspect(const VkTexImage *i, const view_t *v, int hv) { return hv && v->dsmode ? VK_IMAGE_ASPECT_STENCIL_BIT : i->aspect; }
static VkImageView view_of(const VkTexImage *i, const view_t *v, int hv, uint16_t type, int storage) {
    if ((uintptr_t)i->image % 7 == type % 7) return VK_NULL_HANDLE;    // cannot serve it
    return (VkImageView)(uintptr_t)((uint64_t)(uintptr_t)i->image << 32 | (uint64_t)(hv ? v->min_layer + 1 : 0) << 16 | (uint64_t)type << 1 | (uint64_t)!!storage);
}
VkImageView vkv_shader(const VkTexImage *i, const view_t *v, int hv, uint16_t type, int storage) { CHECK(held); return view_of(i, v, hv, type, storage); }
VkImageViewType vkv_type(uint16_t t) { return (t & 0xff) != 3 ? VK_IMAGE_VIEW_TYPE_3D : t & 0x100 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D; }
void vkv_swizzle(const VkTexImage *i, const view_t *v, int hv, uint8_t o[4]) { (void)i; memset(o, hv ? (uint8_t)v->min_layer : 99, 4); }
VkImageView vkv_no_image(uint16_t type, int storage, uint8_t f) { return (VkImageView)(uintptr_t)(0x9000000 + type * 512 + (uint32_t)storage * 256 + f); }
VkvNothing vkv_nothing = {.sampler = (VkSampler)0x51, .compare = (VkSampler)0x52};
int vk_matlayer_own_view(int id, VkImageView *v, VkImage *i) { CHECK(held); if (id % 3 == 0) return 0; *v = (VkImageView)(uintptr_t)(0xa000000 + id), *i = (VkImage)(uintptr_t)(0xb000000 + id); return 1; }
static const VkTexImage *graded, *copied;
static VkTexImage copy_img = {.image = (VkImage)0x7001};
void vk_color_alias_get_active(const VkTexImage **s, VkImageView *v, VkImage *i) { *s = graded, *v = (VkImageView)(uintptr_t)(graded ? 0x6001 : 0); if (i) *i = (VkImage)0x6002; }
VkImageView vk_color_alias_sample_view(VkImageViewType t, const uint8_t sw[4]) { return t == VK_IMAGE_VIEW_TYPE_3D ? VK_NULL_HANDLE : (VkImageView)(uintptr_t)(0x60000 + (uint32_t)t * 256 + sw[0]); }
const VkTexImage *vk_dlaa_swap_img;
VkImageView vk_dlaa_swap_view = (VkImageView)0x5001;
const VkTexImage *vk_exec_snapshot_of(const VkExec *ex, VkImage i) { return !ex->chunked && copied && copied->image == i ? &copy_img : NULL; }
VkImageView vktw_view(VkExec *ex, const VkTexImage *i, int array, uint64_t d) { (void)ex; CHECK(held && d); return i->format == 100 ? (VkImageView)(uintptr_t)(0x70000 + (uintptr_t)i->image * 2 + (uint32_t)array) : VK_NULL_HANDLE; }

static void new_texture(int i) {
    static uint64_t images = 1;
    static const VkImageAspectFlags as[] = {1, 1, 2, 6};
    T *t = &tex[i];
    uint64_t version = t->now;
    memset(t, 0, sizeof *t);
    t->pub.image = (VkImage)(uintptr_t)++images, t->pub.format = rnd(3) ? 1 : 100, t->pub.aspect = as[rnd(4)], t->pub.width = 100 + rnd(400);
    t->mirrored = rnd(6) != 0;
    uint32_t r = rnd(REGIONS - 8);
    t->size = !rnd(12) ? 0 : 1 + (rnd(3) ? rnd(1 << 20) : rnd(12 << 20));
    t->pub.addr = ((uint64_t)r << 21) + rnd(1 << 21);
    t->now = t->due = version + 1;
}
static void slot_changed(S *s) { s->token += 1 + rnd(3), slots_gen++; }

int main(int argc, char **argv) {
    mode = argc > 1 ? atoi(argv[1]) : 0;
    VkExec *ex = calloc(1, sizeof *ex);
    VktdTable *table = vktd_new();
    CHECK(!((uintptr_t)table & 63));
    for (int i = 0; i < TEXTURES; i++) new_texture(i);
    for (int i = 0; i < SLOTS; i++) slot[i] = (S){.id = i * 3001 + 1, .tex = (int)rnd(TEXTURES), .token = 1 + rnd(9), .has_view = (int)rnd(2), .view = {.min_layer = (uint16_t)rnd(200), .dsmode = (int)rnd(2)}};
    for (int i = 1; i < SAMPLERS; i++) sampler_made[i] = i;
    int samplers = SAMPLERS, asked = 0, quiet = 0, loud = 0, twins = 0, copies = 0, scenes = 0, grades = 0, fbl = 0;
    static const uint16_t types[] = {3, 0x103, 4, 0x403, 0x503, 5};
    GfxShaderRes res = {0};
    VktdAsk a = {0};
    ex->pass_w = 300;
    for (step = 0; step < STEPS; step++) {
        uint32_t k = rnd(1000);
        int same = 0;
        if (k < 12) {       // a submission; now and then a long time passes
            for (uint32_t n = rnd(40) ? 1 : 2 + rnd(90); n; n--) epoch++;
            for (int i = 0; i < TEXTURES; i++) tex[i].due = tex[i].now;
            for (int i = rnd(3) ? REGIONS : 40; i--;) snap(i >= 40 ? (uint32_t)i : rnd(REGIONS));
            ex->chunked = !rnd(8);
            for (int i = 0; i < SLOTS; i++) if (slot[i].moves) slot_changed(&slot[i]);
            for (int i = 0; i < SLOTS; i++) slot[i].moves = ex->chunked && !rnd(4);
            continue;
        } else if (k < 14) {
            T *t = &tex[rnd(TEXTURES)];
            if (!t->size) continue;
            t->now++;
            pending[first_region(t) + rnd(last_region(t) - first_region(t) + 1)] = 1;
            continue;
        } else if (k < 15) {
            S *s = &slot[rnd(SLOTS)];
            s->tex = rnd(9) ? (int)rnd(TEXTURES) : -1, s->view.min_layer = (uint16_t)rnd(200), s->checked_at = 0, slot_changed(s);
            continue;
        } else if (k < 16) {
            if (rnd(4)) { slots_gen++; continue; }      // of a slot nobody binds
            int i = (int)rnd(TEXTURES);
            if (graded == &tex[i].pub || vk_dlaa_swap_img == &tex[i].pub || copied == &tex[i].pub) continue;
            new_texture(i);
            for (int j = 0; j < SLOTS; j++) if (slot[j].tex == i) slot[j].checked_at = 0, slot_changed(&slot[j]);
            continue;
        } else if (k < 17) {
            if (rnd(20)) continue;
            sampler_made[1 + rnd(SAMPLERS - 1)] = rnd(4) ? samplers++ : 0, sampler_gen++;
            continue;
        } else if (k < 18) {
            int i = (int)rnd(TEXTURES);
            if (tex[i].mirrored && !rnd(5)) tex[i].gpu = 1;
            if (!rnd(30)) untracked[rnd(REGIONS)] ^= 1;
            continue;
        } else if (k < 30) {
            graded = rnd(3) ? NULL : &tex[rnd(TEXTURES)].pub, vk_dlaa_swap_img = rnd(3) ? NULL : &tex[rnd(TEXTURES)].pub;
            copied = rnd(3) ? NULL : &tex[rnd(TEXTURES)].pub, ex->in_pass = (int)rnd(2), ex->pass_w = 100 + rnd(400);
            ex->nfbl = (int)rnd(4);
            for (int i = 0; i < ex->nfbl; i++) ex->fbl_img[i] = rnd(5) ? tex[rnd(TEXTURES)].pub.image : (VkImage)0x6002;
            continue;
        } else if (k < 300 && asked) {
            same = 1;       // the same question again
        } else {
            S *s = &slot[rnd(4) ? rnd(30) : rnd(SLOTS - 6)];
            res = (GfxShaderRes){.type = types[rnd(6)], .separate = !rnd(6)};
            int stand_in = rnd(3) == 0;
            for (int i = 0; stand_in && i < SLOTS - 6; i++)
                if (slot[i].tex >= 0 && (&tex[slot[i].tex].pub == graded || &tex[slot[i].tex].pub == vk_dlaa_swap_img || &tex[slot[i].tex].pub == copied) && !rnd(3)) s = &slot[i];
            a = (VktdAsk){.res = &res, .handle = (uint64_t)s->id | (uint64_t)rnd(SAMPLERS) << 20, .storage = !rnd(9),
                          .stage = rnd(3) ? NVN_STAGE_FS : rnd(2) ? NVN_STAGE_VS : -1};
            if (a.storage) res.format = (uint8_t)rnd(9);     // a texture has none
            if (!rnd(30)) a.handle = 0;
            if (!rnd(30)) a.handle = (uint64_t)(VK_MATL_OWN_ID + rnd(0x100000 - VK_MATL_OWN_ID)) | (uint64_t)rnd(SAMPLERS) << 20;
            if (!rnd(5)) a.stage = NVN_STAGE_CS, a.dispatch = 1 + rnd(99);
            if (!rnd(3)) {      // a few that are bound the same way in every submission, by nobody else
                res = (GfxShaderRes){.type = 3};
                a = (VktdAsk){.res = &res, .handle = (uint64_t)slot[SLOTS - 1 - rnd(6)].id | 1 << 20, .stage = NVN_STAGE_FS};
            }
        }
        asked = 1;
        for (int i = 0; i < 2 && ex->chunked; i++) {        // from one operation of a chunk to the next
            S *s = &slot[rnd(30)];
            if (s->moves) s->tex = (int)rnd(TEXTURES), s->checked_at = 0;
        }

        // What it has to be
        int id = (int)(a.handle & 0xfffff), sid = (int)(a.handle >> 20 & 0xfff), own = id >= VK_MATL_OWN_ID, shadow = !!(res.type & 0x400);
        const S *s = a.handle && !own ? slot_of(id) : NULL;
        T *t = s && s->tex >= 0 ? &tex[s->tex] : NULL;
        VkDescriptorImageInfo want = {.imageLayout = VK_IMAGE_LAYOUT_GENERAL};
        VkImage image = VK_NULL_HANDLE;
        int whole = 0;
        if (own && !a.storage && id % 3) want.imageView = (VkImageView)(uintptr_t)(0xa000000 + id), image = (VkImage)(uintptr_t)(0xb000000 + id);
        if (own && want.imageView) want.sampler = smp(sid, 0);
        if (s) want.sampler = smp(sid, t && t->pub.aspect & 2 && !shadow && !(s->has_view && s->view.dsmode));
        if (t) want.imageView = view_of(&t->pub, &s->view, s->has_view, res.type, a.storage), image = t->pub.image;
        if (!want.imageView) want.imageView = vkv_no_image(res.type, a.storage, res.format);
        if (!want.sampler) want.sampler = shadow ? vkv_nothing.compare : vkv_nothing.sampler;
        if (res.separate || a.storage) want.sampler = VK_NULL_HANDLE;
        for (int i = 0; i < ex->nfbl; i++) if (!a.storage && image && ex->fbl_img[i] == image) want.imageLayout = VK_IMAGE_LAYOUT_ATTACHMENT_FEEDBACK_LOOP_OPTIMAL_EXT;
        if (t && !a.storage) {
            VkImageViewType vt = vkv_type(res.type);
            if (&t->pub == graded) {
                uint8_t sw[4];
                vkv_swizzle(&t->pub, &s->view, s->has_view, sw);
                want.imageView = vk_color_alias_sample_view(vt, sw), want.imageLayout = VK_IMAGE_LAYOUT_GENERAL, whole = 1, grades++;
                if (!want.imageView) want.imageView = (VkImageView)0x6001;
                for (int i = 0; i < ex->nfbl; i++) if (ex->fbl_img[i] == (VkImage)0x6002) want.imageLayout = VK_IMAGE_LAYOUT_ATTACHMENT_FEEDBACK_LOOP_OPTIMAL_EXT;
            }
            if (&t->pub == vk_dlaa_swap_img && ex->in_pass && ex->pass_w > t->pub.width + 1) want.imageView = vk_dlaa_swap_view, want.imageLayout = VK_IMAGE_LAYOUT_GENERAL, whole = 1, scenes++;
            if (&t->pub == copied && !ex->chunked && a.stage == NVN_STAGE_FS && view_of(&copy_img, &s->view, s->has_view, res.type, 0))
                want.imageView = view_of(&copy_img, &s->view, s->has_view, res.type, 0), want.imageLayout = VK_IMAGE_LAYOUT_GENERAL, whole = 1, copies++;
            if (a.dispatch && shadow && !res.separate && vt != VK_IMAGE_VIEW_TYPE_3D && t->pub.format == 100)
                want.imageView = (VkImageView)(uintptr_t)(0x70000 + (uintptr_t)image * 2 + (vt == VK_IMAGE_VIEW_TYPE_2D_ARRAY)), want.imageLayout = VK_IMAGE_LAYOUT_GENERAL, whole = 1, twins++;
        }
        fbl += want.imageLayout != VK_IMAGE_LAYOUT_GENERAL;

        VkDescriptorImageInfo got;
        memset(&got, 0xee, sizeof got);
        int l0 = locks, b0 = storage_bound;
        vktd_prefetch(table, a.res, a.handle);
        vktd_make(table, ex, &a, &got);
        CHECK(!held);
        CHECK(got.sampler == want.sampler);
        CHECK(got.imageView == want.imageView);
        CHECK(got.imageLayout == want.imageLayout);
        CHECK(storage_bound - b0 == (t && a.storage));
        if (t) {        // its bytes, and that it counts as used
            if (t->mirrored && !t->gpu) CHECK(t->uploaded && t->sent >= t->due);
            CHECK(epoch - (uint32_t)s->checked_at < 64);
        }
        if (same && !whole && !a.storage && !own && (!mode || mode == 2) && !(ex->chunked && s && s->moves) &&
            !(a.dispatch && shadow && !res.separate)) quiet += locks == l0, loud += locks != l0;
    }
    vktd_perf_line(1, 1);
    printf("mode %d: %d looks, %d uploads, asked again: %d without a lock, %d with; %d in the feedback layout, %d twins, %d copies, %d scaled, %d graded\n%s\n",
           mode, looks, uploads, quiet, loud, fbl, twins, copies, scenes, grades, said);
    CHECK(fbl > 1000 && twins > 1000 && copies > 1000 && scenes > 1000 && grades > 1000);
    CHECK(mode & 1 || quiet > 100 * loud / 2);
    const char *c = strstr(said, "frame, ");
    CHECK(c && (mode == 2 || mode == 3 ? atof(c + 7) == 0 : atof(c + 7) > 10000));
    puts("ok");
    return 0;
}
