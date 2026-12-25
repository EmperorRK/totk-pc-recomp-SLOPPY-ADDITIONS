// The record format: how a recorded command buffer looks to whoever replays it.
//
// A recording is a run of records in host memory. Each is an op_hdr followed by the payload its op names below, padded
// to 8 bytes; op_hdr.size counts all of it. The first record is OP_BEGIN, the last OP_END. The handle the game gets from
// EndRecording is the address of OP_BEGIN. Texture pointers in payloads name host copies that outlive the recording
// (nvn_pins.c); buffer addresses are GPU addresses. This format is an agreement between the front end and every back
// end: an op keeps its number and its payload.
#pragma once
#include "nvn_obj.h"

typedef struct { uint32_t op, size; } op_hdr;

// Every op in number order. nvn_cmd.c nvn_op_name spells them.
#define NVN_OPS(_)                                                                                                    \
    _(END) _(JUMP) _(BEGIN) _(CALL)                                                                                   \
    _(SIGNAL_EVENT) _(REPORT_COUNTER) _(COPY_B2B) _(UPDATE_UB)                                                        \
    _(SET_RT) _(CLEAR_COLOR) _(CLEAR_DS) _(VIEWPORTS) _(SCISSOR) _(DEPTH_RANGE)                                       \
    _(BIND_PROGRAM) _(BIND_STATE) _(BIND_VATTR) _(BIND_VSTREAM) _(BIND_VBUF)                                          \
    _(BIND_UBO) _(BIND_SSBO) _(BIND_TEX) _(BIND_SAMP)                                                                 \
    _(STENCIL) _(POLY_OFFSET) _(DRAW) _(DRAW_IDX) _(DISPATCH) _(BARRIER)                                              \
    _(SET_TEX_POOL) _(SET_SAMP_POOL) _(COPY_B2T) _(COPY_STRIDE) _(BLEND_COLOR)                                        \
    _(COPY_T2B) _(BIND_IMG) _(COPY_T2T) _(RESET_COUNTER) _(CLEAR_TEX)                                                 \
    _(DEPTH_CLAMP) _(RENDER_ENABLE) _(RASTER_DISCARD) _(RENDER_COND) _(PRIM_RESTART)                                  \
    _(DRAW_IDX_IND) _(DISPATCH_IND) _(CLEAR_BUF) _(FENCE_SYNC)
enum {
#define NVN_OP_NUMBER(name) OP_##name,
    NVN_OPS(NVN_OP_NUMBER)
#undef NVN_OP_NUMBER
    OP_COUNT_
};

// ---- targets and clears
typedef struct {                                 // OP_SET_RT; n colour targets, the views count where has_* is set
    int32_t n;
    const tex_t *color[8];
    view_t cview[8];
    uint8_t has_cview[8];
    const tex_t *depth;
    view_t dview;
    uint8_t has_dview;
} p_set_rt;
typedef struct { int32_t index, mask; float rgba[4]; } p_clear_color;                         // OP_CLEAR_COLOR
typedef struct { float depth; int32_t depth_mask, stencil, stencil_mask; } p_clear_ds;        // OP_CLEAR_DS
typedef struct {                                 // OP_CLEAR_TEX; c.u when is_uint, else c.f
    const tex_t *tex;
    view_t view;
    uint8_t has_view, is_uint;
    NVNcopyRegion r;
    int32_t mask;
    union { float f[4]; uint32_t u[4]; } c;
} p_clear_tex;

// ---- state of the draws that follow
typedef struct { int32_t first, n; float v[16][6]; } p_viewports;   // OP_VIEWPORTS: x, y, width, height, two unused
typedef struct { int32_t x, y, w, h; } p_scissor;                   // OP_SCISSOR
typedef struct { float n, f; } p_depth_range;                       // OP_DEPTH_RANGE
typedef struct { int32_t value; } p_flag;                           // OP_DEPTH_CLAMP, OP_RENDER_ENABLE, OP_RASTER_DISCARD
// OP_RENDER_COND: draws and clears run when the counters of the two NVNcounterData at addr are equal (mode 0) or differ (1)
typedef struct { int32_t mode, pad; uint64_t addr; } p_render_cond;
typedef struct { int32_t enable; uint32_t index; } p_prim_restart;  // OP_PRIM_RESTART
typedef struct { int32_t kind; uint8_t bytes[0x18]; } p_bind_state; // OP_BIND_STATE: a state object by NVN_STATE_*
enum { NVN_STATE_BLEND, NVN_STATE_COLOR, NVN_STATE_CHMASK, NVN_STATE_MS, NVN_STATE_POLY, NVN_STATE_DS,
       NVN_STATE_POINT_SIZE };                                      // the last: bytes holds one float
typedef struct { int32_t face, value_mask, mask, ref, which; } p_stencil;   // OP_STENCIL; which: 0, 1 or 2 of the three
typedef struct { float factor, units, clamp; } p_poly_offset;       // OP_POLY_OFFSET
typedef struct { float rgba[4]; } p_blend_color;                    // OP_BLEND_COLOR

// ---- bindings. A payload that ends in an array holds only its first n elements.
// One stage of a program: control section, code, and from the control section the code's length and where in the code
// the compiler's constants start; ctl is NULL for a stage the program lacks.
typedef struct { const uint8_t *ctl, *code; uint32_t len, c1; } p_prog_stage;
// OP_BIND_PROGRAM: st holds the vertex, fragment and compute stage as they were at the bind, so a program set again
// later does not change commands recorded before.
typedef struct { const prog_t *prog; int32_t stages; uint32_t pad; uint64_t serial; p_prog_stage st[3]; } p_bind_program;
void nvn_bind_program(p_bind_program *b, const prog_t *p, int stages);   // nvn_cmd.c: fills one in
typedef struct { int32_t first, n; uint32_t st[16]; } p_bind_vattr;      // OP_BIND_VATTR: va_st each
typedef struct { int32_t first, n; vs_st st[16]; } p_bind_vstream;       // OP_BIND_VSTREAM
typedef struct { int32_t first, n; NVNbufferRange r[16]; } p_bind_vbuf;  // OP_BIND_VBUF
typedef struct { int32_t stage, index; uint64_t addr, size; } p_bind_buf;     // OP_BIND_UBO, OP_BIND_SSBO
// OP_BIND_TEX, OP_BIND_IMG, OP_BIND_SAMP: n handles from slot first. src: 0, or for a deferred bind the game's handle
// array, which the submit reads into h.
typedef struct { int32_t stage, first, n, pad_; uint64_t src, h[32]; } p_bind_handles;
typedef struct { const dpool_t *pool; } p_set_pool;                 // OP_SET_TEX_POOL, OP_SET_SAMP_POOL

// ---- draws and dispatches; caller is the game's return address, to tell call sites apart
typedef struct { int32_t prim, first, count, base_instance, instances; } p_draw;                              // OP_DRAW
typedef struct { int32_t prim, itype, count, base_vertex, base_instance, instances; uint64_t ibuf; } p_draw_idx;   // OP_DRAW_IDX
// OP_DRAW_IDX_IND: the GPU reads {count, instances, first index, base vertex, base instance} at ind when it draws
typedef struct { int32_t prim, itype; uint64_t ibuf, ind; } p_draw_idx_ind;
typedef struct { int32_t x, y, z; uint64_t caller; } p_dispatch;    // OP_DISPATCH
typedef struct { uint64_t ind, caller; } p_dispatch_ind;            // OP_DISPATCH_IND: the three counts lie at ind

// ---- copies and writes in GPU order
typedef struct { uint64_t src, dst, size; } p_copy_b2b;             // OP_COPY_B2B
typedef struct { uint64_t dst, size; uint8_t data[]; } p_update_ub; // OP_UPDATE_UB: size bytes for dst
typedef struct { uint64_t addr, size; uint32_t value, pad; } p_clear_buf;   // OP_CLEAR_BUF: value over size bytes
typedef struct { int64_t stride; } p_copy_stride;                   // OP_COPY_STRIDE: bytes per buffer row, 0 packed
// OP_COPY_B2T from buffer src to the texture; OP_COPY_T2B from the texture to buffer src
typedef struct { uint64_t src; const tex_t *tex; view_t view; uint8_t has_view; NVNcopyRegion r; int32_t flags; } p_copy_b2t;
typedef struct { const tex_t *src, *dst; view_t sv, dv; uint8_t has_sv, has_dv; NVNcopyRegion sr, dr; int32_t flags; } p_copy_t2t;

// ---- order and results the CPU sees
typedef struct { int32_t bits, pad; } p_barrier;                    // OP_BARRIER
typedef struct { volatile uint32_t *val; uint32_t mode, value; } p_signal_event;   // OP_SIGNAL_EVENT
typedef struct { uint64_t type, addr; } p_report_counter;           // OP_REPORT_COUNTER: an NVNcounterData at addr
typedef struct { uint64_t type; } p_reset_counter;                  // OP_RESET_COUNTER
// OP_FENCE_SYNC: the front end fences the sync at the submit (nvn_submit_fence_syncs); a replay skips the record
typedef struct { sync_t *sync; } p_fence_sync;
// OP_CALL: the recording to replay in place, by handle. OP_JUMP, which goes on at another record, is no longer written.
typedef struct { uint64_t target; } p_jump;
_Static_assert(sizeof(p_barrier) == 8 && sizeof(p_signal_event) == 16 && sizeof(p_report_counter) == 16 &&
               sizeof(p_copy_b2b) == 24 && sizeof(p_update_ub) == 16, "payload sizes of the record format");

static inline const op_hdr *nvn_op_first(uint64_t handle) { return (const op_hdr *)(uintptr_t)handle; }
static inline const op_hdr *nvn_op_next(const op_hdr *h) { return (const op_hdr *)((uintptr_t)h + h->size); }
static inline const void *nvn_op_payload(const op_hdr *h) { return h + 1; }
const char *nvn_op_name(uint32_t op);   // "DRAW_IDX", "?" for a number that is no op
