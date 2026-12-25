#include "vk_bufdesc.h"
#include <stdlib.h>
#include <string.h>
#include "cfg.h"
#include "coop_core.h"
#include "host.h"
#include "memx.h"
#include "vk_binds.h"
#include "vk_shader_sel.h"
#include "vk_transient.h"
#include "vk_ubupdate.h"
#include "vk_views.h"

enum { STAGES = 6, FIRST = 3, BLOCKS = 18 };        // the game's uniform slots: c3 to c20
enum { C0_GROUPS = 0x200 };                         // where c0 of a compute shader has the size of the dispatch

// The driver's bank of one stage, and what it was filled from.
typedef struct {
    int valid;
    uint32_t dispatch[3], base_instance;
    p_bind_buf storage[16], uniform[16];            // uniform: compute only
    VkBuffer buf;
    VkDeviceSize off;
} Bank;

// The copy of the block bound to a uniform slot, in the submission of this serial.
typedef struct { uint64_t of, serial; int32_t copy; } Slot;

struct VkbfTable {
    Bank bank[3];
    Slot slot[STAGES][BLOCKS];
    uint32_t dispatch[3], base_instance;
    // The submission's uniform binds with the copy vk_usnap.c made of each, walked along with the commands.
    struct { uint64_t fence; VkUsnapBinds list; uint32_t next; int in_step; } walk;
    uint64_t copies_used;
};

#define ONCE(...) do { static int32_t said; if (!__atomic_exchange_n(&said, 1, __ATOMIC_RELAXED)) rt_log(__VA_ARGS__); } while (0)

VkbfTable *vkbf_new(void) {
    VkbfTable *t = calloc(1, sizeof *t);
    if (!t) rt_fatal("vk: out of memory (buffer descriptors)");
    t->walk.fence = UINT64_MAX;
    return t;
}

void vkbf_forget(VkbfTable *t) {
    for (int i = 0; i < 3; i++) t->bank[i].valid = 0;
}

void vkbf_flush_counts(VkbfTable *t) { vk_usnap_hits_add(t->copies_used), t->copies_used = 0; }

void vkbf_call(VkbfTable *t, const uint32_t dispatch[3], uint32_t base_instance) {
    if (dispatch) memcpy(t->dispatch, dispatch, sizeof t->dispatch);
    t->base_instance = base_instance;
}

const VkbfLimits *vkbf_limits(void) {
    static VkbfLimits l;
    static int read;
    if (!__atomic_load_n(&read, __ATOMIC_ACQUIRE)) {
        const VkPhysicalDeviceLimits *d = &vk_ctx()->props.limits;
        l = (VkbfLimits){d->maxUniformBufferRange, d->minUniformBufferOffsetAlignment, d->maxStorageBufferRange, d->minStorageBufferOffsetAlignment};
        __atomic_store_n(&read, 1, __ATOMIC_RELEASE);
    }
    return &l;
}

// ---- memory

typedef struct { int use, written; uint64_t max, align; } How;

// [addr, addr+size), size 0: to the end of what is there. 0: no GPU memory, or none a descriptor can name.
static int range(VkExec *ex, uint64_t addr, uint64_t size, How how, VkDescriptorBufferInfo *out, int *lasting) {
    VkMemSpan s;
    if (!addr || !vk_mem_resolve(addr, 1, &s)) return 0;
    uint64_t n = size && size < s.avail ? size : s.avail;
    if (n > how.max) n = how.max;
    if (!n) return 0;
    if (!how.written && vkub_bind(ex, addr, n, how.align, out)) return vk_mem_count(VK_MCLS_SCRATCH, how.use, n), 1;
    if (s.offset % how.align) {
        if (s.alloc) return 0;      // only the GPU has the bytes
        VkBuffer buf;
        VkDeviceSize off;
        MX_CPY(vkt_alloc(vk_exec_transient(ex), n, &buf, &off), (const void *)(uintptr_t)addr, n);
        vk_mem_count(s.cls, VK_MUSE_CPU_READ, n), vk_mem_count(VK_MCLS_SCRATCH, how.use, n);
        *out = (VkDescriptorBufferInfo){buf, off, n}, *lasting = 0;
        return 1;
    }
    VK_MEM_USE(s, n);
    VK_AHEAD_READ(s, addr, n, how.use);
    if (how.written) {
        vkub_before_write(ex, addr, n);
        vk_mem_gpu_wrote_shader(&s, n);
        vk_usnap_drop_at(addr, n, ex->chunked ? ex->drop_n : 0);
        vk_exec_ub_foreign(ex, addr, n);
    }
    vk_mem_count(s.cls, how.use, n);
    VK_MEM_BOUND(s);
    *out = (VkDescriptorBufferInfo){s.buffer, s.offset, n};
    return 1;
}

static VkDescriptorBufferInfo zeros(uint64_t max) {
    return (VkDescriptorBufferInfo){vkv_nothing.buf, 0, max < VKV_ZEROS ? max : VKV_ZEROS};
}

// ---- c0

static void table(uint8_t *at, const p_bind_buf b[16]) {
    for (int i = 0; i < 16; i++, at += 16) {
        uint32_t size = (uint32_t)b[i].size;
        memcpy(at, &b[i].addr, 8), memcpy(at + 8, &size, 4);
    }
}

// What the game's compiled shaders find in the driver's constant bank, by stage: a table of 16 storage buffers, each a
// 64-bit address, a 32-bit size and 4 unused bytes; for compute also the size of the dispatch and such a table of the
// uniform buffers; for the others the largest point size of the hardware and the draw's base instance.
void vk_c0_fill(uint8_t bank[VK_C0_BYTES], int stage, const p_bind_buf ssbo[16], const p_bind_buf ubo[16],
                const uint32_t dispatch[3], uint32_t base_instance) {
    static const float largest_point = 2047;
    memset(bank, 0, VK_C0_BYTES);
    switch (stage) {
    case NVN_STAGE_CS:
        memcpy(bank + C0_GROUPS, dispatch, 12), table(bank + 0x210, ubo), table(bank + 0x310, ssbo);
        break;
    case NVN_STAGE_VS: case NVN_STAGE_FS:
        table(bank + (stage == NVN_STAGE_VS ? 0x110 : 0x510), ssbo);
        memcpy(bank + 0x610, &largest_point, 4), memcpy(bank + 0x644, &base_instance, 4);
        break;
    default: break;
    }
}

static VkDescriptorBufferInfo driver_bank(VkbfTable *t, VkExec *ex, int stage) {
    int compute = stage == NVN_STAGE_CS;
    Bank *b = &t->bank[compute ? 2 : stage == NVN_STAGE_FS];
    if (!b->valid || MX_NE(b->storage, ex->ssbo[stage], sizeof b->storage) || (!compute && b->base_instance != t->base_instance) ||
        (compute && (MX_NE(b->uniform, ex->ubo[stage], sizeof b->uniform) || memcmp(b->dispatch, t->dispatch, 12)))) {
        MX_CPY(b->storage, ex->ssbo[stage], sizeof b->storage), b->base_instance = t->base_instance;
        if (compute) MX_CPY(b->uniform, ex->ubo[stage], sizeof b->uniform), memcpy(b->dispatch, t->dispatch, 12);
        uint8_t bytes[VK_C0_BYTES];
        vk_c0_fill(bytes, stage, b->storage, b->uniform, b->dispatch, b->base_instance);
        MX_CPY(vkt_alloc(vk_exec_transient(ex), VK_C0_BYTES, &b->buf, &b->off), bytes, VK_C0_BYTES);
        b->valid = 1;
    }
    return (VkDescriptorBufferInfo){b->buf, b->off, VK_C0_BYTES};
}

int vkbf_take_groups(VkbfTable *t, VkBuffer *buf, VkDeviceSize *off) {
    Bank *b = &t->bank[2];
    int had = b->valid;
    b->valid = 0, *buf = b->buf, *off = b->off + C0_GROUPS;
    return had;
}

static int has_driver_bank(void) {
    static int on = -1;
    if (on < 0) on = cfg_bool("TOTK_FIX_C0");
    return on;
}

// ---- uniform blocks

void vkbf_bound(VkbfTable *t, VkExec *ex, const p_bind_buf *b) {
    typeof(t->walk) *w = &t->walk;
    if (ex->chunked) return;
    if (w->fence != ex->fence) w->in_step = vk_usnap_binds(&w->list), w->fence = ex->fence, w->next = 0;
    if (!w->in_step) return;
    uint32_t i = w->next++;
    if (i >= w->list.n || w->list.addr[i] != b->addr) {
        w->in_step = 0;
        ONCE("vk: uniform bind %u of submission %llu is not the one that was copied: the rest is looked up (logged once)", i, (unsigned long long)ex->fence);
    } else if (b->stage >= 0 && b->stage < STAGES && b->index >= 0 && b->index < BLOCKS) {
        Slot *s = &t->slot[b->stage][b->index];
        s->of = b->addr, s->serial = w->list.serial, s->copy = w->list.reg[i];
    }
}

// The block as it was at the submit. There is none if the GPU has written there since, updates included (vk_usnap_drop).
static int copied(VkbfTable *t, VkExec *ex, const Slot *s, const p_bind_buf *b, uint64_t n, uint64_t align, VkDescriptorBufferInfo *out) {
    int known = !ex->chunked && t->walk.fence == ex->fence && t->walk.in_step && s->serial == t->walk.list.serial && s->of == b->addr;
    if (known && t->walk.list.mode == 1) return vk_usnap_find_reg(s->copy, b->addr, n, UINT32_MAX, align, out, &t->copies_used);
    int found = vk_usnap_find(b->addr, n, ex->chunked ? ex->drop_n : UINT32_MAX, align, out, &t->copies_used);
    if (known && t->walk.list.mode == 3) {
        static int logged;
        VkDescriptorBufferInfo by_list;
        int same = vk_usnap_peek_reg(s->copy, b->addr, n, UINT32_MAX, align, &by_list) == found &&
                   (!found || (by_list.buffer == out->buffer && by_list.offset == out->offset && by_list.range == out->range));
        if (!same && logged++ < 8) rt_log("usnap binds check: the uniform block at %#llx, %#llx bytes, has another copy", (unsigned long long)b->addr, (unsigned long long)n);
    }
    return found;
}

static int block(VkbfTable *t, VkExec *ex, int stage, int i, How how, VkDescriptorBufferInfo *out, int *lasting) {
    const p_bind_buf *b = &ex->ubo[stage][i];
    uint64_t n = b->size < how.max ? b->size : how.max;
    if (n && copied(t, ex, &t->slot[stage][i], b, n, how.align, out)) return vk_mem_count(VK_MCLS_SCRATCH, how.use, n), 1;
    return range(ex, b->addr, b->size, how, out, lasting);
}

VkDescriptorBufferInfo vkbf_uniform(VkbfTable *t, VkExec *ex, int stage, int slot, int *lasting) {
    const VkbfLimits *l = vkbf_limits();
    const How how = {VK_MUSE_UBO, 0, l->uniform_max, l->uniform_align};
    VkDescriptorBufferInfo out;
    const uint8_t *code;
    uint32_t len, constants;
    *lasting = 1;
    if (!slot && has_driver_bank()) return driver_bank(t, ex, stage);
    if (slot == 1 && ex->prog && vks_code(ex, stage, &code, &len, &constants) && constants < len &&
        range(ex, (uint64_t)(uintptr_t)code + constants, len - constants, how, &out, lasting)) return out;
    if (slot >= FIRST && slot < FIRST + BLOCKS && block(t, ex, stage, slot - FIRST, how, &out, lasting)) return out;
    return zeros(l->uniform_max);
}

// ---- storage buffers

// A shader finds a storage buffer's address in c0 or in one of the game's own blocks. The terrain of the Depths does
// the latter for its vertices, about 500 draws a frame, and rewrites the address before every draw.
// addr 0: nothing there. Returns 0 when the address is somewhere else.
typedef struct { uint64_t addr, size; int uniform; } Named;
static int named(const VkExec *ex, int stage, const GfxShaderRes *r, Named *out) {
    int uniform, slot = vkb_storage_slot(r, stage, &uniform), i = r->cbuf_slot - FIRST;
    *out = (Named){0};
    if (slot >= 0 && slot < 16) {
        const p_bind_buf *b = uniform ? &ex->ubo[stage][slot] : &ex->ssbo[stage][slot];
        *out = (Named){b->addr, b->size, uniform};
    } else if (i >= 0 && i < BLOCKS) {
        const p_bind_buf *b = &ex->ubo[stage][i];
        uint64_t at = b->addr + (uint64_t)r->handle * 4;
        VkMemSpan s;
        if (!b->addr || (uint64_t)r->handle * 4 + 8 > b->size) return 1;
        if (!vk_exec_upd_read(ex, at, &out->addr, 8) && vk_mem_resolve(at, 8, &s)) memcpy(&out->addr, (const void *)(uintptr_t)at, 8);
    } else {
        return 0;
    }
    // On a device with a coarse alignment shaders count from the address rounded down to it (vk_caps.c).
    uint64_t lead = vk_caps.sbuf_align ? out->addr & (vk_caps.sbuf_align - 1) : 0;
    out->addr -= lead, out->size += out->size ? lead : 0;
    return 1;
}

VkDescriptorBufferInfo vkbf_storage(VkbfTable *t, VkExec *ex, int stage, const GfxShaderRes *r, int written, int *lasting) {
    (void)t;
    const VkbfLimits *l = vkbf_limits();
    VkDescriptorBufferInfo out;
    Named b;
    *lasting = 1;
    if (!named(ex, stage, r, &b)) {
        ONCE("vk: a storage buffer whose address is in c%d at %#x (stage %d) reads zeros (logged once)", r->cbuf_slot, r->handle * 4, stage);
    } else if (range(ex, b.addr, b.size, (How){b.uniform ? VK_MUSE_UBO : VK_MUSE_SSBO, written, l->storage_max, l->storage_align}, &out, lasting)) {
        if (written) vkt_written(vk_exec_transient(ex), b.addr, out.range);
        return out;
    } else if (b.addr) {
        ONCE("vk: the storage buffer at %#llx is no GPU memory or not aligned and reads zeros (logged once)", (unsigned long long)b.addr);
    }
    return zeros(l->storage_max);
}

// For the scan of a chunked submission: the ranges the shaders of the draw or dispatch may write, -1 if it cannot tell.
int vk_exec_draw_writes(const VkExec *ex, int dispatch, uint64_t (*out)[2], int max) {
    int n = 0, stage[2] = {dispatch ? NVN_STAGE_CS : NVN_STAGE_VS, NVN_STAGE_FS};
    if (!ex->prog) return 0;
    for (int i = 0; i < 2 - dispatch; i++) {
        const GfxShader *sh;
        const GfxShaderRes *r;
        if (!vks_known(ex->prog_serial, stage[i], &sh)) return -1;
        for (int left = sh ? gfx_shader_resources(sh, GFX_RES_SSBO, &r) : 0; left--; r++) {
            Named b;
            VkMemSpan s;
            if (!(r->flags & 1) || !named(ex, stage[i], r, &b) || !b.addr || !vk_mem_resolve(b.addr, 1, &s)) continue;
            uint64_t size = b.size && b.size < s.avail ? b.size : s.avail, most = vkbf_limits()->storage_max;
            if (!size) continue;
            if (n == max) return -1;
            out[n][0] = b.addr, out[n++][1] = size < most ? size : most;
        }
    }
    return n;
}
