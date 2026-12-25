// The front end's objects: what lies in the memory the game reserves for each NVN object (nvn_types.h has the sizes).
//
// Two sides read these structures. The front end (nvn_*.c) writes them; the back ends (gfx.h GfxBackend) read textures,
// views, samplers, programs, pools and state objects, straight from the game's memory or from a record (nvn_rec.h). A
// field another file uses keeps its name, type and place. An object may be copied by the game with a plain memory copy,
// so nothing here depends on its own address.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "nvn_types.h"

// Four letters as the first word of an initialized object.
#define MAGIC(a, b, c, d) ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)
// T lives in the memory the game reserves for the NVN object H.
#define FITS(T, H) _Static_assert(sizeof(T) <= sizeof(H), #T " needs more memory than the game gives a " #H)

// ---- device and queue
typedef struct { uint32_t flags; } dev_builder_t;
typedef struct { uint32_t magic, flags, origin, depth_mode; void *dbg_cb, *dbg_data; } dev_t_;
typedef struct {
    NVNdevice *dev;
    uint32_t flags;
    uint64_t cmd_sz, comp_sz, ctl_sz, flush;   // bytes of command, compute and control memory; the flush threshold
    void *mem;
    uint64_t mem_sz;
} queue_builder_t;
typedef struct { uint32_t magic; NVNdevice *dev; uint64_t submits; } queue_t;
FITS(dev_builder_t, NVNdeviceBuilder);
FITS(dev_t_, NVNdevice);
FITS(queue_builder_t, NVNqueueBuilder);
FITS(queue_t, NVNqueue);

// ---- memory pools
typedef struct { NVNdevice *dev; void *mem; uint64_t size; uint32_t flags; } pool_builder_t;
// mem is the pool's GPU address. For most pools that is the game's own storage. A pool the CPU cannot see gets a range of
// the GPU address window instead (gfx.h RT_GPU_VA_BASE): span is its length, game_mem the storage the game gave, which
// nothing touches. host is the back end's, NULL while the pool is backed by the game's storage.
typedef struct {
    uint32_t magic, flags;
    uint8_t *mem;
    uint64_t size;
    uint8_t *game_mem, *host;
    uint64_t span;
} pool_t;
typedef struct { const pool_t *pool; int64_t off; int32_t n; } dpool_t;   // a pool of texture or sampler descriptors
FITS(pool_builder_t, NVNmemoryPoolBuilder);
FITS(pool_t, NVNmemoryPool);
FITS(dpool_t, NVNtexturePool);
FITS(dpool_t, NVNsamplerPool);

// ---- textures
// What a texture is; the storage layout follows from it alone (nvn_tex.h).
typedef struct {
    int target, format, flags, samples;             // samples: 0 and 1 both mean one
    uint32_t width, height, depth, levels, stride;  // stride: bytes per row of a linear texture, 0 to derive it
    signed int pkg_block_h : 8;                     // first byte of a packaged layout + 1 (as a signed byte), 0: none
    unsigned int swizzle_r : 3, swizzle_g : 3, swizzle_b : 3, swizzle_a : 3, swizzle_pad : 12;
} nvn_texdesc;
typedef struct {
    uint64_t size, layer_size;     // bytes of the whole texture and of one layer
    uint32_t align, layers, bpb;   // storage alignment; layers; bytes per texel or compressed block, 0: unknown format
    unsigned tileH, tileD;         // height and depth of a tile at level 0, log2 of 8-row blocks and of slices
} nvn_texlayout;

typedef struct {
    NVNdevice *dev;
    nvn_texdesc d;
    pool_t *pool;
    int64_t off;
    uint8_t has_layout, layout[8];
    const void *pkg_data;          // packaged texels to copy into the storage when the texture is initialized
} tex_builder_t;
typedef struct {
    uint32_t magic;
    nvn_texdesc d;
    uint8_t has_layout, layout[8];
    uint16_t pool_flags;           // the pool's flags at Initialize: the pool may be gone when the back end looks
    nvn_texlayout L;
    uint8_t *mem;                  // the storage
    pool_t *pool;
    int64_t off;
    uint64_t serial;               // one number per Initialize: names the texture where its address cannot
} tex_t;
// A view: which levels, layers, format, target, component order and depth/stencil plane of a texture to use. The game
// keeps 16 bytes for it, on its stack.
typedef struct {
    uint8_t set_levels : 1, set_layers : 1, set_format : 1, set_target : 1, set_swizzle : 1, set_dsmode : 1, dsmode : 2;
    uint8_t base_level, nlevels, target;
    uint16_t min_layer, nlayers, format;
    uint8_t swz[4], pad1[2];
} view_t;
FITS(tex_builder_t, NVNtextureBuilder);
FITS(tex_t, NVNtexture);
FITS(view_t, NVNtextureView);
_Static_assert(sizeof(view_t) == 16, "the back end compares views as 16 bytes");

// ---- samplers
typedef struct {
    uint8_t minf, magf, ws, wt, wr, cmp_mode, cmp_func, reduction;   // every value is below 256
    float lod_min, lod_max, lod_bias, aniso, border[4], lod_snap;     // lod_snap: only reported back
} samp_par;
typedef struct { NVNdevice *dev; samp_par p; } samp_builder_t;
typedef struct { uint32_t magic; samp_par p; } samp_t;
FITS(samp_builder_t, NVNsamplerBuilder);
FITS(samp_t, NVNsampler);
_Static_assert(sizeof(samp_par) == 44, "the back end hashes sampler parameters without padding");

// ---- programs, syncs, events
typedef struct { uint32_t magic, nstage; NVNshaderData sd[6]; uint64_t serial; } prog_t;   // serial: one per SetShaders
// fenced: 0 never, 1 a wait lasts until the back end completed `fence`, 3 set by AcquireTexture, nothing to wait for
typedef struct { uint32_t magic, fenced; uint64_t fence; } sync_t;
typedef struct { const pool_t *pool; int64_t off; } ev_builder_t;
typedef struct { uint32_t magic; volatile uint32_t *val; } ev_t;   // the value lies in pool storage
FITS(prog_t, NVNprogram);
FITS(sync_t, NVNsync);
FITS(ev_builder_t, NVNeventBuilder);
FITS(ev_t, NVNevent);

// ---- windows
typedef struct { NVNdevice *dev; void *native; int32_t ntex, interval, active; NVNtexture *tex[4]; } win_builder_t;
typedef struct {
    uint32_t magic;
    void *native;
    int32_t ntex, interval;        // images; display ticks per frame
    int32_t next, active;          // acquires so far; how many images AcquireTexture hands out in turn
    int32_t crop[4];               // x, y, width, height; all 0: the whole image
    NVNtexture *tex[4];
    uint64_t presents;
    uint64_t avail[4];             // when image i may be acquired again (kern_now_ns)
    uint64_t pace;                 // display time of the newest present
    uint64_t ticket[4];            // the present that last showed image i
} win_t;
FITS(win_builder_t, NVNwindowBuilder);
FITS(win_t, NVNwindow);

// ---- command buffers
// The game's code writes and reads three of these fields itself: it sets dirty flags at +0x10, and its inlined fast
// paths compare the write pointer at +0x20 with the end at +0x28 and emit hardware commands when they fit. The pointer
// stays at ~0 and the end at 0, so nothing ever fits and every command comes through the API.
typedef struct NvnRecorder NvnRecorder;        // nvn_recording.h: where the records go, in host memory
typedef struct {
    uint32_t magic, recording;
    NvnRecorder *rec;                          // NULL until the first command
    uint64_t guest_flags;
    void *ctl;                                 // control memory: finished recordings live as long as the game leaves it be
    uint64_t inline_cur, inline_end;
    uint64_t callback, callback_data;          // the game's out-of-memory callback
    NVNdevice *dev;
    size_t ctl_size, ctl_used;                 // control memory given, and used as reported
    size_t mem_size;                           // command memory given; nothing is ever written there
    uint64_t hw_added;                         // NvnRecorder.hw when that memory was given
    uint32_t callback_off;                     // bit n: no callback for memory event n
} cmd_t;
FITS(cmd_t, NVNcommandBuffer);
_Static_assert(offsetof(cmd_t, guest_flags) == 0x10 && offsetof(cmd_t, inline_cur) == 0x20 &&
               offsetof(cmd_t, inline_end) == 0x28, "fields the game's inlined code uses");

// ---- state objects, packed because the game copies them by value
typedef struct { uint32_t blend_en : 8, logic_op : 4, alpha_func : 4; } color_st;   // blend_en: one bit per target
typedef struct { uint32_t mask; } chmask_st;                                        // 4 bits per target: r, g, b, a
typedef struct { uint64_t target : 3, src_rgb : 7, dst_rgb : 7, src_a : 7, dst_a : 7, eq_rgb : 3, eq_a : 3; } blend_st;
typedef struct { uint8_t enable, samples, a2c, a2c_dither, raster_samples, cov_mod, cov2color_en, cov2color_out, sl_en, sl_grid; } ms_st;
typedef struct { uint32_t cull : 2, front : 1, mode : 2, offset_en : 3; } poly_st;
typedef struct {
    uint64_t dt : 1, dw : 1, df : 4, st : 1;                         // depth test, write, function; stencil test
    uint64_t sf_f : 4, sf_b : 4;                                     // stencil function, front and back
    uint64_t fail_f : 4, zfail_f : 4, zpass_f : 4, fail_b : 4, zfail_b : 4, zpass_b : 4;
} ds_st;
typedef struct { uint32_t fmt : 8, offset : 19, stream : 5; } va_st;
typedef struct { uint32_t stride, divisor; } vs_st;
FITS(color_st, NVNcolorState);
FITS(chmask_st, NVNchannelMaskState);
FITS(blend_st, NVNblendState);
FITS(ms_st, NVNmultisampleState);
FITS(poly_st, NVNpolygonState);
FITS(ds_st, NVNdepthStencilState);
FITS(va_st, NVNvertexAttribState);
FITS(vs_st, NVNvertexStreamState);

#include "nvn_rec.h"
