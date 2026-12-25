// The game's own ambient occlusion (TOTK_GAME_AO, percent of it kept, 100 = as the game draws it). See vk_game_ao.c.
#pragma once

typedef struct VkExec VkExec;
typedef struct VkExecJob VkExecJob;

int  vk_game_ao_wanted(void);   // 1 when the setting is below 100
// The hook before the lighting composite (VK_JOB_GAME_AO): lighting target 0's blue channel pulled toward 1
int  vk_game_ao_plan(const VkExec *ex, int pass, VkExecJob *j);
void vk_game_ao_exec(VkExec *ex, const VkExecJob *j);
void vk_game_ao_release(void);
