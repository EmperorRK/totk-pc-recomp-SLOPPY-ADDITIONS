// Sky and environment colour, and the cloud shadows, live (TOTK_SKY_*, TOTK_ENV_*, TOTK_CLOUD_SHADOWS). See
// vk_skycolor.c.
#pragma once
#include <stdint.h>
#include "vk_pass.h"

// The sky lookup's row of vk_fx_hooks (vk_pass.c): at its draw the end of the pass is asked for, where the picture just
// drawn is recoloured.
int vk_skycolor_draw(VkExec *ex, VkFxDraw *d);
void vk_skycolor_pass_end(VkExec *ex);
// The environment's row: changed as the lighting pass starts, put back where the bloom chain does.
int vk_envcolor_plan(const VkExec *ex, int pass, VkExecJob *j);
void vk_envcolor_exec(VkExec *ex, const VkExecJob *j);

// The part made in the copy of the light block (vk_frame.c vk_frame_edit): the fog's colours and the sunlight. wanted:
// 0 when the block would not change.
int vk_skycolor_wanted(void);
void vk_skycolor_light(float *c9);
void vk_skycolor_sun(float rgb[3]);   // the sunlight as the game's shaders now read it, for the effects' own copy
void vk_skycolor_fog(float rgb[3]);   // a fog layer's colour, likewise
void vk_skycolor_release(void);
