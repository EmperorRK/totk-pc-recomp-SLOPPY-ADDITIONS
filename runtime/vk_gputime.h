// How long the GPU works and how long it idles, for the performance overlay and TOTK_TRACE=perf: every part of a submission
// writes a timestamp where it starts and one where it ends. See vk_sync_ts_open and vk_sync_ts_close (vk.h), too.
#pragma once
#include "vk.h"

void gt_wanted(VkCtx *c);       // before each submission: from here on, if anybody wants to know
void gt_drop(int pair);         // opened, but the command buffer is never submitted
void gt_sent(const VkCommandBuffer *cb, uint32_t n);    // they go to the queue now
void gt_stop(VkCtx *c);         // the device is idle
