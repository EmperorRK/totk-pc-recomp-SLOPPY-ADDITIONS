#include "vk_pipecache.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "platform/platform.h"

static struct {
    VkDevice device;
    VkPipelineCache cache;
    char path[PLAT_PATH_MAX * 2];
    int hold_back, calm;
    size_t filed;                       // the driver's size for what the file holds. A cache only grows: no more, nothing new
    struct { int begun; uint64_t built, saved, seen, grew, retry; } t;      // vkpc_tick's: pipelines at the last save and its time; the last count and when it changed
} C;
// Vulkan lets a cache be read while pipelines are built into it, but Intel's Windows driver (101.7085, Iris Xe) crashes
// then (#681). Builds hold in_use shared, and a copy that keeps them out holds it alone. saving: one save at a time.
static PlatMutex in_use = PLAT_MUTEX_INIT, saving = PLAT_MUTEX_INIT;

void vkpc_enter(void) {
    if (plat_mutex_trylock_shared(&in_use)) return;
    uint64_t t = plat_now_ns();
    plat_mutex_lock_shared(&in_use);
    vk_wait_note(VKW_PBUILD, plat_now_ns() - t);
}
void vkpc_leave(void) { plat_mutex_unlock_shared(&in_use); }

static size_t size_now(void) {
    size_t n = 0;
    return vkGetPipelineCacheData(C.device, C.cache, &n, NULL) == VK_SUCCESS ? n : 0;
}

// A driver has to refuse the data of another one itself, but not every driver does.
static int is_ours(const uint8_t *data, uint64_t n, const VkPhysicalDeviceProperties *p) {
    VkPipelineCacheHeaderVersionOne h;
    if (n <= sizeof h) return 0;
    memcpy(&h, data, sizeof h);
    return h.headerVersion == VK_PIPELINE_CACHE_HEADER_VERSION_ONE && h.vendorID == p->vendorID && h.deviceID == p->deviceID &&
           !memcmp(h.pipelineCacheUUID, p->pipelineCacheUUID, sizeof h.pipelineCacheUUID);
}

VkPipelineCache vkpc_open(const VkCtx *c, const char *path, int hold_back, int calm) {
    memset(&C, 0, sizeof C);
    C.device = c->device, C.hold_back = hold_back, C.calm = calm;
    snprintf(C.path, sizeof C.path, "%s", path);
    uint64_t n = 0;
    uint8_t *data = *C.path ? plat_file_read(C.path, &n) : NULL;
    if (data && !is_ours(data, n, &c->props)) n = 0, rt_log("vk_pipecache: %s is of another device or driver, or no cache; starting empty", C.path);
    VkPipelineCacheCreateInfo i = {VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO, .initialDataSize = data ? (size_t)n : 0, .pInitialData = n ? data : NULL};
    VkResult r = vkCreatePipelineCache(C.device, &i, NULL, &C.cache);
    if (r != VK_SUCCESS && i.initialDataSize) {
        i.initialDataSize = 0, i.pInitialData = NULL;
        r = vkCreatePipelineCache(C.device, &i, NULL, &C.cache);
    }
    if (r != VK_SUCCESS) C.cache = VK_NULL_HANDLE;
    else if (i.initialDataSize) C.filed = size_now();       // need not be the file's
    free(data);
    rt_log("vk_pipecache: %.1f MB from %s", (double)i.initialDataSize / 1e6, *C.path ? C.path : "nowhere, and no file is written");
    return C.cache;
}

void vkpc_close(void) {
    plat_mutex_lock(&saving);
    if (C.cache) vkDestroyPipelineCache(C.device, C.cache, NULL);
    C.cache = VK_NULL_HANDLE;
    plat_mutex_unlock(&saving);
}

// The cache's bytes, NULL if there are none to be had. alone: nothing is built meanwhile. Otherwise it can outgrow the
// buffer, which is then made anew; data that was cut short is worth nothing.
static uint8_t *copy(int alone, size_t *n) {
    for (int tries = 0; tries < 4; tries++) {
        size_t room = size_now();
        uint8_t *data = room ? malloc(room += alone ? 0 : room / 16) : NULL;
        if (!data) return NULL;
        *n = room;
        VkResult r = vkGetPipelineCacheData(C.device, C.cache, n, data);
        if (r == VK_SUCCESS) return data;
        free(data);
        if (r != VK_INCOMPLETE) return NULL;
    }
    return NULL;
}

// 0: builds were under way all the time, and it is to be tried again.
static int save(int at_exit) {
    int alone = at_exit || C.hold_back, done = 1;
    plat_mutex_lock(&saving);
    if (!C.cache || !*C.path) goto out;
    uint64_t t = plat_now_ns();
    if (at_exit) plat_mutex_lock(&in_use);
    else if (alone) {
        // Not by waiting in line: that would hold up the builds that come after, the drawing thread's too
        for (int i = 0; i < 1000 && !(done = plat_mutex_trylock(&in_use)); i++) plat_sleep_ms(2);
        if (!done) goto out;
    }
    uint64_t begun = plat_now_ns();
    size_t n = 0;
    int new = size_now() > C.filed;
    uint8_t *data = new ? copy(alone, &n) : NULL;
    if (alone) plat_mutex_unlock(&in_use);
    if (!new) goto out;
    uint64_t took = plat_now_ns() - begun;
    vk_wait_note(VKW_PCOPY, took);
    int filed = data && plat_file_write_atomic(C.path, data, n);
    if (filed) C.filed = n;
    rt_log("vk_pipecache: %.1f MB %s after %.1f ms of waiting for builds, copied in %.1f ms%s", (double)n / 1e6,
           filed ? "saved" : data ? "NOT saved, the file cannot be written," : "NOT saved, the driver gave no copy,", (double)(begun - t) / 1e6,
           (double)took / 1e6, alone ? "" : ", builds going on");
    free(data);
out:
    plat_mutex_unlock(&saving);
    return done;
}

void vkpc_save(void) { save(1); }

// A save writes all of the cache, which can be hundreds of MB, for the little that a session adds, and what it saves the
// next start is not much: the driver keeps a cache of its own, and the pipelines' keys are on the disk within seconds
// (vk_pipekeys.h). So calm is: half an hour after the last one, when nothing was built for three seconds, and a little
// later in any case. Without calm: 20 s after the last.
void vkpc_tick(uint64_t now, uint64_t built) {
    if (!C.t.begun) C.t.begun = 1, C.t.saved = C.t.grew = now;
    if (built != C.t.seen) C.t.seen = built, C.t.grew = now;
    if (built == C.t.built || now < C.t.retry) return;
    uint64_t since = now - C.t.saved;
    if (C.calm ? since < 1800000 || (since < 1920000 && now - C.t.grew < 3000) : since < 20000) return;
    if (save(0)) C.t.built = built, C.t.saved = now;
    else C.t.retry = now + 20000;
}
