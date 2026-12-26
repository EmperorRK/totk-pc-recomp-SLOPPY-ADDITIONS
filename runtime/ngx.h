// NVIDIA's upscaler, DLSS, through the NGX core that comes with the driver. Nothing of NVIDIA's is compiled in or linked:
// ngx.c loads the core while the game runs and declares the few types of its documented interface it needs.
#pragma once
#include "vk.h"

// Before the device exists: the extensions NGX wants on the instance and on the device, added to a list with room for max.
// ngx_device_exts takes only what the device has.
void ngx_instance_exts(const char **ext, uint32_t *n, uint32_t max);
void ngx_device_exts(const VkExtensionProperties *have, uint32_t nhave, const char **ext, uint32_t *n, uint32_t max);

int ngx_start(void);    // with the device there: 1 when this GPU and driver run DLSS and its library is beside the game
int ngx_ready(void);    // what ngx_start found; 0 before it
int ngx_asked(void);    // 1 once the core was looked for: ngx_ready is then an answer

// One DLSS feature: DLSS set up for a scene size and a picture size. The caller frees it once no GPU work uses it.
typedef struct NgxHandle NgxDlss;
typedef struct {
    uint32_t w, h, ow, oh;   // the scene, the picture made of it
    int preset;              // the model, 1 A to 13 M; 0: the one NVIDIA recommends for the size
    int fixed_exposure;      // 0: DLSS works out the exposure from the picture
} NgxDlssSetup;
NgxDlss *ngx_dlss_make(VkCommandBuffer cb, const NgxDlssSetup *s, unsigned *error);
void ngx_dlss_free(NgxDlss *d);
int ngx_dlss_mode(uint32_t w, uint32_t ow);          // NVIDIA's number of the mode: 0 Performance, 1 Balanced, 2 Quality,
                                                     // 3 Ultra Performance, 5 DLAA
int ngx_dlss_preset(const NgxDlssSetup *s);          // the model used, 1 A to 13 M

typedef struct { VkImage image; VkImageView view; VkFormat format; } NgxImage;
typedef struct {
    NgxImage color, depth, motion, out;   // level 0, layer 0 of the views; all in GENERAL
    NgxImage bias;                        // where to trust this frame over the history (R8); image 0: nowhere
    uint32_t w, h, ow, oh;
    float jitter[2], ms;                  // the scene's offset in its pixels; the time since the last frame
    int reset;                            // a new scene: no history
} NgxDlssFrame;
unsigned ngx_dlss_run(VkCommandBuffer cb, NgxDlss *d, const NgxDlssFrame *f);   // 0, or the error
