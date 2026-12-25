// Realistic water (TOTK_WATER_*): waves, clarity, tint, caustics and rain rings on the game's own water. See vk_water.c.
#pragma once

typedef struct VkExec VkExec;
typedef struct VkExecJob VkExecJob;

// The row of vk_fx_hooks (vk_pass.c): the plan in replay order, the exec on the chunk that holds it
int  vk_water_plan(const VkExec *ex, int pass, VkExecJob *j);
void vk_water_exec(VkExec *ex, const VkExecJob *j);
void vk_water_release(void);
