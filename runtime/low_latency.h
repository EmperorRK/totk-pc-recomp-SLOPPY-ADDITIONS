// The present's side of low_latency.c. The marks a frame gets elsewhere are in gfx.h and vk.h (vk_reflex_*, vk_antilag_*).
#pragma once
#include "vk.h"

// gfx_present.c's lock around the swapchain: held to use it, and never replaced or destroyed while another thread has it
void vk_present_lock(void);
void vk_present_unlock(void);

// All with that lock held.
void low_latency_swapchain(VkSwapchainKHR sc);   // the swapchain is now sc; before one goes away: VK_NULL_HANDLE
void low_latency_follow(void);                   // every present: the setting and the frame limit as they are now
uint64_t low_latency_blit_frame(void);           // the frame the blit being made shows (vk_reflex_present_frame), 0 none
// Around vkQueuePresentKHR of `frame`'s picture. begin gives the present ID to present it with, 0: without one.
uint64_t low_latency_present_begin(uint64_t frame, int generated);
void low_latency_present_end(uint64_t frame, uint64_t id, int generated);
void low_latency_release(void);                  // the device goes away
