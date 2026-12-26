// Textures the game has let go of, and which of their images may go for good. The game finalizes and makes its render
// targets anew every frame, so an image stays when its texture goes: mostly the same one is asked for again within
// frames. This decides which stay for nothing. It knows no textures, only these records; the texture lock covers it.
#ifndef VK_TEXAGE_H
#define VK_TEXAGE_H
#include <stdint.h>

typedef struct VkaItem {
    // the texture's to set
    uint64_t addr, size;      // storage
    uint32_t bound;           // the submission that last used it in a draw, 0 none
    uint8_t own;              // its image has memory of its own
    // vk_texage.c's
    uint8_t released;
    uint8_t refills;          // released: the storage still has its content
    uint8_t taken;            // (within a search)
    uint64_t placed;          // order of its making or of its last return, among all
    uint64_t left;            // released: the newest placed then
    uint64_t ms, bytes;       // released: when, and the memory of its own
    struct VkaItem *older, *newer;   // the released, in the order they were
    struct VkaItem *prev, *next;     // all
} VkaItem;

void vka_init(void (*drop)(VkaItem *));   // drop destroys the texture, which calls vka_gone
void vka_made(VkaItem *i);
void vka_back(VkaItem *i);                // the game uses a released one again
void vka_gone(VkaItem *i);
// refills: an upload would bring it back. May drop others.
void vka_release(VkaItem *i, uint64_t bytes, int refills);
// Once a submission: drops some when they hold too much, or the video memory runs full.
void vka_submit(uint32_t submit, uint64_t ms);
void vka_out_of_memory(void);             // drops all that nobody misses, up to a few hundred
void vka_log(uint64_t frame);             // TOTK_TRACE=perf
#endif
