// Memory for staging buffers, for the scratch buffers of the uploads and for textures, each in blocks of its own.
//
// In VMA's common blocks a small buffer had to wait while another thread made a block of 256 MiB there (a staging buffer
// of a few bytes took 47 to 50 ms in the first frame after loading a save), and a block with a few small textures left in
// it held on to its memory: after some minutes 800 MiB more than was in use.
#ifndef VK_BLOCKS_H
#define VK_BLOCKS_H
#include "vk.h"

enum { STAGING_MOST = 32 << 20 };       // vk_staging: a larger buffer gets memory of its own

uint64_t blocks_texture_room(void);     // free bytes inside the blocks of the textures
void blocks_shutdown(void);             // nothing is left in them
#endif
