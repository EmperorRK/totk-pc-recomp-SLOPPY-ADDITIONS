#include "vk_binds.h"
#include <stdlib.h>
#include <string.h>
#include "cfg.h"
#include "host.h"
#include "vk_rec.h"
#include "vk_shader_sel.h"

enum { MOST = 1024, MOST_BINDINGS = 128, PASSES = 3 };

// The slots of a stage as cells: uniform slots from 0, storage from 32, images from 64, textures from 128.
enum { STORAGE = 32, IMAGE = 64, TEXTURE = 128, CELLS = 256 };
typedef struct { uint64_t w[4]; } Cells;
#define C0_CELL 1ull
#define C1_CELL 2ull

typedef struct {
    const VkPipeInfo *info;
    uint32_t n, first;          // first: items [0, first) are VKB_FIRST
    uint32_t count[2];          // descriptors per set
    Cells reads[2];             // by its VKB_KEPT items
    uint64_t fragment_tex[2];
    int each;                   // has VKB_EACH items the stamps matter to
    VkbItem item[];
} Plan;

typedef struct { VkDescSlot d; uint64_t as, alias; } Cell;

typedef struct {                // what a set number of the command buffer holds
    enum { NOTHING, PUSHED, SET } how;
    int live;                   // and still does under the current layout
    VkDescriptorSetLayout layout;
    VkDescriptorSet set;
    VkDescSlot d[MOST];
} Held;

struct VkBinds {
    const VkbOps *ops;
    int keep;                   // 0 no, 1 yes, 2 yes and checked
    const Plan *plan;           // of the last draw, whose descriptors now[] has
    uint32_t base_instance;
    uint64_t alias;
    VkbStamps stamps;
    Cells stale[2];
    Cell cell[2][CELLS];
    VkDescSlot now[2][MOST], dispatch[2][MOST];
    VkPipelineLayout layout;
    Held held[2];
    const Plan **plans;         // by info, open addressing
    uint32_t n_plans, cap;
    VkbCounts c;
    VkWriteDescriptorSet w[MOST_BINDINGS];
    VkBufferView view[MOST];
};

VkBinds *vkb_new(const VkbOps *ops) {
    VkBinds *b = calloc(1, sizeof *b);
    if (!b) rt_fatal("vk: out of memory (descriptors)");
    b->ops = ops;
    vkb_forget(b);
    return b;
}

static int mode(void) {
    static int m = -1;
    if (m < 0) {
        const char *e = cfg_get("TOTK_BIND_FAST");
        m = e && !strcmp(e, "check") ? 3 : rt_knob("BIND_FAST", "1");
        if (m != 1) rt_log("vk: descriptors %s (TOTK_BIND_FAST)", !m ? "made anew for every draw" : m == 2 ? "kept in the B blocks" : "kept and compared with new ones");
    }
    return m == 3 ? 2 : RT_KNOB_ON(m) != 0;
}

void vkb_forget(VkBinds *b) {
    b->keep = mode();
    b->plan = NULL, b->layout = VK_NULL_HANDLE;
    for (int s = 0; s < 2; s++) b->held[s].how = NOTHING, b->held[s].live = 0;
    memset(b->stale, 0xff, sizeof b->stale);
}

void vkb_forget_pipelines(VkBinds *b) {
    for (uint32_t i = 0; i < b->cap; i++) free((void *)b->plans[i]);
    free(b->plans);
    b->plans = NULL, b->cap = b->n_plans = 0, b->plan = NULL;
}

const uint64_t *vkb_fragment_textures(const VkBinds *b) { return b->plan ? b->plan->fragment_tex : NULL; }

VkbCounts vkb_take_counts(VkBinds *b) {
    VkbCounts c = b->c;
    memset(&b->c, 0, sizeof b->c);
    return c;
}

// ---- plans

int vkb_storage_slot(const GfxShaderRes *r, int stage, int *uniform) {
    *uniform = 0;
    if (r->cbuf_slot) return -1;
    // Tables of 16 entries, 16 bytes each
    int byte = r->handle * 4, table = stage == NVN_STAGE_VS ? 0x110 : stage == NVN_STAGE_FS ? 0x510 : stage == NVN_STAGE_CS ? 0x310 : -1;
    if (stage == NVN_STAGE_CS && byte >= 0x210 && byte < 0x310) table = 0x210, *uniform = 1;
    if (table < 0 || byte < table || byte >= table + 256 || (byte - table) % 16) return *uniform = 0, -1;
    return (byte - table) / 16;
}

static int within(int slot, int n) { return slot >= 0 && slot < n; }

static void classify(VkbItem *it, const VkPipeBinding *b) {
    const GfxShaderRes *r = b->res;
    int uniform;
    it->when = VKB_KEPT;
    switch (b->kind) {
    case VK_PIPE_SUPPORT:
        it->kind = VKB_SUPPORT, it->when = VKB_EACH;
        break;
    case GFX_RES_UBO:
        it->kind = it->slot == 0 ? VKB_C0 : it->slot == 1 ? VKB_C1 : within(it->slot - 3, 18) ? VKB_UBO : VKB_ZEROS;
        if (it->kind == VKB_ZEROS) it->when = VKB_FIXED;
        else it->cell = (uint8_t)it->slot;
        break;
    case GFX_RES_SSBO:
        it->kind = VKB_STORAGE;
        it->slot = (int16_t)vkb_storage_slot(r, it->stage, &uniform);
        if (r->flags & 1) it->when = VKB_FIRST;
        else if (it->slot < 0) it->when = VKB_EACH;
        else it->cell = (uint8_t)(STORAGE + it->slot);
        break;
    case GFX_RES_TEX: case GFX_RES_IMG: {
        int img = b->kind == GFX_RES_IMG;
        it->kind = img ? VKB_IMAGE : VKB_TEXTURE;
        it->as = (uint64_t)r->type | (uint64_t)r->format << 16 | (uint64_t)(r->separate != 0) << 24;
        if (b->type == VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER || b->type == VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER)
            it->kind = VKB_TEXELS, it->when = VKB_FIXED;
        else if (!within(it->slot, img ? 32 : 128)) it->when = VKB_FIXED;
        else it->cell = (uint8_t)((img ? IMAGE : TEXTURE) + it->slot);
        break;
    }
    default: rt_fatal("vk: a binding of kind %d", (int)b->kind);
    }
}

static Plan *plan_new(const VkPipeInfo *info) {
    uint32_t n = 0;
    for (uint32_t i = 0; i < info->n_bindings; i++) n += info->bindings[i].count ? info->bindings[i].count : 1;
    if (n > MOST || info->n_bindings > MOST_BINDINGS) rt_fatal("vk: a pipeline with %u bindings and %u descriptors", info->n_bindings, n);
    Plan *p = calloc(1, sizeof *p + n * sizeof p->item[0]);
    if (!p) rt_fatal("vk: out of memory (descriptor plan)");
    p->info = info;
    int split = info->n_sets == 2;
    for (int written = 1; written >= 0; written--) {
        p->count[0] = p->count[1] = 0;
        for (uint32_t i = 0; i < info->n_bindings; i++) {
            const VkPipeBinding *b = &info->bindings[i];
            uint8_t set = split && b->set == 1;
            for (int k = 0; k < (b->count ? b->count : 1); k++) {
                VkbItem it = {.res = b->res, .set = set, .at = (uint16_t)p->count[set]++, .slot = (int16_t)(b->res ? b->res->slot + k : 0),
                              .stage = b->stage == GFX_STAGE_VS ? NVN_STAGE_VS : b->stage == GFX_STAGE_FS ? NVN_STAGE_FS : NVN_STAGE_CS};
                classify(&it, b);
                if ((it.when == VKB_FIRST) != written) continue;
                if (it.kind == VKB_TEXTURE || it.kind == VKB_TEXELS)
                    if (it.stage == NVN_STAGE_FS && within(it.slot, 128)) p->fragment_tex[it.slot >> 6] |= 1ull << (it.slot & 63);
                if (it.when == VKB_KEPT) {
                    // A cell has room for one descriptor of a draw, and there are cells for the two stages of draws only
                    uint64_t bit = 1ull << (it.cell & 63);
                    if (it.stage > NVN_STAGE_FS || p->reads[it.stage].w[it.cell >> 6] & bit) it.when = VKB_EACH;
                    else p->reads[it.stage].w[it.cell >> 6] |= bit;
                }
                p->each |= it.when == VKB_EACH && it.kind != VKB_SUPPORT;
                p->item[p->n++] = it;
            }
        }
        if (written) p->first = p->n;
    }
    return p;
}

static const Plan **plan_at(const Plan **t, uint32_t cap, const VkPipeInfo *info) {
    uint32_t i = (uint32_t)((uint64_t)(uintptr_t)info * 0x9E3779B97F4A7C15ull >> 32) & (cap - 1);
    while (t[i] && t[i]->info != info) i = (i + 1) & (cap - 1);
    return &t[i];
}

static const Plan *plan_of(VkBinds *b, const VkPipeInfo *info) {
    if (b->plan && b->plan->info == info) return b->plan;
    if (b->n_plans * 2 >= b->cap) {
        uint32_t cap = b->cap ? b->cap * 2 : 1024;
        const Plan **t = calloc(cap, sizeof *t);
        if (!t) rt_fatal("vk: out of memory (descriptor plans)");
        for (uint32_t i = 0; i < b->cap; i++)
            if (b->plans[i]) *plan_at(t, cap, b->plans[i]->info) = b->plans[i];
        free(b->plans);
        b->plans = t, b->cap = cap;
    }
    const Plan **at = plan_at(b->plans, b->cap, info);
    if (!*at) *at = plan_new(info), b->n_plans++;
    return *at;
}

// ---- sets

static void write_with(VkBinds *b, const VkPipeInfo *info, uint32_t set, const VkDescSlot *d, uint32_t *n) {
    int split = info->n_sets == 2;
    uint32_t at = 0;
    *n = 0;
    for (uint32_t i = 0; i < info->n_bindings; i++) {
        const VkPipeBinding *x = &info->bindings[i];
        if ((split && x->set == 1) != set) continue;
        uint32_t cnt = x->count ? x->count : 1;
        VkWriteDescriptorSet w = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = x->binding,
                                  .descriptorCount = cnt, .descriptorType = x->type};
        if (x->type == VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER || x->type == VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER) {
            for (uint32_t k = 0; k < cnt; k++) b->view[at + k] = d[at + k].view;
            w.pTexelBufferView = &b->view[at];
        } else if (x->kind == GFX_RES_TEX || x->kind == GFX_RES_IMG) {
            w.pImageInfo = &d[at].image;
        } else {
            w.pBufferInfo = &d[at].buffer;
        }
        b->w[(*n)++] = w;
        at += cnt;
    }
}

static void push(VkBinds *b, VkExec *ex, const VkPipeInfo *info, uint32_t set, const VkDescSlot *d, uint32_t n) {
    if (info->tpl[set]) {
        rec_push_tpl(vk_pipeline_push_tpl_fn(), ex->cb, info->tpl[set], info->layout, set, d, n * (uint32_t)sizeof *d);
    } else {
        uint32_t nw;
        write_with(b, info, set, d, &nw);
        rec_push(vk_pipeline_push_fn(), ex->cb, info->bind_point, info->layout, set, nw, b->w);
    }
    b->c.pushes++, ex->recorded++;
}

// The template write of a set nothing uses yet may be left to the recorder thread (TOTK_DESCWRITE).
static int write_later(void) {
    static int m = -1;
    if (m < 0) {
        const char *e = cfg_get("TOTK_DESCWRITE");
        m = e && !strcmp(e, "check") ? 3 : rt_knob("DESCWRITE", "0");
    }
    return m == 3 ? 3 : RT_KNOB_ON(m);
}

static VkDescriptorSet new_set(VkBinds *b, VkExec *ex, const VkPipeInfo *info, uint32_t set, const VkDescSlot *d, uint32_t n) {
    VkTransient *t = b->ops->transient(ex);
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet s = vkt_set(t, set ? info->set_layout1 : info->set_layout, 0, &pool);
    b->c.sets++;
    if (!n) return s;
    VkDevice dev = vk_ctx()->device;
    int later = info->tpl[set] ? write_later() : 0;
    if (later) {
        RecSetOwner own = {vkt_serial(t), vkt_fence(t), pool, later == 3};
        rec_set_tpl(vk_pipeline_update_tpl_fn(), ex->cb, dev, s, info->tpl[set], d, n * (uint32_t)sizeof *d, &own);
    } else if (info->tpl[set]) {
        vk_pipeline_update_tpl_fn()(dev, s, info->tpl[set], d);
    } else {
        uint32_t nw;
        write_with(b, info, set, d, &nw);
        for (uint32_t i = 0; i < nw; i++) b->w[i].dstSet = s;
        vkUpdateDescriptorSets(dev, nw, b->w, 0, NULL);
    }
    return s;
}

static void bind_set(VkExec *ex, const VkPipeInfo *info, uint32_t set, VkDescriptorSet s) {
    vkCmdBindDescriptorSets(ex->cb, info->bind_point, info->layout, set, 1, &s, 0, NULL);
    ex->recorded++;
}

static int equal(const VkDescSlot *a, const VkDescSlot *b, uint32_t n) {
    uint64_t diff = 0;
    for (uint32_t i = 0; i < n; i++) diff |= (a[i].w[0] ^ b[i].w[0]) | (a[i].w[1] ^ b[i].w[1]) | (a[i].w[2] ^ b[i].w[2]);
    return !diff;
}

// Brings set number `set` of the command buffer to now[set]. touched 0: that is what it was at the last draw.
static void settle(VkBinds *b, VkExec *ex, const Plan *p, uint32_t set, int touched) {
    const VkPipeInfo *info = p->info;
    Held *h = &b->held[set];
    const VkDescSlot *d = b->now[set];
    uint32_t n = p->count[set];
    if (!n) return;
    int pushes = set ? info->push1 : info->push;
    VkDescriptorSetLayout layout = set ? info->set_layout1 : info->set_layout;
    int same = h->how == (pushes ? PUSHED : SET) && h->layout == layout && (!touched || equal(h->d, d, n));
    if (same && h->live) return;
    if (pushes) push(b, ex, info, set, d, n);
    else {
        if (!same) h->set = new_set(b, ex, info, set, d, n);
        bind_set(ex, info, set, h->set);
    }
    if (!same) memcpy(h->d, d, n * sizeof *d);
    h->how = pushes ? PUSHED : SET, h->live = 1, h->layout = layout;
}

static void settle_all(VkBinds *b, VkExec *ex, const Plan *p, const int touched[2]) {
    const VkPipeInfo *info = p->info;
    uint32_t first = 0;
    if (!p->n) return;
    if (info->layout != b->layout) {
        b->layout = info->layout;
        b->held[0].live = b->held[1].live = 0;
        // The validation layer goes on using the pushed set of the layout before, though that set may lack bindings of
        // this one, and then crashes. Binding set 1 before the push makes it drop the old one.
        if (info->n_sets == 2 && vk_ctx()->validation) {
            first = 1;
            if (!p->count[1] && !info->push1) bind_set(ex, info, 1, new_set(b, ex, info, 1, NULL, 0)), b->held[1].how = NOTHING;
        }
    }
    settle(b, ex, p, first, touched[first]);
    settle(b, ex, p, !first, touched[!first]);
}

// ---- draws

static uint64_t is_stale(const VkBinds *b, const VkbItem *it) { return b->stale[it->stage].w[it->cell >> 6] >> (it->cell & 63) & 1; }

static void take_marks(VkBinds *b, const VkExec *ex) {
    const VkExecDirty *d = &ex->dirt;
    for (int st = 0; st < 2; st++) {
        uint64_t *w = b->stale[st].w;
        w[0] |= (uint64_t)d->ubo[st] << 3 | (uint64_t)d->ssbo[st] << STORAGE | (d->ssbo[st] ? C0_CELL : 0) | (d->prog ? C1_CELL : 0);
        w[1] |= d->img[st];
        w[2] |= d->tex[st][0], w[3] |= d->tex[st][1];
    }
}

// 1 when a group went stale
static int take_stamps(VkBinds *b, VkExec *ex) {
    VkbStamps now;
    b->ops->stamps(ex, &now);
    int tex = memcmp(now.tex, b->stamps.tex, sizeof now.tex) != 0, buf = memcmp(now.buf, b->stamps.buf, sizeof now.buf) != 0;
    if (!(tex | buf)) return 0;
    for (int st = 0; st < 2; st++) {
        uint64_t *w = b->stale[st].w;
        if (buf) w[0] |= ~C0_CELL;
        if (tex) w[1] = w[2] = w[3] = ~0ull;
    }
    b->stamps = now;
    return 1;
}

static int wanted_other(const Cell *c, const VkbItem *it, uint64_t alias) {
    return c->as != it->as || (it->kind == VKB_TEXTURE && it->stage == NVN_STAGE_FS && c->alias != alias);
}

static int put(VkBinds *b, const VkbItem *it, const VkDescSlot *d) {
    VkDescSlot *to = &b->now[it->set][it->at];
    if (equal(to, d, 1)) return 0;
    *to = *d;
    return 1;
}

static void check(VkBinds *b, VkExec *ex, const Plan *p, const uint64_t *made) {
    for (uint32_t i = 0; i < p->n; i++) {
        const VkbItem *it = &p->item[i];
        if (it->when != VKB_KEPT || is_stale(b, it) || made[i >> 6] >> (i & 63) & 1) continue;
        VkDescSlot d = {0};
        b->ops->make(ex, it, &d);
        b->c.checked++;
        if (equal(&d, &b->now[it->set][it->at], 1)) continue;
        VkbStamps now;
        b->ops->stamps(ex, &now);
        if (memcmp(&now, &b->stamps, sizeof now)) return;   // changed under the draw, by another thread: the next one sees it
        const uint64_t *w = b->now[it->set][it->at].w;
        if (b->c.wrong++ < 8)
            rt_log("vk: descriptor check: program %llu stage %d kind %d slot %d: kept %llx %llx %llx, new %llx %llx %llx",
                   (unsigned long long)ex->prog_serial, it->stage, it->kind, it->slot, (unsigned long long)w[0], (unsigned long long)w[1],
                   (unsigned long long)w[2], (unsigned long long)d.w[0], (unsigned long long)d.w[1], (unsigned long long)d.w[2]);
    }
}

void vkb_draw(VkBinds *b, VkExec *ex, const VkPipeInfo *info, uint32_t base_instance, uint64_t alias) {
    const Plan *p = plan_of(b, info);
    int same = p == b->plan, touched[2] = {!same, !same};
    uint64_t made[MOST / 64] = {0}, before = b->c.made;
    take_marks(b, ex);
    if (base_instance != b->base_instance) b->stale[0].w[0] |= C0_CELL, b->stale[1].w[0] |= C0_CELL;
    // In a chunk a handle may name another texture from one op to the next; the traffic census wants every use counted
    int keep = !ex->chunked && !vk_mem_counting ? b->keep : 0;
    if (!keep) memset(b->stale, 0xff, sizeof b->stale);
    for (uint32_t i = 0; i < p->first; i++) {
        VkDescSlot d = {0};
        b->ops->make(ex, &p->item[i], &d);
        touched[p->item[i].set] |= put(b, &p->item[i], &d);
        b->c.made++;
    }
    take_stamps(b, ex);
    int look = !same || alias != b->alias;
    // Making one descriptor may move the stamps others were made under (a texture's first use, a buffer's copy in video
    // memory): then they are made again. When the stamps never come to rest the cells are left stale for the next draw.
    for (int pass = 0; pass < PASSES; pass++) {
        uint64_t any = 0;
        for (int st = 0; st < 2; st++)
            for (int k = 0; k < 4; k++) any |= b->stale[st].w[k] & p->reads[st].w[k];
        if (pass && !any && !p->each) break;
        if (look || (any && b->ops->ahead))
            for (uint32_t i = p->first; i < p->n; i++) {
                const VkbItem *it = &p->item[i];
                if (it->when != VKB_KEPT || it->kind < VKB_TEXTURE) continue;
                if (look && wanted_other(&b->cell[it->stage][it->cell], it, alias)) b->stale[it->stage].w[it->cell >> 6] |= 1ull << (it->cell & 63);
                if (it->kind == VKB_TEXTURE && b->ops->ahead && is_stale(b, it)) b->ops->ahead(ex, it);
            }
        look = 0;
        int busy = 0;
        for (uint32_t i = p->first; i < p->n; i++) {
            const VkbItem *it = &p->item[i];
            Cell *c = it->when == VKB_KEPT ? &b->cell[it->stage][it->cell] : NULL;
            if (c && !is_stale(b, it)) {
                if (!same && !pass) b->now[it->set][it->at] = c->d;
                continue;
            }
            if (it->when == VKB_FIXED && (same || pass)) continue;
            VkDescSlot d = {0};
            int good = b->ops->make(ex, it, &d);
            touched[it->set] |= put(b, it, &d);
            made[i >> 6] |= 1ull << (i & 63), b->c.made++;
            busy = busy || it->kind != VKB_SUPPORT;
            if (c && good) {
                *c = (Cell){d, it->as, alias};
                b->stale[it->stage].w[it->cell >> 6] &= ~(1ull << (it->cell & 63));
            }
        }
        if (!busy || !take_stamps(b, ex)) break;
        b->c.again++;
    }
    b->plan = p, b->base_instance = base_instance, b->alias = alias;
    if (keep == 2) check(b, ex, p, made);
    uint64_t cmds = ex->recorded;
    settle_all(b, ex, p, touched);
    b->c.draws++, b->c.read += p->n;
    b->c.unchanged += b->c.made == before && ex->recorded == cmds;
}

void vkb_dispatch(VkBinds *b, VkExec *ex, const VkPipeInfo *info) {
    const Plan *p = plan_of(b, info);
    VkbStamps was, now;
    for (uint32_t i = 0, pass = 0; i <= p->n; i++) {
        if (i == p->first) b->ops->stamps(ex, &was);
        if (i == p->n) {        // as in a draw: again when the stamps moved meanwhile
            b->ops->stamps(ex, &now);
            if (!memcmp(&was, &now, sizeof now) || ++pass == PASSES) break;
            i = p->first, was = now;
            if (i == p->n) break;
        }
        VkDescSlot *d = &b->dispatch[p->item[i].set][p->item[i].at];
        *d = (VkDescSlot){0};
        b->ops->make(ex, &p->item[i], d);
    }
    for (uint32_t s = 0; s < 2; s++) {
        uint32_t n = p->count[s];
        if (!n) continue;
        if (s ? info->push1 : info->push) push(b, ex, info, s, b->dispatch[s], n);
        else bind_set(ex, info, s, new_set(b, ex, info, s, b->dispatch[s], n));
    }
}
