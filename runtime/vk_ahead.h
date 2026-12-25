// One more frame in flight without shadow storage (TOTK_SYNC_AHEAD=1, nvn_sync.c): the game goes on, and writes to its
// memory, while the GPU still reads the last frame's from there. vk_ahead_g says which measures against that are on.
//
// And a check of it (TOTK_SYNC_AHEAD=check, or TOTK_SYNC_AHEAD_CHECK=1 beside the real thing): what did the game change in
// memory that the GPU was still to read, and which of the GPU's results did it read too soon? vk_ahead_check.c.
#pragma once
#include <stdint.h>

// Each can be turned off by TOTK_SYNC_AHEAD_<NAME>=0, to compare. All are 0 when the game does not run ahead.
typedef struct {
    int lag;            // it does
    int msync;          // what the game wrote is copied for the mirrors at submit, by the CPU (vk_mirror.c)
    int wbmerge;        // every GPU write into a mirror goes back word by word, not only a shader's (vk_wback.c wb_note)
    int deswz;          // a texture that the game writes again and again is read by the CPU, at once (vk_texture.c upload_gpu)
    int reads;          // the game's reads of what it does not read every frame wait for the GPU (vk_memory.c game_reads)
    int oneshot;        // so does the frame wait, for small targets that are read back once in a while
    int queries;        // and for reports of samples passed
    int parts;          // each part of a submission writes back at its end, and waits are for a part (vk_mem_mirror_part_end)
    int mask;           // copies go past the words that the last submission is still writing back (vk_mirror.c judge)
} VkAheadGuards;
extern VkAheadGuards vk_ahead_g;

void vk_ahead_init(void);               // once, when it is known whether there is shadow storage
// The game waits for a frame and could go on when `sure` is over. The newest submission up to `asked` that it has to wait
// for all the same, because it reads the result right away; 0: none.
uint64_t vk_ahead_oneshot(uint64_t sure, uint64_t asked);
void vk_ahead_query(uint64_t value);    // this submission reports samples passed
void vk_ahead_log_guards(void);         // at exit

// ---- the check. Nothing here is called unless vk_ahead_on
extern int vk_ahead_on;
void vk_ahead_check_start(void);

// The GPU's uses of the game's memory: as vertices, indices, uniforms, storage, indirect arguments, source of a copy; copied
// into a mirror, read as a texture, written back as it is or word by word. BOUND: what draws use of a mirror: no use of the
// game's memory, but it tells which of the bytes copied into the mirror matter.
enum { AH_VB, AH_IB, AH_UBO, AH_SSBO, AH_IND, AH_COPY, AH_MSYNC, AH_DESWZ, AH_WB, AH_WBM, AH_BOUND, AH_N };
// value: the submission's; 0: the one being recorded, or else the next
void vk_ahead_read(uint64_t addr, uint64_t size, int use, uint64_t value);
enum { AHW_WRITE, AHW_COUNTER, AHW_SAMPLES, AHW_EVENT, AHW_N };         // the GPU's results
void vk_ahead_gpu_write(uint64_t addr, uint64_t size, int kind, uint64_t value);
void vk_ahead_invalidate(uint64_t addr, uint64_t size);         // the game is about to read this
void vk_ahead_small(uint64_t addr, uint64_t value);             // a small target drawn by `value` is written back for it

// Around the frame wait, on the game's thread: at its start; before the results are given to the game, with the submission
// asked for and the one a late wait lasts for, and whether the GPU was behind; and at its end. ok 0: it timed out.
void vk_ahead_frame_entry(void);
void vk_ahead_frame_lag(uint64_t asked, uint64_t late, int behind);
void vk_ahead_frame_done(int ok);
void vk_ahead_log_final(void);          // at exit
