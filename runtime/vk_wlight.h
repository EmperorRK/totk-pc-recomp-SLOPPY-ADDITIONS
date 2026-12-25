// Placed lights (TOTK_WORLD_LIGHTS): up to four point lights the player sets down in the world. See vk_wlight.c.
#pragma once

#include <stdint.h>

typedef struct VkExec VkExec;
typedef struct VkExecJob VkExecJob;
typedef struct VkFrame VkFrame;

int  vk_wlight_wanted(void);   // 1 when the setting is on and a light is placed
// Records the pass for a VK_JOB_SCENE_FX job: j->scene the lit scene colour, j->depth the linear depth, j->albedo,
// j->normal and j->obj_id the G-buffer, j->fr the camera.
void vk_wlight_exec(VkExec *ex, const VkExecJob *j);
void vk_wlight_release(void);
// For the ray tracing (vk_hwrt.c trace_frame): the lights of this camera that cast shadows, at most four. pos[i] is
// light i in view space with its reach (m) in w, serial[i] the number that names it to vk_hwrt_light_vis. Returns
// how many; 0 with the setting off.
int  vk_wlight_shadow_list(const VkFrame *fr, float pos[4][4], uint32_t serial[4]);
// For the volumetric fog (vk_vfog.c): the lights of this camera as wlight.comp shades with them. pos[i] is light i in
// view space with its reach (m) in w, col[i] its colour times its strength. Returns how many; 0 with the setting off.
int  vk_wlight_list(const VkFrame *fr, float pos[4][4], float col[4][4]);
// For the bounce light (vk_rt_probes.c): the placed lights around the camera, in view or not. pos[i] is light i in the
// world relative to the camera with its reach (m) in w, col[i] its light with 1 in w when it casts shadows. Returns how
// many; 0 with the setting off.
int  vk_wlight_bounce_list(const VkFrame *fr, float pos[4][4], float col[4][4]);
// input.c, on a fresh press of TOTK_WORLD_LIGHT_KEY or TOTK_WORLD_LIGHT_PAD: sets a light down above the player (at
// the free camera while that is on), or takes away the one standing there.
void vk_wlight_hotkey(void);
void vk_wlight_clear(void);    // the menu's button: takes all lights away
int  vk_wlight_count(void);
