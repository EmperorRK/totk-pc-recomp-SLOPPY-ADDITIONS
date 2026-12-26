// How much memory is left for the GPU: what the driver grants us in video memory, what the machine can still give where
// video memory comes out of its own, and whether a pool's mirror (vk_memory.c) may take some of either.
#ifndef VK_ROOM_H
#define VK_ROOM_H
#include "vk.h"

// The room at one moment. Bytes throughout.
typedef struct {
    uint64_t used, budget;      // device-local memory; budget 0: unknown, nothing is refused for it
    uint64_t holes;             // part of `used` that no allocation holds, inside VMA's blocks
    uint64_t system;            // what the machine has left; UINT64_MAX: device memory costs it nothing
    uint64_t block;             // VMA makes new blocks of this size
} Room;

enum { ROOM_NEW,                // fits, new device memory included
       ROOM_HOLES,              // fits only into the holes of the blocks there are
       ROOM_NO_VRAM, ROOM_NO_SYSTEM };

int room_setup(const VkPhysicalDeviceProperties *p, const VkPhysicalDeviceMemoryProperties *m);   // once; 1: a discrete GPU
void room_frame(uint64_t frame);        // the frame now, for TOTK_VRAM_LIMIT_FRAMES
void room_look(Room *r);
int room_judge(const Room *r, uint64_t n, uint64_t promised);   // n bytes for a mirror, on top of what others were promised
void room_reason(const Room *r, int verdict, uint64_t n, char *text, size_t size);     // why not
void room_took(uint64_t bytes);         // device memory made just now: counts until the machine is asked again
void room_blocks(VmaStatistics *s);     // VMA's device-local blocks and allocations
#endif
