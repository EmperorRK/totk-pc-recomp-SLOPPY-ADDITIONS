// A picture of the present copied into memory the CPU reads, at full size: screenshots, the menu's test pictures, the
// problem report's screenshot and the probes' read-back.
#pragma once
#include "img_state.h"

typedef struct {
    int w, h, hdr;
    VkFormat format;               // the swapchain's
    uint8_t *pixels;               // NULL: nothing here
    VkDeviceSize bytes;
    VkBuffer buf;
    VmaAllocation buf_mem;
    VkImage img;                   // only for host_copy_picture
    VmaAllocation img_mem;
} HostCopy;

int host_copy_room(HostCopy *c, int w, int h, VkFormat format, int hdr);   // 0: no memory. Kept while the size is the same
void host_copy_image(HostCopy *c, VkCommandBuffer cb, ImgState *src);      // all of src, which has this size and format
// The part `from` (x, y, w, h) of src, of any format, converted to c's and not scaled when the sizes are equal. src
// stays in its layout. 0: not possible, nothing is recorded.
int host_copy_picture(HostCopy *c, VkCommandBuffer cb, ImgState *src, const int from[4]);
void host_copy_arrived(HostCopy *c);                                       // the submission is through: pixels are valid
uint8_t *host_copy_rgba(const HostCopy *c, const int cut[4], int fast);    // malloc'd sRGB of that part; NULL no memory
// As a PNG. picture: where the game's picture lies in it (x, y, w, h), of which the player may want only a part or an
// outfit card (screenshot.h). NULL: all of it, as it is.
int host_copy_save(const HostCopy *c, const char *path, const int picture[4]);
void host_copy_free(HostCopy *c);
