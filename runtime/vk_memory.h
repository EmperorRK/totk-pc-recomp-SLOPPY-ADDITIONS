// The game's memory as the GPU sees it, and memory of our own. Included through vk.h.
#pragma once
#include "nvn_obj.h"
#include "vk_ahead.h"
#include "vk_device.h"

// ---- pools (vk_pools.c, vk_poolmem.c)
// A pool the CPU can see is the game's own memory, imported as one buffer, or a copy the GPU uses (a shadow, vk_shadow.c).
// A physical pool is video memory, and a virtual one maps pages of 64 KiB onto others. Calls come from any thread.
int vk_pool_init(pool_t *p);
void vk_pool_fini(pool_t *p);               // with the images in it, when the GPU is done with it
// The same in two halves, when submissions are replayed later: the game's thread says that the pool goes (0: there is none),
// and the replay's thread lets it go when it gets there.
int vk_pool_fini_begin(const pool_t *p, uint64_t *lo, uint64_t *size, int *physical);
void vk_pool_fini_queued(const pool_t *key);
uint64_t vk_mem_dying_resolves(void);       // lookups that met a pool between the two
int vk_pool_map_virtual(pool_t *v, int n, const void *requests);    // nvn_mapping_t[n], which were looked at already
int vk_fix_zero(void);                      // TOTK_FIX_ZERO: video memory and images of their own start as zeros

typedef struct { uint64_t imported_pools, physical_pools, virtual_pools, import_failures, upload_batches; } VkMemStats;
void vk_mem_stats(VkMemStats *s);
void vk_mem_shutdown(void);                 // frees all memory and all textures; waits for the GPU

// ---- what is behind an address
enum { VK_MCLS_NONE, VK_MCLS_HOST_NOACC, VK_MCLS_HOST_UNC, VK_MCLS_HOST_CACHED,     // pools by what the CPU may do with them
       VK_MCLS_DEVICE, VK_MCLS_SCRATCH, VK_MCLS_N };                                // video memory; the replay's own copies
typedef struct {
    VkBuffer buffer;
    VkDeviceSize offset, avail;             // avail: how far it goes on from there
    VmaAllocation alloc;                    // the video memory itself, NULL for a pool the CPU can see
    VkDeviceSize alloc_offset;
    int cls;                                // VK_MCLS_*
    void *pool;                             // the pool the CPU can see, or NULL
} VkMemSpan;
int vk_mem_resolve(uint64_t addr, uint64_t size, VkMemSpan *out);   // 1: all of it is there
uint64_t vk_mem_gen(void);                  // changes when an address may lead elsewhere: other pools, other mirrors, a new submission
uint64_t vk_mem_pool_gen(void);             // changes with the pools alone
int vk_mem_span_live(const VkMemSpan *sp);  // the GPU reads the game's memory itself, as it is when the work is submitted
int vk_mem_span_inplace(const VkMemSpan *sp);   // 1: the same; 2: the mirror of such a pool; 0: neither
int vk_mem_pool_info(uint64_t addr, uint64_t *lo, uint64_t *size, uint32_t *flags, int *mirrored);  // 0: there is no pool

// ---- mirrors (vk_memory.c, vk_mirror.c): a pool the CPU can see, kept in video memory too, so that a graphics card need
// not fetch it over the bus for each draw. The offsets are the same. By the thread that records a submission.
extern int vk_mirror_on;                    // TOTK_MEMORY: mirror, verify, or auto on a graphics card
void vk_mem_use(VkMemSpan *sp, uint64_t n);
void vk_mem_pick(VkMemSpan *sp, uint64_t n);
// Before a draw or dispatch is given a span: it may read n bytes from there and no others. Makes the mirror if there is none.
#define VK_MEM_USE(sp, n) do { if (vk_mirror_on && (sp).pool) vk_mem_use(&(sp), (n)); } while (0)
// Before a copy, fill or update of n bytes: goes to the mirror if there is one.
#define VK_MEM_PICK(sp, n) do { if (vk_mirror_on && (sp).pool) vk_mem_pick(&(sp), (n)); } while (0)
// After the GPU's write into a span was recorded, so that the game gets to see it. For a shader's write into a storage
// buffer only the words that it changed go back (vk_wback.c).
void vk_mem_gpu_wrote(const VkMemSpan *sp, uint64_t size);
void vk_mem_gpu_wrote_shader(const VkMemSpan *sp, uint64_t size);
// A submission from its first command to its last: begin; end, which records what goes back to the game; and part_end, at
// the end of each part and outside a render pass, for TOTK_SYNC_AHEAD. Both return how many commands that took.
void vk_mem_mirror_begin(void);
int vk_mem_mirror_part_end(VkCommandBuffer cb, uint64_t fence);
int vk_mem_mirror_end(VkCommandBuffer cb, uint64_t fence);
int vk_mem_parts_on(void);                  // writes go back at the end of the part, not of the submission
// The copies into mirrors that a part needs go ahead of it, in a command buffer of their own. seal: these are all.
void vk_mem_mirror_seal(void);
int vk_mem_mirror_pending(void);
void vk_mem_mirror_prologue(VkCommandBuffer cb, uint64_t fence);
void vk_mem_ahead_log(void), vk_mem_verify_log(void);   // at exit: TOTK_SYNC_AHEAD's waits and copies; TOTK_MEMORY=verify's finds
int vk_mem_merge_selftest(void);            // of the shader that finds changed words. 0: passed
// For probes: bytes copied into mirrors; whether they hold only what is used (TOTK_MIRROR_LAZY); a mirror as if n bytes at addr
// (0: all from there) were used, 1: there is one; and one refused for want of room (stage 0; 1: it was), then tried again
// (stage 1; 2: it was made).
uint64_t vk_mem_mirror_uploaded(void);
int vk_mem_mirror_lazy(void);
int vk_mem_mirror_probe(uint64_t addr, uint64_t n);
int vk_mem_mirror_retry_probe(uint64_t addr, int stage);

// ---- shadows (vk_shadow.c): what the game wrote goes into the copy at each submit, and what the GPU writes comes back
void vk_mem_shadow_sync(uint64_t fence);    // before the submit of the part with this value
int vk_mem_shadow_deferred(void);           // TOTK_SHADOW_DEFER: some of it has to go by the GPU, which may still read the old
void vk_mem_shadow_prologue(VkCommandBuffer cb, uint64_t fence);    // that; ahead of the mirrors' copies
void vk_mem_shadow_read_log(void);          // at exit, for TOTK_SYNC_AHEAD
void vk_mem_gpu_pending(uint64_t addr, uint64_t size);  // the GPU will write there (as it is recorded)
void vk_gpu_written(uint64_t addr, uint64_t size);      // and has: the submission is over

// ---- who wrote what (vk_pagegen.c). Every page of the game's memory that is watched has the number of its last write
void vk_guest_written(uint64_t addr, uint64_t size);    // by us, past the watch
// 1: written after `since`; 0: not; -1: it is not watched, so take it as written. *now: the `since` of the next question.
int vk_mem_changed(uint64_t addr, uint64_t size, uint32_t since, uint32_t *now);
// As of the first question about that memory in this epoch (vk_texture_epoch), without asking the system again: a write
// made since then shows in the next epoch.
int vk_mem_changed_snap(uint64_t addr, uint64_t size, uint32_t since, uint32_t epoch, uint32_t *now);
void vk_mem_snap_stats(uint64_t *checks, uint64_t *calls, uint64_t *untracked);     // since it was last asked
enum { VK_SNAP_CLEAN, VK_SNAP_UNSNAPPED, VK_SNAP_UNTRACKED, VK_SNAP_WRITTEN };
int vk_mem_snap_clean(uint32_t region, uint32_t n, uint32_t since, uint32_t epoch); // n regions of 2 MiB: why not, if not. No lock
uint32_t vk_mem_gen_now(void);              // any write that is over has this number or a lower one
uint32_t vk_mem_newest(uint64_t addr, uint64_t size);   // the highest there; 0: none

// ---- how much goes where (vk_census.c), by the pool's kind and what for
enum { VK_MUSE_VB, VK_MUSE_IB, VK_MUSE_UBO, VK_MUSE_SSBO, VK_MUSE_IND, VK_MUSE_COPY_SRC,
       VK_MUSE_GPU_WRITE,                   // of any kind but a shader's: copies, fills, counters, uniform updates
       VK_MUSE_CPU_READ,                    // our code reads what the GPU can't: a bind that is not aligned, 8-bit indices
       VK_MUSE_N };
extern int vk_mem_counting;                 // 0 where nobody will read it (TOTK_DRAWCUT): it is asked ten times a draw
void vk_mem_count_add(int cls, int use, uint64_t bytes);
static inline void vk_mem_count(int cls, int use, uint64_t bytes) {
    if (vk_mem_counting) vk_mem_count_add(cls, use, bytes);
}
void vk_mem_count_local(int64_t (*own)[VK_MUSE_N]);     // this thread counts in here, until NULL
void vk_mem_count_flush(int64_t (*own)[VK_MUSE_N]);     // adds that to the whole and clears it
void vk_mem_census(uint64_t frame);                     // at each present; logs it now and then

// TOTK_SYNC_AHEAD=check (vk_ahead_check.c): the GPU reads these bytes, or writes them for VK_MUSE_GPU_WRITE, in the
// game's memory itself. After VK_MEM_USE or VK_MEM_PICK.
void vk_ahead_span(const VkMemSpan *sp, uint64_t addr, uint64_t size, int use);
#define VK_AHEAD_READ(sp, addr, size, use) \
    do { if (__builtin_expect(vk_ahead_on, 0)) vk_ahead_span(&(sp), (addr), (size), (use)); } while (0)

// ---- room (vk_room.c), and blocks made ahead of need (vk_headroom.c)
void vk_mem_class_log(const VkPhysicalDeviceProperties *p, const VkPhysicalDeviceMemoryProperties *m, int host_import);     // once
int vk_mem_uma(void);                       // video memory is the machine's own
void vk_mem_host_probe(void);               // once: whether a graphics card's memory takes some of the machine's too
uint64_t vk_mem_host_room(void);            // then: what the machine can still give (less TOTK_MEM_RESERVE_MIB); else UINT64_MAX
// Video memory used and granted. exact: the driver's word for the whole program, not only a sum of ours. 0: unknown.
int vk_mem_vram(uint64_t *used, uint64_t *budget, int *exact);
const VmaDeviceMemoryCallbacks *vk_headroom_callbacks(void);
void vk_headroom_start(void);
void vk_headroom_stop(void);
void vk_headroom_pool(VmaPool pool, uint32_t type, VkDeviceSize block);     // this pool too; NULL: not any more
void vk_headroom_release(void);             // out of memory: gives up the spare blocks for a while. Not under VMA's locks
void vk_oom_release(void);                  // and all else that can go now, for the thread whose allocation failed

// ---- uploads (vk_upload.c): copies on gfx_queue, in batches, which go ahead of the submissions
VkCommandBuffer vk_upload_begin(void);      // where to record. Until vk_upload_end no other thread gets in; this one may again
void vk_upload_end(void);
uint64_t vk_upload_flush(int wait);         // submits the batch: its number. wait: and until it is over
VkDeviceSize vk_upload_held(void);          // memory that waits for the open batch
void vk_upload_pools_init(void);            // (vk_blocks.c) when memory can be allocated
// Between begin and end, a buffer to write to. It goes with the batch, or, if alloc is given, when the caller destroys it.
void *vk_staging(VkDeviceSize size, VkBuffer *buffer, VmaAllocation *alloc);
VkResult vk_scratch_buffer(VkDeviceSize size, VkBuffer *buffer, VmaAllocation *alloc);  // in video memory
// An image with memory of its own; and when there is none left, wherever there is some (in_host: the machine's).
VkResult vk_texture_image(const VkImageCreateInfo *ci, VkImage *image, VmaAllocation *alloc);
VkResult vk_texture_image_fallback(const VkImageCreateInfo *ci, VkImage *image, VmaAllocation *alloc, int *in_host);

// ---- burials (vk_bury.c): destroyed when the GPU is past the newest submission and all uploads recorded so far
void vk_defer_image(VkImage image, VmaAllocation alloc);        // alloc NULL: its memory is somebody else's
void vk_defer_view(VkImageView view);
void vk_defer_buffer(VkBuffer buffer, VmaAllocation alloc);
void vk_defer_buffer_until(VkBuffer buffer, VmaAllocation alloc, uint64_t value);   // and past this value
void vk_defer_free(void *p);                // free(): a record that a recording may still read
void vk_mem_note_fence(uint64_t value);     // the submission with this value is being recorded
void vk_mem_note_submit(uint64_t value);    // and goes to the queue
void vk_mem_collect(void);                  // destroys all that can be
int vk_mem_reap(int most);                  // so many at a time, holding no lock while it does; 1: there are more
void vk_exec_image_gone(VkImage image);     // the replay's views of it go too (vk_views.c); with the texture lock

// ---- the uniform blocks of a submission, as they were when the game submitted it (vk_usnap.c). They are copied before
// anything is recorded, and draws use the copy; a write by the GPU makes it void from there on.
void vk_usnap_begin(const uint64_t *handles, int n, uint64_t fence);
void vk_usnap_end(uint64_t fence);
// The copy of [addr, addr + n) as a descriptor; 0: there is none, take the memory. at: only writes up to this one count
// (vk_usnap_drop_at), UINT32_MAX: all. hits: where the caller counts, to add up later, or NULL.
int vk_usnap_find(uint64_t addr, uint64_t n, uint64_t at, uint64_t align, VkDescriptorBufferInfo *out, uint64_t *hits);
void vk_usnap_hits_add(uint64_t n);
const uint8_t *vk_usnap_bytes(uint64_t addr, uint64_t n);
void vk_usnap_drop(uint64_t addr, uint64_t n);                  // the GPU writes there
void vk_usnap_drop_at(uint64_t addr, uint64_t n, uint32_t at);  // as the at-th that may, for a replay on several threads
uint64_t vk_usnap_gen(void);                // changes when a block may be found elsewhere
void vk_usnap_shutdown(void);
void vk_usnap_exit_log(void);

// The last frame's blocks, for the motion of objects (vk_mvprev.c)
void vk_usnap_scene(void);                  // this submission draws the scene: its copy is kept for the next one that does
int vk_usnap_prev(uint64_t addr, uint64_t n, uint64_t align, VkDescriptorBufferInfo *out, const uint8_t **bytes);   // 0: not in it
int vk_mvprev_on(void);                     // it is wanted: DLAA is on and TOTK_DLAA_OBJMV is not 0
int vk_mvprev_checking(void);               // TOTK_MVPREV_CHECK: what lies around the blocks is copied too
int vk_mvprev_kept(int index);              // the blocks of this vertex stage binding are kept: an object's matrices, bones
void vk_mvprev_want(uint32_t indices);      // so are these (bit n: binding n)
uint64_t vk_mvprev_step(int stage, int index, uint64_t size);   // the game has two of each block, this far apart; 0: not of this one
enum { MVPREV_NONE, MVPREV_SELF, MVPREV_SIDE, MVPREV_NEARER };  // where the last frame's was: nowhere, the same place, the other
int vk_mvprev_find(int index, uint64_t addr, uint64_t size, uint64_t *prev, int *how);
void vk_mvprev_frame(void);                 // at each present
int vk_mv_addr_slot(void);                  // TOTK_MVOBJ_ADDR_SLOT
// The place of a block in a table of them; the caller cuts it to size. The game puts the blocks of objects it draws one
// after the other next to each other, and the tables are read for every draw, so neighbours stay neighbours: on a Steam
// Deck, with its 4 MiB of cache, that made a frame 0.6 ms shorter than a hash that scatters them. Only the MiB is hashed.
static inline uint32_t vk_mv_slot(uint64_t addr) {
    const uint64_t scattered = (addr >> 20) * 0x9E3779B97F4A7C15ull;
    return (uint32_t)(addr >> 8) + (uint32_t)(scattered >> 40);
}

// What a kept descriptor rests on is counted in many places: texture slots, samplers, pools, mirrors, uniform copies.
// This moves after each of those does, so if it is still what it was before they were looked at, so are they. Game threads
// write it, hence the cache line of its own.
typedef struct { _Alignas(64) uint64_t v; uint8_t rest[56]; } VkBindEpoch;
extern VkBindEpoch vk_bind_epoch;
static inline void vk_bind_epoch_bump(void) { __atomic_add_fetch(&vk_bind_epoch.v, 1, __ATOMIC_RELEASE); }
