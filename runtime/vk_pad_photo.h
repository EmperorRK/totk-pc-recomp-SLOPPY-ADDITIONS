// Purah Pad photos: the game's shrinking copy into the photo gets a proper filter (vk_pad_photo.c).
#pragma once

typedef struct VkExec VkExec;
typedef struct VkFxDraw VkFxDraw;

int vk_pad_photo_draw(VkExec *ex, VkFxDraw *d);   // a draw hook, a row of vk_fx_hooks (vk_pass.c)
void vk_pad_photo_pass_end(VkExec *ex);            // its row's pass_end: records the full-size copy (TOTK_PAD_PHOTO_FULL)
void vk_pad_photo_kept(const char *path);          // fs_host.c: the game opened this file for writing
void vk_pad_photo_release(void);                   // before the device goes away
