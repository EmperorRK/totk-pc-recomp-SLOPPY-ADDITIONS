// The Switch's GPU keeps textures in blocks of rows, ours wants them row after row. tex_deswizzle.c does that on the CPU;
// here a compute shader (shaders/bl_deswizzle.comp) does it from the game's own memory, where the driver can import that
// (vk_mem_span_live). On the CPU it cost frames of 50 to 236 ms on entering an area. TOTK_DESWIZZLE: auto or gpu, cpu.
#include <string.h>

#include "bl_deswizzle_spv.h"
#include "cfg.h"
#include "host.h"
#include "platform/platform.h"
#include "vk_own.h"

enum { SEGMENT = 16, LANES = 64 };   // bytes a lane of the shader moves; lanes of a group
typedef struct { uint32_t src, dst, segs, pitch16, rows, slices, th, td, gobs_x, blocks_y, groups_x; } Params;

typedef struct { VkDevice dev; OwnLayout layout; VkPipeline pipe; } Pass;   // pipe: null when the CPU does it
static PlatMutex lock = PLAT_MUTEX_INIT;
static Pass the;
static volatile int64_t n_regions, n_bytes;   // since the start

static void decide(VkCtx *c, Pass *p) {
    static const VkDescriptorType two[2] = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER};
    *p = (Pass){.dev = c->device};
    const char *said = cfg_get("TOTK_DESWIZZLE");
    if (!said || !*said) said = "auto";
    const int cpu = !strcmp(said, "cpu") || !strcmp(said, "0");
    if (!cpu && strcmp(said, "auto") && strcmp(said, "gpu") && strcmp(said, "1")) rt_log("vk: TOTK_DESWIZZLE=%s is not auto, gpu or cpu: auto", said);
    if (!cpu) {
        if (own_layout(&p->layout, VK_SHADER_STAGE_COMPUTE_BIT, sizeof(Params), 2, two)) p->pipe = own_compute(&p->layout, bl_deswizzle_spv, sizeof bl_deswizzle_spv);
        if (!p->pipe) {
            own_layout_free(&p->layout);
            rt_log("vk: the deswizzle compute pass is unavailable on %s: textures deswizzle on the CPU", c->props.deviceName);
        }
    }
    rt_log("vk: block-linear textures deswizzle on the %s", p->pipe ? "GPU where the storage is an imported pool" : "CPU");
}

static Pass pass(VkCtx *c) {   // decided by the first who asks on a device
    plat_mutex_lock_shared(&lock);
    Pass p = the;
    plat_mutex_unlock_shared(&lock);
    if (p.dev == c->device) return p;
    plat_mutex_lock(&lock);
    if (the.dev != c->device) decide(c, &the);   // what was there went with its device
    p = the;
    plat_mutex_unlock(&lock);
    return p;
}

int vk_deswz_mode(void) {
    VkCtx *c = vk_ctx();
    return c && pass(c).pipe ? VK_DESWZ_GPU : VK_DESWZ_CPU;
}

static VkDeviceSize whole(VkDeviceSize v, VkDeviceSize by) { return v / by * by; }
static VkDeviceSize grid(const VkCtx *c) { return c->props.limits.minStorageBufferOffsetAlignment; }

// A region needs a group for every 64 segments, in rows of as many groups as the device takes.
static void groups_of(const VkCtx *c, const VkDeswzRegion *r, uint32_t *x, uint64_t *y) {
    const uint32_t all = r->segs / LANES + (r->segs % LANES != 0), most = c->props.limits.maxComputeWorkGroupCount[0];
    *x = all < most ? all : most;
    *y = ((uint64_t)all + *x - 1) / *x;
}

static uint64_t bytes_out(const VkDeswzRegion *r) { return (uint64_t)r->pitch16 * r->rows * SEGMENT * r->slices; }

int vk_deswz_fits(VkDeviceSize src_off, VkDeviceSize src_size, const VkDeswzRegion *rg, int n, VkDeviceSize max_dst) {
    VkCtx *c = vk_ctx();
    if (!c || !n || src_off % SEGMENT || vk_deswz_mode() == VK_DESWZ_CPU) return 0;
    const VkDeviceSize ahead = src_off - whole(src_off, grid(c)), most = c->props.limits.maxStorageBufferRange;   // ahead: bound before the texture
    if (ahead + src_size > most || max_dst > most) return 0;   // a range of 32 bits: so are all the numbers of segments in it
    for (const VkDeswzRegion *r = rg; r < rg + n; r++) {
        uint32_t x;
        uint64_t y;
        if (!r->segs || r->src % SEGMENT || r->src > src_size || (uint64_t)r->segs * SEGMENT > src_size - r->src) return 0;
        if ((uint64_t)r->pitch16 * r->rows > UINT32_MAX || bytes_out(r) > max_dst) return 0;
        groups_of(c, r, &x, &y);
        if (y > c->props.limits.maxComputeWorkGroupCount[1]) return 0;
    }
    return 1;
}

int vk_deswz_record(VkCommandBuffer cb, VkBuffer src, VkDeviceSize src_off, VkDeviceSize src_size, VkBuffer dst, VkDeviceSize dst_size,
                    const VkDeswzRegion *rg, int n) {
    if (!vk_deswz_fits(src_off, src_size, rg, n, dst_size)) return 0;
    for (int i = 0; i < n; i++)
        if (rg[i].dst % SEGMENT || rg[i].dst > dst_size - bytes_out(&rg[i])) return 0;
    VkCtx *c = vk_ctx();
    const Pass p = pass(c);
    const VkDeviceSize from = whole(src_off, grid(c));
    const OwnArg arg[2] = {own_buffer(src, from, src_off - from + src_size), own_buffer(dst, 0, dst_size)};
    int64_t bytes = 0;
    for (const VkDeswzRegion *r = rg; r < rg + n; r++) {
        uint32_t x;
        uint64_t y;
        groups_of(c, r, &x, &y);
        const Params q = {(uint32_t)((src_off - from + r->src) / SEGMENT), (uint32_t)(r->dst / SEGMENT), r->segs, r->pitch16, r->rows, r->slices,
                          r->th, r->td, r->gobs_x, r->blocks_y, x};
        if (r == rg) own_bind(cb, &p.layout, p.pipe, arg, &q);
        else vkCmdPushConstants(cb, p.layout.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof q, &q);
        vkCmdDispatch(cb, x, (uint32_t)y, 1);
        bytes += (int64_t)r->segs * SEGMENT;
    }
    const int64_t regions = plat_add64(&n_regions, n), all = plat_add64(&n_bytes, bytes);
    if (regions == n || regions / 4096 != (regions - n) / 4096)
        rt_log("vk: deswizzle: %lld regions, %.1f MiB of block-linear storage deswizzled on the GPU so far", (long long)regions, (double)all / 1048576.0);
    return 1;
}

void vk_deswz_release(void) {
    VkCtx *c = vk_ctx();
    plat_mutex_lock(&lock);
    if (c && the.dev == c->device) {
        if (the.pipe) vkDestroyPipeline(c->device, the.pipe, NULL);
        own_layout_free(&the.layout);
    }
    the = (Pass){0};
    plat_mutex_unlock(&lock);
}
