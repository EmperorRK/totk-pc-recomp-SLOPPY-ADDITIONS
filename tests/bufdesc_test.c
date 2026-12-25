// Runs runtime/vk_bufdesc.c, vk_ubupdate.c and vk_uboverlay.c without a device. Commands take effect as they are recorded,
// on bytes, and every buffer a shader is given must hold what the game's commands up to there have put in memory. A copy
// over bytes that a draw reads, or a draw on bytes a copy writes, needs a barrier in between.
// ARG: 0 as it ships, 1 no list of copied blocks, 2 the list with its own check, 3 updates copied at once.
// Compile with a runtime file's flags: clang <flags> tests/bufdesc_test.c runtime/vk_bufdesc.c runtime/vk_ubupdate.c runtime/vk_uboverlay.c -o t
#include "vk_bufdesc.h"
#include "coop_core.h"
#include "host.h"
#include "platform/platform.h"
#include "vk_binds.h"
#include "vk_shader_sel.h"
#include "vk_transient.h"
#include "vk_ubupdate.h"
#include "vk_views.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { printf("line %d, step %d: %s\n", __LINE__, step, #c); fflush(stdout); _Exit(1); } } while (0)
enum { STEPS = 1000000, SIZE = 64 << 10, DEEP = 56 << 10, SCRATCH = 32 << 20, PART = 4096, MOST = 2048, PLAN = 400 };
static int step, mode;

static uint64_t x = 88172645463325252ull;
static uint32_t rnd(uint32_t n) { x ^= x << 13, x ^= x >> 7, x ^= x << 17; return (uint32_t)(x >> 24) % n; }

void rt_fatal(const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); puts(" (fatal)"); fflush(stdout); _Exit(2); }
static char said[1000];
void rt_log(const char *f, ...) { va_list a; va_start(a, f); vsnprintf(said, sizeof said, f, a); if (strstr(said, "check:") || strstr(said, "never copied")) puts(said), fflush(stdout), _Exit(1); }
int cfg_bool(const char *n) { return !strcmp(n, "TOTK_FIX_C0"); }
int rt_knob(const char *n, const char *d) { (void)d; return strcmp(n, "UB_OVERLAY") ? 1 : mode != 3; }
int rt_ab(void) { return 0; }
int vk_memx_mode = 1;
void vk_memx_bad(const char *f, int l, size_t n) { (void)f, (void)l, (void)n; }
static VkCtx ctx;
VkCtx *vk_ctx(void) { return &ctx; }
VkCaps vk_caps;

// ---- memory: what the game's commands make of it, what the device has, what it was at the submit
static _Alignas(4096) uint8_t real[SIZE], truth[SIZE], before[SIZE], zero[VKV_ZEROS];
static uint8_t *scratch;
static uint64_t used, serial = 1, usnap_gen = 1, drops;
static uint8_t part_copied[SIZE / PART], foreign[SIZE];
static uint32_t read_at[SIZE], written_at[SIZE], reads_done = 1, writes_done = 1, copies_done = 1, copied_at[SIZE], put_off_at[SIZE];
#define BASE ((uint64_t)(uintptr_t)real)
enum { REAL = 1, SCRATCH_BUF, BEFORE, NOTHING };

VkTransient *vk_exec_transient(VkExec *ex) { (void)ex; return (VkTransient *)&serial; }
uint64_t vkt_serial(const VkTransient *t) { (void)t; return serial; }
uint8_t *vkt_alloc(VkTransient *t, uint64_t n, VkBuffer *b, VkDeviceSize *o) { (void)t; CHECK(used + n <= SCRATCH); *b = (VkBuffer)SCRATCH_BUF, *o = used, used += (n + 255) & ~255ull; return scratch + *o; }
static uint64_t told_lo, told_n;
void vkt_written(VkTransient *t, uint64_t a, uint64_t n) { (void)t; told_lo = a, told_n = n; }
int vk_mem_resolve(uint64_t a, uint64_t n, VkMemSpan *s) {
    if (a < BASE || a + n > BASE + SIZE) return 0;
    uint64_t at = a - BASE, end = at < DEEP ? DEEP : SIZE;
    if (at + n > end) return 0;
    *s = (VkMemSpan){.buffer = (VkBuffer)REAL, .offset = at, .avail = end - at, .alloc = at < DEEP ? NULL : (VmaAllocation)1};
    return 1;
}
uint64_t vk_mem_gen(void) { return 1; }
int vk_mirror_on, vk_ahead_on, vk_mem_counting, vk_mem_census_on;
void vk_mem_use(VkMemSpan *s, uint64_t n) { (void)s, (void)n; }
void vk_mem_pick(VkMemSpan *s, uint64_t n) { (void)s, (void)n; }
void vk_ahead_span(const VkMemSpan *s, uint64_t a, uint64_t n, int u) { (void)s, (void)a, (void)n, (void)u; }
void vk_mem_count_add(int c, int u, uint64_t n) { (void)c, (void)u, (void)n; }
void vk_mem_bound_note(void *p) { (void)p; }
static uint64_t gpu_wrote;
void vk_mem_gpu_wrote(const VkMemSpan *s, uint64_t n) { (void)s; gpu_wrote = n; }
void vk_mem_gpu_wrote_shader(const VkMemSpan *s, uint64_t n) { (void)s; gpu_wrote = n; }

// The copies of uniform blocks made at the submit, by part of memory
static VkExec *ex;
static int part_of(uint64_t a, uint64_t n) {
    if (a < BASE || a + n > BASE + SIZE) return -1;
    int p = (int)((a - BASE) / PART);
    return part_copied[p] && (int)((a - BASE + n - 1) / PART) == p ? p : -1;
}
void vk_usnap_drop(uint64_t a, uint64_t n) { for (uint64_t p = (a - BASE) / PART; p <= (a - BASE + n - 1) / PART; p++) usnap_gen += part_copied[p], part_copied[p] = 0; drops++; }
void vk_usnap_drop_at(uint64_t a, uint64_t n, uint32_t at) { CHECK(at == (ex->chunked ? ex->drop_n : 0)); vk_usnap_drop(a, n); }
const uint8_t *vk_usnap_bytes(uint64_t a, uint64_t n) { return part_of(a, n) >= 0 ? before + (a - BASE) : NULL; }
uint64_t vk_usnap_gen(void) { return usnap_gen; }
static int find(uint64_t a, uint64_t n, uint64_t align, VkDescriptorBufferInfo *o) {
    if (part_of(a, n) < 0 || (a - BASE) % align) return 0;
    *o = (VkDescriptorBufferInfo){(VkBuffer)BEFORE, a - BASE, n};
    return 1;
}
int vk_usnap_find(uint64_t a, uint64_t n, uint64_t at, uint64_t align, VkDescriptorBufferInfo *o, uint64_t *h) { CHECK(at == (ex->chunked ? ex->drop_n : UINT32_MAX)); int f = find(a, n, align, o); *h += (uint64_t)f; return f; }
static int by_list;
static int32_t reg_of(uint64_t a);
int vk_usnap_find_reg(int32_t r, uint64_t a, uint64_t n, uint64_t at, uint64_t align, VkDescriptorBufferInfo *o, uint64_t *h) {
    CHECK(mode != 1 && mode != 2 && at == UINT32_MAX && r == reg_of(a) && !ex->chunked);
    by_list++, *h += 1;
    return find(a, n, align, o);
}
int vk_usnap_peek_reg(int32_t r, uint64_t a, uint64_t n, uint64_t at, uint64_t align, VkDescriptorBufferInfo *o) { (void)at; CHECK(r == reg_of(a)); return find(a, n, align, o); }
static uint64_t hits;
void vk_usnap_hits_add(uint64_t n) { hits += n; }
static uint64_t plan_addr[PLAN];
static int32_t plan_reg[PLAN];
static uint64_t plan_serial = 1;
int vk_usnap_binds(VkUsnapBinds *b) { *b = (VkUsnapBinds){plan_addr, plan_reg, PLAN, mode == 1 ? 0 : mode == 2 ? 3 : 1, plan_serial}; return mode != 1; }

static int32_t reg_of(uint64_t a) { return (int32_t)((a - BASE) / PART * 8 + plan_serial % 7); }     // numbered anew every time

// ---- commands
static void full_barrier(void) { reads_done++, writes_done++, copies_done++; }
void vk_exec_barrier(VkExec *e) { e->in_pass = 0, vk_exec_ub_flush(e), full_barrier(); }
void vk_exec_pass_begin(VkExec *e) { e->in_pass = 1; }
void vkCmdPipelineBarrier2(VkCommandBuffer c, const VkDependencyInfo *d) {
    (void)c;
    const VkMemoryBarrier2 *b = d->pMemoryBarriers;
    CHECK(d->memoryBarrierCount == 1 && !ex->in_pass && b->dstStageMask == VK_PIPELINE_STAGE_2_COPY_BIT && b->dstAccessMask == VK_ACCESS_2_TRANSFER_WRITE_BIT);
    CHECK(b->srcStageMask == VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT && b->srcAccessMask & VK_ACCESS_2_MEMORY_WRITE_BIT);
    reads_done++, copies_done++;
}
static int cmd_copies;
void vkCmdCopyBuffer(VkCommandBuffer c, VkBuffer from, VkBuffer to, uint32_t n, const VkBufferCopy *r) {
    (void)c;
    CHECK(n == 1 && from == (VkBuffer)SCRATCH_BUF && to == (VkBuffer)REAL && !ex->in_pass && r->dstOffset + r->size <= SIZE && r->srcOffset + r->size <= used);
    for (uint64_t i = r->dstOffset; i < r->dstOffset + r->size; i++) {
        CHECK(read_at[i] != reads_done && copied_at[i] != copies_done);
        copied_at[i] = copies_done, written_at[i] = writes_done;
    }
    memcpy(real + r->dstOffset, scratch + r->srcOffset, r->size), cmd_copies++;
}

// ---- shaders
int vkb_storage_slot(const GfxShaderRes *r, int stage, int *uniform) { *uniform = 0; if (r->cbuf_slot) return -1; *uniform = stage == NVN_STAGE_CS && r->flags & 128; return r->handle; }
static uint32_t constants;
int vks_code(const VkExec *e, int st, const uint8_t **code, uint32_t *len, uint32_t *c1) { (void)e, (void)st; *code = real + 256, *len = 1024, *c1 = constants; return 1; }
static GfxShaderRes shader_res[4];
int vks_known(uint64_t s, int st, const GfxShader **sh) { (void)s; *sh = (const GfxShader *)(uintptr_t)(1 + (st == NVN_STAGE_FS)); return 1; }
int gfx_shader_resources(const GfxShader *s, int kind, const GfxShaderRes **r) { CHECK(kind == GFX_RES_SSBO); *r = shader_res + 2 * ((uintptr_t)s - 1); return 2; }
VkvNothing vkv_nothing = {.buf = (VkBuffer)NOTHING};

static const uint8_t *bytes_of(const VkDescriptorBufferInfo *d) {
    uint8_t *b = d->buffer == (VkBuffer)REAL ? real : d->buffer == (VkBuffer)SCRATCH_BUF ? scratch : d->buffer == (VkBuffer)BEFORE ? before : zero;
    CHECK(d->range && d->offset + d->range <= (b == scratch ? used : b == zero ? sizeof zero : SIZE));
    return b + d->offset;
}
// The shader reads the buffer: is it [at, at+n) of the game's memory? What another GPU write put there may be missing in one
// case only: beside an update that is put off and did not touch it (vk_ubupdate.c counts these as mixed).
static int mixed;
static void shader_reads(const VkDescriptorBufferInfo *d, uint64_t at, uint64_t n, uint64_t align) {
    const uint8_t *b = bytes_of(d);
    CHECK(d->range == n && d->offset % align == 0);
    if (d->buffer == (VkBuffer)REAL) {
        CHECK(d->offset == at);
        for (uint64_t i = at; i < at + n; i++) { CHECK(written_at[i] != writes_done); read_at[i] = reads_done; }
    }
    if (!memcmp(b, truth + at, n)) return;
    int beside = 0;
    for (uint64_t i = at; i < at + n; i++) beside |= put_off_at[i] == writes_done;
    CHECK(beside);
    for (uint64_t i = 0; i < n; i++) CHECK(b[i] == truth[at + i] || (d->buffer != (VkBuffer)REAL && foreign[at + i]));
    mixed++;
}

static uint64_t some_addr(void) { return BASE + (rnd(3) ? rnd(24) * 256 : rnd(12) ? rnd(SIZE / 256) * 256 : rnd(SIZE)); }
static p_bind_buf some_buffer(int stage, int index) {
    p_bind_buf b = {stage, index, some_addr(), rnd(9) ? 16 + rnd(120) * 16 : rnd(5000)};
    if (!rnd(40)) b.addr = rnd(2) ? 0 : 0x1000;
    return b;
}

int main(int argc, char **argv) {
    mode = argc > 1 ? atoi(argv[1]) : 0;
    static const int stages[] = {NVN_STAGE_VS, NVN_STAGE_FS, NVN_STAGE_CS};
    ctx.props.limits = (VkPhysicalDeviceLimits){.maxUniformBufferRange = MOST, .minUniformBufferOffsetAlignment = 64, .maxStorageBufferRange = 8192, .minStorageBufferOffsetAlignment = 16};
    vk_caps.sbuf_align = 16;
    scratch = malloc(SCRATCH), ex = calloc(1, sizeof *ex);
    VkbfTable *t = vkbf_new();
    static uint8_t payload[4 << 20];
    static VkExecUpd chunk_list[20000];
    static p_bind_buf plan[PLAN];
    struct { VkDescriptorBufferInfo d; uint64_t fence, ub, us; p_bind_buf b; int slot; } last = {0};
    uint32_t used_payload = 0, planned = 0;
    int stored = 0, banks = 0, again = 0, zeros = 0, unaligned = 0, pointers = 0, chunks = 0;
    ex->prog = (const prog_t *)1, ex->fence = 1;
    for (int i = 0; i < SIZE; i++) real[i] = truth[i] = (uint8_t)rnd(256);
    for (step = 0; step < STEPS; step++) {
        uint32_t k = rnd(1000);
        if (k < 3 || !step || used > SCRATCH / 2 || used_payload > sizeof payload - 8192) {     // the next submission
            vk_exec_barrier(ex);
            CHECK(!vk_exec_ub_pending(ex) && !memcmp(real, truth, SIZE));
            ex->fence++, serial++, used = 0, used_payload = 0, plan_serial++, planned = 0, ex->upd_n = 0, ex->upd = chunk_list;
            ex->chunked = !rnd(4), ex->drop_n = rnd(100), chunks += ex->chunked;
            for (int i = 0; i < 300; i++) { uint32_t a = rnd(SIZE); real[a] = truth[a] = (uint8_t)rnd(256); }     // the game's CPU
            memcpy(before, real, SIZE), memset(foreign, 0, SIZE);
            int copies = rnd(4) != 0;
            for (int i = 0; i < SIZE / PART; i++) usnap_gen += (uint64_t)copies, part_copied[i] = copies && rnd(3);
            for (int i = 0; i < PLAN; i++) plan[i] = some_buffer(stages[rnd(3)], (int)rnd(18)), plan_addr[i] = plan[i].addr, plan_reg[i] = reg_of(plan[i].addr);
            vkbf_forget(t), vkbf_flush_counts(t);
            continue;
        }
        int st = stages[rnd(3)];
        if (k < 150) {
            p_bind_buf b = planned < PLAN && rnd(200) ? plan[planned] : some_buffer(st, (int)rnd(18));
            planned++;
            ex->ubo[b.stage][b.index] = b;
            vkbf_bound(t, ex, &b);
        } else if (k < 170) {
            int i = (int)rnd(16);
            ex->ssbo[st][i] = some_buffer(st, i);
            if (!rnd(8)) memcpy(ex->ssbo[NVN_STAGE_FS], ex->ssbo[NVN_STAGE_VS], sizeof ex->ssbo[0]);
        } else if (k < 200) {
            if (rnd(5)) ex->in_pass = 1;
            else vk_exec_barrier(ex);
        } else if (k < 300) {       // an update, often of the place a storage buffer's address is read from
            p_update_ub *u = (p_update_ub *)(payload + used_payload);
            u->dst = rnd(6) ? BASE + rnd(24 * 16) * 16 : some_addr(), u->size = rnd(8) ? 16 * (1 + rnd(8)) : rnd(700);
            if (!rnd(8)) u->dst += 4 * rnd(4);
            if (!rnd(60)) u->dst = 0x500;
            int there = u->dst >= BASE && u->dst + u->size <= BASE + SIZE && (u->dst - BASE >= DEEP || u->dst + u->size <= BASE + DEEP);
            for (uint32_t i = 0; i < u->size; i++) u->data[i] = (uint8_t)rnd(256);
            if (u->size >= 16) { uint64_t p = some_addr(); memcpy(u->data + 8, &p, 8); }
            used_payload += (uint32_t)((sizeof *u + u->size + 15) & ~15ull);
            if (ex->chunked && there && u->size) chunk_list[ex->upd_n] = (VkExecUpd){u->dst, u->dst + u->size, u->data};
            uint32_t n0 = ex->upd_n;
            gpu_wrote = told_n = 0;
            vkub_update(ex, u);
            CHECK(ex->upd_n - n0 == (ex->chunked && there && u->size));
            if (ex->chunked && there && u->size) vk_usnap_drop(u->dst, u->size);    // the scan's part
            if (!there || !u->size) { CHECK(!gpu_wrote); continue; }
            CHECK(gpu_wrote == u->size && told_lo == u->dst && told_n == u->size);
            int over = !!memchr(foreign + (u->dst - BASE), 1, u->size);
            for (uint64_t i = u->dst - BASE; i < u->dst - BASE + u->size; i++) put_off_at[i] = over ? 0 : writes_done;
            memcpy(truth + (u->dst - BASE), u->data, u->size), memset(foreign + (u->dst - BASE), 0, u->size);
            if (!vk_exec_ub_pending(ex)) full_barrier();        // the barrier the game sets after it
        } else if (k < 310) {       // another GPU write: a copy of the game's
            uint64_t a = rnd(SIZE - 600), n = 1 + rnd(500);
            vk_exec_barrier(ex), vk_exec_ub_foreign(ex, BASE + a, n), vk_usnap_drop(BASE + a, n);
            for (uint64_t i = a; i < a + n; i++) real[i] = truth[i] = (uint8_t)rnd(256), foreign[i] = 1;
        } else if (k < 360) {       // the driver's constants
            uint32_t groups[3] = {rnd(4), rnd(4), rnd(4)}, base = rnd(3);
            int cs = st == NVN_STAGE_CS, lasting = 0;
            vkbf_call(t, cs ? groups : NULL, base);
            VkDescriptorBufferInfo d = vkbf_uniform(t, ex, st, 0, &lasting);
            const uint8_t *b = bytes_of(&d);
            CHECK(lasting && d.range == VK_C0_BYTES);
            banks++;
            for (uint32_t at = 0; at < VK_C0_BYTES; at += 4) {
                uint32_t want = 0, got, tab = st == NVN_STAGE_VS ? 0x110 : cs ? 0x310 : 0x510;
                const p_bind_buf *w = at >= tab && at < tab + 256 ? &ex->ssbo[st][(at - tab) / 16] : cs && at >= 0x210 && at < 0x310 ? &ex->ubo[st][(at - 0x210) / 16] : NULL;
                if (w) want = at % 16 == 0 ? (uint32_t)w->addr : at % 16 == 4 ? (uint32_t)(w->addr >> 32) : at % 16 == 8 ? (uint32_t)w->size : 0;
                if (cs && at >= 0x200 && at < 0x20c) want = groups[(at - 0x200) / 4];
                if (!cs && at == 0x610) want = 0x44ffe000;
                if (!cs && at == 0x644) want = base;
                memcpy(&got, b + at, 4);
                CHECK(got == want);
            }
            VkBuffer buf;
            VkDeviceSize off;
            if (!rnd(4)) {
                int had = vkbf_take_groups(t, &buf, &off);
                if (cs) CHECK(had && buf == d.buffer && off == d.offset + 0x200);
                CHECK(!vkbf_take_groups(t, &buf, &off));
                memset(scratch + (had ? off : 0), 0xcc, had ? 12 : 0);     // the GPU writes it: nobody may get this bank again
            }
        } else if (k < 760) {       // a uniform block
            int slot = rnd(3) ? 3 + (int)rnd(18) : rnd(9) ? 1 : (int)rnd(24), lasting = 9, i = slot - 3;
            constants = rnd(3) ? 512 : 1024;
            if (!slot) continue;
            // the last one again, if nothing it hangs on has moved
            if (last.fence == ex->fence && last.ub == vkub_gen() && last.us == usnap_gen && !memcmp(&last.b, &ex->ubo[last.b.stage][last.slot - 3], sizeof last.b))
                shader_reads(&last.d, last.b.addr - BASE, last.d.range, 1), again++;
            VkDescriptorBufferInfo d = vkbf_uniform(t, ex, st, slot, &lasting);
            CHECK(lasting == 0 || lasting == 1);
            uint64_t a = 0, n = 0, end;
            if (i >= 0 && i < 18) a = ex->ubo[st][i].addr, n = ex->ubo[st][i].size;
            if (slot == 1 && constants < 1024) a = BASE + 256 + constants, n = 1024 - constants;
            VkMemSpan s;
            int there = a && vk_mem_resolve(a, 1, &s);
            end = there ? s.avail : 0;
            if (!n || n > end) n = end;
            if (n > MOST) n = MOST;
            if (d.buffer == (VkBuffer)NOTHING) { CHECK(!there || (s.alloc && s.offset % 64)); CHECK(d.range == MOST && !d.offset); zeros++; continue; }
            CHECK(there);
            if (s.alloc && s.offset % 64 && mode == 3) CHECK(d.buffer == (VkBuffer)BEFORE);     // the CPU cannot read it
            if (d.buffer == (VkBuffer)BEFORE && ex->ubo[st][i < 0 ? 0 : i].size > MOST) n = MOST;
            shader_reads(&d, a - BASE, n, 64);
            unaligned += (a - BASE) % 64 != 0;
            last.fence = 0;
            if (lasting && i >= 0) last = (typeof(last)){d, ex->fence, vkub_gen(), usnap_gen, ex->ubo[st][i], slot}, last.b.stage = st;
            if (lasting && i >= 0 && memcmp(&last.b, &ex->ubo[st][i], sizeof last.b)) last.fence = 0;
        } else {                    // a storage buffer
            GfxShaderRes r = {.type = 0, .flags = (uint8_t)(rnd(4) == 0), .cbuf_slot = 0, .handle = (uint16_t)rnd(16)};
            if (rnd(2)) r.cbuf_slot = (int8_t)(3 + rnd(18)), r.handle = (uint16_t)(rnd(40) * 2);
            else if (!rnd(40)) r.cbuf_slot = 2;
            if (!rnd(4)) r.flags |= 128;
            int uniform, slot = vkb_storage_slot(&r, st, &uniform), lasting = 9, known = r.cbuf_slot != 2;
            uint64_t a = 0, size = 0;
            const p_bind_buf *in = slot < 0 ? NULL : uniform ? &ex->ubo[st][slot] : &ex->ssbo[st][slot];
            if (in) a = in->addr, size = in->size;
            else if (known) {
                const p_bind_buf *b = &ex->ubo[st][r.cbuf_slot - 3];
                uint64_t at = b->addr + (uint64_t)r.handle * 4;
                int fits = b->addr >= BASE && (uint64_t)r.handle * 4 + 8 <= b->size && (at < BASE + DEEP ? at + 8 <= BASE + DEEP : at + 8 <= BASE + SIZE);
                if (fits) {
                    memcpy(&a, truth + (at - BASE), 8);
                    if (memcmp(real + (at - BASE), &a, 8) && vk_exec_upd_read(ex, at, &(uint64_t){0}, 8) == 0) continue;    // half an update: not in memory yet
                    if (memchr(foreign + (at - BASE), 1, 8)) continue;      // a shader wrote it: only the GPU knows the address
                    pointers++;
                }
            }
            uint64_t lead = a % 16, n = size ? size + lead : 0;
            a -= lead;
            VkMemSpan s;
            int there = a && vk_mem_resolve(a, 1, &s), pass = ex->in_pass;
            if (there && (!n || n > s.avail)) n = s.avail;
            if (n > 8192) n = 8192;
            uint64_t w[8][2];
            shader_res[0] = shader_res[1] = r, shader_res[2] = shader_res[3] = (GfxShaderRes){0};
            int writes = vk_exec_draw_writes(ex, st == NVN_STAGE_CS, w, 8);
            if (st != NVN_STAGE_FS) CHECK(writes == (there && r.flags & 1 ? 2 : 0));
            if (writes && st != NVN_STAGE_FS) CHECK(w[0][0] == a && w[0][1] == n && w[1][0] == a);
            if (writes > 0) CHECK(vk_exec_draw_writes(ex, st == NVN_STAGE_CS, w, writes - 1) == -1);
            gpu_wrote = told_n = 0;
            uint64_t d0 = drops;
            VkDescriptorBufferInfo d = vkbf_storage(t, ex, st, &r, r.flags & 1, &lasting);
            CHECK(ex->in_pass == pass);
            if (!there) { CHECK(d.buffer == (VkBuffer)NOTHING && d.range == 8192 && !gpu_wrote); continue; }
            shader_reads(&d, a - BASE, n, 16);
            CHECK(!!gpu_wrote == (r.flags & 1) && (drops != d0) == (r.flags & 1));
            if (!(r.flags & 1)) continue;
            CHECK(d.buffer == (VkBuffer)REAL && gpu_wrote == n && told_lo == a && told_n == n);
            for (uint64_t i = d.offset; i < d.offset + 64 && i < d.offset + n; i++) real[i] = truth[i] = (uint8_t)rnd(256);
            memset(foreign + d.offset, 1, n), stored++;
            vk_exec_barrier(ex);
        }
    }
    for (int i = 0; i < 600; i++) vk_exec_ub_perf();
    printf("mode %d: %d copies, %d stores, %d banks, %d zeros, %d unaligned, %d kept ones read again, %d by the list, %d pointers, %d chunks, %d mixed, %llu copied blocks\n%s\n",
           mode, cmd_copies, stored, banks, zeros, unaligned, again, by_list, pointers, chunks, mixed, (unsigned long long)hits, said);
    CHECK(stored > 1000 && banks > 1000 && zeros > 1000 && unaligned > 100 && again > 1000 && pointers > 1000 && chunks > 100 && hits > 1000);
    CHECK((mode == 0 || mode == 3) == (by_list > 1000));
    puts("ok");
    return 0;
}
