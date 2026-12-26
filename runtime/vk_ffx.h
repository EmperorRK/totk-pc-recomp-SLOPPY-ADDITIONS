// FSR 4 as an engine of the scene upscaler (vk_dlaa.c; scene_upscaler = fsr4), through AMD's own signed DLLs beside the
// program: amd_fidelityfx_loader_vk.dll and amd_fidelityfx_upscaler_vk.dll. On Windows; elsewhere none of this does a thing.
#pragma once
#include "vk.h"

int vk_ffx_wanted(void);            // the settings asked for it at the start, whether this GPU can or not
int vk_ffx_tried(void);             // vk_ffx_init has looked for it
int vk_ffx_available(void);         // and found it
const char *vk_ffx_version(void);   // such as "FSR 4.1.2"; "" as long as it is not found

// In this order: while the device is made, once it exists, and before it goes.
// Adds to ext what FSR 4's shaders can use of what the device has, and chains the features that go with it.
void vk_ffx_device_exts(const VkExtensionProperties *have, uint32_t nhave, const char **ext, uint32_t *n, uint32_t max);
void vk_ffx_init(void);
void vk_ffx_release(void);          // also without an init

typedef struct {        // level 0, layer 0
    VkImage image;
    VkFormat format;
    uint32_t width, height;
} VkFfxImage;

typedef struct {
    VkFfxImage color;           // the scene in linear light, R11G11B10F or RGBA16F
    VkFfxImage depth;           // D32F, 0 is near; the far plane is not at infinity
    VkFfxImage mv;              // RG16F, in pixels of the scene and free of jitter, as Fsr3Frame.mv (vk_fsr3.h)
    VkFfxImage out;             // RGBA16F, a storage image
    float jx, jy;               // the jitter the scene was drawn with: its pixels, to the right and down
    float dt_ms;                // since the last one
    float cam_near, cam_far;    // in metres
    float fov_y;                // from top to bottom, in radians
    float sharpness;            // 0 (off) to 1, for the sharpening FSR does itself
    int reset;                  // 1: this picture has nothing to do with the last
    uint64_t fence;             // VkExec.fence of the submission
} VkFfxDispatch;

// Puts the work into cb. All images are in GENERAL and stay in it, no pass is open, and the recorder is drained (vk_rec.h),
// as AMD's code makes its own calls; what it binds stays bound. The scene may have any size up to that of out. A new size of
// out makes everything anew, as the first call does. 0: it failed, which is in the log, and it is off from then on.
int vk_ffx_dispatch(VkCommandBuffer cb, const VkFfxDispatch *d);
