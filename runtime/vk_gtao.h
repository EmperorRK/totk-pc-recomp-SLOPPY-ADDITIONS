// Full-Resolution XeGTAO Screen-Space Ambient Occlusion (Milestone 3 — runtime/vk_gtao.c).
#pragma once
#include "vk.h"

typedef struct VkExec VkExec;
typedef struct VkExecJob VkExecJob;

int  vk_gtao_wanted(void);   // 1 when TOTK_GTAO_QUALITY != off
void vk_gtao_exec(VkExec *ex, const VkExecJob *j);
void vk_gtao_release(void);
