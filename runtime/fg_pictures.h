// The pictures frame generation reads and makes: the finished frame before the HUD and the frame in between, each of them
// twice, for the present may still show the last ones while the next are drawn.
#pragma once
#include "vk.h"

#ifdef __cplusplus
extern "C" {
#endif

// The formats are such that the values are the window texture's bytes, or on an HDR display the game's float picture.
typedef struct {
    VkImage before_hud, made;
    VkFormat before_format, made_format;
    uint32_t w, h;
} FgPictures;

// Copies the picture before the HUD (level, layer of src) into p->before_hud. p->made is to be filled by the caller. No pass
// open, src's writes done. 0: not possible, said why; it will not be the next time either.
int fg_pictures_take(VkCommandBuffer cb, VkImage src, VkFormat format, uint32_t level, uint32_t layer, uint32_t w, uint32_t h, int hdr, FgPictures *p);
// The finished HDR picture as AMD's code can read it: win itself, or a copy in p->before_format.
VkImage fg_pictures_finished(VkCommandBuffer cb, const FgPictures *p, VkImage win, VkFormat format);
void fg_pictures_turn(void);      // the frame is over, the other two are next
void fg_pictures_release(void);   // the device is idle

// TOTK_FG_SHOT=<frame>, or w<seconds of the loaded game>: that frame and the two after it as PNGs in TOTK_FG_SHOT_DIR, each as
// fg_<frame>_real, _gen and _hudless.
void fg_pictures_shoot(VkCommandBuffer cb, uint64_t fence, uint64_t frame, const FgPictures *p, VkImage win, VkFormat format);

#ifdef __cplusplus
}
#endif
