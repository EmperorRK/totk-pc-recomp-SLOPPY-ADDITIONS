// What an upscaler, frame generation and the motion blur need besides the scene itself: the images of each size of
// scene, the motion of every pixel since the last frame, the camera of the last frame, and the depth from before faded
// plants were drawn over the scene. On the recording thread; one record at a time.
#pragma once
#include "ngx.h"
#include "scene_follow.h"
#include "vk_cfx.h"

// The images of a scene of w x h that becomes a picture of out_w x out_h. The dynamic resolution goes back and forth
// between a few, so the last five stay.
typedef struct {
    uint32_t w, h, out_w, out_h;
    VkCfxImg motion;         // R16G16F: from a pixel to where it was last frame, in scene pixels, both without a shift
    VkCfxImg out;            // RGBA16F, the picture (only where it was asked for)
    VkCfxImg bias, who[2];   // R8, once a bias was asked for: where DLSS trusts this frame more; where characters are
    int biased;              // bias is this frame's
    int who_now, who_known;  // who[who_now] is written next; the other is the last frame's
    NgxDlss *dlss;
    uint64_t used;
} SceneSize;
SceneSize *scene_size(uint32_t w, uint32_t h, uint32_t out_w, uint32_t out_h, int picture);   // NULL: no memory
void scene_sizes_drop_dlss(void);   // they are to be made with other settings

typedef struct {
    const SceneTargets *scene;
    const VkExecTarget *depth;      // scene_depth's answer, and its view
    VkImageView depth_view;
    float shift[2];                 // of the scene (cam_jitter.h)
    float bias;                     // 0 .. 1; 0: none is needed
    int objects;                    // what moves by itself too, not the camera alone
    uint8_t particles;              // the frame's particles in the scene (VkExecJob.part)
} SceneMotionAsk;
// Makes s->motion, once a frame: who comes later gets the first one's. No pass open. 0: there is none to be had (the
// first frame, no camera), the image is all zero.
int scene_motion(VkExec *ex, SceneSize *s, const SceneMotionAsk *a);
int scene_motion_made(SceneSize **s, int *moves);     // 1: this frame's is made, in *s; *moves: scene_motion's answer
int scene_last_camera(VkDescriptorBufferInfo *block); // the camera block of the last frame. 0: none

// Before the first pass into the lit scene (SCENE_LIT) the depth is copied. Faded plants around the camera write theirs
// in that pass; invisible in the picture, they would cover the screen with a surface half a metre away.
void scene_depth_keep(VkExec *ex, const VkExecTarget *depth);
// The depth to work with: that copy where this frame has one of `depth`, else depth itself. *own holds the copy's target.
const VkExecTarget *scene_depth(const VkExecTarget *depth, VkExecTarget *own, VkImageView *view);

void scene_motion_frame(void);     // at each present
void scene_motion_restart(void);   // and the last frame's camera does not count
void scene_motion_release(void);   // the device is idle
uint64_t scene_motion_count(int moves);   // frames with and without motion so far, for the log

// Clip space of cur to clip space of prev: to_last * cur = prev, 4x4 of rows. 0: cur has no inverse
int scene_reprojection(const double prev[16], const double cur[16], double to_last[16]);
