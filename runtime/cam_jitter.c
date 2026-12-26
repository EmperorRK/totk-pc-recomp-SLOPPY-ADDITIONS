// See cam_jitter.h.
#include "cam_jitter.h"

#include <math.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "nvn_api.h"
#include "platform/platform.h"
#include "scene_follow.h"
#include "vk_dlaa.h"

static struct {
    float next[2];           // the shift the scene's draws take, or took this frame (viewports)
    float taken[2];          // the shift of the frame's scene, as it was drawn
    int allowed, used;       // the scene may be shifted; a draw was
    int rest;                // frames left without a shift
    uint32_t phase;
    uint64_t rests;
    VkImage depth;           // the scene's, from the last frame that finished it
    uint64_t block;
    float range[2];
} c;

// ---- the shift
// Halton's sequence in base 2 and 3 fills the pixel evenly at any length. NVIDIA asks for 8 shifts per output pixel of a
// scene pixel's area: 18 for Quality, 32 for Performance, 72 for Ultra Performance; never fewer than 16 here.
static float halton(uint32_t i, uint32_t base) {
    float value = 0, digit = 1;
    for (; i; i /= base) digit /= (float)base, value += digit * (float)(i % base);
    return value;
}
static void shift_of(uint32_t phase, uint32_t w, uint32_t out_w, float px[2]) {
    const double scale = w ? (double)out_w / w : 1;
    const double wanted = ceil(8 * scale * scale - 1e-6);
    const uint32_t length = wanted < 16 ? 16 : wanted > 72 ? 72 : (uint32_t)wanted;
    px[0] = halton(phase % length + 1, 2) - 0.5f, px[1] = halton(phase % length + 1, 3) - 0.5f;
}
static int shifts_on(void) {   // TOTK_DLAA_JITTER=0 (test): none
    static int on = -1;
    if (on < 0) on = rt_knob("DLAA_JITTER", "1") != 0;
    return on;
}

int cam_in_blocks(void) {      // TOTK_DLAA_CAM_JITTER=0 (test): by the viewports on 1.4.3 too
    static int on = -1;
    if (on < 0) on = rt_game_version == 143 && rt_knob("DLAA_CAM_JITTER", "1") && rt_knob("UBO_SNAPSHOT", "1");
    return on;
}

uint64_t cam_block(void) { return c.block; }
const float *cam_block_depth_range(void) { return c.range; }
uint64_t cam_shift_rests(void) { return c.rests; }

static void answer(int yes, const float from[2], float px[2]) { px[0] = yes ? from[0] : 0, px[1] = yes ? from[1] : 0; }
void cam_shift(float px[2]) { answer(__atomic_load_n(&c.used, __ATOMIC_RELAXED), c.taken, px); }
void cam_shift_due(float px[2]) {
    if (cam_in_blocks()) cam_shift(px);
    else answer(c.allowed, c.next, px);
}

void cam_scene_depth(VkImage depth) { c.depth = depth; }

void cam_shift_viewport(const VkExec *ex, VkViewport *v) {
    if (cam_in_blocks() || !c.allowed || !ex->depth.image || ex->depth.image != c.depth || scene_over(ex)) return;
    v->x += c.next[0], v->y += c.next[1];
    c.taken[0] = c.next[0], c.taken[1] = c.next[1];
    __atomic_store_n(&c.used, 1, __ATOMIC_RELAXED);
}

void cam_scene_draw(const VkExec *ex) {
    const p_bind_buf *b = &ex->ubo[0][1];   // bank c4: the replay's slots begin at c3
    const VkExecTarget *z = &ex->depth;
    if (!b->addr || b->size != CAM_BLOCK_BYTES) return;
    if (!z->image || z->format != VK_FORMAT_D32_SFLOAT || z->width < SCENE_MIN_W || (c.depth && z->image != c.depth)) return;
    if (cam_in_blocks() && b->addr != c.block) {
        float clip[2];
        const int shifted = cam_block_shift(b->addr, clip);
        c.taken[0] = clip[0] * (float)z->width * 0.5f, c.taken[1] = -clip[1] * (float)z->height * 0.5f;
        __atomic_store_n(&c.used, shifted, __ATOMIC_RELAXED);
    }
    c.block = b->addr;
    memcpy(c.range, ex->depth_range, sizeof c.range);
}

// Taken when the picture is made, not at the present: the replay may be in the next frame's scene by then.
void cam_next_shift(uint32_t w, uint32_t out_w) {
    shift_of(c.phase++, w, out_w, c.next);
    c.allowed = !c.rest && shifts_on();
}

// A shifted scene that no upscaler finished shakes on the screen. After one, a second without.
void cam_frame(int made) {
    int rest = c.rest;
    if (c.used && !made) rest = 60, c.rests++;
    else if (rest) rest--;
    __atomic_store_n(&c.rest, rest, __ATOMIC_RELAXED);
    if (!made) c.allowed = 0;
    c.used = 0, c.block = 0;
}

void cam_restart(void) {
    __atomic_store_n(&c.rest, 0, __ATOMIC_RELAXED);
    c.allowed = c.used = 0, c.block = 0, c.depth = VK_NULL_HANDLE;
}

// ---- in the game's blocks
// f_70000e31d4 of 1.4.3 fills a camera block: the projection, then the view-projection, a memcpy of 64 bytes each, where
// the shader's layout has them. Behind each copy a camera that looks like the scene's (perspective, centred, the
// scene's shape; the half-size copies of it too) gets the frame's shift: P[0][2] -= x, P[1][2] -= y, and the same in
// clip space for the product, row 0 += x * row 3, row 1 += y * row 3. Shadow cameras have no perspective and stay. The
// game keeps two sets of blocks and fills them in turn, so the shift moves on with its presents, not with a block's
// return.
//
// The replay knows a shift by the block's centre terms. Those of the inventory's camera are the game's own (Link stands
// right of the middle), so only a shift from the list of given ones counts.
#define COPY_PROJ 0x70000e3688ull        // where the two memcpy return to
#define COPY_VIEW_PROJ 0x70000e36f4ull
enum { CAMERAS = 16, GIVEN = 256 };      // of a frame; and shifts remembered, about 40 frames of them
typedef struct { uint64_t block; float clip[2]; } Shifted;
static struct {
    PlatMutex lock;
    uint64_t presents, seen;             // the game's, and how many there were at the last shift
    uint32_t phase;
    float clip[2];                       // this frame's
    Shifted now[CAMERAS], given[GIVEN];  // projections shifted this frame; blocks shifted in full, a ring
    int n;
    uint32_t n_given;
} g = {.lock = PLAT_MUTEX_INIT};

void cam_game_present(void) { __atomic_add_fetch(&g.presents, 1, __ATOMIC_RELEASE); }

static int scene_camera(const float *p, float shape) {
    if (p[2] != 0 || p[6] != 0 || p[14] != -1 || p[15] != 0 || !(p[0] > 0)) return 0;
    return fabsf(p[5] / p[0] - shape) <= 0.01f * shape;
}

static void projection_copied(uint64_t block, float *p) {
    unsigned out[2], scene[2];
    res_sizes(out, scene);
    if (!scene[0] || !scene[1] || !scene_camera(p, (float)scene[0] / (float)scene[1])) return;
    const uint64_t presents = __atomic_load_n(&g.presents, __ATOMIC_ACQUIRE);
    if (presents != g.seen) {
        g.seen = presents, g.n = 0, g.clip[0] = g.clip[1] = 0;
        if (shifts_on() && !__atomic_load_n(&c.rest, __ATOMIC_RELAXED)) {
            float px[2];
            shift_of(g.phase++, scene[0], out[0], px);
            g.clip[0] = 2 * px[0] / (float)scene[0], g.clip[1] = -2 * px[1] / (float)scene[1];
        }
    }
    if (g.clip[0] == 0 && g.clip[1] == 0) return;
    int i = 0;
    while (i < g.n && g.now[i].block != block) i++;
    if (i == CAMERAS) return;            // no room: this camera goes without
    if (i == g.n) g.n++;
    g.now[i] = (Shifted){block, {g.clip[0], g.clip[1]}};
    p[2] -= g.clip[0], p[6] -= g.clip[1];
}

static void view_projection_copied(uint64_t block, float *m, uint64_t at) {
    int i = 0;
    while (i < g.n && g.now[i].block != block) i++;
    if (i == g.n) return;
    const Shifted s = g.now[i];
    if (at != CAM_BLOCK_VIEW_PROJ) {     // a layout the rest of this file does not know: the projection goes back
        float *p = (float *)(uintptr_t)(block + CAM_BLOCK_PROJ);
        p[2] += s.clip[0], p[6] += s.clip[1];
        g.now[i] = g.now[--g.n];
        return;
    }
    for (int k = 0; k < 4; k++) m[k] += s.clip[0] * m[12 + k], m[4 + k] += s.clip[1] * m[12 + k];
    g.given[g.n_given++ % GIVEN] = s;
}

void vk_dlaa_camera_copied(uint64_t from, uint64_t to, uint64_t at) {
    if (from != COPY_PROJ && from != COPY_VIEW_PROJ) return;
    if (!cam_in_blocks() || !scene_use.upscaled || (from == COPY_PROJ && at != CAM_BLOCK_PROJ)) return;
    plat_mutex_lock(&g.lock);
    if (from == COPY_PROJ) projection_copied(to - at, (float *)(uintptr_t)to);
    else view_projection_copied(to - at, (float *)(uintptr_t)to, at);
    plat_mutex_unlock(&g.lock);
}

int cam_block_shift(uint64_t block, float clip[2]) {
    clip[0] = clip[1] = 0;
    if (!block) return 0;
    // As of the submission. The scan may ask before that copy is made: the block itself then still has this frame's
    const float *p = (const float *)vk_usnap_bytes(block + CAM_BLOCK_PROJ, 32);
    if (!p) p = (const float *)(uintptr_t)(block + CAM_BLOCK_PROJ);
    const float x = -p[2], y = -p[6];
    if (x == 0 && y == 0) return 0;
    int ours = 0;
    plat_mutex_lock(&g.lock);
    const uint32_t n = g.n_given < GIVEN ? g.n_given : GIVEN;
    for (uint32_t i = 0; i < n && !ours; i++) ours = g.given[i].block == block && g.given[i].clip[0] == x && g.given[i].clip[1] == y;
    plat_mutex_unlock(&g.lock);
    if (ours) clip[0] = x, clip[1] = y;
    return ours;
}

void cam_rows_as_is(const float *b, float rows[16]) {
    memcpy(rows, b + CAM_BLOCK_VIEW_PROJ / 4, 32), memcpy(rows + 8, b + CAM_BLOCK_PROJ / 4, 32);
}
void cam_rows_plain(const float *b, const float clip[2], float rows[16]) {
    const float *w = b + CAM_BLOCK_VIEW_PROJ / 4 + 12;
    cam_rows_as_is(b, rows);
    for (int k = 0; k < 4; k++) rows[k] -= clip[0] * w[k], rows[4 + k] -= clip[1] * w[k];
    rows[10] = rows[14] = 0;             // a shifted projection was centred
}

// The rows on their way to the GPU: a ring of mapped memory, some sixty frames long
enum { PIECES = 4096, PIECE = 64 };
static struct { VkBuffer buf; VmaAllocation mem; uint8_t *at; uint32_t next; PlatOnce once; } ring = {.once = PLAT_ONCE_INIT};
static void ring_make(void *arg) {
    (void)arg;
    const VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = PIECES * PIECE, .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT};
    const VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                                        .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT};
    VmaAllocationInfo info;
    if (vmaCreateBuffer(vk_ctx()->vma, &bi, &ai, &ring.buf, &ring.mem, &info) == VK_SUCCESS) ring.at = info.pMappedData;
}

int cam_rows_write(VkCommandBuffer cb, const float rows[16], VkBuffer buf, VkDeviceSize block) {
    plat_once(&ring.once, ring_make, NULL);
    if (!ring.at) return 0;
    const VkDeviceSize at = (VkDeviceSize)(__atomic_fetch_add(&ring.next, 1, __ATOMIC_RELAXED) % PIECES) * PIECE;
    memcpy(ring.at + at, rows, PIECE);
    vmaFlushAllocation(vk_ctx()->vma, ring.mem, at, PIECE);
    const VkBufferCopy part[2] = {{at, block + CAM_BLOCK_VIEW_PROJ, 32}, {at + 32, block + CAM_BLOCK_PROJ, 32}};
    vkCmdCopyBuffer(cb, ring.buf, buf, 2, part);
    return 1;
}

static void whole_barrier(VkCommandBuffer cb) {
    const VkMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                .srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT, .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT};
    vkCmdPipelineBarrier2(cb, &(VkDependencyInfo){.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &b});
}

// 1 the first time a command buffer asks in a frame
static int first_time(VkCommandBuffer cb) {
    static PlatMutex lock = PLAT_MUTEX_INIT;
    static VkCommandBuffer had[32];
    static uint64_t frame;
    static int n;
    const uint64_t now = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED) + 1;
    int first = 1;
    plat_mutex_lock(&lock);
    if (now != frame) frame = now, n = 0;
    for (int i = 0; i < n && first; i++) first = had[i] != cb;
    if (first && n < 32) had[n++] = cb;
    plat_mutex_unlock(&lock);
    return first;
}

void cam_blocks_plain(VkExec *ex) {
    if (!cam_in_blocks() || !scene_use.upscaled || !scene_over(ex) || !first_time(ex->cb)) return;
    uint64_t blocks[CAMERAS];            // the ones shifted last, each once
    int n = 0;
    plat_mutex_lock(&g.lock);
    for (uint32_t k = 0; k < GIVEN && k < g.n_given && n < CAMERAS; k++) {
        const uint64_t b = g.given[(g.n_given - 1 - k) % GIVEN].block;
        int i = 0;
        while (i < n && blocks[i] != b) i++;
        if (i == n) blocks[n++] = b;
    }
    plat_mutex_unlock(&g.lock);
    const uint64_t bytes = CAM_BLOCK_PROJ + 64;
    int wrote = 0;
    for (int i = 0; i < n; i++) {
        const float *b = (const float *)vk_usnap_bytes(blocks[i], bytes);
        VkDescriptorBufferInfo at;
        float clip[2], rows[16];
        if (!b || !cam_block_shift(blocks[i], clip) || !vk_usnap_find(blocks[i], bytes, UINT32_MAX, 4, &at, NULL)) continue;
        if (!wrote) whole_barrier(ex->cb);   // the scene's draws have read the shifted rows
        cam_rows_plain(b, clip, rows);
        wrote |= cam_rows_write(ex->cb, rows, at.buffer, at.offset);
    }
    if (wrote) whole_barrier(ex->cb), ex->recorded += 3;
}
