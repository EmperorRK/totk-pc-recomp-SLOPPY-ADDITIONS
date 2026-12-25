// ASTC textures. The Switch's GPU samples them; few GPUs of PCs do. TOTK_ASTC says who takes them apart:
//   auto     the device itself where it reports textureCompressionASTC_LDR, else as gpu
//   gpu      a compute shader (shaders/astc_decode.comp) makes RGBA8 texels of them, the same to the bit as the CPU's
//   native   as auto, and the log says so when the device cannot
//   cpu      the uploading thread and its helpers (tex_astc_mt.c)
// With TOTK_ASTC_BC a second shader (shaders/bc3_encode.comp) makes BC3 blocks of the texels: 8 bits a texel in place of
// 32, somewhat blockier, and normal maps lose precision.
//
// An upload runs in steps (vk_astc_plan.c). In each the blocks go to scratch memory on the GPU, a dispatch for every part
// decodes them to the texels behind the blocks, with BC3 another one encodes those behind the texels, and the result is
// copied into the image. The next step uses the same scratch.
#include <stdlib.h>
#include <string.h>

#include "astc_decode_spv.h"
#include "astc_tables.h"
#include "bc3_encode_spv.h"
#include "cfg.h"
#include "host.h"
#include "platform/platform.h"
#include "vk.h"
#include "vk_astc_plan.h"
#include "vk_astc_time.h"

#define COMPUTE VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT
#define COPY VK_PIPELINE_STAGE_2_COPY_BIT
#define SHADER_READ VK_ACCESS_2_SHADER_STORAGE_READ_BIT
#define SHADER_WRITE VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT
#define COPY_READ VK_ACCESS_2_TRANSFER_READ_BIT
#define COPY_WRITE VK_ACCESS_2_TRANSFER_WRITE_BIT

typedef struct { uint32_t first_block, first_texel, width, height, block_w, block_h, across, slice, per_group, srgb; } DecodeParams;
typedef struct { uint32_t first_texel, first_block, width, height, across, slice; } EncodeParams;

typedef struct {
    VkDevice dev;                // what this was decided for; the probes make several
    int mode;                    // VK_ASTC_*
    VkPipeline decode, encode;   // encode: only when the textures are to be BC3
    VkPipelineLayout layout;     // of both
    VkDescriptorSetLayout sets;
    PFN_vkCmdPushDescriptorSetKHR push;
    VkBuffer tables;             // AstcTables
    VmaAllocation tables_mem;
    int tables_filled;           // or the copy is in an upload batch
} Decoder;
static PlatMutex lock = PLAT_MUTEX_INIT;
static Decoder the;
static uint64_t n_regions, n_texels, n_steps;   // since the start; under the upload batch's lock

// ---- what there is on a device
static VkPipeline make_pipeline(VkCtx *c, VkPipelineLayout layout, const uint32_t *code, size_t size) {
    const VkShaderModuleCreateInfo mi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = size, .pCode = code};
    VkShaderModule m;
    if (vkCreateShaderModule(c->device, &mi, NULL, &m) != VK_SUCCESS) return VK_NULL_HANDLE;
    const VkComputePipelineCreateInfo ci = {
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .layout = layout,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main"}};
    VkPipeline p;
    const VkResult r = vkCreateComputePipelines(c->device, VK_NULL_HANDLE, 1, &ci, NULL, &p);
    vkDestroyShaderModule(c->device, m, NULL);
    return r == VK_SUCCESS ? p : VK_NULL_HANDLE;
}

static void destroy(VkCtx *c, Decoder *d) {
    if (d->decode) vkDestroyPipeline(c->device, d->decode, NULL);
    if (d->encode) vkDestroyPipeline(c->device, d->encode, NULL);
    if (d->layout) vkDestroyPipelineLayout(c->device, d->layout, NULL);
    if (d->sets) vkDestroyDescriptorSetLayout(c->device, d->sets, NULL);
    if (d->tables) vmaDestroyBuffer(c->vma, d->tables, d->tables_mem);
    d->decode = d->encode = VK_NULL_HANDLE, d->layout = VK_NULL_HANDLE, d->sets = VK_NULL_HANDLE, d->tables = VK_NULL_HANDLE;
}

static int make_decoder(VkCtx *c, Decoder *d) {
    const uint64_t start = plat_now_ns();
    d->push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR");
    if (!d->push) return 0;
    VkDescriptorSetLayoutBinding b[3];
    for (uint32_t i = 0; i < 3; i++)
        b[i] = (VkDescriptorSetLayoutBinding){i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL};
    const VkDescriptorSetLayoutCreateInfo si = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                                .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                                .bindingCount = 3, .pBindings = b};
    if (vkCreateDescriptorSetLayout(c->device, &si, NULL, &d->sets) != VK_SUCCESS) return d->sets = VK_NULL_HANDLE, 0;
    const VkPushConstantRange params = {VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(DecodeParams)};
    const VkPipelineLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                           .pSetLayouts = &d->sets, .pushConstantRangeCount = 1, .pPushConstantRanges = &params};
    if (vkCreatePipelineLayout(c->device, &li, NULL, &d->layout) != VK_SUCCESS) return d->layout = VK_NULL_HANDLE, 0;
    const VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = sizeof(AstcTables),
                                   .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    const VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateBuffer(c->vma, &bi, &ai, &d->tables, &d->tables_mem, NULL) != VK_SUCCESS) return d->tables = VK_NULL_HANDLE, 0;
    d->decode = make_pipeline(c, d->layout, astc_decode_spv, sizeof astc_decode_spv);
    if (!d->decode) return 0;
    rt_log("vk: ASTC compute decoder ready (pipeline built in %.1f ms)", (double)(plat_now_ns() - start) / 1e6);
    return 1;
}

// Whether to store ASTC textures as BC3. Without a word in the settings: on GPUs whose memory they would fill as RGBA8.
// Under 5 GiB that is so (a GTX 1650 with 4 GiB went from 10-23 to 3-12 ms a frame, issue #87), and a GPU without memory
// of its own shares the computer's, however large its heap looks (737 MiB less after a minute in the field).
static int wants_bc3(VkCtx *c) {
    const char *said = cfg_get("TOTK_ASTC_BC");
    const VkFormatFeatureFlags need = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    int on;
    if (said && *said) on = *said != '0';
    else {
        VkDeviceSize most = 0;
        for (uint32_t h = 0; h < c->mem_props.memoryHeapCount; h++) {
            const VkMemoryHeap *heap = &c->mem_props.memoryHeaps[h];
            if ((heap->flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) && heap->size > most) most = heap->size;
        }
        const int shared = vk_mem_uma();
        on = shared || most < 5ull << 30;
        rt_log("vk: TOTK_ASTC_BC unset: BC3 %s (largest device-local heap %llu MiB%s)", on ? "on" : "off", (unsigned long long)(most >> 20),
               shared ? ", uma: system memory" : "");
    }
    if (!on) return 0;
    VkFormatProperties p;
    vkGetPhysicalDeviceFormatProperties(c->phys, VK_FORMAT_BC3_SRGB_BLOCK, &p);
    if ((p.optimalTilingFeatures & need) == need) return 1;
    rt_log("vk: TOTK_ASTC_BC: the device does not sample BC3; ASTC stays RGBA8");
    return 0;
}

static void decide(VkCtx *c, Decoder *d) {
    static const char *const names[] = {[VK_ASTC_CPU] = "cpu", [VK_ASTC_GPU] = "gpu", [VK_ASTC_NATIVE] = "native"};
    *d = (Decoder){.dev = c->device};
    const char *said = cfg_value("TOTK_ASTC");
    const int native = !strcmp(said, "native"), cpu = !strcmp(said, "cpu"), gpu = !strcmp(said, "gpu");
    if (!native && !cpu && !gpu && strcmp(said, "auto")) rt_log("vk: TOTK_ASTC=%s is not cpu, gpu, native or auto: auto", said);
    if (native && !c->has_astc_ldr) rt_log("vk: TOTK_ASTC=native: the device lacks textureCompressionASTC_LDR; gpu");
    d->mode = cpu ? VK_ASTC_CPU : !gpu && c->has_astc_ldr ? VK_ASTC_NATIVE : VK_ASTC_GPU;
    // The decoder is there for native too: a device may sample ASTC and still lack one of its formats.
    if (d->mode != VK_ASTC_CPU && !make_decoder(c, d)) {
        rt_log("vk: ASTC compute decoder unavailable on %s: ASTC decodes on the CPU", c->props.deviceName);
        destroy(c, d);
        if (d->mode == VK_ASTC_GPU) d->mode = VK_ASTC_CPU;
    }
    if (d->mode == VK_ASTC_GPU && wants_bc3(c)) {
        d->encode = make_pipeline(c, d->layout, bc3_encode_spv, sizeof bc3_encode_spv);
        rt_log(d->encode ? "vk: ASTC textures are encoded to BC3 after the decode (TOTK_ASTC_BC)"
                         : "vk: TOTK_ASTC_BC: the BC3 encoder pipeline failed; ASTC stays RGBA8");
    }
    rt_log("vk: ASTC textures: %s (textureCompressionASTC_LDR %d)", names[d->mode], c->has_astc_ldr);
}

static Decoder decoder(VkCtx *c) {   // decided by the first who asks on a device
    plat_mutex_lock_shared(&lock);
    Decoder d = the;
    plat_mutex_unlock_shared(&lock);
    if (d.dev == c->device) return d;
    plat_mutex_lock(&lock);
    if (the.dev != c->device) decide(c, &the);   // what was there went with its device
    d = the;
    plat_mutex_unlock(&lock);
    return d;
}

int vk_astc_mode(void) {
    VkCtx *c = vk_ctx();
    return c ? decoder(c).mode : VK_ASTC_CPU;
}

int vk_astc_native(VkFormat f) {
    const VkFormatFeatureFlags need = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT;
    if (vk_astc_mode() != VK_ASTC_NATIVE) return 0;
    VkFormatProperties p;
    vkGetPhysicalDeviceFormatProperties(vk_ctx()->phys, f, &p);
    return (p.optimalTilingFeatures & need) == need;
}

int vk_astc_gpu(void) {
    VkCtx *c = vk_ctx();
    return c && decoder(c).decode != VK_NULL_HANDLE;
}

int vk_astc_bc(void) {
    VkCtx *c = vk_ctx();
    return c && decoder(c).encode != VK_NULL_HANDLE;
}

// ---- an upload
static void barrier(VkCommandBuffer cb, VkPipelineStageFlags2 from, VkAccessFlags2 did, VkPipelineStageFlags2 to, VkAccessFlags2 will) {
    const VkMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = from, .srcAccessMask = did, .dstStageMask = to, .dstAccessMask = will};
    const VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cb, &d);
}

static void bind(VkCommandBuffer cb, const Decoder *d, VkPipeline p, const VkDescriptorBufferInfo *buf, uint32_t n) {
    VkWriteDescriptorSet w[3];
    for (uint32_t i = 0; i < n; i++)
        w[i] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = i, .descriptorCount = 1,
                                      .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &buf[i]};
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p);
    rec_push(d->push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, d->layout, 0, n, w);
}

static void dispatch(VkCommandBuffer cb, const Decoder *d, const void *params, uint32_t size, uint32_t x, uint32_t y, uint32_t z) {
    vkCmdPushConstants(cb, d->layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, size, params);
    vkCmdDispatch(cb, x, y, z);
}

static void fill_tables(VkCommandBuffer cb, const Decoder *d) {   // the first upload of a device; its first barrier covers this copy too
    plat_mutex_lock(&lock);
    const int filled = the.tables_filled;
    the.tables_filled = 1;
    plat_mutex_unlock(&lock);
    if (filled) return;
    AstcTables *t = malloc(sizeof *t);
    if (!t) rt_fatal("vk: out of memory (the ASTC tables)");
    astc_tables(t);
    VkBuffer from;
    memcpy(vk_staging(sizeof *t, &from, NULL), t, sizeof *t);
    free(t);
    const VkBufferCopy all = {0, 0, sizeof *t};
    vkCmdCopyBuffer(cb, from, d->tables, 1, &all);
}

static int few(int32_t volatile *n) { return plat_inc32(n) <= 16; }

// A BC3 block goes to a whole block of the image, and a part of a texture with 5x5 or 6x6 blocks may start inside one.
static int on_corners(const VkAstcRegion *rg, int n) {
    static volatile int32_t told;
    for (int i = 0; i < n; i++)
        if ((rg[i].offset.x | rg[i].offset.y) & 3) {
            if (few(&told))
                rt_log("vk: ASTC to BC3: region at %d,%d is not on a 4x4 block corner: texture left as it was", rg[i].offset.x, rg[i].offset.y);
            return 0;
        }
    return 1;
}

int vk_astc_record(VkCommandBuffer cb, VkBuffer src, VkDeviceSize src_size, const VkAstcRegion *rg, int n, uint32_t bw, uint32_t bh,
                   int srgb, int bc, VkImage img, VkImageAspectFlags aspect, VkBuffer readback) {
    static volatile int32_t told_cut, told_memory;
    (void)src_size;
    VkCtx *c = vk_ctx();
    if (!c || bw < 4 || bh < 4 || bw > 12 || bh > 12) return 0;
    const Decoder d = decoder(c);
    if (!d.decode || (bc && (!d.encode || !on_corners(rg, n)))) return 0;
    AstcPlan p;
    astc_plan(&p, rg, n, bw, bh, bc, cfg_bool("TOTK_ASTC_BAND"));
    if (!p.parts) return 1;
    if (p.parts > n && few(&told_cut))
        rt_log("vk: ASTC: %d regions (the first %ux%u, %u slices) decoded as %d parts of at most %d MiB of scratch (TOTK_ASTC_BAND)",
               n, rg->w, rg->h, rg->slices, p.parts, ASTC_STEP_MOST >> 20);

    VkDeviceSize grid = c->props.limits.minStorageBufferOffsetAlignment;
    if (grid < 16) grid = 16;
    const VkDeviceSize blocks = (p.blocks + grid - 1) / grid * grid, texels = (p.texels + grid - 1) / grid * grid;
    VkBuffer scratch;
    VmaAllocation scratch_mem;
    VkBufferCopy *in = malloc((size_t)p.parts * sizeof *in);
    VkBufferImageCopy *out = malloc((size_t)p.parts * sizeof *out);
    if (!in || !out) rt_fatal("vk: out of memory (the copies of an ASTC upload)");
    const int got = vk_scratch_buffer(blocks + texels + p.bc, &scratch, &scratch_mem) == VK_SUCCESS;
    if (!got && few(&told_memory))
        rt_log("vk: ASTC scratch buffer of %llu bytes failed: texture left undecoded", (unsigned long long)(blocks + texels + p.bc));
    if (got) {
        const VkDescriptorBufferInfo decode[3] = {{scratch, 0, blocks}, {scratch, blocks, texels}, {d.tables, 0, sizeof(AstcTables)}};
        const VkDescriptorBufferInfo encode[2] = {{scratch, blocks, texels}, {scratch, blocks + texels, p.bc}};
        const uint32_t per_group = bw * bh <= 64 ? 64 / (bw * bh) : 1;
        VkDeviceSize read_at = 0;
        fill_tables(cb, &d);
        astc_time_open(cb, bw, bh, rg, n);
        for (int first = 0, end; first < p.parts; first = end) {
            const AstcPart *part = &p.part[first];
            uint32_t count = 0;
            uint64_t step_texels = 0;
            for (end = first; end < p.parts && p.part[end].step == part->step; end++, count++) {
                const AstcPart *a = &p.part[end];
                const VkAstcRegion *r = &a->r;
                in[count] = (VkBufferCopy){r->src, a->blocks_at, (VkDeviceSize)a->across * a->down * r->slices * 16};
                out[count] = (VkBufferImageCopy){.bufferOffset = blocks + a->texels_at, .imageSubresource = {aspect, r->level, r->layer, 1},
                                                 .imageOffset = r->offset, .imageExtent = {r->w, r->h, r->slices}};
                if (bc) out[count].bufferOffset = blocks + texels + a->bc_at;
                step_texels += (uint64_t)r->w * r->h * r->slices;
            }
            vk_crumb(cb, VK_CRUMB_ASTC, ++n_steps);
            // The step before is done with what this one overwrites: its last barrier has the blocks' readers before this
            // copy, and the next one here has its copies out of the scratch before this step's shaders.
            vkCmdCopyBuffer(cb, src, scratch, count, in);
            barrier(cb, COPY, COPY_WRITE, COMPUTE, SHADER_READ);
            astc_time_step(cb, step_texels);
            bind(cb, &d, d.decode, decode, 3);
            for (const AstcPart *a = part; a < part + count; a++) {
                const DecodeParams q = {(uint32_t)(a->blocks_at / 16), (uint32_t)(a->texels_at / 4), a->r.w, a->r.h, bw, bh, a->across,
                                        a->across * a->down, per_group, srgb != 0};
                dispatch(cb, &d, &q, sizeof q, (a->across + per_group - 1) / per_group, a->down, a->r.slices);
            }
            astc_time_step_end(cb);
            if (bc) {
                barrier(cb, COMPUTE, SHADER_WRITE, COMPUTE, SHADER_READ);
                bind(cb, &d, d.encode, encode, 2);
                for (const AstcPart *a = part; a < part + count; a++) {
                    const uint32_t across = (a->r.w + 3) / 4, down = (a->r.h + 3) / 4;
                    const EncodeParams q = {(uint32_t)(a->texels_at / 4), (uint32_t)(a->bc_at / 16), a->r.w, a->r.h, across, across * down};
                    dispatch(cb, &d, &q, sizeof q, (across + 7) / 8, (down + 7) / 8, a->r.slices);
                }
            }
            barrier(cb, COMPUTE, SHADER_WRITE, COPY, COPY_READ);
            vkCmdCopyBufferToImage(cb, scratch, img, VK_IMAGE_LAYOUT_GENERAL, count, out);
            if (readback && !bc) {
                const VkBufferCopy step = {blocks, read_at, step_texels * 4};
                vkCmdCopyBuffer(cb, scratch, readback, 1, &step);
                read_at += step.size;
            }
        }
        if (read_at) barrier(cb, COPY, COPY_WRITE, VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
        astc_time_close(cb);
        vk_defer_buffer(scratch, scratch_mem);

        const uint64_t before = n_regions;
        n_regions += (uint64_t)n, n_texels += p.all_texels;
        if (!before || before / 1024 != n_regions / 1024) {
            rt_log("vk: ASTC: %llu regions, %.1f M texels decoded on the GPU so far", (unsigned long long)n_regions, (double)n_texels / 1e6);
            vk_astc_time_summary();
        }
    }
    free(in), free(out);
    astc_plan_free(&p);
    return got;
}

void vk_astc_stats(uint64_t *dispatches, uint64_t *texels) { *dispatches = n_regions, *texels = n_texels; }

void vk_astc_release(void) {
    VkCtx *c = vk_ctx();
    vk_astc_time_summary();
    astc_time_release();
    plat_mutex_lock(&lock);
    if (c && the.dev == c->device) destroy(c, &the);
    the = (Decoder){0};
    plat_mutex_unlock(&lock);
}
