// Outlines around enemies and things to pick up (TOTK_OUTLINE_ENEMIES, TOTK_OUTLINE_ITEMS: a colour, 0 = off). See
// vk_outline.c.
#pragma once

typedef struct VkExec VkExec;
typedef struct VkExecJob VkExecJob;

int  vk_outline_wanted(void);
void vk_outline_exec(VkExec *ex, const VkExecJob *j);   // a VK_JOB_SCENE_FX row (vk_scene.c)
void vk_outline_release(void);
