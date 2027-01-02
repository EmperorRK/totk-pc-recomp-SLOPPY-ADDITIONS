// Outlines around enemies (TOTK_OUTLINE_ENEMIES) and around things to pick up (TOTK_OUTLINE_ITEMS), each in a colour of
// the player's choice, so that they stand out from grass, rocks and the dark.
//
// What a draw shows is known by its textures (vk_itemtype.h): while an outline is on, the draws of an enemy, an item or a
// weapon leave a mark in the alpha of G-buffer slot 0. outline.comp colours the pixels beside a marked one. What stands
// in front of a marked thing stays as it is, so an outline never shows through a wall, and Link's own gear has none.
//
// A row of the scene stage (vk_scene.c stages[]), after the effects that light the scene. The picture is linear light
// there and the game brightens or darkens it later, so the colour's brightness follows the scene's own: the shader
// measures it once a frame and keeps the value in a small buffer. It needs the object classes at the scene's size,
// which MSAA does not leave; without them it does nothing.
#include "vk_outline.h"

#include <math.h>
#include <string.h>

#include "cfg.h"
#include "outline_spv.h"
#include "platform/platform.h"
#include "vk_cfx.h"
#include "vk_exec.h"
#include "vk_itemtype.h"
#include "vk_prof.h"
#include "vk_scene.h"

// Linear light. The names are the settings' values (cfg_table.c) in the menu's order.
static const struct { const char *name; float rgb[3]; } COLOURS[] = {
    {"red", {1.0f, 0.03f, 0.02f}},      {"orange", {1.0f, 0.27f, 0.01f}},    {"yellow", {1.0f, 0.8f, 0.03f}},
    {"green", {0.06f, 1.0f, 0.08f}},    {"lightblue", {0.08f, 0.7f, 1.0f}},  {"blue", {0.04f, 0.12f, 1.0f}},
    {"pink", {1.0f, 0.14f, 0.5f}},      {"white", {1.0f, 1.0f, 1.0f}},
};

static struct {
    PlatMutex lock;
    unsigned seen;
    int enemies, items;   // the colour's number from 1, 0 = off
    VkCfxPipe pipe;
    VkBuffer buf;         // outline.comp's State
    VmaAllocation mem;
    uint64_t last_ns;
} G = {.lock = PLAT_MUTEX_INIT, .seen = ~0u};

static int colour_of(const char *key) {
    const char *v = cfg_value(key);
    for (int i = 0; i < (int)(sizeof COLOURS / sizeof *COLOURS); i++)
        if (!strcmp(v, COLOURS[i].name)) return i + 1;
    return 0;
}

static void sync(void) {
    unsigned v = cfg_version();
    if (__atomic_load_n(&G.seen, __ATOMIC_ACQUIRE) == v) return;
    plat_mutex_lock(&G.lock);
    if (G.seen != v) {
        int e = colour_of("TOTK_OUTLINE_ENEMIES"), i = colour_of("TOTK_OUTLINE_ITEMS");
        if (!e != !G.enemies || !i != !G.items) vk_itemtype_outline(e, i);
        __atomic_store_n(&G.enemies, e, __ATOMIC_RELAXED);
        __atomic_store_n(&G.items, i, __ATOMIC_RELAXED);
        __atomic_store_n(&G.seen, v, __ATOMIC_RELEASE);
    }
    plat_mutex_unlock(&G.lock);
}

int vk_outline_wanted(void) {
    sync();
    return __atomic_load_n(&G.enemies, __ATOMIC_RELAXED) || __atomic_load_n(&G.items, __ATOMIC_RELAXED);
}

static int buffer(void) {
    if (G.buf) return 1;
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 16,
                             .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    return vmaCreateBuffer(vk_ctx()->vma, &bi, &ai, &G.buf, &G.mem, NULL) == VK_SUCCESS;
}

void vk_outline_exec(VkExec *ex, const VkExecJob *j) {
    const VkExecTarget *t = &j->scene;
    const VkImageUsageFlags need = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    if (!vk_outline_wanted() || !t->img || !j->depth.img || t->samples != 1 || (t->img->usage & need) != need) return;
    VkImageView cls = vk_scene_normal_view(&j->obj_id, t);
    VkImageView scene = vk_exec_target_view(t->img, VK_FORMAT_B10G11R11_UFLOAT_PACK32, VK_IMAGE_VIEW_TYPE_2D,
                                            VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    VkImageView depth = vk_exec_target_view(j->depth.img, VK_FORMAT_R32_SFLOAT, VK_IMAGE_VIEW_TYPE_2D,
                                            VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1, 0);
    if (!cls || !scene || !depth) return;
    vk_cfx_lock();
    VkPipeline p = vk_cfx_pipe(&G.pipe, outline_spv, sizeof outline_spv, "outlines");
    int fresh = !G.buf;
    if (!p || !buffer()) {
        vk_cfx_unlock();
        return;
    }
    uint64_t now = plat_now_ns();
    double dt = G.last_ns ? (double)(now - G.last_ns) * 1e-9 : 1e9;
    G.last_ns = now;
    struct { float size[4], enemy[4], item[4]; } pc = {
        // the width: 3 pixels of a picture 1080 lines high. The brightness settles in about a third of a second, and at once
        // after a gap.
        .size = {(float)t->width, (float)t->height, fmaxf(1.0f, (float)t->height / 360.0f),
                 fresh || dt > 0.5 ? 1.0f : (float)(1.0 - exp(-dt * 9.0))},
    };
    int e = __atomic_load_n(&G.enemies, __ATOMIC_RELAXED), i = __atomic_load_n(&G.items, __ATOMIC_RELAXED);
    if (e) memcpy(pc.enemy, COLOURS[e - 1].rgb, 12);
    if (i) memcpy(pc.item, COLOURS[i - 1].rgb, 12);
    pc.item[3] = j->pc[2] > 1.0f ? j->pc[2] : 1.0f;   // metres at depth 1
    VkCommandBuffer cb = ex->cb;
    VkProfSpan span = vk_prof_begin(cb, PROF_OUTLINE);
    VkCfxArgs a = {.src = {scene, cls, depth}, .dst = {scene}, .buf = G.buf, .pc = &pc, .pc_bytes = sizeof pc};
    vk_cfx_barrier(cb);
    vk_cfx_run(cb, p, &a, 1, 1);
    vk_cfx_barrier(cb);
    pc.enemy[3] = 1;   // now the picture
    vk_cfx_run(cb, p, &a, (t->width + 15) / 16, (t->height + 15) / 16);
    vk_cfx_barrier(cb);
    vk_prof_end(cb, &span, 2);
    vk_texture_storage_written(t->img);   // a write-back snapshot of the scene colour made before is stale
    ex->recorded += 9;
    vk_cfx_unlock();
}

void vk_outline_release(void) {
    if (!vk_ctx()) return;
    vk_cfx_pipe_free(&G.pipe);
    if (G.buf) vmaDestroyBuffer(vk_ctx()->vma, G.buf, G.mem);
    G.buf = VK_NULL_HANDLE, G.mem = NULL, G.last_ns = 0;
}
