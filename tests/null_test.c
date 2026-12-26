// Test of runtime/gfx_null.c, gfx_backend.c and vk_formats.c: random recordings against a model of what each command does
// to memory, the choice of the back end with the counts of the run, and the Vulkan format of the texture formats.
//   null_test [random <seed>]
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gfx.h"
#include "host.h"
#include "nvn_api.h"
#include "tex.h"

#define CHECK(c, ...) do { if (!(c)) { printf("line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); exit(1); } } while (0)
enum { SIZE = 4096 };
static uint32_t seed = 1;
static uint32_t rnd(uint32_t n) { seed = seed * 1664525u + 1013904223u; return (seed >> 8) % n; }

static _Alignas(16) uint8_t memory_[SIZE], model[SIZE];
static uint64_t now_ns = 1, records, sweeps;
static const char *gpu;
int nvn_rec_checking = 1;
void nvn_rec_check(uint64_t h) { (void)h; records++; }
void nvn_pins_sweep(uint64_t n, const tex_t *const *k, int nk) { CHECK(n == 42 && !k && !nk, "the sweep"); sweeps++; }
uint64_t nvn_submit_count(void) { return 42; }
const pool_t *nvn_pool_find(uint64_t a, uint64_t n) {
    const uint64_t lo = (uintptr_t)memory_;
    return n && a >= lo && a + n <= lo + SIZE ? (const pool_t *)memory_ : NULL;
}
uint64_t kern_now_ns(void) { return now_ns; }
const RtConfig *rt_config(void) { static RtConfig c; c.gpu = gpu; return &c; }
static int outside;
_Noreturn void rt_fatal(const char *f, ...) { printf("%s\n", f); exit(!outside); }
const GfxBackend gfx_vulkan_backend = {.name = "vulkan"};
static VkCtx ctx;
static VkFormat lacking[2];
VkCtx *vk_ctx(void) { return &ctx; }
static int native, bc;
int vk_astc_native(VkFormat f) { return native && f != VK_FORMAT_ASTC_12x12_SRGB_BLOCK; }
int vk_astc_bc(void) { return bc; }
void vkGetPhysicalDeviceFormatProperties(VkPhysicalDevice p, VkFormat f, VkFormatProperties *o) {
    (void)p;
    *o = (VkFormatProperties){.optimalTilingFeatures = f == lacking[0] || f == lacking[1] ? VK_FORMAT_FEATURE_TRANSFER_SRC_BIT : ~0u};
}

// ---- recordings
static _Alignas(8) uint8_t rec[4][1 << 15];
static size_t used[4];
static void *add(int r, int op, size_t payload) {
    op_hdr *h = (op_hdr *)(rec[r] + used[r]);
    const size_t size = (sizeof *h + payload + 7) & ~(size_t)7;
    CHECK(used[r] + size <= sizeof rec[r], "the recording is full");
    h->op = (typeof(h->op))op, h->size = (typeof(h->size))size;
    used[r] += size;
    return h + 1;
}
static uint64_t at(uint8_t *base, uint64_t a) { return a - (uintptr_t)memory_ + (uintptr_t)base; }
static uint64_t pick(uint64_t n, uint64_t align) { return (uintptr_t)memory_ + rnd((uint32_t)((SIZE - n) / align + 1)) * align; }
#define GPU_SIDE (RT_GPU_VA_BASE + 4096)   // a pool the CPU cannot see

static uint64_t entered;
static void apply(int r);
static void one(int r) {
    const uint64_t n = 4 * (1 + rnd(60));
    const int far = !rnd(6);
    switch (rnd(7)) {
    case 0: *(p_copy_b2b *)add(r, OP_COPY_B2B, sizeof(p_copy_b2b)) = (p_copy_b2b){far ? GPU_SIDE : pick(n, 1), !rnd(6) ? GPU_SIDE : pick(n, 1), n}; break;
    case 1: *(p_clear_buf *)add(r, OP_CLEAR_BUF, sizeof(p_clear_buf)) = (p_clear_buf){far ? GPU_SIDE : pick(n, 4), n, rnd(1 << 24), 0}; break;
    case 2: {
        const uint32_t odd = (uint32_t)n - rnd(4);
        p_update_ub *u = add(r, OP_UPDATE_UB, sizeof *u + odd);
        u->dst = far ? GPU_SIDE : pick(odd, 1), u->size = odd;
        for (uint32_t i = 0; i < odd; i++) u->data[i] = (uint8_t)rnd(256);
        break;
    }
    case 3: *(p_report_counter *)add(r, OP_REPORT_COUNTER, sizeof(p_report_counter)) = (p_report_counter){rnd(3), far ? GPU_SIDE : pick(16, 1)}; break;
    case 4: *(p_signal_event *)add(r, OP_SIGNAL_EVENT, sizeof(p_signal_event)) = (p_signal_event){(volatile uint32_t *)(uintptr_t)pick(4, 4), rnd(2) ? NVN_EVENT_SIGNAL_MODE_ADD : NVN_EVENT_SIGNAL_MODE_WRITE, rnd(1000)}; break;
    case 5: memset(add(r, OP_DRAW_IDX, 40), 0xff, 40); break;   // drawing leaves no trace
    case 6: if (r < 3) ((p_jump *)add(r, OP_CALL, sizeof(p_jump)))->target = (uintptr_t)rec[r + 1 + (int)rnd((uint32_t)(3 - r))]; break;
    }
}
static void apply(int r) {   // to the model
    entered++;
    for (const op_hdr *h = (const op_hdr *)rec[r]; h->op != OP_END; h = nvn_op_next(h)) {
        const void *p = h + 1;
        if (h->op == OP_CALL) for (int i = 0; i < 4; i++) if (((const p_jump *)p)->target == (uintptr_t)rec[i]) apply(i);
        if (h->op == OP_COPY_B2B) {
            const p_copy_b2b *c = p;
            uint8_t t[256];
            if (c->src == GPU_SIDE || c->dst == GPU_SIDE) continue;
            memcpy(t, (void *)at(model, c->src), c->size), memcpy((void *)at(model, c->dst), t, c->size);
        }
        if (h->op == OP_CLEAR_BUF) {
            const p_clear_buf *c = p;
            for (uint64_t i = 0; c->addr != GPU_SIDE && i < c->size; i++) ((uint8_t *)at(model, c->addr))[i] = (uint8_t)(c->value >> 8 * (i & 3));
        }
        if (h->op == OP_UPDATE_UB) {
            const p_update_ub *u = p;
            for (uint64_t i = 0; u->dst != GPU_SIDE && i < u->size; i++) ((uint8_t *)at(model, u->dst))[i] = u->data[i];
        }
        if (h->op == OP_REPORT_COUNTER && ((const p_report_counter *)p)->addr != GPU_SIDE) {
            const uint64_t v[2] = {0, (uint64_t)((long double)now_ns * 0.0192L)};
            memcpy((void *)at(model, ((const p_report_counter *)p)->addr), v, sizeof v);
        }
        if (h->op == OP_SIGNAL_EVENT) {
            const p_signal_event *s = p;
            uint32_t *v = (uint32_t *)at(model, (uintptr_t)s->val);
            *v = s->mode == NVN_EVENT_SIGNAL_MODE_ADD ? *v + s->value : s->value;
        }
    }
}

static void recordings(int rounds) {
    const GfxBackend *b = &gfx_null_backend;
    uint64_t subs = b->fence_done();
    for (int round = 0; round < rounds; round++) {
        memset(used, 0, sizeof used);
        for (int r = 0; r < 4; r++) {
            for (uint32_t n = rnd(12); n; n--) one(r);
            add(r, OP_END, 0);
        }
        uint64_t h[3];
        const int n = (int)rnd(4);
        now_ns += rnd(1 << 30) * 1000ull, records = entered = 0;
        for (int i = 0; i < n; i++) { const int r = (int)rnd(4); h[i] = (uintptr_t)rec[r], apply(r); }
        CHECK(b->submit(h, n) == ++subs && b->fence_done() == subs, "submission %llu", (unsigned long long)subs);
        CHECK(b->fence_wait(subs, 0) && b->fence_wait(1, 0) && !b->fence_wait(subs + 1, 0), "waits");
        CHECK(records == entered, "%llu recordings checked, %llu entered", (unsigned long long)records, (unsigned long long)entered);
        for (int i = 0; i < SIZE; i++) CHECK(memory_[i] == model[i], "round %d: byte %d is %#x, expected %#x", round, i, memory_[i], model[i]);
    }
    CHECK(sweeps >= (uint64_t)rounds, "finalized textures stay");
}

static void rest(void) {
    const GfxBackend *b = &gfx_null_backend;
    CHECK(b->pool_init(NULL) && b->pool_map_virtual(NULL, 1, NULL), "pools");
    uint8_t px[4 * 100];
    memset(px, 7, sizeof px);
    b->read_texels(NULL, NULL, &(NVNcopyRegion){.width = 4, .height = 3, .depth = 2}, px, 16, 100);
    for (int i = 0; i < 400; i++) CHECK(px[i] == (i % 100 < 48 && i < 200 ? 0 : 7), "texel byte %d", i);
    memset(px, 7, sizeof px);
    b->read_texels(NULL, NULL, &(NVNcopyRegion){.width = 4}, px, 16, 100);
    CHECK(!px[15] && px[16] == 7, "one row");
    b->pool_fini(NULL), b->texture_register(0, NULL, NULL), b->sampler_register(0, NULL), b->texture_release(NULL), b->program_release(NULL), b->finish();
    b->write_texels(NULL, NULL, NULL, NULL, 0, 0), b->guest_written(0, 0), b->guest_read(0, 0), b->cpu_synced(0);
    for (int i = 0; i < 3; i++) b->present(NULL, NULL, 0);
    gfx_counters.draws_skipped = 9, gfx_counters.nvn_calls = 8;
    const GfxStats s = gfx_stats();
    CHECK(s.frames == 3 && s.draws_skipped == 9 && s.nvn_calls == 8 && !s.unimplemented, "the counts");
}

static void formats(void) {
    static const struct { int nvn; VkFormat vk; } known[] = {
        {0x01, VK_FORMAT_R8_UNORM}, {0x03, VK_FORMAT_R8_UINT}, {0x05, VK_FORMAT_R16_SFLOAT}, {0x07, VK_FORMAT_R16_SNORM}, {0x09, VK_FORMAT_R16_SINT}, {0x0A, VK_FORMAT_R32_SFLOAT},
        {0x0C, VK_FORMAT_R32_SINT}, {0x0D, VK_FORMAT_R8G8_UNORM}, {0x12, VK_FORMAT_R16G16_UNORM}, {0x17, VK_FORMAT_R32G32_UINT}, {0x19, VK_FORMAT_R8G8B8A8_UNORM},
        {0x1D, VK_FORMAT_R16G16B16A16_SFLOAT}, {0x24, VK_FORMAT_R32G32B32A32_SINT}, {0x25, VK_FORMAT_R8G8B8A8_UNORM}, {0x28, VK_FORMAT_R8G8B8A8_SINT}, {0x2B, VK_FORMAT_R16G16B16A16_SNORM},
        {0x2E, VK_FORMAT_R32G32B32A32_SFLOAT}, {0x31, VK_FORMAT_S8_UINT}, {0x34, VK_FORMAT_D32_SFLOAT}, {0x38, VK_FORMAT_R8G8B8A8_SRGB}, {0x3F, VK_FORMAT_B10G11R11_UFLOAT_PACK32},
        {0x42, VK_FORMAT_BC1_RGBA_UNORM_BLOCK}, {0x4F, VK_FORMAT_BC6H_SFLOAT_BLOCK}, {0x6E, VK_FORMAT_R8G8B8A8_SNORM}, {0x78, VK_FORMAT_R32G32B32A32_SINT}, {0x9A, VK_FORMAT_B8G8R8A8_UNORM},
        {0x9C, VK_FORMAT_B8G8R8A8_SRGB}};
    static const int sizes[14] = {44, 54, 55, 65, 66, 85, 86, 88, 105, 106, 108, 1010, 1210, 1212};
    TexVkFormat t;
    for (size_t i = 0; i < sizeof known / sizeof *known; i++) CHECK(tex_vk_format(known[i].nvn, &t) && t.vk == known[i].vk && t.ideal == t.vk, "format %#x is %d", known[i].nvn, t.vk);
    int mapped = 0;
    for (int f = -2; f < 300; f++) {
        const int ok = tex_vk_format(f, &t);
        mapped += ok;
        CHECK(ok ? t.vk && !t.reason && tex_vk_format_supported(&t) : !t.vk && t.reason, "format %#x: neither format nor reason", f);
        CHECK(t.expand_rgb == (f >= 0x19 && f <= 0x24) && t.alpha_one == (f == 0x37 || f == 0x3A || f == 0x96 || (f >= 0x6D && f <= 0x78)), "format %#x: components", f);
        CHECK(t.depth == (f >= 0x32 && f <= 0x36) && t.stencil == (f == 0x31 || f == 0x35 || f == 0x36), "format %#x: depth, stencil", f);
        const int i = f - 0x79;
        if (i >= 0 && i < 28)
            CHECK(t.astc_bw * (t.astc_bh > 9 ? 100 : 10) + t.astc_bh == sizes[i % 14] && t.astc_srgb == i / 14 && t.vk == (i < 14 ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_R8G8B8A8_SRGB) &&
                  t.ideal == VK_FORMAT_ASTC_4x4_UNORM_BLOCK + i % 14 * 2 + i / 14, "ASTC %#x", f);
        else CHECK(!t.astc_bw, "format %#x is no ASTC", f);
    }
    CHECK(mapped == 0x9C - 26, "%d formats", mapped);
    bc = 1, tex_vk_format(0x87, &t);
    CHECK(t.vk == VK_FORMAT_BC3_SRGB_BLOCK && t.astc_bc && t.astc_bw == 4, "ASTC as BC3");
    native = 1, tex_vk_format(0x86, &t);
    CHECK(t.vk == VK_FORMAT_ASTC_12x12_UNORM_BLOCK && !t.astc_bw && !t.astc_bc, "ASTC as it is");
    tex_vk_format(0x94, &t);
    CHECK(t.vk == VK_FORMAT_BC3_SRGB_BLOCK && t.astc_bw == 12, "the ASTC format the device lacks");
    tex_vk_format(0x3B, &t);
    CHECK(t.vk == VK_FORMAT_A1R5G5B5_UNORM_PACK16 && t.chan[0] == NVN_TEXTURE_SWIZZLE_B && t.chan[3] == NVN_TEXTURE_SWIZZLE_A, "RGB5A1");
    tex_vk_format(0x3C, &t);
    CHECK(t.vk == VK_FORMAT_B5G6R5_UNORM_PACK16 && !t.chan[0], "RGB565");
    lacking[0] = VK_FORMAT_B5G6R5_UNORM_PACK16, lacking[1] = VK_FORMAT_A4B4G4R4_UNORM_PACK16;
    tex_vk_format(0x3C, &t);
    CHECK(t.vk == VK_FORMAT_R5G6B5_UNORM_PACK16 && t.ideal == VK_FORMAT_B5G6R5_UNORM_PACK16 && t.chan[0] == NVN_TEXTURE_SWIZZLE_B && t.chan[2] == NVN_TEXTURE_SWIZZLE_R, "RGB565 without its format");
    tex_vk_format(0x39, &t);
    CHECK(t.vk == VK_FORMAT_B4G4R4A4_UNORM_PACK16 && t.chan[0] == NVN_TEXTURE_SWIZZLE_A && t.chan[1] == NVN_TEXTURE_SWIZZLE_R && t.chan[3] == NVN_TEXTURE_SWIZZLE_B, "RGBA4 without its format");
    tex_vk_format(0x35, &t);
    CHECK(t.vk == VK_FORMAT_D32_SFLOAT_S8_UINT && t.ideal == VK_FORMAT_D24_UNORM_S8_UINT && t.need & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT, "D24S8");
}

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "outside")) {   // must end the program
        outside = 1;
        ((p_report_counter *)add(0, OP_REPORT_COUNTER, sizeof(p_report_counter)))->addr = (uintptr_t)memory_ + SIZE - 8;
        add(0, OP_END, 0);
        gfx_null_backend.submit(&(uint64_t){(uintptr_t)rec[0]}, 1);
        return 1;
    }
    if (argc > 1 && !strcmp(argv[1], "null")) {
        gpu = "null";
        CHECK(gfx_backend() == &gfx_null_backend, "TOTK_GPU=null");
        gpu = NULL;
        CHECK(gfx_backend() == &gfx_null_backend, "the back end changes in the middle");
        return 0;
    }
    if (argc > 2) seed = (uint32_t)atoi(argv[2]) * 7919u;
    CHECK(gfx_backend() == &gfx_vulkan_backend, "the usual back end");
    recordings(3000);
    if (argc < 2) rest(), formats();
    printf("ok\n");
    return 0;
}
