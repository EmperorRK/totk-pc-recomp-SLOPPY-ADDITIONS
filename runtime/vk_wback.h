// What the GPU writes into a mirror (vk_mirror.h) goes back into the game's memory: word by word, and only the words it
// changed.
//
// The CPU may write other fields of the same records meanwhile. The game's particle emitters put a new particle into a free
// slot of a buffer the shaders update; when whole ranges were copied back, those particles were lost (rain, waterfalls). So
// the mirror's words are kept before the GPU's work, and compared after it (shaders/wb_merge.comp).
#ifndef VK_WBACK_H
#define VK_WBACK_H
#include "vk_mirror.h"

void wb_begin(void);                    // a submission starts
void wb_note(Mirror *m, uint64_t off, uint64_t size, int shader);   // recording threads: the GPU writes this
int wb_seal(void);                      // before mirror_seal; 1: there is something to keep
void wb_keep(VkCommandBuffer cb);       // after mirror_copies: keeps the words as they are now
int wb_part(VkCommandBuffer cb, uint64_t value, uint64_t part);     // a part ends: what it wrote goes back; commands recorded
int wb_end(VkCommandBuffer cb, uint64_t value, uint64_t part);      // the submission ends

// Change masks: which words of a mirror the submission `value` changed and has not written back yet. Whoever copies the
// CPU's bytes into the mirror meanwhile must leave them alone. A mirror has room for MASKS submissions.
int wb_masks(void);                                 // in use at all
int wb_masked(const Mirror *m, uint64_t value);     // that submission's changes are in m's mask
void wb_copy_past(VkCommandBuffer cb, const MirrorRun *r, int n, uint64_t value);   // from the game's memory, r[].past != 0

enum { WORDS_MOST = 4 << 20 };          // the largest range compared, or copied past a mask
void wb_free(VkCtx *c, Mirror *m);
void wb_log(uint64_t frames);           // since the last time
void wb_ahead_log(void);
void wb_shutdown(VkCtx *c);
#endif
