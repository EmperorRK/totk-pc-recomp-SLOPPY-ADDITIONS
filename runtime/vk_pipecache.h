// The driver's cache of built pipelines and the file that keeps it from one run to the next.
#pragma once
#include "vk.h"

// path "": no file. hold_back: the running saves keep builds waiting while they copy, too. calm: they come rarely.
VkPipelineCache vkpc_open(const VkCtx *c, const char *path, int hold_back, int calm);
void vkpc_close(void);

void vkpc_enter(void);          // around a build into the cache: a save that copies it waits, or is waited for
void vkpc_leave(void);

void vkpc_save(void);           // at exit: waits for the builds under way
// For a thread of its own, every half second or so: saves when it is time to. built: how many pipelines there are so far.
void vkpc_tick(uint64_t now_ms, uint64_t built);
