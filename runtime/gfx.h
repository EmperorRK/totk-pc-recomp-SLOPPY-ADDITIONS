// The graphics layer as the rest of the runtime sees it: window, shaders, back end and the front end of the game's
// graphics API (NVN). Every group names the file that has it.
#pragma once
#include <stdint.h>
#include "host.h"
#include "nvn_obj.h"

// ---- the console's system, as far as graphics is concerned (ov_system.c, ov_gfx.c)
enum { OE_MSG_FOCUS_STATE_CHANGED = 15 };
void oe_push_message(uint32_t message);   // the game reads it with its next look at the system's messages
void oe_set_focus(int in_focus);          // what the game is told of its focus; TOTK_ASSUME_FOCUS holds it at 1
typedef struct { uint64_t alloc, free, realloc, user; } OvNvAllocator;   // guest functions
typedef struct { OvNvAllocator graphics, devtools; uint64_t memory, memory_size; int initialized; } OvNvState;
const OvNvState *ov_nv_state(void);       // what the game gave the driver at its start

// Addresses of pools the CPU cannot see. Nothing of the process is ever there.
#define RT_GPU_VA_BASE 0x8000000000ull
#define RT_GPU_VA_SIZE (64ull << 30)
_Static_assert(RT_GPU_VA_BASE >= RT_ADDRESS_LIMIT, "addresses of the GPU alone lie above all of the game's memory");

// ---- window and pictures (gfx_present.c, swapchain.c, window_state.c, vsync.c; the system's part: gfx_wsys.h). Never on
// a thread that runs guest code, except where a line says so.
void gfx_window_start(void);                   // window, Vulkan device and swapchain; again: nothing
int gfx_window_focused(void);
double gfx_window_refresh_hz(void);            // of the monitor the window is on, 0 unknown
int gfx_picture_rect(float out[4]);            // where the last picture is in the window: x, y, w, h as parts of 1; 0: none yet
uint64_t gfx_presents_shown(void);             // pictures shown so far, those of frame generation too
int gfx_frame_gen_live(void);                  // vk_presenter.c: the last frame had a generated picture before it
void gfx_present_hold(int on);                 // 1: the window keeps its picture (quick load)
// The console's 60 Hz clock, which the game paces itself by.
void gfx_vsync_start(void);                    // again: nothing; binding starts it too
void gfx_vsync_bind(uint64_t system_event);    // the guest event it signals
uint64_t gfx_vsync_ticks(void);
uint64_t gfx_vsync_time_ns(uint64_t tick);     // on the clock of kern_now_ns
// Low latency (low_latency.c): NVIDIA Reflex or AMD Anti-Lag 2, as the device was made (vk_device.c); without either all
// return at once. For the threads that go through a frame's stages.
void vk_reflex_sleep(void);                         // before a frame starts: waits as long as the driver wants
uint64_t vk_reflex_frame_begin(void);               // a new frame; its number
uint64_t vk_reflex_frame(void);                     // the number of the frame the game works on
void vk_reflex_marker(int marker, uint64_t frame);  // VK_LATENCY_MARKER_*_NV
void vk_antilag_input(uint64_t frame);              // before the frame's input is read; may wait

// ---- shaders (gfx_shader.c): the game's Maxwell programs as SPIR-V, from memory, from disk or freshly translated
enum { GFX_STAGE_VS, GFX_STAGE_TCS, GFX_STAGE_TES, GFX_STAGE_GS, GFX_STAGE_FS, GFX_STAGE_CS };
enum { GFX_TYPE_FLOAT, GFX_TYPE_SINT, GFX_TYPE_UINT };
enum {   // the order of gfx_shader.c tex_names; 0 is "not asked"
    GFX_TEX_1D = 1, GFX_TEX_1D_ARRAY, GFX_TEX_BUFFER, GFX_TEX_2D, GFX_TEX_2D_ARRAY, GFX_TEX_2D_MS, GFX_TEX_2D_MS_ARRAY,
    GFX_TEX_3D, GFX_TEX_CUBE, GFX_TEX_CUBE_ARRAY
};
// A program alone does not say everything a translation needs; this is what the state at the draw adds.
typedef struct {
    uint8_t tex_type[32], img_type[32];   // by slot in c2: GFX_TEX_*
    uint8_t img_format[32];               // by slot in c2: the translator's texture format
    uint8_t attr_type[32], frag_out_type[8];   // GFX_TYPE_*
    uint16_t local[3];                    // compute: the group's size
    uint32_t shared_bytes;                // compute: shared memory
    uint8_t depth_minus_w;                // clip space reaches from -w, not from 0
    uint8_t mvprev;                       // vertices: also write where the vertex was a frame ago (totk/PreviousPosition.cs,
                                          // vk_mvprev.c); stored as bit 7 of the byte of depth_minus_w
} GfxShaderAnswers;
typedef struct GfxShader GfxShader;       // belongs to the cache unless a function says otherwise

// The shader of a program with these answers. NULL: it cannot be translated, which is counted and not tried again.
const GfxShader *gfx_shader_get(int stage, const uint8_t *control, const uint8_t *code, uint64_t code_size,
                                const uint8_t *c1, const GfxShaderAnswers *a);   // waits for a translation
// Without waiting: NULL with *pending 1 while a translation in the background is under way. c1 is in the code.
const GfxShader *gfx_shader_get_async(int stage, const uint8_t *control, const uint8_t *code, uint64_t code_size,
                                      const GfxShaderAnswers *a, int *pending);
// The same request when it cannot wait any longer: goes to the front of the queue and waits.
const GfxShader *gfx_shader_await(int stage, const uint8_t *control, const uint8_t *code, uint64_t code_size,
                                  const GfxShaderAnswers *a);
uint64_t gfx_shader_async_done(void);     // translations the background has finished
void gfx_shader_counts(uint64_t *keys, uint64_t *translated);   // shaders in memory; translations made (TOTK_TRACE=perf)
uint64_t gfx_shader_failures(void);       // translations that failed
// What translations must know of the GPU, once before the first (vk_caps.c decides it): 64-bit floats, the storage
// buffer alignment (0: any), lanes of vertex, fragment and compute shaders, bits to move gathers by, variables from 0.
void gfx_shader_set_host(int float64, uint32_t sbuf_align, const uint32_t subgroup[3], uint32_t gather_bits, int zero_locals);

// Names of a shader. The key goes with one translator, the input id with the program and its answers in all of them.
const uint8_t *gfx_shader_key(const GfxShader *s);        // 32 bytes
const uint8_t *gfx_shader_input_id(const GfxShader *s);   // 32 bytes
uint64_t gfx_shader_code_id(const GfxShader *s);          // the game's code alone, with any answers; 0 unknown

// Shaders before they are needed.
const GfxShader *gfx_shader_load_input(const uint8_t iid[32], int xlate);   // from the cache; xlate 1: or translated from its stored input
// out[i] is the shader of iids[i]; then every other stored input this translator has not done. Logs how far it is.
void gfx_shader_prewarm(const uint8_t (*iids)[32], size_t n, const GfxShader **out, int threads, int procs, int cel_off);
// From this call on, each program and its answers met in play are noted beside keys_path (shader-programs.bin,
// shader-answers.bin).
void gfx_shader_record_at(const char *keys_path);
void gfx_shader_record_flush(int force);                  // to disk; force 0: at most every 2 s
void gfx_shader_prepare_recorded(int threads, int procs); // translates all that was noted (TOTK_TEST_PREPARE_SHADERS)
int gfx_shader_prepare_seed(const char *dir, int threads, int procs);   // totk.exe --prepare-shaders: the list of
                                                          // tools/prepare_shaders.py in dir -> shader-prepared.bin; 0 done
typedef struct { uint8_t iid[32]; uint8_t stage, prio; } GfxWarmEnt;    // prio 0: met in play, 1 to 3: prepared
size_t gfx_shader_warm_list(GfxWarmEnt **out);            // those met in play first; the caller frees it
const GfxShader *gfx_shader_load_private(const uint8_t iid[32], int *owned);   // *owned 1: release it; 0: the cache's
void gfx_shader_release_private(const GfxShader *s);

// Shaders of our own, and changed ones of the game.
const GfxShader *gfx_shader_own(const uint32_t *spirv, uint64_t words, const char *res_json);   // never freed; NULL: bad SPIR-V
const uint32_t *gfx_shader_spirv(const GfxShader *s, uint64_t *words);
const char *gfx_shader_reflection(const GfxShader *s);    // in the form gfx_shader_own takes
void vk_hdr_shader_swap(uint32_t **spirv, uint64_t *words);   // vk_hdr_shader.c: every fragment shader on its way into the cache;
                                                          // the game's tonemap becomes ours in HDR (malloc'd)
const GfxShader *vk_cel_make_variant(const GfxShader *s, const char *res_json);   // vk_cel.c: a cel-shaded one with smooth
                                                          // light, NULL for others
const GfxShader *gfx_shader_cel_off(const GfxShader *s);  // that variant
int gfx_shader_is_tonemap(const GfxShader *s);

// What a shader reads and writes, worked out once.
enum { GFX_RES_UBO, GFX_RES_SSBO, GFX_RES_TEX, GFX_RES_IMG, GFX_RES_KINDS };
typedef struct {
    uint16_t set, binding;   // in the SPIR-V: set 0, from 1 in each shader (0 is the translator's own buffer)
    int16_t slot;            // where the game puts it, -1 elsewhere. UBO: c[slot]. SSBO: its number. TEX: slot of the
                             // handle in c2, at 0x20 + 8 slot (0x168 + 8 slot when separate). IMG: at 0x120 + 8 slot
    uint16_t type;           // TEX, IMG: 1 1D, 2 buffer, 3 2D, 4 3D, 5 cube; plus 0x100 array, 0x200 multisample, 0x400 shadow
    uint8_t format;          // IMG: as GfxShaderAnswers.img_format, 0 unknown
    uint8_t flags;           // SSBO: 1 written. TEX, IMG: 4 written, 8 coherent
    int8_t cbuf_slot;        // the constant buffer with the handle (SSBO: the address); -1: the bound texture buffer
    uint16_t handle;         // SSBO: where in it the address is. TEX, IMG: the word; separate: texture | sampler << 14
    uint16_t count;          // how many, for an array
    uint8_t separate;        // TEX: texture and sampler have a handle each
} GfxShaderRes;
typedef struct { uint8_t type, comps, packed; } GfxShaderIo;   // GFX_TYPE_*, components; packed: it starts at a later component
int gfx_shader_stage(const GfxShader *s);
int gfx_shader_resources(const GfxShader *s, int kind, const GfxShaderRes **res);   // how many of a GFX_RES_* kind
uint32_t gfx_shader_slot_mask(const GfxShader *s);        // the texture slots whose type the translation went by
uint32_t gfx_shader_inputs(const GfxShader *s, GfxShaderIo io[32]);    // the locations as a mask
uint32_t gfx_shader_outputs(const GfxShader *s, GfxShaderIo io[32]);
uint32_t gfx_shader_mvprev_banks(const GfxShader *s);     // with answers.mvprev: bit n, last frame's position reads c[n]
void gfx_shader_local_size(const GfxShader *s, uint32_t local[3]);     // compute; 1, 1, 1 for others

// ---- back end (gfx_backend.c chooses: gfx_null.c or vk_backend.c). The front end calls it on the game's threads.
typedef struct {
    const char *name;
    // Objects as the game makes and drops them. pool_init: 0 refuses the pool.
    int  (*pool_init)(pool_t *p);
    void (*pool_fini)(pool_t *p);
    int  (*pool_map_virtual)(pool_t *v, int n, const void *requests);   // n NVNmappingRequest of 0x28 bytes
    void (*texture_register)(int id, const tex_t *t, const view_t *v);
    void (*sampler_register)(int id, const samp_par *s);
    void (*texture_release)(const tex_t *t);
    void (*program_release)(const prog_t *p);
    // Work. A submission's number is the fence to wait for; it counts as done when what it wrote is there to read.
    uint64_t (*submit)(const uint64_t *handles, int n);
    int  (*fence_wait)(uint64_t value, uint64_t timeout_ns);   // 1: done. The caller has given its core away
    uint64_t (*fence_done)(void);                              // the highest one done
    void (*present)(const tex_t *t, const int crop[4], uint64_t at_ns);   // returns at once; shown at at_ns (kern_now_ns), 0: now
    void (*finish)(void);
    // Texels, and memory the CPU and the GPU both touch.
    void (*read_texels)(const tex_t *t, const view_t *v, const NVNcopyRegion *r, uint8_t *dst, uint64_t row, uint64_t img);
    void (*write_texels)(const tex_t *t, const view_t *v, const NVNcopyRegion *r, const uint8_t *src, uint64_t row, uint64_t img);
    void (*guest_written)(uint64_t addr, uint64_t size);       // the CPU wrote there
    void (*guest_read)(uint64_t addr, uint64_t size);          // the CPU is about to read there
    void (*cpu_synced)(uint64_t fence);                        // the CPU has waited for it and may read small targets now
} GfxBackend;
extern const GfxBackend gfx_null_backend, gfx_vulkan_backend;
const GfxBackend *gfx_backend(void);      // TOTK_GPU: vulkan (default) or null

// ---- front end (nvn_table.c)
void nvn_procs_register(void);            // all functions of the API, before hostfn_seal (ov_gfx.c)
uint64_t nvn_proc_address(const char *name);   // what the game calls for that name; 0 unknown

// ---- counters (gfx_backend.c)
typedef struct { uint64_t frames, nvn_calls, nvn_distinct, unimplemented, validation_errors, shader_failures,
                 draws_skipped; } GfxStats;
GfxStats gfx_stats(void);
void rt_frame_presented(const tex_t *t, uint64_t n);   // boot.c: after each picture; --frames and --shot act on it
