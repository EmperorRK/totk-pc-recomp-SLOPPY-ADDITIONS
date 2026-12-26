// TOTK_MEMORY=verify: compares the mirrors with the game's memory while the game runs (vk_mverify.c).
#ifndef VK_MVERIFY_H
#define VK_MVERIFY_H
#include "vk_mirror.h"

int mverify_record(VkCommandBuffer cb, uint64_t value);     // behind everything of the submission; commands recorded
void mverify_log(void);
#endif
