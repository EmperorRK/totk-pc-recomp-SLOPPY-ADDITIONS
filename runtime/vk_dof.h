// Photo-Mode HDR Bokeh Depth of Field (Milestone 2 — runtime/vk_dof.c).
// Runs in VK_JOB_SCENE_FX (pre-tonemap HDR linear space) when enabled in Camera tab.
#pragma once
#include "vk.h"

typedef struct VkExec VkExec;
typedef struct VkExecJob VkExecJob;

int  vk_dof_wanted(void);     // live check: 1 when DoF should run this frame (off / freecam / always)
int  vk_dof_any_enabled(void); // 1 when TOTK_DOF_ENABLE != off (so scene buffer gets STORAGE_BIT)
void vk_dof_exec(VkExec *ex, const VkExecJob *j);
void vk_dof_release(void);
