// Adaptive exposure (TOTK_AUTO_EXPOSURE, percent, 0 = off). See vk_exposure.c.
#pragma once

typedef struct VkExec VkExec;
typedef struct VkExecJob VkExecJob;

int  vk_exposure_wanted(void);
void vk_exposure_exec(VkExec *ex, const VkExecJob *j);   // a VK_JOB_SCENE_LATE row (vk_scene.c)
void vk_exposure_release(void);
