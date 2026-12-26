// Texels the GPU drew, on their way back to the game's memory. A texture whose storage the CPU can read ("mirrored") has
// its newest texels in the image alone once the GPU drew into it, and the game may read that storage without telling
// anyone. So this knows which textures are ahead of their storage, since when, and writes them back when the game waits
// for a fence or reads the memory. The texture lock covers all of it, but for vkb_ahead.
#ifndef VK_TEXBACK_H
#define VK_TEXBACK_H
#include "vk_texmove.h"

typedef struct VkbItem {
    // the texture's to set, and to leave alone from then on
    VktTex tex;
    uint64_t addr, size;       // storage
    // vk_texback.c's
    uint64_t written;          // the newest submission recorded to write the image in any way, 0 none
    int part;                  // vk_exec_part_mark of its first write
    uint8_t ahead;             // the storage lacks what the GPU drew
    uint8_t streak;            // frames in a row it was drawn in, up to a limit
    uint32_t gen;              // ahead: the storage's page generation at the draw
    uint64_t order;            // of the newest draw among all
    uint64_t value, frame;     // the submission and the frame of the newest draw
    uint64_t returned;         // the value whose texels the storage got last, 0 none
    uint8_t *bytes;            // a texture without a page of its own: its storage at the draw
    struct VkbShot *shot[2];   // copies made ahead of time: the newest, and for the grass map the one before
    struct VkbItem *next_shot; // others that have some
} VkbItem;

void vkb_drawn(VkbItem *i, int mirrored);    // by the submission being recorded
void vkb_stored(VkbItem *i);                 // the same for a shader's or a compute pass's writes: the storage stays behind
void vkb_edited(VkbItem *i);                 // the game's WriteTexels went into the image: no copy made before has it
int vkb_holds_newest(const VkbItem *i);      // the storage lacks its texels, and the CPU wrote nothing there since
void vkb_gone(VkbItem *i);

int vkb_ahead(uint64_t addr, uint64_t size);           // some texture there is; needs no lock
uint64_t vkb_value(uint64_t addr, uint64_t size);      // the newest submission that writes one of them, 0 none
void vkb_return(uint64_t addr, uint64_t size);         // brings the storage there up to date; waits for the GPU
int vkb_waiting(void);                                 // vkb_return_done may have work; needs no lock
void vkb_return_done(uint64_t value);                  // the same for all that the game may read once it saw value done
uint64_t vkb_oneshot(uint64_t lo, uint64_t hi);        // vk_texture_oneshot

// The submission of this value is recorded up to its end: cb takes the copies that spare vkb_return_done a wait.
void vkb_record(VkCommandBuffer cb, uint64_t value);
void vkb_log(void);                                    // at exit
#endif
