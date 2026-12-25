// The window's swapchain: made for the settings, replaced when the window or a setting changes, and handed back whole.
// Everything here is used with vk_present_lock held, except screen_stale and the two questions the menu asks (vk.h,
// ui/menu.h).
#pragma once
#include "low_latency.h"

enum { SCREEN_IMAGES = 16 };
typedef struct {
    VkSwapchainKHR sc;             // VK_NULL_HANDLE: none now
    VkFormat format;
    VkExtent2D size;
    int hdr;                       // HDR10: PQ code values in Rec. 2020 (vk_hdr.c)
    uint32_t count;
    struct {
        VkImage image;
        VkImageView view;          // to draw into; VK_NULL_HANDLE when the driver refused one
        VkSemaphore drawn;         // signalled by the submission that wrote the image, waited for by its present
    } at[SCREEN_IMAGES];
} Screen;
extern Screen screen;

void screen_open(VkSurfaceKHR surface);      // a new window surface; the caller keeps it until after screen_close
void screen_close(void);                     // the device is idle
void screen_stale(void);                     // any thread: the next screen_usable makes a new one
int screen_rebuild(void);                    // makes one now. 0: could not, and `screen` is the old one or none
int screen_usable(void);                     // 1: there is a swapchain for the window as it is now, or an older one still
int screen_acquire(VkSemaphore ready, uint32_t *image);   // 0: no image this time
void screen_result(VkResult r);              // what an acquire or a present said about the swapchain
void screen_settings_changed(void);          // after a change of settings: stale when one of them concerns the swapchain

void present_waiting_images(void);           // gfx_present.c: presents what is acquired, called before a replacement
