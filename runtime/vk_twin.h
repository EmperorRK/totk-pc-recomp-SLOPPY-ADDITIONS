// Depth twins. Some of the game's compute shaders compare against a colour image (R32_SFLOAT, R16_UNORM) through a shadow
// sampler. The Switch does that; Vulkan leaves the result open unless the driver says it compares the format, and AMD's
// do not for R32_SFLOAT. Such a dispatch samples a depth image with the same texels instead.
#pragma once
#include "vk.h"
#include "vk_exec.h"

// A number for one dispatch, never 0: an image it samples in several places is copied once.
uint64_t vktw_dispatch(void);

// The twin's view (array: of all layers, else of the first), its copy recorded into ex->cb, outside any pass.
// VK_NULL_HANDLE: sample img itself. img stays valid for the call (texture lock held); any recording thread.
VkImageView vktw_view(VkExec *ex, const VkTexImage *img, int array, uint64_t dispatch);

void vktw_shutdown(void);       // device idle
