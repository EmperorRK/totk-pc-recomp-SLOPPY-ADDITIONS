// World particles: fireflies, butterflies, leaves, ash and embers, snow, rain drips and the placed emitters'. See
// vk_particles.c.
#pragma once
#include <stdint.h>
#include <vulkan/vulkan.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct VkExec VkExec;
typedef struct VkExecJob VkExecJob;

// The kinds, as the shaders number them (shaders/particles.glsl KIND_*)
enum { PART_FIREFLY, PART_BUTTERFLY, PART_LEAF, PART_ASH, PART_SNOW, PART_DRIP, PART_SPARKLE, PART_KINDS };

int  vk_particles_wanted(void);                           // 1 when any amount is above 0 or an emitter is placed
void vk_particles_plan(VkExecJob *j);                     // scene_late, as it is planned (vk_scene.c): j->part
void vk_particles_exec(VkExec *ex, const VkExecJob *j);   // the late stage's row (vk_scene.c late[])
// The slot of this frame's particles that are already planned into the scene colour, for the upscaler's job
// (vk_pass.c dlaa_plan); 0: none, or they are drawn over its picture and need no motion
uint8_t vk_particles_planned(void);
// Their motion over the finished motion vectors (scene_motion.c): mv_view is an R16G16_SFLOAT colour target of w x h
void vk_particles_motion(VkExec *ex, uint8_t part, VkImageView mv_view, uint32_t w, uint32_t h);
// The lens in the rain (vk_rain_lens.c): how wet it is, the particles' clock, and whether houses keep it dry too (0) or
// not (1: "always"). 0: nothing to draw.
int  vk_particles_lens(float *wet, float *clock, int *in_houses);
VkBuffer vk_particles_drips(void);                        // the drips' buffer, whose head holds the interior's share
void vk_particles_release(void);

#ifdef __cplusplus
}
#endif
