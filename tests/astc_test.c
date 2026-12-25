// Test of the ASTC uploads (runtime/vk_astc.c, vk_astc_plan.c, vk_astc_time.c, astc_tables.c) on a pretended GPU that
// carries out what is recorded: copies move bytes, the two shaders write a number made of the block and the place. The
// image must then hold what every region asks for, each access must wait for the one before it on the same bytes, and the
// times must add up. The tables are compared with the CPU's decoder.
//   astc_test [random <seed>] [trace]
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "platform/platform.h"
#include "tex.h"
#include "vk.h"
#ifdef ASTC_SRC   // another file in place of runtime/vk_astc*.c
#include ASTC_SRC
#else
#include "astc_decode_spv.h"
#include "astc_tables.h"
#include "vk_astc_plan.h"
#endif

#define CHECK(c, ...) ((c) ? (void)0 : wrong(__LINE__, __VA_ARGS__))
static char said[1 << 16];
static size_t said_n;
static uint32_t seed = 1;
static _Noreturn void wrong(int line, const char *f, ...) {
    va_list a;
    va_start(a, f);
    printf("line %d: ", line), vprintf(f, a), printf("\n%s", said);
    va_end(a);
    exit(1);
}
static uint32_t rnd(uint32_t n) { seed = seed * 1664525u + 1013904223u; return (seed >> 8) % n; }
void rt_log(const char *f, ...) {
    va_list a;
    va_start(a, f);
    if (said_n > sizeof said - 4096) said_n = 0;
    said_n += (size_t)vsnprintf(said + said_n, 2048, f, a);
    va_end(a);
    said[said_n++] = '\n', said[said_n] = 0;
}
void rt_fatal(const char *f, ...) { CHECK(0, "fatal: %s", f); }

// ---- the rest of the port
static const char *s_mode, *s_bc, *s_band = "1", *s_time;
const char *cfg_get(const char *n) { return !strcmp(n, "TOTK_ASTC") ? s_mode : !strcmp(n, "TOTK_ASTC_BC") ? s_bc : !strcmp(n, "TOTK_ASTC_BAND") ? s_band : !strcmp(n, "TOTK_ASTC_TIME") ? s_time : (CHECK(0, "asked for %s", n), ""); }
const char *cfg_value(const char *n) {
    CHECK(strcmp(n, "TOTK_ASTC_TIME"), "TOTK_ASTC_TIME has no default");
    const char *v = cfg_get(n);
    return v && *v ? v : !strcmp(n, "TOTK_ASTC") ? "auto" : !strcmp(n, "TOTK_ASTC_BAND") ? "1" : "";
}
int cfg_bool(const char *n) { return strcmp(cfg_value(n), "0") != 0; }
static int locks, uma, time_ok = 1, valid_bits = 40, fail, step, objects;   // fail: the how-manieth creation fails
void plat_mutex_lock(PlatMutex *m) { (void)m, CHECK(!locks++, "a lock inside a lock"); }
void plat_mutex_unlock(PlatMutex *m) { (void)m, locks--; }
void plat_mutex_lock_shared(PlatMutex *m) { plat_mutex_lock(m); }
void plat_mutex_unlock_shared(PlatMutex *m) { plat_mutex_unlock(m); }
uint64_t plat_now_ns(void) { return 0; }
int vk_mem_uma(void) { return uma; }
static VkCtx ctx;
static int no_ctx;
VkCtx *vk_ctx(void) { return no_ctx ? NULL : &ctx; }
static int crumbs, idle;   // idle: the GPU does nothing, only the times count
void vk_crumb(VkCommandBuffer cb, int kind, uint64_t n) { (void)cb, (void)n, CHECK(kind == VK_CRUMB_ASTC, "crumb %d", kind), crumbs++; }

// ---- creating things: counted, and any one can fail
static int breaks(void) { return ++step == fail; }
#define MAKE(name, Info, Handle, what) VKAPI_ATTR VkResult VKAPI_CALL name(VkDevice d, const Info *i, const VkAllocationCallbacks *a, Handle *o) { \
    (void)a; CHECK(d == ctx.device && i, "device"); if (breaks()) { *o = (Handle)(uintptr_t)0xBAD; return VK_ERROR_OUT_OF_DEVICE_MEMORY; } objects++; what; return VK_SUCCESS; }
#define DROP(name, Handle) VKAPI_ATTR void VKAPI_CALL name(VkDevice d, Handle h, const VkAllocationCallbacks *a) { (void)a; CHECK(d == ctx.device && h && (uintptr_t)h != 0xBAD, #name); objects--; }
static size_t decode_size;
static int decoding_module;
MAKE(vkCreateShaderModule, VkShaderModuleCreateInfo, VkShaderModule, decoding_module = i->codeSize == decode_size; *o = (VkShaderModule)(uintptr_t)(decoding_module ? 0x51 : 0x52))
MAKE(vkCreateDescriptorSetLayout, VkDescriptorSetLayoutCreateInfo, VkDescriptorSetLayout, CHECK(i->bindingCount == 3 && i->flags == VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR, "push"); *o = (VkDescriptorSetLayout)(uintptr_t)0x61)
static uint32_t push_size;
static void pool_made(void);
MAKE(vkCreatePipelineLayout, VkPipelineLayoutCreateInfo, VkPipelineLayout, push_size = i->pPushConstantRanges[0].size; *o = (VkPipelineLayout)(uintptr_t)0x62)
MAKE(vkCreateQueryPool, VkQueryPoolCreateInfo, VkQueryPool, CHECK(i->queryCount == 512 && i->queryType == VK_QUERY_TYPE_TIMESTAMP, "queries"); pool_made(); *o = (VkQueryPool)(uintptr_t)0x63)
VKAPI_ATTR VkResult VKAPI_CALL vkCreateComputePipelines(VkDevice d, VkPipelineCache c, uint32_t n, const VkComputePipelineCreateInfo *i, const VkAllocationCallbacks *a, VkPipeline *o) {
    (void)d, (void)c, (void)a;
    CHECK(n == 1 && i->layout == (VkPipelineLayout)(uintptr_t)0x62 && !strcmp(i->stage.pName, "main"), "pipeline");
    if (breaks()) { *o = VK_NULL_HANDLE; return VK_ERROR_OUT_OF_HOST_MEMORY; }
    objects++, *o = (VkPipeline)((uintptr_t)i->stage.module + 0x20);   // 0x71 decodes, 0x72 encodes
    return VK_SUCCESS;
}
DROP(vkDestroyShaderModule, VkShaderModule) DROP(vkDestroyDescriptorSetLayout, VkDescriptorSetLayout) DROP(vkDestroyPipelineLayout, VkPipelineLayout) DROP(vkDestroyPipeline, VkPipeline)
static void pool_gone(void);
VKAPI_ATTR void VKAPI_CALL vkDestroyQueryPool(VkDevice d, VkQueryPool h, const VkAllocationCallbacks *a) { (void)a; CHECK(d == ctx.device && (uintptr_t)h == 0x63, "pool"); pool_gone(), objects--; }
static int no_push;
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice d, const char *n) { (void)d; CHECK(!strcmp(n, "vkCmdPushDescriptorSetKHR"), "%s", n); return no_push ? NULL : (PFN_vkVoidFunction)(uintptr_t)1; }
static VkFormatFeatureFlags bc_can, astc_can;
VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFormatProperties(VkPhysicalDevice p, VkFormat f, VkFormatProperties *o) { (void)p; memset(o, 0, sizeof *o); o->optimalTilingFeatures = f == VK_FORMAT_BC3_SRGB_BLOCK ? bc_can : astc_can; }
VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFeatures2(VkPhysicalDevice p, VkPhysicalDeviceFeatures2 *o) { (void)p; ((VkPhysicalDeviceVulkan12Features *)o->pNext)->hostQueryReset = time_ok; }
VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceQueueFamilyProperties(VkPhysicalDevice p, uint32_t *n, VkQueueFamilyProperties *o) { (void)p; if (o) o[1].timestampValidBits = (uint32_t)valid_bits; *n = 2; }

// ---- memory, and who touched it since when
typedef struct { uint8_t *p; VkDeviceSize n; } Mem;
static Mem mem[8];   // 1 source, 2 readback, 3 the tables, 4 their staging, 5 scratch
#define MEM(b) ({ const uintptr_t k_ = (uintptr_t)(b); CHECK(k_ > 0 && k_ < 8 && mem[k_].p, "buffer %d", (int)k_); &mem[k_]; })
typedef struct { uintptr_t buf; VkDeviceSize at, end; int write, made, seen; VkPipelineStageFlags2 stage, reached; VkAccessFlags2 access, visible; } Touch;
static Touch touch[1 << 12];
static int touches;
static void use(VkBuffer b, VkDeviceSize at, VkDeviceSize n, VkPipelineStageFlags2 stage, VkAccessFlags2 access) {
    const Mem *m = MEM(b);
    const int write = (access & (VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT)) != 0;
    CHECK(n && at + n <= m->n, "%llu bytes at %llu of a buffer of %llu", (unsigned long long)n, (unsigned long long)at, (unsigned long long)m->n);
    for (int i = 0; i < touches; i++) {
        const Touch *t = &touch[i];
        if (t->buf != (uintptr_t)b || t->at >= at + n || at >= t->end || (!write && !t->write)) continue;
        CHECK((t->reached & stage) && (!t->write || t->made) && (write || (t->visible & access)), "buffer %d at %llu is used before what was done to it is over", (int)t->buf, (unsigned long long)at);
    }
    CHECK(touches < (int)(sizeof touch / sizeof *touch), "too many");
    touch[touches++] = (Touch){.buf = (uintptr_t)b, .at = at, .end = at + n, .write = write, .stage = stage, .access = access};
}
VKAPI_ATTR void VKAPI_CALL vkCmdPipelineBarrier2(VkCommandBuffer cb, const VkDependencyInfo *d) {
    (void)cb;
    CHECK(d->memoryBarrierCount == 1 && !d->bufferMemoryBarrierCount, "barrier");
    const VkMemoryBarrier2 *b = d->pMemoryBarriers;
    for (int i = 0; i < touches; i++) {
        Touch *t = &touch[i];
        if (!((t->stage | t->reached) & b->srcStageMask)) continue;
        if ((t->stage & b->srcStageMask) && (t->access & b->srcAccessMask)) t->made = 1;
        t->reached |= b->dstStageMask;
        if (t->made) t->visible |= b->dstAccessMask;
    }
}
static VkDeviceSize scratch_most;
static int scratches, defers, scratch_fails, tables_sent;
VkResult vk_scratch_buffer(VkDeviceSize n, VkBuffer *b, VmaAllocation *a) {
    if (scratch_fails) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    CHECK(!mem[5].p, "two scratch buffers");
    mem[5] = (Mem){malloc(n), n}, memset(mem[5].p, 0xEE, idle ? 0 : n);
    if (n > scratch_most) scratch_most = n;
    *b = (VkBuffer)(uintptr_t)5, *a = (VmaAllocation)(uintptr_t)5, scratches++;
    return VK_SUCCESS;
}
void vk_defer_buffer(VkBuffer b, VmaAllocation a) { CHECK((uintptr_t)b == 5 && (uintptr_t)a == 5, "deferred"); defers++; }
void *vk_staging(VkDeviceSize n, VkBuffer *b, VmaAllocation *a) { CHECK(!a && !mem[4].p && !tables_sent++, "the tables again"); mem[4] = (Mem){malloc(n), n}; *b = (VkBuffer)(uintptr_t)4; return mem[4].p; }
VkResult vmaCreateBuffer(VmaAllocator v, const VkBufferCreateInfo *i, const VmaAllocationCreateInfo *ai, VkBuffer *b, VmaAllocation *a, VmaAllocationInfo *o) {
    (void)v, (void)ai, (void)o;
    if (breaks()) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    free(mem[3].p), mem[3] = (Mem){calloc(1, i->size), i->size}, *b = (VkBuffer)(uintptr_t)3, *a = (VmaAllocation)(uintptr_t)3, objects++;
    return VK_SUCCESS;
}
void vmaDestroyBuffer(VmaAllocator v, VkBuffer b, VmaAllocation a) { (void)v, (void)a; CHECK((uintptr_t)b == 3, "destroyed"); free(mem[3].p), mem[3] = (Mem){0}, objects--; }

// ---- the commands
#define COMPUTE_ VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT
#define COPY_ VK_PIPELINE_STAGE_2_COPY_BIT
static VkPipeline bound;
static VkDescriptorBufferInfo set[3];
static uint32_t params[16];
static uint64_t ticks;    // the GPU's clock: a texel decoded takes 1, a copy 1000
VKAPI_ATTR void VKAPI_CALL vkCmdBindPipeline(VkCommandBuffer cb, VkPipelineBindPoint p, VkPipeline o) { (void)cb; CHECK(p == VK_PIPELINE_BIND_POINT_COMPUTE && o, "bound"); bound = o; }
void rec_push(PFN_vkCmdPushDescriptorSetKHR fn, VkCommandBuffer cb, VkPipelineBindPoint bp, VkPipelineLayout l, uint32_t s, uint32_t n, const VkWriteDescriptorSet *w) {
    (void)cb, (void)bp, (void)l;
    CHECK(fn && !s && n <= 3, "pushed");
    memset(set, 0, sizeof set);
    for (uint32_t i = 0; i < n; i++) {
        CHECK(w[i].descriptorType == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER && w[i].descriptorCount == 1 && w[i].dstBinding < 3, "descriptor");
        const VkDescriptorBufferInfo *b = w[i].pBufferInfo;
        CHECK(b->offset % ctx.props.limits.minStorageBufferOffsetAlignment == 0 && b->offset + b->range <= MEM(b->buffer)->n, "range of descriptor %u", i);
        set[w[i].dstBinding] = *b;
    }
}
VKAPI_ATTR void VKAPI_CALL vkCmdPushConstants(VkCommandBuffer cb, VkPipelineLayout l, VkShaderStageFlags s, uint32_t at, uint32_t n, const void *v) { (void)cb, (void)l, (void)s; CHECK(!at && n <= push_size, "constants"); memcpy(params, v, n); }
static uint32_t *words(int i, uint64_t at, uint64_t n, VkAccessFlags2 a) {   // n words at `at` of binding i, for the shader
    CHECK(set[i].buffer && (at + n) * 4 <= set[i].range, "outside binding %d", i);
    use(set[i].buffer, set[i].offset + at * 4, n * 4, COMPUTE_, a);
    return (uint32_t *)(MEM(set[i].buffer)->p + set[i].offset) + at;
}
static uint32_t texel(const uint32_t *block, uint32_t x, uint32_t y, uint32_t srgb) { return (block[(x + y) & 3] + x + 16 * y) * 2654435761u + srgb; }
static uint32_t over4(uint32_t v) { return (v + 3) / 4; }
static void encode(const uint32_t *t, uint32_t w, uint32_t h, uint32_t x, uint32_t y, uint32_t *o) {
    o[0] = o[1] = o[2] = o[3] = 0;
    for (uint32_t i = 0; i < 16; i++) {
        uint32_t tx = x * 4 + (i & 3), ty = y * 4 + (i >> 2);
        tx = tx < w ? tx : w - 1, ty = ty < h ? ty : h - 1;
        o[i & 3] = o[i & 3] * 31 + t[(size_t)ty * w + tx];
    }
}
static int dispatches;
VKAPI_ATTR void VKAPI_CALL vkCmdDispatch(VkCommandBuffer cb, uint32_t x, uint32_t y, uint32_t z) {
    (void)cb;
    dispatches++;
    CHECK(x && y && z && x < 65536 && y < 65536 && z < 65536, "a dispatch of %u %u %u", x, y, z);
    if ((uintptr_t)bound == 0x71) {
        const uint32_t w = params[2], h = params[3], bw = params[4], bh = params[5], across = params[6], slice = params[7];
#ifdef ASTC_SRC
        const uint32_t srgb = params[8], per = bw * bh <= 64 ? 64 / (bw * bh) : 1;
#else
        const uint32_t srgb = params[9], per = params[8];
        words(2, 0, sizeof(AstcTables) / 4, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        static AstcTables want;
        if (!want.shape[0]) astc_tables(&want);
        CHECK(!memcmp(mem[3].p, &want, sizeof want), "the tables are not on the GPU");
#endif
        CHECK(per * bw * bh <= 64 || per == 1, "%u blocks in a group", per);
        CHECK((per + 1) * bw * bh > 64, "only %u blocks in a group", per);
        CHECK(across == (w + bw - 1) / bw && y == (h + bh - 1) / bh && slice == across * y, "rows and slices");
        CHECK((uint64_t)x * per >= across && (uint64_t)(x - 1) * per < across, "%u groups for %u blocks", x, across);
        const uint32_t *b = words(0, (uint64_t)params[0] * 4, (uint64_t)slice * z * 4, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        uint32_t *t = words(1, params[1], (uint64_t)w * h * z, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        ticks += (uint64_t)w * h * z;
        if (idle) return;
        for (uint32_t k = 0; k < z; k++) for (uint32_t j = 0; j < h; j++) for (uint32_t i = 0; i < w; i++)
            *t++ = texel(b + 4 * ((size_t)k * slice + (size_t)(j / bh) * across + i / bw), i % bw, j % bh, srgb);
        return;
    }
    CHECK((uintptr_t)bound == 0x72, "no pipeline");
    const uint32_t w = params[2], h = params[3], across = params[4], slice = params[5];
    CHECK(across == over4(w) && slice == across * over4(h) && x == (across + 7) / 8 && y == (over4(h) + 7) / 8, "BC3 rows and slices");
    const uint32_t *t = words(0, params[0], (uint64_t)w * h * z, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
    uint32_t *o = words(1, (uint64_t)params[1] * 4, (uint64_t)slice * z * 4, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    for (uint32_t k = 0; k < z; k++, t += (size_t)w * h) for (uint32_t j = 0; j < over4(h); j++) for (uint32_t i = 0; i < across; i++, o += 4) encode(t, w, h, i, j, o);
}
VKAPI_ATTR void VKAPI_CALL vkCmdCopyBuffer(VkCommandBuffer cb, VkBuffer from, VkBuffer to, uint32_t n, const VkBufferCopy *c) {
    (void)cb;
    CHECK(n, "an empty copy");
    for (uint32_t i = 0; i < n; i++) {
        if ((uintptr_t)from > 2 && (uintptr_t)from != 4) use(from, c[i].srcOffset, c[i].size, COPY_, VK_ACCESS_2_TRANSFER_READ_BIT);
        use(to, c[i].dstOffset, c[i].size, COPY_, VK_ACCESS_2_TRANSFER_WRITE_BIT);
        CHECK(c[i].srcOffset + c[i].size <= MEM(from)->n, "copied from outside");
        memcpy(MEM(to)->p + c[i].dstOffset, MEM(from)->p + c[i].srcOffset, c[i].size);
    }
    ticks += 1000;
}
enum { REGIONS = 12 };
static VkAstcRegion region[REGIONS];
static uint8_t *image[REGIONS];   // what the image holds where region i goes: texels, or BC3 blocks
static int regions, image_bc;
VKAPI_ATTR void VKAPI_CALL vkCmdCopyBufferToImage(VkCommandBuffer cb, VkBuffer from, VkImage img, VkImageLayout l, uint32_t n, const VkBufferImageCopy *c) {
    (void)cb;
    CHECK((uintptr_t)img == 0x99 && l == VK_IMAGE_LAYOUT_GENERAL && n, "image copy");
    for (; n--; c++) {
        int k = 0;
        while (k < regions && (region[k].level != c->imageSubresource.mipLevel || region[k].layer != c->imageSubresource.baseArrayLayer)) k++;
        CHECK(k < regions && c->imageSubresource.layerCount == 1 && c->imageSubresource.aspectMask == VK_IMAGE_ASPECT_COLOR_BIT, "a place nobody asked for");
        const VkAstcRegion *r = &region[k];
        const uint32_t unit = image_bc ? 4 : 1, bytes = image_bc ? 16 : 4, x = (uint32_t)(c->imageOffset.x - r->offset.x), y = (uint32_t)(c->imageOffset.y - r->offset.y), z = (uint32_t)(c->imageOffset.z - r->offset.z);
        const VkExtent3D e = c->imageExtent;
        CHECK(!x && e.width == r->w && y + e.height <= r->h && z + e.depth <= r->slices && y % unit == 0 && (e.height % unit == 0 || y + e.height == r->h), "a part in the wrong place");
        const uint32_t across = (r->w + unit - 1) / unit, down = (e.height + unit - 1) / unit, all = (r->h + unit - 1) / unit;
        CHECK((!c->bufferRowLength || c->bufferRowLength == across * unit) && (!c->bufferImageHeight || c->bufferImageHeight == down * unit) && c->bufferOffset % bytes == 0, "rows");
        const VkDeviceSize size = (VkDeviceSize)across * down * e.depth * bytes;
        use(from, c->bufferOffset, size, COPY_, VK_ACCESS_2_TRANSFER_READ_BIT);
        for (uint32_t s = 0; s < e.depth; s++)
            if (!idle) memcpy(image[k] + ((size_t)(z + s) * all + y / unit) * across * bytes, MEM(from)->p + c->bufferOffset + size / e.depth * s, size / e.depth);
    }
    ticks += 1000;
}

// ---- timestamps: 0 reset, 1 recorded, 2 there
static struct { int state; uint32_t turn; uint64_t v; } query[512];
static uint32_t turns;
static int pool_there;
VKAPI_ATTR void VKAPI_CALL vkCmdWriteTimestamp2(VkCommandBuffer cb, VkPipelineStageFlags2 s, VkQueryPool p, uint32_t q) {
    (void)cb, (void)s;
    CHECK((uintptr_t)p == 0x63 && pool_there && q < 512 && !query[q].state, "query %u is not ready", q);
    query[q].state = 1, query[q].turn = ++turns, query[q].v = ticks & ((1ull << valid_bits) - 1);
}
VKAPI_ATTR void VKAPI_CALL vkResetQueryPool(VkDevice d, VkQueryPool p, uint32_t q, uint32_t n) {
    (void)d, (void)p;
    CHECK(q + n <= 512, "queries");
    for (; n--; q++) { CHECK(query[q].state != 1, "query %u is reset while the GPU may write it", q); query[q].state = 0; }
}
VKAPI_ATTR VkResult VKAPI_CALL vkGetQueryPoolResults(VkDevice d, VkQueryPool p, uint32_t q, uint32_t n, size_t size, void *o, VkDeviceSize stride, VkQueryResultFlags f) {
    (void)d, (void)p;
    CHECK(size >= n * stride && f == (VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT), "results");
    for (uint32_t i = 0; i < n; i++) {
        uint64_t *v = (uint64_t *)((char *)o + i * stride);
        v[1] = query[q + i].state == 2, v[0] = v[1] ? query[q + i].v : 0xDEAD;
    }
    return VK_SUCCESS;
}
static void gpu_at(uint32_t turn) { for (int i = 0; i < 512; i++) if (query[i].state == 1 && query[i].turn <= turn) query[i].state = 2; }
static void gpu_done(void) { gpu_at(turns); }

static void pool_made(void) { CHECK(!pool_there, "two pools"); pool_there = 1, memset(query, 0, sizeof query); }
static void pool_gone(void) { pool_there = 0; }

// ---- an upload, checked
static uint8_t *source;
static size_t source_size = 24 << 20;
static uint64_t my_texels[13][13];
static int upload(uint32_t bw, uint32_t bh, int srgb, int bc, int back) {
    size_t texels = 0;
    for (int i = 0; i < regions; i++) {
        const VkAstcRegion *r = &region[i];
        texels += (size_t)r->w * r->h * r->slices;
        const size_t room = (size_t)(r->w + 3) * (r->h + 3) * (r->slices + 1) * 4;
        image[i] = malloc(room);
        if (!idle) memset(image[i], 0x77, room);
    }
    image_bc = bc, touches = 0, scratches = defers = dispatches = crumbs = 0;
    mem[1] = (Mem){source, source_size}, mem[2] = (Mem){malloc(texels * 4 + 4), texels * 4 + 4};
    const int ok = vk_astc_record((VkCommandBuffer)(uintptr_t)8, (VkBuffer)(uintptr_t)1, source_size, region, regions, bw, bh, srgb, bc, (VkImage)(uintptr_t)0x99, VK_IMAGE_ASPECT_COLOR_BIT, back ? (VkBuffer)(uintptr_t)2 : VK_NULL_HANDLE);
    CHECK(scratches == defers, "%d scratch buffers, %d given back", scratches, defers);
    CHECK(ok || (!touches && !dispatches), "recorded something and failed");
    if (ok) {
        my_texels[bw][bh] += texels;
        uint32_t *b = (uint32_t *)mem[2].p;
        if (back && !bc && texels) {
            const Touch *t = touch + touches - 1;
            while (t->buf != 2) t--;
            CHECK((t->visible & VK_ACCESS_2_HOST_READ_BIT) && (t->reached & VK_PIPELINE_STAGE_2_HOST_BIT), "the read back is not for the CPU yet");
        }
        for (int i = 0; bc && i < touches; i++) CHECK(touch[i].buf != 2, "BC3 blocks are not read back");
        for (int i = 0; i < regions && !idle; i++) {
            const VkAstcRegion *r = &region[i];
            const uint32_t across = (r->w + bw - 1) / bw, slice = across * ((r->h + bh - 1) / bh);
            uint32_t *t = malloc((size_t)r->w * r->h * 4 + 4), *o = (uint32_t *)image[i];
            for (uint32_t z = 0; z < r->slices; z++) {
                const uint32_t *s = (const uint32_t *)(source + r->src) + 4 * (size_t)z * slice;
                uint32_t *q = t;
                for (uint32_t y = 0; y < r->h; y++) for (uint32_t x = 0; x < r->w; x++) *q++ = texel(s + 4 * ((size_t)(y / bh) * across + x / bw), x % bw, y % bh, (uint32_t)srgb);
                const size_t n = (size_t)r->w * r->h;
                if (back && !bc) { CHECK(!memcmp(b, t, n * 4), "region %d slice %u: read back differs", i, z); b += n; }
                if (!bc) { CHECK(!memcmp(o, t, n * 4), "region %d slice %u of %ux%ux%u: the image differs", i, z, r->w, r->h, r->slices); o += n; continue; }
                for (uint32_t y = 0; y < over4(r->h); y++) for (uint32_t x = 0; x < over4(r->w); x++, o += 4) {
                    uint32_t want[4];
                    encode(t, r->w, r->h, x, y, want);
                    CHECK(!memcmp(o, want, 16), "region %d slice %u: BC3 block %u,%u differs", i, z, x, y);
                }
            }
            free(t);
        }
    }
    for (int i = 0; i < regions; i++) free(image[i]);
    for (int i = 2; i < 6; i++) if (i != 3) free(mem[i].p), mem[i] = (Mem){0};
    return ok;
}
static void one(uint32_t w, uint32_t h, uint32_t slices) { regions = 1, region[0] = (VkAstcRegion){.w = w, .h = h, .slices = slices}; }

static void device(int n) {
    vk_astc_release();
    CHECK(!objects, "%d objects are left", objects);
    tables_sent = 0;
    memset(query, 0, sizeof query);
    memset(&ctx, 0, sizeof ctx);
    ctx.device = (VkDevice)(uintptr_t)(0x100 + n), ctx.gfx_family = 1;
    ctx.props.limits.timestampPeriod = 1000, ctx.props.limits.minStorageBufferOffsetAlignment = 16u << rnd(5);
    ctx.mem_props.memoryHeapCount = 2, ctx.mem_props.memoryHeaps[0] = (VkMemoryHeap){64ull << 30, 0}, ctx.mem_props.memoryHeaps[1] = (VkMemoryHeap){(uint64_t)16 << 30, VK_MEMORY_HEAP_DEVICE_LOCAL_BIT};
    bc_can = astc_can = ~0u, uma = 0, fail = 0, step = 0, no_push = 0, s_mode = s_bc = NULL, s_band = "1", scratch_fails = 0;
}

static const uint8_t sizes[14][2] = {{4, 4}, {5, 4}, {5, 5}, {6, 5}, {6, 6}, {8, 5}, {8, 6}, {8, 8}, {10, 5}, {10, 6}, {10, 8}, {10, 10}, {12, 10}, {12, 12}};

// ---- the tables against the CPU's decoder
#ifndef ASTC_SRC
static uint32_t sum_of(const void *p, size_t n) { uint32_t h = 2166136261u; for (size_t i = 0; i < n; i++) h = (h ^ ((const uint8_t *)p)[i]) * 16777619u; return h; }
static void tables(void) {
    static AstcTables t;
    astc_tables(&t);
    for (int s = 0; s < 14; s++) for (uint32_t m = 0; m < 2048; m++) {   // allowed or not: a block with one partition of grey
        const uint32_t bw = sizes[s][0], bh = sizes[s][1], v = t.mode[m];
        if ((m & 0x1FF) == 0x1FC) { CHECK(!v, "a void extent has mode %x", v); continue; }
        uint8_t b[16] = {(uint8_t)m, (uint8_t)(m >> 8)}, out[576];
        const int want = astc_decode_block(b, bw, bh, 0, out), got = v && (v & 15) <= bw && (v >> 4 & 15) <= bh;
        CHECK(want == got, "mode %x with %ux%u: %d, the CPU says %d", m, bw, bh, got, want);
    }
    // The other tables: the same as when they were compared value by value with the CPU's and gave its texels on a GPU.
    const uint32_t sums[] = {sum_of(t.mode, sizeof t.mode), sum_of(t.shape, sizeof t.shape), sum_of(t.trits, sizeof t.trits), sum_of(t.quints, sizeof t.quints), sum_of(t.level, sizeof t.level), sum_of(t.weight, sizeof t.weight), sum_of(t.colour, sizeof t.colour)};
    static const uint32_t want[] = {0x8bfe8b57, 0x8f9390db, 0xcbf1cff5, 0x647bfe1, 0x100a69c7, 0x181131dd, 0xfbfdf15b};
    for (int i = 0; i < 7; i++) CHECK(sums[i] == want[i], "table %d has the sum %#x, not %#x", i, sums[i], want[i]);
}
#endif

static void cases(void) {
    no_ctx = 1;
    CHECK(vk_astc_mode() == VK_ASTC_CPU && !vk_astc_gpu() && !vk_astc_bc() && !vk_astc_native(VK_FORMAT_ASTC_4x4_UNORM_BLOCK), "without a device");
    one(4, 4, 1);
    CHECK(!upload(4, 4, 0, 0, 0), "an upload without a device");
    no_ctx = 0;
    uint64_t a, b;
    double us;
    // A texture of a whole step, one over it, one of many slices, one with rows cut to 4: what it takes and that it is cut.
    device(1), s_time = "1";
    one(2048, 2048, 1);
    CHECK(upload(8, 8, 1, 0, 1) && crumbs == 1 && dispatches == 1, "%d steps", crumbs);
    one(3000, 3000, 1);
    CHECK(upload(8, 8, 1, 0, 0) && crumbs == 2 && dispatches == 2 && scratch_most <= (20 << 20) + 1024, "%d steps, %llu bytes", crumbs, (unsigned long long)scratch_most);
    one(512, 512, 121);
    CHECK(upload(8, 8, 0, 0, 1) && crumbs == 7, "%d steps", crumbs);
    CHECK(vk_astc_time_get(8, 8, &a, &b, &us) && !a, "times before the GPU is done");
    gpu_done();
    CHECK(vk_astc_time_get(8, 8, &a, &b, &us) && a == my_texels[8][8] && b == 10 && us == (double)a, "%llu texels, %llu steps, %f us", (unsigned long long)a, (unsigned long long)b, us);
    CHECK(!vk_astc_time_get(13, 4, &a, &b, &us), "times of 13x4");
    s_band = "0";
    one(3000, 3000, 1);
    CHECK(upload(8, 8, 1, 0, 0) && crumbs == 1, "TOTK_ASTC_BAND=0: %d steps", crumbs);
    vk_astc_stats(&a, &b);
    CHECK(a == 4 && b == 2048 * 2048 + 2 * 9000000 + 512 * 512 * 121, "%llu regions, %llu texels", (unsigned long long)a, (unsigned long long)b);
    CHECK(strstr(said, "largest decode so far 31.72 M texels (8x8; 1 regions, the first 512x512; 7 scratch chunks): dispatches 31719424 us of GPU time (1000000 us per M texel), 31740424 us"), "the largest");
    gpu_done(), vk_astc_time_summary();
    CHECK(strstr(said, "largest decode 31.72 M texels (8x8): dispatches 31719424 us GPU"), "the largest of all");
    device(2), s_bc = "1";
    CHECK(vk_astc_bc(), "BC3");
    one(2399, 3001, 1);
    CHECK(upload(5, 5, 0, 1, 1) && crumbs == 2, "%d steps", crumbs);
    one(2401, 3001, 1);
    CHECK(upload(6, 6, 0, 1, 0), "6x6");
    region[0].offset.y = 6;
    CHECK(!upload(5, 5, 0, 1, 0), "a region that starts inside a BC3 block");
    region[0].offset = (VkOffset3D){5};
    CHECK(!upload(5, 5, 0, 1, 0) && upload(5, 5, 0, 0, 0), "a region that starts inside a BC3 block");
    scratch_fails = 1;
    CHECK(!upload(5, 5, 0, 0, 0), "without scratch");
    scratch_fails = 0;
    CHECK(!upload(3, 5, 0, 0, 0) && !upload(5, 13, 0, 0, 0), "sizes ASTC does not have");
    for (int i = 0; i < 3; i++) one(i ? 5 : 0, i == 1 ? 0 : 5, i == 2 ? 0 : 1), CHECK(upload(4, 4, 0, 0, 0) && !dispatches, "nothing to do");
    regions = 2, region[1] = (VkAstcRegion){.w = 7, .h = 7, .slices = 1, .level = 1}, region[0].w = 0, region[0].slices = 1;
    CHECK(upload(4, 4, 0, 0, 0) && dispatches == 1, "a region of nothing and one of something");
    // Uploads the GPU does not finish: the queries run out, and nothing breaks.
    device(3), s_time = "1", vk_astc_time_enable(1);
    for (int i = 0; i < 100; i++) one(40 + i, 9, 1), CHECK(upload(4, 4, 0, 0, 0), "upload %d", i);
    gpu_done();
    one(3000, 3000, 10), region[0].src = 0, idle = 1, said_n = 0, said[0] = 0;
    for (int i = 0; i < 12; i++) CHECK(upload(12, 12, 0, 0, 0), "large upload %d", i);
    gpu_done(), one(8, 8, 1);
    for (int i = 0; i < 10; i++) CHECK(upload(4, 4, 0, 0, 0), "a small one");
    for (int i = 0; i < 12; i++) region[i] = (VkAstcRegion){.w = 3000, .h = 3000, .slices = 10, .level = (uint32_t)i};
    regions = 12;
    CHECK(upload(12, 12, 0, 0, 0), "one with more steps than there are queries");
    one(8, 8, 1);
    CHECK(upload(4, 4, 0, 0, 0), "one with none left");
    gpu_done(), vk_astc_time_summary();
    CHECK(strstr(said, "largest decode 90.00 M texels (12x12)") && !strstr(said, "scratch chunks): dispatches 1"), "the largest one that was timed in full");
    idle = 0;
    // The end of an upload is not there yet when its first step is.
    vk_astc_time_get(4, 4, &a, &b, &us);
    const uint64_t was = a;
    const uint32_t turn = turns;
    one(16, 16, 1), CHECK(upload(4, 4, 0, 0, 0), "a small one");
    for (uint32_t k = 1; k <= 4; k++) gpu_at(turn + k), vk_astc_time_get(4, 4, &a, &b, &us), CHECK(a == was + (k < 4 ? 0 : 256), "after %u of 4 timestamps: %llu texels", k, (unsigned long long)a);
    for (int i = 0; i < 3; i++) one(8, 8, 1), CHECK(upload(4, 4, 0, 0, 0), "after"), gpu_done();
    // A GPU without the timestamps: said once, uploads go on.
    device(4), time_ok = 0, vk_astc_time_enable(1), said_n = 0, said[0] = 0;
    one(8, 8, 1);
    CHECK(upload(4, 4, 0, 0, 0) && upload(4, 4, 0, 0, 0) && strstr(said, "ASTC decodes not timed"), "no timestamps");
    time_ok = 1;
    // Who decodes.
    static const struct { const char *said; int has, mode, gpu; } who[] = {{NULL, 0, VK_ASTC_GPU, 1}, {NULL, 1, VK_ASTC_NATIVE, 1}, {"native", 1, VK_ASTC_NATIVE, 1}, {"native", 0, VK_ASTC_GPU, 1}, {"gpu", 1, VK_ASTC_GPU, 1}, {"cpu", 1, VK_ASTC_CPU, 0}, {"what", 1, VK_ASTC_NATIVE, 1}, {"what", 0, VK_ASTC_GPU, 1}};
    for (int i = 0; i < 8; i++) {
        device(10 + i), s_mode = who[i].said, ctx.has_astc_ldr = who[i].has;
        CHECK(vk_astc_mode() == who[i].mode && vk_astc_gpu() == who[i].gpu && !vk_astc_bc(), "TOTK_ASTC=%s, a device that %s", s_mode ? s_mode : "", who[i].has ? "can" : "cannot");
        CHECK(vk_astc_native(VK_FORMAT_ASTC_8x8_UNORM_BLOCK) == (who[i].mode == VK_ASTC_NATIVE), "native");
        astc_can = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
        CHECK(!vk_astc_native(VK_FORMAT_ASTC_8x8_UNORM_BLOCK), "a format it only samples");
    }
    static const struct { const char *said; uint64_t mib; int uma, can, bc; } bcs[] = {{NULL, 4096, 0, 1, 1}, {NULL, 5119, 0, 1, 1}, {NULL, 5120, 0, 1, 0}, {"", 16384, 1, 1, 1}, {"0", 4096, 1, 1, 0}, {"1", 16384, 0, 1, 1}, {"1", 16384, 0, 0, 0}};
    for (int i = 0; i < 7; i++) {
        device(20 + i), s_bc = bcs[i].said, uma = bcs[i].uma, ctx.mem_props.memoryHeaps[1].size = bcs[i].mib << 20;
        if (!bcs[i].can) bc_can = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
        CHECK(vk_astc_bc() == bcs[i].bc && vk_astc_gpu(), "BC3 case %d", i);
    }
    for (int i = 1; i < 12; i++) {   // the i-th thing cannot be made
        device(30 + i), fail = i, s_bc = "1", ctx.has_astc_ldr = 0;
        const int gpu = vk_astc_gpu();
        CHECK(vk_astc_mode() == (gpu ? VK_ASTC_GPU : VK_ASTC_CPU) && gpu == (i > 5), "failure %d", i);
        CHECK(vk_astc_bc() == (i > 7), "BC3 after failure %d", i);
        one(9, 9, 1);
        CHECK(upload(4, 4, 0, 0, 0) == gpu, "an upload after failure %d", i);
    }
    device(50), no_push = 1, ctx.has_astc_ldr = 1;
    CHECK(vk_astc_mode() == VK_ASTC_NATIVE && !vk_astc_gpu(), "no push descriptors");
    ctx.device = (VkDevice)(uintptr_t)0x777, no_push = 0, objects = tables_sent = 0;   // another device without a word: its own decision
    memset(query, 0, sizeof query), pool_there = 0;
    CHECK(vk_astc_gpu(), "the next device");
    vk_astc_time_enable(1);
    for (int i = 0; i < 3; i++) one(9, 9, 1), CHECK(upload(4, 4, 0, 0, 0), "on the next device"), gpu_done();
    ctx.device = (VkDevice)(uintptr_t)0x778, objects = tables_sent = pool_there = 0;   // and one more, with the times on
    CHECK(upload(4, 4, 0, 0, 0) && objects > 4, "the times on another device");
    vk_astc_release();
    tables_sent = 0;
    CHECK(upload(4, 4, 0, 0, 0), "after a release, the same handle");
    vk_astc_release();
    CHECK(!objects, "%d objects are left", objects);
}

int main(int n, char **v) {
    const int trace = !strcmp(v[n - 1], "trace");
    decode_size = sizeof astc_decode_spv;
    source = malloc(source_size + 16);
    for (size_t i = 0; i < source_size / 4; i++) ((uint32_t *)source)[i] = (uint32_t)i * 2654435761u ^ (uint32_t)i >> 7;
    ctx.device = (VkDevice)(uintptr_t)0x100;
#ifndef ASTC_SRC
    tables();
#endif
    if (n < 3 || strcmp(v[1], "random")) { cases(); return 0; }
    seed = (uint32_t)atoi(v[2]) * 2654435761u;
    valid_bits = 24;   // the clock wraps every few uploads
    static const char *const modes[] = {NULL, "auto", "gpu", "native", "cpu", "odd"};
    for (int d = 0; d < 6; d++) {
        device(100 + d);
        s_mode = modes[rnd(6)], ctx.has_astc_ldr = (int)rnd(2), s_bc = rnd(2) ? "1" : NULL, uma = (int)rnd(2);
        fail = rnd(4) ? 0 : (int)rnd(12), s_time = "1";
        vk_astc_time_enable((int)rnd(3) != 0);
        const int mode = vk_astc_mode(), gpu = vk_astc_gpu(), bc = vk_astc_bc();
        if (trace) printf("mode %d gpu %d bc %d\n", mode, gpu, bc);
        for (int u = 0; u < 12; u++) {
            const uint32_t s = rnd(14), bw = sizes[s][0], bh = sizes[s][1], big = rnd(8) == 0 ? 700 : 60;
            size_t at = 0, texels = 0;
            regions = 0;
            for (int want = 1 + (int)rnd(REGIONS); regions < want;) {
                VkAstcRegion r = {.w = 1 + rnd(big * (1 + rnd(4))), .h = 1 + rnd(big * (1 + rnd(4))), .slices = rnd(3) ? 1 : 1 + rnd(9), .level = (uint32_t)regions, .layer = rnd(5)};
                r.offset = (VkOffset3D){(int32_t)rnd(20) * 4, (int32_t)rnd(20) * 4, (int32_t)rnd(3)};
                if (rnd(200) == 0) r.offset.y++;
                const size_t size = (size_t)((r.w + bw - 1) / bw) * ((r.h + bh - 1) / bh) * r.slices * 16;
                texels += (size_t)r.w * r.h * r.slices;
                if (at + size > source_size || (regions && texels > 14u << 20)) break;
                r.src = at, at += size + 16 * rnd(3), region[regions++] = r;
            }
            if (!regions) continue;
            const int with_bc = bc && rnd(2), back = (int)rnd(2), srgb = (int)rnd(2);
            int corners = 1;
            for (int i = 0; i < regions; i++) corners &= !(region[i].offset.y & 3);
            said_n = 0, said[0] = 0;
            const int ok = upload(bw, bh, srgb, with_bc, back);
            CHECK(ok == (gpu && (!with_bc || corners)), "an upload says %d", ok);
            CHECK(scratch_most <= 0 || ok || !crumbs, "steps");
            if (trace) printf("%ux%u, %d regions, bc %d: %d, %d steps, %d dispatches, clock %llu\n%s", bw, bh, regions, with_bc, ok, crumbs, dispatches, (unsigned long long)ticks, said);
            const uint32_t lag = rnd(3) ? 0 : rnd(6);
            if (rnd(2)) gpu_at(turns - lag);
        }
        gpu_done();
        uint64_t a, b, sum = 0;
        double us;
        for (int s = 0; s < 14; s++) { vk_astc_time_get(sizes[s][0], sizes[s][1], &a, &b, &us); CHECK(us == (double)a, "%f us for %llu texels", us, (unsigned long long)a); sum += a; if (trace) printf("%llu %llu\n", (unsigned long long)a, (unsigned long long)b); }
        vk_astc_stats(&a, &b);
        CHECK(sum <= b, "more texels timed than decoded");
    }
    vk_astc_release();
    CHECK(!objects, "%d objects are left", objects);
    return 0;
}
