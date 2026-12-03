// Tier 1 Screen-Space Ray Tracing — Pre-HUD HDR Hi-Z SSR + SSGI + A-Trous Denoiser (Milestone 5).
#pragma once
#include "vk.h"

typedef struct VkExec VkExec;
typedef struct VkExecJob VkExecJob;

int  vk_ssrt_wanted(void);   // 1 when SSR or SSGI is active
void vk_ssrt_exec(VkExec *ex, const VkExecJob *j);
void vk_ssrt_release(void);
