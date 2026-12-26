// Which frames drew into a render target, so a draw whose pipeline is still being made can be left out where the next
// frame draws it again, and waits where it is made only once (a volume, a lookup table, an item's picture).
//
// Kept for each slice, not for each image: a volume may be filled a few slices a frame. Any thread may call.
#pragma once
#include "vk.h"

void drawn_note(VkImage image, uint32_t level, uint32_t slice, uint64_t frame);   // frames count from 1 and never go back
// The last frame before `frame` that drew there; 0: none that is remembered.
uint64_t drawn_before(VkImage image, uint32_t level, uint32_t slice, uint64_t frame);
