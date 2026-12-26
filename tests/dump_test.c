// Runs runtime/vk_dump.c on a pretend device. `dump_test scene`: one small frame by hand, whose passes.txt is compared
// line by line, because scripts read that file. `dump_test random <seed>`: frames of random passes, dispatches and copies
// under every setting; each copy must stand between its barriers, each picture passes.txt names must be there, nothing
// may leak. `dump_test files <seed> <folder>`: such frames into a folder that is kept, to compare two versions.
// Compile with a runtime file's flags: clang <flags> tests/dump_test.c runtime/vk_dump.c runtime/texel_image.c -o t
#include <stdint.h>
#include "vk_exec.h"
#include "cfg.h"
#include "host.h"
#include "platform/platform.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void failed(int line, const char *c) { printf("line %d: %s\n", line, c); fflush(stdout); _Exit(1); }
#define CHECK(c) ((c) ? (void)0 : failed(__LINE__, #c))
static uint64_t rs = 88172645463325252ull;
static uint32_t rnd(uint32_t n) { rs ^= rs << 13, rs ^= rs >> 7, rs ^= rs << 17; return (uint32_t)(rs >> 24) % n; }
static int kept_files;               // `files`: an older version may be under test, whose barriers are its own affair

// ---- the rest of the runtime
static char said[1 << 16];
void rt_log(const char *f, ...) { va_list a; va_start(a, f); size_t n = strlen(said); vsnprintf(said + n, sizeof said - n, f, a); strcat(said, "\n"); }
void rt_fatal(const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); puts(" (fatal)"); fflush(stdout); _Exit(2); }
GfxStats gfx_counters;
static int64_t world_us = -1;
int64_t frame_step_world_us(void) { return world_us; }
static const char *set[8][2];
static int n_set;
const char *cfg_get(const char *k) { for (int i = 0; i < n_set; i++) if (!strcmp(set[i][0], k)) return set[i][1]; return NULL; }
#ifdef _WIN32
#include <direct.h>
void plat_file_mkdir_p(const char *p) { _mkdir(p); }
#else
#include <sys/stat.h>
void plat_file_mkdir_p(const char *p) { mkdir(p, 0755); }
#endif
void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }
static int pictures;
void rt_write_png(const char *path, const uint8_t *px, uint32_t w, uint32_t h) {   // a file with the pixels' sum
    uint64_t sum = 1469598103934665603ull;
    for (uint64_t i = 0; i < 4ull * w * h; i++) sum = (sum ^ px[i]) * 1099511628211ull;
    FILE *f = fopen(path, "rb");
    CHECK(!f || kept_files || strstr(path, "_img") || !"written twice");   // a dispatch may name a storage slot twice
    if (f) fclose(f);
    CHECK(f = fopen(path, "wb"));
    fprintf(f, "%ux%u %016llx\n", w, h, (unsigned long long)sum), fclose(f);
    pictures++;
}

// ---- the device: copies take effect at once, the completion later
static VkCtx ctx;
VkCtx *vk_ctx(void) { return &ctx; }
typedef struct { uint8_t *px; uint64_t bytes; int live, wet, read; } Buf;
static Buf buf[1 << 14];
static int n_buf, live, fail_in, unmapped, failures;
VkResult vmaCreateBuffer(VmaAllocator a, const VkBufferCreateInfo *b, const VmaAllocationCreateInfo *c, VkBuffer *out, VmaAllocation *mem, VmaAllocationInfo *info) {
    (void)a, (void)c;
    int fails = fail_in && !--fail_in;
    failures += fails;
    if (fails && !unmapped) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    CHECK(++n_buf < (int)(sizeof buf / sizeof *buf) && b->usage == VK_BUFFER_USAGE_TRANSFER_DST_BIT && b->size);
    buf[n_buf] = (Buf){calloc(1, b->size), b->size, 1, 0, 0}, live++;
    memset(info, 0, sizeof *info);
    info->pMappedData = fails ? NULL : buf[n_buf].px;
    *out = (VkBuffer)(uintptr_t)n_buf, *mem = (VmaAllocation)(uintptr_t)n_buf;
    return VK_SUCCESS;
}
void vmaDestroyBuffer(VmaAllocator a, VkBuffer b, VmaAllocation mem) {
    Buf *x = &buf[(uintptr_t)b];
    (void)a;
    CHECK((uintptr_t)mem == (uintptr_t)b && x->live && !x->wet);
    free(x->px), x->live = 0, live--;
}
VkResult vmaInvalidateAllocation(VmaAllocator a, VmaAllocation m, VkDeviceSize o, VkDeviceSize n) { (void)a, (void)o, (void)n; buf[(uintptr_t)m].read = 1; return VK_SUCCESS; }

static int ready, open_copy, commands;    // a barrier lets copies read; the buffer of the copy no barrier follows yet
VKAPI_ATTR void VKAPI_CALL vkCmdPipelineBarrier2(VkCommandBuffer cb, const VkDependencyInfo *d) {
    (void)cb, commands++;
    CHECK(d->memoryBarrierCount == 1);
    const VkMemoryBarrier2 *m = d->pMemoryBarriers;
    if (open_copy) {
        CHECK(m->srcStageMask & VK_PIPELINE_STAGE_2_COPY_BIT && m->srcAccessMask & VK_ACCESS_2_TRANSFER_WRITE_BIT);
        CHECK(m->dstStageMask & VK_PIPELINE_STAGE_2_HOST_BIT && m->dstAccessMask & VK_ACCESS_2_HOST_READ_BIT);
        CHECK(kept_files || m->dstStageMask & VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT);   // the next pass may write the source
        buf[open_copy].wet = 0, open_copy = 0, ready = 0;
    } else {
        CHECK(m->srcStageMask & VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT && m->srcAccessMask & VK_ACCESS_2_MEMORY_WRITE_BIT);
        CHECK(m->dstStageMask & VK_PIPELINE_STAGE_2_COPY_BIT && m->dstAccessMask & VK_ACCESS_2_TRANSFER_READ_BIT);
        ready = 1;
    }
}
static Buf *copying(VkBuffer b) {
    Buf *x = &buf[(uintptr_t)b];
    CHECK(ready && !open_copy && x->live), commands++;
    open_copy = (int)(uintptr_t)b, x->wet = 1;
    return x;
}

// ---- textures. An image's texels follow from its number, level, layer and plane.
enum { TEX = 60 };
static VkTexImage img[TEX];
static view_t views[TEX];
static uint8_t viewed[TEX];
static uint32_t texel_size(VkFormat f) {
    switch (f) {
    case VK_FORMAT_R8_UNORM: return 1;
    case VK_FORMAT_R16_SFLOAT: case VK_FORMAT_D16_UNORM: return 2;
    case VK_FORMAT_R16G16B16A16_SFLOAT: case VK_FORMAT_BC1_RGB_UNORM_BLOCK: return 8;
    case VK_FORMAT_BC7_UNORM_BLOCK: return 16;
    default: return 4;
    }
}
static int compressed(VkFormat f) { return f == VK_FORMAT_BC1_RGB_UNORM_BLOCK || f == VK_FORMAT_BC7_UNORM_BLOCK; }
static int version[TEX], last_z[TEX];
VKAPI_ATTR void VKAPI_CALL vkCmdCopyImageToBuffer(VkCommandBuffer cb, VkImage image, VkImageLayout layout, VkBuffer b, uint32_t n, const VkBufferImageCopy *r) {
    (void)cb;
    Buf *x = copying(b);
    int id = (int)(uintptr_t)image - 1;
    const VkTexImage *t = &img[id];
    CHECK(layout == VK_IMAGE_LAYOUT_GENERAL && n == 1 && !r->bufferOffset && !r->bufferRowLength && t->samples == 1);
    uint32_t l = r->imageSubresource.mipLevel, w = t->width >> l, h = t->height >> l, d = t->type == VK_IMAGE_TYPE_3D ? t->depth >> l : 1;
    w += !w, h += !h, d += !d;
    CHECK(l < t->levels && r->imageSubresource.baseArrayLayer < t->layers && r->imageSubresource.layerCount == 1);
    CHECK(r->imageSubresource.aspectMask && !(r->imageSubresource.aspectMask & ~t->aspect) && !(r->imageSubresource.aspectMask & VK_IMAGE_ASPECT_STENCIL_BIT));
    CHECK(r->imageExtent.width == w && r->imageExtent.height == h && (uint32_t)r->imageOffset.z + r->imageExtent.depth <= d);
    last_z[id] = r->imageOffset.z;
    uint64_t texels = compressed(t->format) ? (uint64_t)((w + 3) / 4) * ((h + 3) / 4) : (uint64_t)w * h;
    CHECK(x->bytes == texels * r->imageExtent.depth * texel_size(t->format));
    uint64_t v = 1 + (uint64_t)id * 7919 + l * 104729 + r->imageSubresource.baseArrayLayer * 1299709 + (uint32_t)r->imageOffset.z * 15485863 + (uint64_t)version[id] * 32452843;
    for (uint64_t i = 0; i < x->bytes; i++) x->px[i] = (uint8_t)(v = v * 6364136223846793005ull + (i / 24 % 5 ? 0 : 1442695040888963407ull), v >> 56);
}
const VkTexImage *vk_texture_by_id(int id, view_t *v, int *has) {
    if (id < 1 || id > TEX || !img[id - 1].image) return NULL;
    *v = views[id - 1], *has = viewed[id - 1];
    return &img[id - 1];
}
void vk_texture_debug(const VkTexImage *t, uint32_t *u, int *l, int *w) { *u = (uint32_t)(t - img), *l = 3, *w = 0; }
int vk_texture_slot_swz(int id, uint8_t s[4]) { if (id % 5 == 0) return 0; s[0] = 2, s[1] = 3, s[2] = 4, s[3] = 5; return 1; }
int vk_sampler_params(int id, samp_par *s) {
    if (id == 0) return 0;
    *s = (samp_par){.minf = (uint8_t)(id % 6), .magf = (uint8_t)(id % 2), .ws = (uint8_t)(id % 8), .wt = 1, .wr = 7, .cmp_mode = id % 7 == 0,
                    .lod_min = -1000, .lod_max = 1000, .lod_bias = id * .25f, .aniso = 8};
    return 1;
}

// ---- memory: one uniform page the CPU reads, and one buffer the GPU writes
int vk_mirror_on;
void vk_mem_pick(VkMemSpan *s, uint64_t n) { (void)s, (void)n; CHECK(0); }
static float page[4096 * 4];
static uint8_t gpu_mem[256];
int vk_mem_resolve(uint64_t addr, uint64_t size, VkMemSpan *s) {
    memset(s, 0, sizeof *s);
    uint64_t at = addr - (uintptr_t)page;
    if (at < sizeof page && at + size <= sizeof page) { s->avail = sizeof page - at; return 1; }
    at = addr - 0x5000;
    if (at < sizeof gpu_mem && at + size <= sizeof gpu_mem) { s->buffer = (VkBuffer)(uintptr_t)999999, s->offset = at, s->avail = sizeof gpu_mem - at; return 1; }
    return 0;
}
VKAPI_ATTR void VKAPI_CALL vkCmdCopyBuffer(VkCommandBuffer cb, VkBuffer s, VkBuffer d, uint32_t n, const VkBufferCopy *r) {
    (void)cb;
    Buf *x = copying(d);
    CHECK((uintptr_t)s == 999999 && n == 1 && !r->dstOffset && r->size == x->bytes && r->srcOffset + r->size <= sizeof gpu_mem);
    memcpy(x->px, gpu_mem + r->srcOffset, r->size);
}

// ---- completion
static struct { void (*fn)(void *); void *arg; uint64_t fence; } todo[4096];
static int n_todo;
void vk_completion_add(uint64_t fence, void (*fn)(void *), void *arg) { CHECK(!open_copy && n_todo < 4096); todo[n_todo].fn = fn, todo[n_todo].arg = arg, todo[n_todo++].fence = fence; }
static void complete(uint64_t fence) {
    int k = 0, n = n_todo;
    for (int i = 0; i < n; i++)
        if (todo[i].fence <= fence) todo[i].fn(todo[i].arg);
        else todo[k++] = todo[i];
    n_todo = k;
}
void vk_sync_finish(void) { complete(UINT64_MAX); }

// ---- shaders: their code is their number
typedef struct { uint32_t code[4]; } Shader;
static Shader shaders[6000];
static int spirv_calls;
const uint32_t *gfx_shader_spirv(const GfxShader *s, uint64_t *words) { spirv_calls++; *words = 4; return ((const Shader *)s)->code; }
#define SHADER(i) ((const GfxShader *)&shaders[i])

// ---- what the replay would do
static VkExec ex;
static tex_t tex[TEX];
static void target(VkExecTarget *t, int id, uint32_t level, uint32_t layer) {
    const VkTexImage *m = &img[id];
    int blocks = compressed(m->format);
    uint32_t w = m->width >> level, h = m->height >> level;
    w += !w, h += !h;
    *t = (VkExecTarget){.tex = &tex[id], .image = m->image, .format = blocks ? texel_size(m->format) == 8 ? VK_FORMAT_R32G32_UINT : VK_FORMAT_R32G32B32A32_UINT : m->format,
                        .aspect = m->aspect, .level = level, .base_layer = layer, .layers = 1, .is3d = m->type == VK_IMAGE_TYPE_3D,
                        .blocks = (uint8_t)blocks, .width = blocks ? (w + 3) / 4 : w, .height = blocks ? (h + 3) / 4 : h, .samples = m->samples, .nvn_format = 0x25, .img = m};
}
static void texture(int id, VkFormat f, VkImageType type, uint32_t w, uint32_t h, uint32_t d, uint32_t levels, uint32_t layers) {
    int depth = f == VK_FORMAT_D16_UNORM || f == VK_FORMAT_D24_UNORM_S8_UINT;
    img[id] = (VkTexImage){.image = (VkImage)(uintptr_t)(id + 1), .format = f, .type = type, .view_type = type == VK_IMAGE_TYPE_3D ? VK_IMAGE_VIEW_TYPE_3D : VK_IMAGE_VIEW_TYPE_2D,
                           .aspect = depth ? VK_IMAGE_ASPECT_DEPTH_BIT | (f == VK_FORMAT_D24_UNORM_S8_UINT ? VK_IMAGE_ASPECT_STENCIL_BIT : 0) : VK_IMAGE_ASPECT_COLOR_BIT,
                           .width = w, .height = h, .depth = d, .levels = levels, .layers = layers, .samples = 1, .addr = 0x100000u * (unsigned)(id + 1), .mirrored = 1, .swz = {2, 3, 4, 5}};
    tex[id] = (tex_t){.d = {.target = 1, .format = 0x25, .width = w, .height = h, .depth = d}, .mem = (uint8_t *)(uintptr_t)(0x100000u * (unsigned)(id + 1))};
}
static uint64_t handle(int id, int sampler) { return (uint64_t)(id + 1) | (uint64_t)sampler << 20; }
static void present(uint64_t f) {
    gfx_counters.frames = f, world_us = (int64_t)f * 1000000;
    vk_dump_present(f);
}

static char *whole_file(const char *folder, const char *name) {
    char path[600];
    snprintf(path, sizeof path, "%s/%s", folder, name);
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    char *s = calloc(1, (size_t)n + 1);
    rewind(f), CHECK(fread(s, 1, (size_t)n, f) == (size_t)n), fclose(f);
    char *o = s;   // Windows text files end lines with \r\n
    for (char *p = s; *p; p++) if (*p != '\r') *o++ = *p;
    *o = 0;
    return s;
}

static void scene(const char *folder) {
    set[n_set][0] = "TOTK_DUMP", set[n_set++][1] = "2";
    set[n_set][0] = "TOTK_DUMP_DIR", set[n_set++][1] = folder;
    set[n_set][0] = "TOTK_DUMP_UBO", set[n_set++][1] = "1";
    set[n_set][0] = "TOTK_DUMP_TEX", set[n_set++][1] = "30x11,99";   // the 30 x 10 texture is not meant
    set[n_set][0] = "TOTK_DUMP_SKIP_RUNS", set[n_set++][1] = "1";
    set[n_set][0] = "TOTK_DUMP_BUF", set[n_set++][1] = "0x5000:64:16:8:3:2";
    vk_dump_init();
    CHECK(vk_dump_armed);
    texture(0, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_TYPE_2D, 64, 32, 1, 1, 1);
    texture(1, VK_FORMAT_D24_UNORM_S8_UINT, VK_IMAGE_TYPE_2D, 64, 32, 1, 1, 1);
    texture(2, VK_FORMAT_R8G8B8A8_SRGB, VK_IMAGE_TYPE_2D, 16, 16, 1, 5, 1);
    texture(3, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_TYPE_3D, 8, 8, 4, 1, 1);
    texture(4, VK_FORMAT_BC1_RGB_UNORM_BLOCK, VK_IMAGE_TYPE_2D, 30, 10, 1, 1, 1);
    texture(5, VK_FORMAT_R8_UNORM, VK_IMAGE_TYPE_2D, 8, 8, 1, 1, 1);
    texture(6, VK_FORMAT_BC1_RGB_UNORM_BLOCK, VK_IMAGE_TYPE_3D, 8, 8, 4, 1, 1);
    viewed[2] = 1, views[2] = (view_t){.set_levels = 1, .base_level = 1, .nlevels = 2, .set_swizzle = 1, .swz = {5, 4, 3, 2}};
    for (int i = 0; i < 64; i++) page[i] = (float)i * .5f;
    static const GfxShaderRes r_tex = {.slot = 3, .type = 3}, r_vol = {.slot = 0, .type = 4, .flags = 4}, r_ubo = {.slot = 4}, r_ssbo = {.slot = 1, .handle = 0x44, .flags = 1},
                              r_none = {.slot = 130, .type = 0x503};
    static const VkPipeBinding draw_b[] = {{.kind = VK_PIPE_SUPPORT}, {.stage = GFX_STAGE_VS, .kind = GFX_RES_UBO, .res = &r_ubo},
        {.stage = GFX_STAGE_FS, .kind = GFX_RES_TEX, .type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .res = &r_tex},
        {.stage = GFX_STAGE_FS, .kind = GFX_RES_TEX, .type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .res = &r_none},
        {.stage = GFX_STAGE_FS, .kind = GFX_RES_SSBO, .res = &r_ssbo}};
    static const VkPipeBinding comp_b[] = {{.stage = GFX_STAGE_CS, .kind = GFX_RES_IMG, .type = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .res = &r_vol}};
    VkPipeInfo draw_i = {.n_bindings = 5, .bindings = draw_b}, comp_i = {.n_bindings = 1, .bindings = comp_b};
    VkPipeState st = {.vs = SHADER(1), .fs = SHADER(2), .prim = 4};
    shaders[1].code[0] = 1, shaders[2].code[0] = 2, shaders[3].code[0] = 3;
    prog_t prog = {.serial = 77};
    ex.prog = &prog, ex.fence = 10, ex.pass_w = 64, ex.pass_h = 32, ex.pass_layers = 1;
    ex.ubo[0][1] = (p_bind_buf){.addr = (uintptr_t)page, .size = 88};   // five rows and a half
    ex.ssbo[1][1] = (p_bind_buf){.addr = 0x5000, .size = 0x40};
    target(&ex.color[0], 0, 0, 0), target(&ex.depth, 1, 0, 0);
    ex.tex[1][3] = handle(2, 9);
    ex.tex[2][2] = handle(5, 1);   // what a slot past the end of the fragment stage would read

    vk_dump_draw(&ex, &st, (VkPipeline)(uintptr_t)5, &draw_i);   // frame 1: nothing
    vk_dump_pass_end(&ex);
    present(1);
    CHECK(!commands && !n_todo);

    vk_dump_draw(&ex, &st, (VkPipeline)(uintptr_t)5, &draw_i);
    vk_dump_draw(&ex, &st, (VkPipeline)(uintptr_t)5, &draw_i);
    ex.tex[1][3] = handle(4, 0);
    vk_dump_draw(&ex, &st, (VkPipeline)(uintptr_t)5, &draw_i);
    vk_dump_pass_end(&ex);
    vk_dump_copy(&ex, OP_COPY_B2B, &(p_copy_b2b){0x10, 0x20, 48});
    vk_dump_copy(&ex, OP_COPY_T2B, &(p_copy_b2t){.src = 0x30, .tex = &tex[2], .r = {1, 2, 0, 4, 5, 1}, .flags = 2});
    vk_dump_copy(&ex, OP_COPY_T2T, &(p_copy_t2t){.src = &tex[0], .dst = NULL, .sr = {0, 0, 0, 64, 32, 1}, .dr = {0, 0, 1, 64, 32, 1}});
    vk_dump_copy(&ex, OP_CLEAR_TEX, &(p_clear_tex){.tex = &tex[0], .r = {0, 0, 0, 64, 32, 1}, .mask = 15});
    // the same targets: logged, not copied; the texture it is the first to use waits for a pass that is
    ex.tex[1][3] = handle(5, 1);
    vk_dump_draw(&ex, &st, (VkPipeline)(uintptr_t)5, &draw_i);
    vk_dump_pass_end(&ex);
    ex.img[5][0] = handle(3, 0);
    gpu_mem[20] = 7;
    int before = ex.recorded, cmd = commands;
    vk_dump_dispatch(&ex, SHADER(3), (VkPipeline)(uintptr_t)6, &comp_i, &(p_dispatch){8, 4, 1, 0x1234});
    CHECK(ex.recorded - before == commands - cmd && commands - cmd == 6);   // the volume once, and the buffer
    // sampled volumes: copied where first sampled, and again after a dispatch wrote them; plane 2 of a volume of blocks
    ex.color[1] = (VkExecTarget){0}, target(&ex.color[1], 6, 0, 2);
    vk_dump_draw(&ex, &st, (VkPipeline)(uintptr_t)5, &draw_i);   // pass 3
    ex.tex[1][3] = handle(3, 1);
    vk_dump_draw(&ex, &st, (VkPipeline)(uintptr_t)5, &draw_i);
    ex.tex[1][3] = handle(2, 9);
    vk_dump_draw(&ex, &st, (VkPipeline)(uintptr_t)5, &draw_i);
    vk_dump_pass_end(&ex);
    CHECK(last_z[6] == 2);
    for (int i = 0; i < 2; i++) {
        version[3]++;
        if (!i) vk_dump_dispatch(&ex, SHADER(3), (VkPipeline)(uintptr_t)6, &comp_i, &(p_dispatch){1, 1, 1, 0});   // pass 4
        ex.tex[1][3] = handle(3, 1);
        target(&ex.color[1], 6, 0, (uint32_t)i);
        vk_dump_draw(&ex, &st, (VkPipeline)(uintptr_t)5, &draw_i);   // passes 5 and 6
        vk_dump_pass_end(&ex);
    }
    CHECK(n_todo);
    present(2);
    CHECK(!n_todo && !live && spirv_calls == 3);
    cmd = commands, gfx_counters.frames = 1;   // a pass of the dumped frame that comes too late
    vk_dump_pass_end(&ex);
    gfx_counters.frames = 2;
    vk_dump_pass_end(&ex);
    present(3);
    CHECK(commands == cmd);

    char *got = whole_file(folder, "passes.txt"), want[8192];
    CHECK(got);
    snprintf(want, sizeof want,
        "pass 0000: render pass, draws 3, area 64x32 layers 1, fence 10, frame 2\n"
        "  t0: nvn 0x25 rgba8(37) 64x32 level 0 layers 0+1 samples 1 addr 0x100000 -> pass_0000_t0_64x32_37_rgba8.png\n"
        "  td: nvn 0x25 d24s8(129) 64x32 level 0 layers 0+1 samples 1 addr 0x200000 -> pass_0000_td_64x32_129_d24s8.png\n"
        "  pipe 0 (draws 2): vs @1 fs @2 prog 77 prim 4\n"
        "    vs ubo c4 addr %#llx size 0x58\n"
        "      [0] 0 0.5 1 1.5 [1] 2 2.5 3 3.5 [2] 4 4.5 5 5.5 [3] 6 6.5 7 7.5\n"
        "      [4] 8 8.5 9 9.5\n"
        "    fs tex slot 3 decl 2D: tex 3 rgba8srgb(43) 16x16x1 levels 5 layers 1 image 2D view-levels 1+2 | samp 9: mag L min L_mipN (vk min L mip N) wrap repeat/repeat/clamp_edge aniso 8 lod -1000..1000 bias 2.25 | addr 0x300000 mirrored 1 gpu_owned 0 bound 0 uploads 2 last-check 3 written-since 0 | swz image 2345 slot 2345 view 5432\n"
        "    fs tex slot 130 decl 2DArrayShadow: no handle (dummy)\n"
        "    fs ssbo at c0+0x110 written, bound: 1=0x5000+0x40\n"
        "  pipe 1 (draws 1): vs @1 fs @2 prog 77 prim 4\n"
        "    vs ubo c4 addr %#llx size 0x58\n"
        "      [0] 0 0.5 1 1.5 [1] 2 2.5 3 3.5 [2] 4 4.5 5 5.5 [3] 6 6.5 7 7.5\n"
        "      [4] 8 8.5 9 9.5\n"
        "    fs tex slot 3 decl 2D: tex 5 vk131(131) 30x10x1 levels 1 layers 1 image 2D | samp 0 empty (default sampler) | addr 0x500000 mirrored 1 gpu_owned 0 bound 0 uploads 4 last-check 3 written-since 0 | swz image 2345 slot 0000\n"
        "    fs tex slot 130 decl 2DArrayShadow: no handle (dummy)\n"
        "    fs ssbo at c0+0x110 written, bound: 1=0x5000+0x40\n"
        "  2D tex 3 -> pass_0000_tex3_16x16x1_43_rgba8srgb.png\n"
        "copy after pass 0: buffer 0x10 -> buffer 0x20, 48 bytes\n"
        "copy after pass 0: texture->buffer buffer 0x30 <- texture addr 0x300000 nvn-fmt 0x25 16x16x1 region (1,2,0 4x5x1) flags 0x2\n"
        "copy after pass 0: texture addr 0x100000 nvn-fmt 0x25 64x32x1 (0,0,0 64x32x1) -> texture null (0,0,1 64x32x1) flags 0\n"
        "clear after pass 0: texture addr 0x100000 nvn-fmt 0x25 64x32x1 region (0,0,0 64x32x1) mask 0xf\n"
        "pass 0001: render pass, draws 1, area 64x32 layers 1, fence 10, frame 2\n"
        "  t0: nvn 0x25 rgba8(37) 64x32 level 0 layers 0+1 samples 1 addr 0x100000 -> pass_0001_t0_64x32_37_rgba8.png skipped: same targets as the previous pass\n",
        (unsigned long long)(uintptr_t)page, (unsigned long long)(uintptr_t)page);
    // the shaders' names stand as @1 and @2
    char *o = got;
    for (char *p = got; *p;) {
        unsigned long long h;
        if ((!strncmp(p, "vs ", 3) || !strncmp(p, "fs ", 3) || !strncmp(p, "cs ", 3)) && strspn(p + 3, "0123456789abcdef") == 16 && sscanf(p + 3, "%16llx", &h) == 1) {
            char name[40];
            int k = 1;
            for (; k < 4; k++) {
                uint64_t f = 0xcbf29ce484222325ull;
                for (int i = 0; i < 16; i++) f = (f ^ ((uint8_t *)shaders[k].code)[i]) * 0x100000001b3ull;
                if (f == h) break;
            }
            CHECK(k < 4);
            snprintf(name, sizeof name, "sh_%016llx.spv", h);
            char *spv = whole_file(folder, name);
            CHECK(spv && spv[0] == k);
            free(spv);
            memmove(o, p, 3), o += 3, *o++ = '@', *o++ = (char)('0' + k), p += 19;
        } else *o++ = *p++;
    }
    *o = 0;
    size_t at = 0;
    while (want[at] && want[at] == got[at]) at++;
    if (want[at]) printf("passes.txt from byte %zu:\n%.300s\nshould be:\n%.300s\n", at, got + at, want + at);
    CHECK(!want[at]);
    CHECK(strstr(got, "pass 0002: dispatch 8x4x1 cs @3 prog 77 caller 0x1234, fence 10\n    cs img slot 0 decl 3D store: tex 4 rgba16f(97) 8x8x4 levels 1 layers 1 image 3D | addr 0x400000 "));
    CHECK(strstr(got, "  writes img slot 0 level 0 layer 0 depth 4 -> pass_0002_img0_8x8x3d_97_rgba16f.png\npass 0003: "));
    CHECK(strstr(got + (strstr(got, "pass 0003: ") - got), "  2D tex 6 -> pass_0003_tex6_8x8x1_9_r8.png\n"));
    static const char *const once[] = {"  2D tex 3 -> pass_0000_tex3_", "  3D tex 4 -> pass_0003_lut4_", "  3D tex 4 -> pass_0005_lut4_"};
    int sampled_ones = 0;
    for (char *q = got; (q = strstr(q, "D tex ")); q++) sampled_ones++;
    for (int i = 0; i < 3; i++) CHECK(strstr(got, once[i]));
    CHECK(sampled_ones == 4);   // and the one of pass 3 above
    char *b = whole_file(folder, "bufs.txt");
    CHECK(b && !strcmp(b, "after pass 0000: bytes 0..0x40 changed\n"
                          "  dword 0:\n     0 aaa\n     1 aaa\n    a=00000000\n  dword 1:\n     0 aaa\n     1 aaa\n    a=00000000\n"
                          "after pass 0002: bytes 0x14..0x15 changed\n"
                          "  dword 0:\n     0 aaa\n     1 aaa\n    a=00000000\n  dword 1:\n     0 abb\n     1 bbb\n    a=00000007 b=00000000\n"));
    char *im = whole_file(folder, "images.txt");
    CHECK(im && strstr(im, "pass_0002_img0_8x8x3d_97_rgba16f 8x8x4 min ") && strstr(im, "\npass_0000_td_64x32_129_d24s8 64x32x1 min 0"));
    free(got), free(b), free(im);
}

// ---- random frames
static const VkFormat pool[] = {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_B10G11R11_UFLOAT_PACK32, VK_FORMAT_R8_UNORM, VK_FORMAT_R16_SFLOAT,
                                VK_FORMAT_BC1_RGB_UNORM_BLOCK, VK_FORMAT_BC7_UNORM_BLOCK, VK_FORMAT_D16_UNORM, VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_R4G4B4A4_UNORM_PACK16};
static void random_frames(const char *folder, uint32_t seed) {
    int c = (int)(seed % 6);
    rs ^= seed * 0x9e3779b97f4a7c15ull;
    for (int i = 0; i < 20; i++) rnd(2);
    set[n_set][0] = "TOTK_DUMP_DIR", set[n_set++][1] = folder;
    set[n_set][0] = "TOTK_DUMP", set[n_set++][1] = c == 1 || c == 3 ? "w4000.5" : "5";    // frame 5, or 6 by the clock
    uint64_t last = c == 1 || c == 3 ? 6 : 5;
    if (c == 1) set[n_set][0] = "TOTK_DUMP_LOG", set[n_set++][1] = "w2000";
    if (c == 2) set[n_set][0] = "TOTK_DUMP_LOG", set[n_set++][1] = "3";
    if (c == 3 || c == 4) set[n_set][0] = "TOTK_DUMP_UBO", set[n_set++][1] = c == 3 ? "1" : "99999";
    if (c == 4 && !kept_files) set[n_set][0] = "TOTK_DUMP_SKIP_RUNS", set[n_set++][1] = "1";
    if (c == 5 || c == 2) set[n_set][0] = "TOTK_DUMP_TEX", set[n_set++][1] = "3,7,1100x1000,12";
    if (c == 5) set[n_set][0] = "TOTK_DUMP_BUF", set[n_set++][1] = "0x5010:128:3:12:5:3";
    if (c == 1 || c == 3) world_us = -1;
    vk_dump_init();
    int n_fail = kept_files ? 0 : 4;
    for (int i = 0; i < TEX - 5; i++) {   // the last five slots stay empty
        VkFormat f = i == 6 ? VK_FORMAT_R8_UNORM : pool[rnd(10)];
        int depth = f == VK_FORMAT_D16_UNORM || f == VK_FORMAT_D24_UNORM_S8_UINT, vol = !depth && rnd(6) == 0;
        if (kept_files && depth && (i == 2 || i == 6 || i == 11)) f = VK_FORMAT_R8_UNORM, depth = 0;   // the old dump copied an asked-for depth texture as colour
        texture(i, f, vol ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D, i == 6 ? 1100 : 1 + rnd(90), i == 6 ? 1000 : 1 + rnd(60), vol ? 1 + rnd(6) : 1, 1 + rnd(3), vol ? 1 : 1 + rnd(3));
        if (rnd(9) == 0 && !vol) img[i].samples = 4;
        if ((viewed[i] = rnd(3) == 0)) views[i] = (view_t){.set_levels = rnd(2), .base_level = (uint8_t)rnd(3), .nlevels = 1, .set_layers = rnd(2), .min_layer = (uint16_t)rnd(3), .nlayers = 1, .set_format = rnd(2), .format = 0x30, .set_swizzle = rnd(2), .swz = {1, 0, 5, 4}};
    }
    for (int i = 0; i < 6000; i++) shaders[i].code[0] = (uint32_t)i * 2654435761u;
    for (int i = 0; i < 4096 * 4; i++) page[i] = (float)rnd(1000) / 8;
    static GfxShaderRes res[400];
    static VkPipeBinding bind[400];
    for (int i = 0; i < 400; i++) {
        int kind_ = (int)rnd(5);
        res[i] = (GfxShaderRes){.slot = (int16_t)(kind_ == GFX_RES_TEX ? (int)rnd(131) - 1 : kind_ == GFX_RES_IMG ? (int)rnd(34) - 1 : (int)rnd(22)), .type = (uint16_t)(rnd(7) | rnd(8) << 8), .flags = (uint8_t)rnd(8),
                                .cbuf_slot = (int8_t)rnd(3), .handle = (uint16_t)rnd(200), .separate = rnd(12) == 0};
        bind[i] = (VkPipeBinding){.stage = (uint8_t)(rnd(2) ? GFX_STAGE_VS : GFX_STAGE_FS), .kind = (uint8_t)kind_, .count = (uint16_t)rnd(3), .res = kind_ == VK_PIPE_SUPPORT ? NULL : &res[i],
            .type = kind_ == GFX_RES_IMG ? rnd(5) ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER : rnd(9) ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER};
    }
    static VkPipeBinding comp[400];
    memcpy(comp, bind, sizeof comp);
    for (int i = 0; i < 400; i++) comp[i].stage = GFX_STAGE_CS;
    prog_t prog = {.serial = 5};
    for (uint64_t f = 1; f <= last + 1; f++) {
        for (int i = 0; i < (kept_files ? 60 : 150); i++) {
            ex.prog = rnd(9) ? &prog : NULL, ex.fence = f * 1000 + (uint64_t)i / 4, ex.pass_w = rnd(99), ex.pass_h = 7, ex.pass_layers = 1;
            for (int k = 0; k < 40; k++) {
                int st = (int[]){0, 1, 5}[rnd(3)];
                uint64_t h = rnd(5) ? handle((int)rnd(TEX), (int)rnd(20)) : 0;
                if (rnd(3)) ex.tex[st][rnd(128)] = h;
                else if (!kept_files || !h || img[(h & 0xfffff) - 1].type != VK_IMAGE_TYPE_3D) ex.img[st][rnd(32)] = h;   // `files`: no written volumes, the old dump copied those twice
                ex.ssbo[st][rnd(16)] = (p_bind_buf){.addr = rnd(3) ? 0x5000 + rnd(64) : 0, .size = rnd(64)};
                ex.ubo[st][rnd(18)] = (p_bind_buf){.addr = rnd(4) ? (uintptr_t)(page + 4 * rnd(4096)) : rnd(2) ? 0x99 : 0, .size = rnd(3) ? rnd(300) : 0};
            }
            if (rnd(4) == 0) {
                VkPipeInfo info = {.n_bindings = rnd(9), .bindings = comp + rnd(390)};
                gpu_mem[rnd(256)] = (uint8_t)rnd(256);
                vk_dump_dispatch(&ex, SHADER(rnd(6000)), (VkPipeline)(uintptr_t)1, &info, &(p_dispatch){(int)rnd(9), 2, 1, rnd(999)});
            } else {
                if (rnd(4)) {
                    memset(ex.color, 0, sizeof ex.color), memset(&ex.depth, 0, sizeof ex.depth);
                    for (int k = 0; k < 9; k++) {
                        int id = (int)rnd(TEX - 5), deep = img[id].aspect != VK_IMAGE_ASPECT_COLOR_BIT;
                        if (rnd(2) || (k == 8) != deep || id == 6) continue;
                        VkExecTarget *t = k < 8 ? &ex.color[k] : &ex.depth;
                        uint32_t level = rnd(img[id].levels), deepest = img[id].depth >> level ? img[id].depth >> level : 1;
                        target(t, id, level, img[id].type == VK_IMAGE_TYPE_3D ? rnd(deepest) : rnd(img[id].layers));
                        if (rnd(12) == 0) t->image = VK_NULL_HANDLE;
                    }
                }
                for (int k = 0, n = (int)rnd(i % 20 ? 6 : 90); k < n; k++) {
                    int at = (int)rnd(40) * 9;
                    VkPipeInfo info = {.n_bindings = (uint32_t)(at % 7 + 2), .bindings = bind + at};
                    VkPipeState st = {.vs = SHADER(rnd(6000)), .fs = rnd(9) ? SHADER(rnd(6000)) : NULL, .prim = (int)rnd(7)};
                    vk_dump_draw(&ex, &st, (VkPipeline)(uintptr_t)(at + 1), &info);
                    if (rnd(3) == 0) ex.tex[1][rnd(128)] = 0;
                }
                gpu_mem[rnd(256)] = (uint8_t)rnd(256);
                if (f == last && n_fail && !fail_in) unmapped = n_fail-- % 2, fail_in = 1 + (int)rnd(4);
                vk_dump_pass_end(&ex);
            }
            CHECK(!open_copy);
            if (rnd(3) == 0) complete(ex.fence - 1);
        }
        CHECK(f <= last || (!n_todo && !live));
        present(f);
        fail_in = unmapped = 0;
        if (f < last && c != 1 && c != 2) CHECK(kept_files || !commands);
    }
    CHECK(!n_todo && !live && commands && pictures && (kept_files || failures == 4));

    // passes.txt and images.txt tell of the same pictures, and those are there
    char *p = whole_file(folder, "passes.txt"), *im = whole_file(folder, "images.txt");
    int named = 0, listed = 0;
    for (char *q = p; (q = strstr(q, " -> pass_")); q++) {
        char name[200], line[220];
        char *end = strstr(q, ".png");
        CHECK(end), snprintf(name, sizeof name, "%.*s", (int)(end - q - 4), q + 4);
        if (end[4] != '\n') { CHECK(!strncmp(end + 4, " skipped: ", 10)); continue; }
        named++;
        snprintf(line, sizeof line, "%s ", name);
        CHECK(strstr(im, line));
        strcat(name, ".png");
        char *there = whole_file(folder, name);
        CHECK(there), free(there);
    }
    for (char *q = im; (q = strchr(q, '\n')); q++) listed++;
    CHECK(named == listed || kept_files);
    printf("seed %u: %d pictures of %d images, %d commands\n", seed, pictures, named, commands);
    free(p), free(im);
}

int main(int argc, char **argv) {
    const char *what = argc > 1 ? argv[1] : "scene";
    char folder[400];
    snprintf(folder, sizeof folder, "%s", argc > 3 ? argv[3] : "dump_test_out");
    kept_files = !strcmp(what, "files");
    if (!strcmp(what, "scene")) scene(folder);
    else random_frames(folder, (uint32_t)atoi(argc > 2 ? argv[2] : "1"));
    if (!strcmp(what, "scene")) puts("vk_dump: the scene is right");
    return 0;
}
