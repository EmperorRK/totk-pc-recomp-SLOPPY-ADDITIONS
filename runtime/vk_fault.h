// The map of GPU addresses a lost device is explained with (vk_fault.c). vk_device.c feeds it.
#pragma once
#include <vulkan/vulkan.h>

int vk_addr_map_open(void);   // makes room for the map; 0: no memory. Again: nothing
void vk_addr_map_note(const VkDebugUtilsMessengerCallbackDataEXT *d);   // one report of the driver, any thread
