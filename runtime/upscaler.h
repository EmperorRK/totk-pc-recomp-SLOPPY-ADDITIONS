// The engines that make the scene's picture from a shifted, often smaller scene and what earlier frames knew: NVIDIA's
// DLSS (ngx.h), AMD's FSR 3.1 (vk_fsr3.h) and FSR 4 (vk_ffx.h), and the port's own TAA (vk_taa.h). cfg.h has what the
// rest of the port asks about them. Where in the frame they run: vk_dlaa.c.
#pragma once
#include "cfg.h"
#include "scene_motion.h"
#include "vk_fg.h"

int upscaler_can_run(void);             // the engine picked at start came up on this device
const char *upscaler_name(int engine);

// At each present. The scene's size follows the mode the menu sets, and while an upscaler runs the materials' textures
// get more detail, for the picture is larger than the scene and gathers the detail of many frames.
void upscaler_follow_settings(int runs);
float upscaler_bias(void);              // how much DLSS trusts this frame on characters, 0 .. 1; 0 with other engines

typedef struct {
    const VkExecTarget *color, *depth;  // the scene, as large as size->w x size->h
    VkImageView color_view, depth_view;
    SceneSize *size;                    // its motion is made; the picture goes to size->out
    float shift[2];
    const VkFgScene *camera;            // near, far, field of view
    int reset;                          // what earlier frames knew does not fit
} UpscalerFrame;
// No pass open. 0: it failed and said why; it will not work the next time either. The command buffer's bindings are lost.
int upscaler_run(VkExec *ex, const UpscalerFrame *f);
