// The present thread: takes each picture the replay made for the window, gives its blit to the GPU at once and shows it
// when its time has come, so the frames follow each other evenly whatever the replay took. The blit is on the queue long
// before, so the wait holds nothing up; whoever submits, frees or writes what a blit may read calls vk_present_drain
// (vk.h) first.
#pragma once
#include "vk.h"

typedef struct {
    VkImage image;      // in VK_IMAGE_LAYOUT_GENERAL, its writes submitted
    VkFormat format;
    int w, h, cropped, crop[4];
    VkImage generated;  // frame generation's picture between the last frame and this one, or VK_NULL_HANDLE
    VkFormat generated_format;
    uint64_t frame;     // the game's count
    uint64_t slot;      // when to show it (kern_now_ns); 0: at once
    uint64_t called;    // when the game presented it
    uint64_t value;     // the timeline value promised for it, 0: none was
    uint64_t id;        // Reflex's present ID
    double step;        // seconds the game moved the world by
} Picture;
void vkp_show(const Picture *p);   // returns once the present thread has taken the picture before it
