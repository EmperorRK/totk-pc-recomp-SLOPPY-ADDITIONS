// The game's camera for the co-op overlay: where a place in the world is on the window, and whether the scene hides it.
//
// The first draw of the frame's G-buffer pass has the game's camera block (vk_frame.h) at vertex uniform 1. Its depth is
// complete when the next pass on another depth target begins: then the depth under each point the overlay asked for is copied
// out, one pixel a point. When the GPU is done, each is compared with the depth the point itself would have, half a metre and
// 3 % nearer, so that a player's own body does not hide them. Nothing is copied while the overlay has no points.
#include <math.h>
#include <string.h>

#include "coop_game.h"
#include "host.h"
#include "nvn_api.h"
#include "platform/platform.h"
#include "vk.h"
#include "vk_exec.h"
#include "coop_core.h"
#include "vk_frame.h"

enum { POINTS = 16, COPIES = 4, CAMERA_MS = 500, ASKED_MS = 1000, MIN_WIDTH = 640 };
#define SAME_POINT 3.0f   // metres a point may have moved since it was tested

typedef struct { float row[VK_C4_NEAR_FAR + 1][4]; } CameraBlock;
typedef struct { float world[3], hidden_from; int copied; } Tested;   // hidden_from: a scene depth beyond this value hides it
typedef struct {
    VkBuffer buffer;
    VmaAllocation memory;
    const float *depth;
    Tested point[POINTS];
    int n, near_is_small, busy;
} Copy;

static PlatMutex lock = PLAT_MUTEX_INIT;
static struct { float view_proj[4][4], eye[3], ahead[3]; uint64_t at; } camera;
static struct { float scale[2], move[2]; int known; } window;   // window fraction = move + scale * clip
static struct { float world[POINTS][3]; int n; uint64_t at; } asked;
static struct { float world[POINTS][3]; uint8_t hidden[POINTS]; int n; uint64_t at; } result;

// The thread that records the frame.
static struct { CameraBlock block; VkImage depth; uint32_t width, height, level, layer; float viewport[6]; int on; } scene;
static Copy copy[COPIES];
static int next_copy;

static void clip_of(const float m[4][4], const float world[3], float out[4]) {
    for (int r = 0; r < 4; r++) out[r] = m[r][0] * world[0] + m[r][1] * world[1] + m[r][2] * world[2] + m[r][3];
}

static int is_gbuffer(const VkExec *ex) {
    const VkExecTarget *d = &ex->depth, *c = &ex->color[0];
    int colours = 0;
    for (uint32_t i = 0; i < ex->pass_ncolor && i < 8; i++) colours += ex->color[i].image != VK_NULL_HANDLE;
    return colours >= 3 && d->image && c->image && c->width == d->width && c->height == d->height && c->width >= MIN_WIDTH &&
           (d->format == VK_FORMAT_D32_SFLOAT || d->format == VK_FORMAT_D32_SFLOAT_S8_UINT);
}

void coop_view_draw(VkExec *ex) {
    static uint32_t pass;
    static uint64_t frame = UINT64_MAX;
    if (ex->pass_serial == pass) return;   // only a pass's first draw
    pass = ex->pass_serial;
    uint64_t now = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    if (now == frame || !is_gbuffer(ex)) return;
    const p_bind_buf *u = &ex->ubo[0][1];   // the vertex stage
    if (!u->addr || u->size != VK_C4_BYTES) return;
    CameraBlock *b = &scene.block;
    VkMemSpan span;
    if (!vk_exec_upd_read(ex, u->addr, b, sizeof *b)) {   // not changed by the commands before this draw: as it is in memory
        if (!vk_mem_resolve(u->addr, sizeof *b, &span)) return;
        memcpy(b, (const void *)(uintptr_t)u->addr, sizeof *b);
    }
    const float *range = b->row[VK_C4_NEAR_FAR];
    if (!(range[0] > 0 && range[1] > range[0])) return;
    frame = now;

    const VkExecTarget *d = &ex->depth;
    scene.on = d->samples <= 1 && !d->is3d && !d->blocks;
    scene.depth = d->image, scene.width = d->width, scene.height = d->height, scene.level = d->level, scene.layer = d->base_layer;
    const float whole[6] = {0, 0, (float)d->width, (float)d->height, 0, 1};
    memcpy(scene.viewport, ex->has_vp ? ex->vp[0] : whole, sizeof scene.viewport);
    if (scene.viewport[4] == scene.viewport[5]) scene.viewport[4] = 0, scene.viewport[5] = 1;   // the game set no depth range

    plat_mutex_lock(&lock);
    memcpy(camera.view_proj, b->row[VK_C4_VIEW_PROJ], sizeof camera.view_proj);
    // the view is a turn, then a move: the eye is the move turned back
    const float (*v)[4] = (const float (*)[4])b->row[VK_C4_VIEW];
    for (int i = 0; i < 3; i++) camera.eye[i] = -(v[0][i] * v[0][3] + v[1][i] * v[1][3] + v[2][i] * v[2][3]), camera.ahead[i] = -v[2][i];
    camera.at = plat_now_ms();
    plat_mutex_unlock(&lock);
}

void coop_view_shown(int w, int h, int cx, int cy, int cw, int ch, const int to[4], int sw, int sh) {
    const int size[2] = {w, h}, from[2] = {cx, cy}, part[2] = {cw, ch}, target[2] = {sw, sh};
    plat_mutex_lock(&lock);
    window.known = w > 0 && h > 0 && cw > 0 && ch > 0 && sw > 0 && sh > 0;
    for (int i = 0; window.known && i < 2; i++) {
        float zoom = (float)to[2 + i] / (float)part[i];
        window.scale[i] = (i ? -0.5f : 0.5f) * (float)size[i] * zoom / (float)target[i];   // up is positive in clip space
        window.move[i] = ((float)to[i] + (0.5f * (float)size[i] - (float)from[i]) * zoom) / (float)target[i];
    }
    plat_mutex_unlock(&lock);
}

int gfx_world_to_screen(const float world[3], float out[2], float *dist) {
    float c[4];
    plat_mutex_lock(&lock);
    int ok = window.known && camera.at && plat_now_ms() - camera.at < CAMERA_MS;   // none for a while: a loading screen
    if (ok) clip_of(camera.view_proj, world, c), ok = c[3] > 0.01f;                  // else it is behind the camera
    for (int i = 0; ok && i < 2; i++) out[i] = window.move[i] + window.scale[i] * c[i] / c[3];
    if (ok && dist) *dist = hypotf(hypotf(world[0] - camera.eye[0], world[1] - camera.eye[1]), world[2] - camera.eye[2]);
    plat_mutex_unlock(&lock);
    return ok;
}

int gfx_camera_view(float eye[3], float ahead[3]) {
    plat_mutex_lock(&lock);
    int ok = camera.at && plat_now_ms() - camera.at < CAMERA_MS;
    if (ok) memcpy(eye, camera.eye, sizeof camera.eye), memcpy(ahead, camera.ahead, sizeof camera.ahead);
    plat_mutex_unlock(&lock);
    return ok;
}

int coop_view_way(const float world[3], float out[2]) {   // also behind the camera, where a place has no point on the window
    float c[4];
    plat_mutex_lock(&lock);
    int ok = window.known && camera.at && plat_now_ms() - camera.at < CAMERA_MS;
    if (ok) clip_of(camera.view_proj, world, c);
    for (int i = 0; ok && i < 2; i++) out[i] = window.scale[i] * c[i];
    plat_mutex_unlock(&lock);
    return ok;
}

// ---- hidden by the scene?

// Clip depth of something `ahead` metres along the view axis, and the depth buffer's value for it.
static float clip_depth(float ahead) {
    const float (*p)[4] = (const float (*)[4])scene.block.row[VK_C4_PROJ];
    float w = p[3][3] - p[3][2] * ahead;
    return w != 0 ? (p[2][3] - p[2][2] * ahead) / w : 0;
}
static float depth_value(float ahead, int from_minus_one) {
    float z = clip_depth(ahead);
    if (from_minus_one) z = z * 0.5f + 0.5f;
    return scene.viewport[4] + z * (scene.viewport[5] - scene.viewport[4]);
}

static void copied(void *arg) {   // the thread that follows the GPU
    Copy *c = arg;
    plat_mutex_lock(&lock);
    result.n = c->n, result.at = plat_now_ms();
    for (int i = 0; i < c->n; i++) {
        const Tested *t = &c->point[i];
        memcpy(result.world[i], t->world, sizeof t->world);
        result.hidden[i] = t->copied && (c->near_is_small ? c->depth[i] < t->hidden_from : c->depth[i] > t->hidden_from);
    }
    plat_mutex_unlock(&lock);
    __atomic_store_n(&c->busy, 0, __ATOMIC_RELEASE);
}

static int has_buffer(Copy *c) {
    if (c->buffer) return 1;
    VkBufferCreateInfo info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = POINTS * sizeof(float), .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VmaAllocationCreateInfo where = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                                     .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT};
    VmaAllocationInfo got;
    if (vmaCreateBuffer(vk_ctx()->vma, &info, &where, &c->buffer, &c->memory, &got) != VK_SUCCESS) return c->buffer = VK_NULL_HANDLE, 0;
    c->depth = got.pMappedData;
    return 1;
}

void coop_view_pass(VkExec *ex) {
    if (!scene.on || ex->depth.image == scene.depth) return;   // still the G-buffer's depth
    scene.on = 0;
    Copy *c = &copy[next_copy];
    plat_mutex_lock(&lock);
    int n = asked.n && plat_now_ms() - asked.at < ASKED_MS ? asked.n : 0;
    if (n && !__atomic_load_n(&c->busy, __ATOMIC_ACQUIRE)) for (int i = 0; i < n; i++) memcpy(c->point[i].world, asked.world[i], sizeof asked.world[i]);
    plat_mutex_unlock(&lock);
    if (!n || __atomic_load_n(&c->busy, __ATOMIC_ACQUIRE) || !has_buffer(c)) return;   // busy: the GPU is frames behind, skip one
    next_copy = (next_copy + 1) % COPIES;

    const float *range = scene.block.row[VK_C4_NEAR_FAR], *vp = scene.viewport;
    int gl = clip_depth(range[0]) < -0.5f || clip_depth(range[1]) < -0.5f;   // clip depth runs from -1, not from 0
    c->near_is_small = depth_value(range[0], gl) < depth_value(range[1], gl);
    c->n = n;
    VkBufferImageCopy region[POINTS];
    uint32_t regions = 0;
    for (int i = 0; i < n; i++) {
        Tested *t = &c->point[i];
        const float *axis = scene.block.row[VK_C4_VIEW + 2];
        float clip[4], ahead = -(axis[0] * t->world[0] + axis[1] * t->world[1] + axis[2] * t->world[2] + axis[3]), nearer = ahead * 0.97f - 0.5f;
        t->copied = 0;
        clip_of((const float (*)[4])scene.block.row[VK_C4_VIEW_PROJ], t->world, clip);
        if (clip[3] <= 0.01f || nearer <= range[0]) continue;
        float x = vp[0] + (0.5f + 0.5f * clip[0] / clip[3]) * vp[2], y = vp[1] + (0.5f - 0.5f * clip[1] / clip[3]) * fabsf(vp[3]);
        if (!(x >= 0 && y >= 0 && x < (float)scene.width && y < (float)scene.height)) continue;
        t->copied = 1, t->hidden_from = depth_value(nearer, gl);
        region[regions++] = (VkBufferImageCopy){.bufferOffset = (VkDeviceSize)i * sizeof(float),
                                                .imageSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, scene.level, scene.layer, 1},
                                                .imageOffset = {(int32_t)x, (int32_t)y, 0}, .imageExtent = {1, 1, 1}};
    }
    if (!regions) return;   // all off the screen
    __atomic_store_n(&c->busy, 1, __ATOMIC_RELEASE);
    vk_exec_barrier(ex);   // what the G-buffer pass wrote
    vkCmdCopyImageToBuffer(ex->cb, scene.depth, VK_IMAGE_LAYOUT_GENERAL, c->buffer, regions, region);
    ex->recorded++;
    vk_completion_add(ex->fence, copied, c);
}

void coop_view_hidden(const float (*world)[3], int n, uint8_t *hidden) {
    if (n > POINTS) n = POINTS;
    plat_mutex_lock(&lock);
    if (n > 0) memcpy(asked.world, world, sizeof *world * (size_t)n);
    asked.n = n, asked.at = plat_now_ms();
    int fresh = result.at && asked.at - result.at < CAMERA_MS;
    for (int i = 0; i < n; i++) {
        hidden[i] = 0;
        float best = SAME_POINT;
        for (int k = 0; fresh && k < result.n; k++) {
            const float *r = result.world[k];
            float d = hypotf(hypotf(world[i][0] - r[0], world[i][1] - r[1]), world[i][2] - r[2]);
            if (d < best) best = d, hidden[i] = result.hidden[k];
        }
    }
    plat_mutex_unlock(&lock);
}
