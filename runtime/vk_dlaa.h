// The scene's upscaler and frame generation in the game's frame (vk_dlaa.c). The name is from the first of them, NVIDIA's
// DLAA: DLSS from a scene as large as the output. cfg.h has what the menu asks about the upscaler.
#pragma once
#include "vk.h"

typedef struct VkExec VkExec;
typedef struct VkExecJob VkExecJob;

// The narrowest scene the game's passes are recognised by: Ultra Performance makes 640 wide of a 1080p output, a small
// window less.
#define DLAA_SCENE_MIN_W 320u

// ---- start (vk_device.c)
int vk_dlaa_wanted(void);            // DLSS is the upscaler picked at start
int vk_dlaa_available(void);         // and came up, once vk_dlaa_init ran
void vk_dlaa_instance_exts(const char **ext, uint32_t *n, uint32_t max);   // what DLSS or FSR 4 need, added to the lists
void vk_dlaa_device_exts(const VkExtensionProperties *have, uint32_t nhave, const char **ext, uint32_t *n, uint32_t max);
void vk_dlaa_init(void);             // the device exists

// ---- the replay
// The row of vk_fx_hooks (vk_pass.c). plan: at each pass start, in the order of the game's commands; 1 with a record due
// before that pass, which exec makes on the thread that records there. pass_prep: before the plan, on every thread.
void vk_dlaa_pass_prep(VkExec *ex);
int vk_dlaa_plan(const VkExec *ex, VkExecJob *j);
void vk_dlaa_exec(VkExec *ex, const VkExecJob *j);
// 1 skips the draw; or *fs is another shader for it (game_fxaa.c)
int vk_dlaa_skip_draw(VkExec *ex, const GfxShader **fs);

void vk_dlaa_draw(VkExec *ex);              // each draw, before its state is recorded
void vk_dlaa_scan_draw(const VkExec *ex);   // and in the scan of a chunked replay
void vk_dlaa_viewport(VkExec *ex, VkViewport *v);   // a viewport on its way into the command buffer
// Frame generation, while vk_dlaa_fg_on: at each draw, in a chunked replay the scan's (1 with a record due), and at the
// end of each submission, no pass open
extern int vk_dlaa_fg_on;
void vk_dlaa_hud(VkExec *ex);
int vk_dlaa_hud_plan(const VkExec *ex, VkExecJob *j);
void vk_dlaa_sub_end(VkExec *ex);

void vk_dlaa_frame(void);                   // each present, between two frames of the replay
void vk_dlaa_game_present(void);            // each present of the game, on its thread
void vk_dlaa_camera_copied(uint64_t from, uint64_t to, uint64_t at);   // nvn_pool.c: the game's thread copied 64 bytes (cam_jitter.c)

// ---- for the other effects. Pixels are the scene's, right and down
int vk_dlaa_scales(void);                       // the upscaler works on a smaller scene, after the tonemap
void vk_dlaa_pending_jitter(float px[2]);       // how far the scene is shifted that has yet to be upscaled, else 0 0
int vk_dlaa_resolved_jitter(float px[2]);       // 1: the frame's picture is made; how far its scene, and depth, are shifted
// The motion of the frame's pixels, R16G16F: from each to where it was last frame, both without the shift, objects and all.
// Made now if the upscaler has not come yet. For effects at the end of a scene of w x h. 0: there is none
int vk_dlaa_scene_motion(VkExec *ex, uint32_t w, uint32_t h, VkImageView *mv);

// What moves by itself (vk_mvprev.c, vk_exec_draw.c)
int vk_objmv_wanted(void);                      // somebody reads its motion
int vk_fg_objects_on(void);                     // frame generation does
int vk_dlaa_prev_camera(VkDescriptorBufferInfo *block, float shift[2]);   // the last frame's camera, this frame's shift; 0: none
// Draws it again into the motion image, over the camera's motion: draws with the camera block cam. Every binding is lost
int vk_mvobj_execute(VkExec *ex, uint64_t cam, VkImageView mv, VkImageView depth, VkFormat depth_fmt, uint32_t w, uint32_t h);
const char *vk_mvobj_frame_masks(void);         // what the last call drew, for vk_mvcheck.c
void vk_mvprev_draw(VkExec *ex);                // notes the uniform blocks of a draw for the next frame

// ---- tests
void vk_mvsurvey_draw(VkExec *ex);              // TOTK_MV_SURVEY (vk_mvsurvey.c): which uniform blocks change
void vk_mvsurvey_frame(void);
// TOTK_MV_CHECK (vk_mvcheck.c): how well the motion explains the picture. After the camera's part, after the objects', and
// the upscaler's picture
void vk_mvcheck_camera(VkCommandBuffer cb, VkImage mv, uint32_t w, uint32_t h, float jx, float jy);
void vk_mvcheck_final(VkCommandBuffer cb, uint64_t fence, VkImage mv, VkImage cimg, VkFormat cfmt, uint32_t level,
                      uint32_t layer, uint32_t w, uint32_t h, float jx, float jy);
void vk_mvcheck_output(VkCommandBuffer cb, VkImage out, uint32_t ow, uint32_t oh);
