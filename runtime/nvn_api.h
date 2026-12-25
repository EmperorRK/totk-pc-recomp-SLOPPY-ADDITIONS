// What the NVN front end offers the rest of the runtime, and what it needs from the back end beyond gfx.h GfxBackend.
// The object layouts are in nvn_obj.h, the records in nvn_rec.h.
#pragma once
#include <stdint.h>

#include "gfx.h"
#include "host.h"
#include "nvn_obj.h"

extern GfxStats gfx_counters;                    // what gfx_stats() returns; count with __atomic_fetch_add
// The rest of the enclosing scope waits for the GPU, the display or a lock: the thread gives its virtual core up.
#define NVN_BLOCKING() __attribute__((cleanup(kern_core_back))) int nvn_core_given_ = kern_core_away()

// ---- objects (nvn_device.c, nvn_texobj.c, nvn_window.c)
#define NVN_POOL_MAGIC MAGIC('P', 'O', 'O', 'L')
#define NVN_TEX_MAGIC MAGIC('T', 'E', 'X', 0)
#define NVN_SAMP_MAGIC MAGIC('S', 'M', 'P', 0)
#define NVN_PROG_MAGIC MAGIC('P', 'R', 'O', 'G')
#define NVN_WIN_MAGIC MAGIC('W', 'I', 'N', 'D')
typedef struct { NVNdevice *dev; pool_t *pool; int64_t off; uint64_t size; } buf_builder_t;
typedef struct { uint32_t magic; pool_t *pool; int64_t off; uint64_t size; } buf_t;
FITS(buf_builder_t, NVNbufferBuilder);
FITS(buf_t, NVNbuffer);

uint64_t nvn_new_serial(void);                   // the next texture or program serial, from 1
int nvn_depth_minus_w(void);                     // 1 after DeviceSetDepthMode(NEAR_IS_MINUS_W)
// A copy of the live texture whose storage starts at mem; 0 when there is none. The game initializes its transient
// textures again each frame without registering them again, so a registered serial that ended is looked up here.
int nvn_tex_live_at(const void *mem, tex_t *out);
uint64_t nvn_tex_view_offset(const tex_t *t, const view_t *v);   // where a view's first level and layer start; v may be NULL
// A combined texture handle: the texture's index in its pool, and the sampler's from bit 20.
#define NVN_HANDLE_TEX(h) ((int)((h) & 0xfffff))
#define NVN_HANDLE_SAMP(h) ((int)((h) >> 20 & 0xfff))

// ---- pool memory (nvn_pool.c)
#define NVN_VPOOL_PAGE 0x10000ull                // virtual pools map in 64 KiB pages
static inline int nvn_gpu_only(uint64_t a) { return a - RT_GPU_VA_BASE < RT_GPU_VA_SIZE; }   // no host memory behind it
typedef struct {                                 // one request of MemoryPoolMapVirtual, as the game passes it
    const NVNmemoryPool *physical_pool;          // NULL: unmap
    int64_t physical_offset, virtual_offset;
    uint64_t size;
    int32_t storage_class;
    uint32_t padding;
} nvn_mapping_t;
_Static_assert(sizeof(nvn_mapping_t) == 0x28, "the game passes an array of these");
const pool_t *nvn_pool_find(uint64_t addr, uint64_t len);        // the GPU-visible pool around [addr, addr + len], or NULL
void nvn_guest_written(uint64_t addr, uint64_t size);            // pool storage changed behind the back end's back
void nvn_pool_invalidate(const pool_t *p, uint64_t off, uint64_t size);   // the CPU is about to read what the GPU wrote
void nvn_pool_flushed(const pool_t *p, uint64_t off, uint64_t size);      // back end: the CPU wrote this range
// Flushes since the last call, by kind (pool, buffer) and the pool's CPU access (cached, uncached, none): calls, bytes.
void nvn_flush_stats(uint64_t out[2][3][2]);

// ---- submits (nvn_sync.c, nvn_recording.c)
uint64_t nvn_submit_count(void);                 // QueueSubmitCommands calls so far
uint64_t nvn_fence_last(void);                   // fence value of the newest submit, 0 before the first
// Before the back end replays handles on this thread: checks that they are live and reads the deferred binds.
void nvn_submit_prepare(const uint64_t *handles, int n);
// The same for a replay on another thread: keeps the recordings until it is done with them and writes the handles to
// replay to out, which differ where an earlier submission still waits with other deferred handles.
void nvn_submit_prepare_async(const uint64_t *handles, uint64_t *out, int n);
void nvn_submit_fence_syncs(const uint64_t *handles, int n, uint64_t fence);   // the syncs their OP_FENCE_SYNC name
void nvn_sync_fence(sync_t *s, uint64_t fence);  // an initialized sync now waits for fence
// Uniform buffer binds for vk_usnap.c: once asked for, nvn_submit_prepare gathers them in replay order, and
// nvn_submit_ubo_binds hands out the list of this thread's last submission, once, if it was for exactly these handles.
void nvn_submit_ubo_log(int on);
int nvn_submit_ubo_binds(const uint64_t *handles, int n, const p_bind_buf **binds, uint32_t *count);
void nvn_submit_prepare_ns(uint64_t *ns, uint64_t *calls);       // time in nvn_submit_prepare while TOTK_TRACE=perf
// The replaying side (vk_backend.c, vk_exec.c): whether it runs on its own thread, the newest submission it is done
// with, a wait until it submitted fence value v, and counts of planned records it missed.
int gfx_replay_async(void);
uint64_t gfx_replayed_submits(void);
void gfx_replay_wait_value(uint64_t v);
void gfx_replay_job_stats(uint64_t out[3]);

// ---- finished recordings and texture pins (nvn_recording.c, nvn_pins.c)
int nvn_handle_live(uint64_t handle);            // 1 until the game adds its control memory again
uint64_t nvn_handle_bytes(uint64_t handle);      // OP_BEGIN to OP_END; 0 when it is not live
// TOTK_REC_COPY=check: recordings are hashed at EndRecording and compared at every later use. A replay calls
// nvn_rec_check for each recording it enters, called ones included, while nvn_rec_checking is set.
extern int nvn_rec_checking;
void nvn_rec_check(uint64_t handle);
// Probes: calls by reference and buffers handed over (TOTK_MAINCOPY, TOTK_ENDHAND) on or off, with or without the check;
// a hold that makes every submission count as not replayed; and counts since the start.
void nvn_rec_force(int by_ref, int hand_over, int check);
void nvn_rec_hold_replay(int on);
typedef struct { uint64_t called, inlined, handed, copied, freed, clones, checks, mismatches; } nvn_rec_counts;
void nvn_rec_stats(nvn_rec_counts *out);
// A pin is freed this many submits after the last recording naming it went: about 20 s of play.
#define NVN_PIN_AGE 1200
// Frees such pins except keep[0..nkeep), the targets the replay still compares by address. Called by the thread that
// replays, between submissions, with nvn_submit_count().
void nvn_pins_sweep(uint64_t now, const tex_t *const *keep, int nkeep);
void nvn_pins_stats(uint64_t *live, uint64_t *freed);

// ---- one more frame in flight, TOTK_SYNC_AHEAD (nvn_sync.c)
int nvn_sync_ahead_on(void);                     // 1 while the game's frame wait runs one frame late
void nvn_sync_ahead_present(void);               // QueuePresentTexture: the frame boundary
// The newest fence value the game was told is done early, 0 for none: CPU writes made since must not reach work up to it.
uint64_t nvn_sync_ahead_guard(void);
// What that wait needs from the back end (vk_memory.c, vk_exec_xfer.c).
int vk_mem_shadow_on(void);                      // shadow storage in use; valid once the back end is up
int vk_mem_mirror_on(void);                      // pools have copies in video memory; as above
void vk_mem_shadow_fence(void);                  // returns when every shadow copy that read the old guard is made
void vk_mem_shadow_read(uint64_t addr, uint64_t size);   // the CPU reads this range: waits for a GPU write told done early
void vk_counter_frame(void);                     // the frame wait returned: later reports are not yet the game's to see
uint64_t vk_counter_timestamp(uint64_t addr, uint64_t t);   // what the game reads for timestamp t of the report at addr
void vk_counter_log(void);

// ---- added delays to find which chain limits the frame rate, TOTK_INJ_REPLAY and TOTK_INJ_GUEST (nvn_sync.c)
void nvn_inject_present(void);
void nvn_inject_replay(void);
