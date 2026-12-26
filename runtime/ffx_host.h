// What AMD's FidelityFX SDK (third_party/FidelityFX) needs around it on Vulkan: memory for its backend, its shaders, images
// of ours as it names them, images two of its effects share, and a check that the GPU is through with what it reuses.
// For the FSR 3.1 upscaler (vk_fsr3.cpp) and frame generation (vk_fg.cpp). One caller at a time.
#pragma once
#include <FidelityFX/host/backends/vk/ffx_vk.h>

extern "C" {
#include "vk.h"
}

// A backend for `effects` effects at once. The effects keep a copy of `sdk`, which points into the memory.
struct FfxHost {
    FfxInterface sdk;
    void *memory;
};
FfxErrorCode ffx_host_open(FfxHost *h, size_t effects);
void ffx_host_close(FfxHost *h);   // after everything made with it. Harmless when nothing was opened

// Images one effect writes and another, or the next frame, reads. They belong to an effect of their own on a backend.
struct FfxHostImages {
    FfxInterface *sdk;             // null: closed
    FfxUInt32 owner;
    int n;
    FfxResourceInternal image[8];
};
FfxErrorCode ffx_host_images_open(FfxHostImages *s, FfxHost *h, FfxEffect as);
FfxErrorCode ffx_host_images_add(FfxHostImages *s, const FfxCreateResourceDescription *what);
FfxResource ffx_host_images_get(const FfxHostImages *s, int i);
void ffx_host_images_close(FfxHostImages *s);

// Level 0, layer 0 of an image of ours, all in GENERAL, which the backend keeps.
enum FfxHostUse { FFX_HOST_READS, FFX_HOST_WRITES };
FfxResource ffx_host_image(VkImage image, VkFormat format, uint32_t w, uint32_t h, FfxHostUse use);

// The backend has descriptor sets, constants and image views for FFX_MAX_QUEUED_FRAMES dispatches, and when it takes
// the oldest for the next one it does not ask whether the GPU is done with them. So each dispatch takes a turn here.
struct FfxHostTurns {
    uint64_t submission[FFX_MAX_QUEUED_FRAMES], n;
    uint64_t waits;
};
// submission: the timeline value of the one this dispatch goes into. false: the GPU is stuck, the dispatch must not be made
bool ffx_host_turn(FfxHostTurns *t, uint64_t submission, const char *who);
