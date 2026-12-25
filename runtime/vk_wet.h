// Wet surfaces in the rain (TOTK_WET_SURFACES, percent, 0 = off). See vk_wet.c.
#pragma once

typedef struct VkExec VkExec;
typedef struct VkExecJob VkExecJob;

int  vk_wet_wanted(void);   // 1 when the strength is above 0
// The hook before the lighting composite (VK_JOB_WET_KEEP): keeps the G-buffer's normals for vk_wet_exec
int  vk_wet_plan(const VkExec *ex, int pass, VkExecJob *j);
void vk_wet_keep(VkExec *ex, const VkExecJob *j);
// Records the three passes for a VK_JOB_SCENE_FX job on j->scene. Returns at once when dry or off.
void vk_wet_exec(VkExec *ex, const VkExecJob *j);
void vk_wet_release(void);
