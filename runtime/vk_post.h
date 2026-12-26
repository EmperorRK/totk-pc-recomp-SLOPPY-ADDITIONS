// Effects on the finished picture before the HUD: colour kept around the focus, depth fog, watercolor, sharpening.
// See vk_post.c.
#pragma once
#include "vk.h"

typedef struct VkExec VkExec;
struct VkFxDraw;

int  vk_post_draw(VkExec *ex, struct VkFxDraw *d);   // draw hook (vk_pass.c): the world's tonemap draw asks for its pass's end
void vk_post_tonemap_end(VkExec *ex);                // that pass ended: ex->color[0] holds the picture
// The upscaler's picture (upscaler.c upscaler_run), RGBA16F, before it goes into the game's target. It gets the effects that
// waited for the full size; none when the tonemap comes after the upscaler.
void vk_post_upscaled(VkExec *ex, VkImage img, VkImageView view, uint32_t w, uint32_t h);
int  vk_post_depth_wanted(void);   // an effect that reads the scene's depth is on (vk_scene.c keeps the camera for it)
void vk_post_release(void);
