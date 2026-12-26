// Submissions: how they are recorded and handed over, and what happens when the GPU is done. Included through vk.h.
#pragma once
#include "vk_device.h"

// ---- values (vk_sync.c, vk_done.c)
// Every submission gets the next value of the device's timeline. It is done when the GPU is past it and what was to happen
// then has happened, on the completion thread. Any thread.
void vk_sync_start(void);                   // the device, if there is none yet, and the completion thread
void vk_sync_shutdown(void);
uint64_t vk_sync_submit(const uint64_t *handles, int n);    // records the game's command lists and hands them over; its value
uint64_t vk_sync_reserve(void);             // the value of one that is queued to be replayed later
uint64_t vk_sync_issued(void);              // the newest handed over. One that is being recorded gets the next
uint64_t vk_sync_fence_reached(void);       // the GPU is past this
uint64_t vk_sync_fence_done(void);          // and this is done
int vk_sync_fence_wait(uint64_t value, uint64_t timeout_ns);    // 0: it took too long, or there is no such submission yet
void vk_sync_finish(void);                  // until all are done
void vk_queue_marker_wait(void);            // until the GPU is past all that is on the queue now, letting others go on using it

// ---- parts: a submission goes to the GPU in pieces, so that it can start early. The value belongs to the last one
int vk_exec_record(VkCommandBuffer cb, const uint64_t *handles, int n, uint64_t fence);     // the replay (vk_exec.c). How many commands are in the last part; 0: don't submit it
VkCommandBuffer vk_sync_split(void);        // from in there, outside a render pass: hands over what there is; where to go on
void vk_sync_part(VkCommandBuffer cb);      // hands over a part that another thread recorded, in its turn
// Parts are numbered too, unless several threads record (untracked).
void vk_sync_parts_untracked(void);
uint64_t vk_sync_part_seq(void);            // of the part being recorded; 0: it has none
uint64_t vk_sync_part_done(void);           // the GPU is past this one; 0: unknown
int vk_sync_part_wait(uint64_t seq, uint64_t fence);    // until it is past either; 0 for one: only the other. 0: it failed
// The GPU's time for a part that another thread records (vk_gputime.c)
int vk_sync_ts_open(VkCommandBuffer cb);    // its first command. -1: it isn't timed
void vk_sync_ts_close(VkCommandBuffer cb, int pair, uint64_t fence);
uint64_t vk_gpu_last_end_ns(void);          // when the newest one ended, by kern_now_ns; 0: unknown. On the completion thread

// ---- afterwards: fn(arg) on the completion thread when the GPU is past the value, in the order they were added
void vk_completion_add(uint64_t fence, void (*fn)(void *), void *arg);
void vk_completion_add_free(uint64_t fence, void (*fn)(void *), void *arg);     // nobody waits for it: only gives something back
// For a part recorded ahead of its turn: what this thread adds is kept in d, until NULL, and added when the turn comes.
typedef struct { void *items; int n, cap; } VkDeferred;
void vk_completion_defer(VkDeferred *d);
void vk_completion_flush(VkDeferred *d);

// ---- the back end (vk_backend.c)
int vk_replay_async(void);                  // TOTK_REPLAY_ASYNC: a thread of its own replays submissions
void vk_backend_shutdown(void);             // of everything, in the right order

// ---- waits, counted for the log (vk_waits.c)
enum {
    // the completion thread, from the GPU's signal on
    VKW_PUBLISH,        // until the value is done
    VKW_LATE,           // how much later than the GPU a thread that slept went on
    VKW_FINI,           // the game gives back a pool that the GPU still uses
    VKW_QL,             // another thread has the queue
    VKW_QL_FINI,        // to give back a pool
    VKW_TEX,            // another thread has the textures, when the game sets or releases one
    VKW_PCOPY,          // the driver writes out its pipelines
    VKW_PBUILD,         // a pipeline that waits for that
    VKW_CB,             // the completion thread's calls for one value
    VKW_COLLECT,        // what it destroys after them
    VKW_UPLOCK,         // another thread has the upload batch
    VKW_GENLOCK,        // another thread has the numbers of the pages (vk_guest_written)
    VKW_OQ_READ,        // counts of samples passed: from the GPU
    VKW_OQ_WRITE,       // and to the game's memory
    VKW_N
};
void vk_wait_note(int which, uint64_t ns);
void vk_waits_log(uint64_t frame, int final);
