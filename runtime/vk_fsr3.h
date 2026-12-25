// AMD's FSR 3.1 as the scene's upscaler (upscaler.h): makes the picture out of a smaller or equally large scene, on any GPU
// that runs AMD's code (third_party/FidelityFX). A plain C interface in front of a C++ library.
#pragma once
#include <stdint.h>
#include <vulkan/vulkan.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    VkImage color;                // the lit scene, linear, w x h. Of every image level 0, layer 0; all in GENERAL
    VkFormat color_format;
    VkImage depth;                // its D32F depth, larger with distance
    VkImage mv;                   // its motion, R16G16F (SceneSize.motion)
    VkImage out;                  // RGBA16F, ow x oh: the picture goes here
    uint32_t w, h, ow, oh;
    float jx, jy;                 // the scene's shift, in its pixels, right and down
    float near_m, far_m, fov_y;   // the camera: metres, radians from top to bottom
    float dt_ms;                  // since the picture before
    int reset;                    // that one shows something else
    float sharpness;              // AMD's own sharpening, 0 none .. 1
    uint64_t fence;               // the timeline value of the submission cb belongs to
} Fsr3Frame;

// Into cb, no pass open, after rec_drain: AMD's code records by itself, and its bindings stay behind. 0: it failed, said why and
// will not work again in this run.
int fsr3_dispatch(VkCommandBuffer cb, const Fsr3Frame *f);
void fsr3_release(void);          // before the device goes

#ifdef __cplusplus
}
#endif
