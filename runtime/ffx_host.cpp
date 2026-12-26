// See ffx_host.h.
#include "ffx_host.h"

#include <malloc.h>
#include <stdlib.h>
#include <string.h>

#include <FidelityFX/host/ffx_fsr3upscaler.h>
#include <ffx_shader_blobs.h>

extern "C" {
#include "host.h"
}
// tools/ffx_shaders.py compiled these, in place of the SDK's own tables with every variant: 32 lanes only; frame
// generation with small motion vectors that carry no shift, for both directions of depth; the upscaler for a linear picture
// and depth that grows with distance, with 32 and with 16 bit floats
#include "ffx_fsr3upscaler_vk.h"
#include "ffx_shaders_vk.h"

// ---- shaders
// Bits of the variant the SDK asks for, from its private headers (..._SHADER_PERMUTATION_DEPTH_INVERTED, _ALLOW_FP16)
enum { GENERATION_DEPTH_INVERTED = 1 << 2, UPSCALER_HALF_FLOATS = 1 << 7 };

static bool half_floats(void) {
    static int have = -1;
    if (have < 0) {
        VkPhysicalDeviceVulkan12Features more = {};
        more.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
        VkPhysicalDeviceFeatures2 all = {};
        all.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, all.pNext = &more;
        vkGetPhysicalDeviceFeatures2(vk_ctx()->phys, &all);
        have = more.shaderFloat16 && all.features.shaderInt16;   // the shaders declare both
    }
    return have;
}

template <size_t N> static const FfxShaderBlob *blob(const FfxShaderBlob (&of)[N], FfxPass pass) {
    return pass < N && of[pass].data ? &of[pass] : nullptr;
}

static const FfxShaderBlob *shader(FfxEffect effect, FfxPass pass, uint32_t variant) {
    switch (effect) {
    case FFX_EFFECT_FRAMEINTERPOLATION: return blob(ffx_fi_blobs[variant & GENERATION_DEPTH_INVERTED ? 1 : 0], pass);
    case FFX_EFFECT_OPTICALFLOW: return blob(ffx_of_blobs, pass);
    case FFX_EFFECT_FSR3UPSCALER: {
        // The two passes that make a pyramid stay with 32 bits: in SDK 1.1.4 their 16 bit code reads zeros in places,
        // and older AMD drivers fail on it
        const bool pyramid = pass == FFX_FSR3UPSCALER_PASS_LUMA_PYRAMID || pass == FFX_FSR3UPSCALER_PASS_SHADING_CHANGE_PYRAMID;
        return blob(ffx_fu_blobs[variant & UPSCALER_HALF_FLOATS && !pyramid && half_floats() ? 1 : 0], pass);
    }
    default: return nullptr;
    }
}

// The SDK calls these three by name.
extern "C" FfxErrorCode ffxGetPermutationBlobByIndex(FfxEffect effect, FfxPass pass, FfxBindStage, uint32_t variant, FfxShaderBlob *out) {
    const FfxShaderBlob *b = shader(effect, pass, variant);
    if (!b) return rt_log("ffx: there is no shader for pass %u of effect %d", (unsigned)pass, (int)effect), FFX_ERROR_INVALID_ARGUMENT;
    memcpy(out, b, sizeof *out);   // its members are const
    return FFX_OK;
}
extern "C" FfxErrorCode ffxIsWave64(FfxEffect, uint32_t, bool &wide) { return wide = false, FFX_OK; }
FfxErrorCode ffxSetFrameGenerationConfigToSwapchainVK(FfxFrameGenerationConfig const *) { return FFX_OK; }   // its swapchain is not built

// ---- the backend
// It calls what vkGetDeviceProcAddr gives it without looking. Debug labels are there only with validation, and one
// function goes by the name it had before Vulkan 1.1.
static VKAPI_ATTR void VKAPI_CALL label_begin(VkCommandBuffer, const VkDebugUtilsLabelEXT *) {}
static VKAPI_ATTR void VKAPI_CALL label_end(VkCommandBuffer) {}
static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL function(VkDevice device, const char *name) {
    static const struct { const char *name, *now; PFN_vkVoidFunction instead; } OTHERWISE[] = {
        {"vkCmdBeginDebugUtilsLabelEXT", nullptr, (PFN_vkVoidFunction)label_begin},
        {"vkCmdEndDebugUtilsLabelEXT", nullptr, (PFN_vkVoidFunction)label_end},
        {"vkGetBufferMemoryRequirements2KHR", "vkGetBufferMemoryRequirements2", nullptr},
    };
    if (PFN_vkVoidFunction f = vkGetDeviceProcAddr(device, name)) return f;
    for (const auto &o : OTHERWISE)
        if (!strcmp(name, o.name)) return o.now ? vkGetDeviceProcAddr(device, o.now) : o.instead;
    return nullptr;
}

enum { ALIGN = 256 };              // some of its members want more than malloc's 16
FfxErrorCode ffx_host_open(FfxHost *h, size_t effects) {
    const VkCtx *c = vk_ctx();
    const size_t size = (ffxGetScratchMemorySizeVK(c->phys, effects) + ALIGN - 1) / ALIGN * ALIGN;
#ifdef _WIN32
    h->memory = _aligned_malloc(size, ALIGN);
#else
    h->memory = aligned_alloc(ALIGN, size);
#endif
    if (!h->memory) return FFX_ERROR_OUT_OF_MEMORY;
    memset(h->memory, 0, size);    // the backend takes zeros for "not used yet"
    VkDeviceContext device = {c->device, c->phys, function};
    return ffxGetInterfaceVK(&h->sdk, ffxGetDeviceVK(&device), h->memory, size, effects);
}

void ffx_host_close(FfxHost *h) {
#ifdef _WIN32
    _aligned_free(h->memory);
#else
    free(h->memory);
#endif
    *h = {};
}

// ---- images
FfxErrorCode ffx_host_images_open(FfxHostImages *s, FfxHost *h, FfxEffect as) {
    const FfxErrorCode e = h->sdk.fpCreateBackendContext(&h->sdk, as, nullptr, &s->owner);
    if (e == FFX_OK) s->sdk = &h->sdk, s->n = 0;
    return e;
}
FfxErrorCode ffx_host_images_add(FfxHostImages *s, const FfxCreateResourceDescription *what) {
    const FfxErrorCode e = s->sdk->fpCreateResource(s->sdk, what, s->owner, &s->image[s->n]);
    if (e == FFX_OK) s->n++;
    return e;
}
FfxResource ffx_host_images_get(const FfxHostImages *s, int i) { return s->sdk->fpGetResource(s->sdk, s->image[i]); }
void ffx_host_images_close(FfxHostImages *s) {
    if (!s->sdk) return;
    while (s->n) s->sdk->fpDestroyResource(s->sdk, s->image[--s->n], s->owner);
    s->sdk->fpDestroyBackendContext(s->sdk, s->owner);
    *s = {};
}

FfxResource ffx_host_image(VkImage image, VkFormat format, uint32_t w, uint32_t h, FfxHostUse use) {
    const bool writes = use == FFX_HOST_WRITES;
    VkImageCreateInfo like = {};
    like.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, like.imageType = VK_IMAGE_TYPE_2D, like.format = format, like.extent = {w, h, 1};
    like.mipLevels = like.arrayLayers = 1, like.samples = VK_SAMPLE_COUNT_1_BIT;
    like.usage = VK_IMAGE_USAGE_SAMPLED_BIT | (writes ? VK_IMAGE_USAGE_STORAGE_BIT : 0);
    return ffxGetResourceVK((void *)image, ffxGetImageResourceDescriptionVK(image, like, writes ? FFX_RESOURCE_USAGE_UAV : FFX_RESOURCE_USAGE_READ_ONLY),
                            nullptr, writes ? FFX_RESOURCE_STATE_UNORDERED_ACCESS : FFX_RESOURCE_STATE_GENERIC_READ);
}

// ---- turns
bool ffx_host_turn(FfxHostTurns *t, uint64_t submission, const char *who) {
    enum { ROOM = FFX_MAX_QUEUED_FRAMES };
    const uint64_t reused = t->n + 1 >= ROOM ? t->submission[(t->n + 1) % ROOM] : 0;   // of ROOM - 1 dispatches ago
    if (reused && vk_sync_fence_done() < reused) {   // rare: the game has two or three frames under way
        if (!t->waits++) rt_log("%s: the GPU is more frames behind than AMD's code allows for: waiting for it", who);
        if (!vk_sync_fence_wait(reused, 2000000000)) {
            rt_log("%s: submission %llu is not done after two seconds: off until the next start", who, (unsigned long long)reused);
            return false;
        }
    }
    t->submission[t->n++ % ROOM] = submission;
    return true;
}
