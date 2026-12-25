// The commands: each proc turns its arguments into one record (nvn_rec.h) at the end of the command buffer's recording.
//
// Everything the game may change after the call is copied into the record: state objects, views, regions, uniform data
// and, as pins, textures. Buffer contents and descriptors are read by the GPU when it gets there, on the console too, so
// their addresses are enough.
#include <string.h>

#include "nvn_call.h"
#include "nvn_recording.h"

#define CB ARG_OBJ(cmd_t)
#define WORDS(n) (4 * (size_t)(n))               // hardware commands are counted in 32-bit words

const char *nvn_op_name(uint32_t op) {
#define NVN_OP_TEXT(name) #name,
    static const char *const names[] = {NVN_OPS(NVN_OP_TEXT)};
#undef NVN_OP_TEXT
    return op < OP_COUNT_ ? names[op] : "?";
}

// Argument n as a float, for the procs that take pixels as integers.
#define ARG_PIXELS(n) ((float)ARG_I(n))

static void pin(NvnRecorder *r, const tex_t **slot, const NVNtexture *texture) {
    if (!(*slot = pin_take(texture))) return;
    recorder_mark(r, slot, MARK_PIN);
}
static void take_view(view_t *to, uint8_t *has, const NVNtextureView *view) {
    if (!view) return;                           // the record is zeroed: no view
    memcpy(to, view, sizeof *to);
    *has = 1;
}
static NVNcopyRegion region(const Cpu *c, int n) { return *(const NVNcopyRegion *)arg_p(c, n); }
// first and n name elements of an array of most entries.
static int in_array(int first, int n, int most) { return first >= 0 && n >= 0 && first <= most && n <= most - first; }

// ---- targets and clears
// void nvnCommandBufferSetRenderTargets(NVNcommandBuffer *cb, int count, const NVNtexture *const *colors,
//     const NVNtextureView *const *color_views, const NVNtexture *depth, const NVNtextureView *depth_view)
NVN_PROC(nvnCommandBufferSetRenderTargets) {
    int n = ARG_I(1);
    const NVNtexture *const *colors = arg_p(c, 2);
    const NVNtextureView *const *views = arg_p(c, 3);
    if (!in_array(0, n, 8)) {
        rt_log("nvn: SetRenderTargets with %d colour targets", n);
        n = n < 0 ? 0 : 8;
    }
    cmd_t *cb = CB;
    p_set_rt *p = RECORD(cb, OP_SET_RT, p_set_rt);
    p->n = n;
    for (int i = 0; i < n; i++) {
        if (colors) pin(cb->rec, &p->color[i], colors[i]);
        if (views) take_view(&p->cview[i], &p->has_cview[i], views[i]);
    }
    pin(cb->rec, &p->depth, arg_p(c, 4));
    take_view(&p->dview, &p->has_dview, arg_p(c, 5));
}
// void nvnCommandBufferClearColor(NVNcommandBuffer *cb, int target, const float *rgba, int channels)
NVN_PROC(nvnCommandBufferClearColor) {
    p_clear_color *p = RECORD(CB, OP_CLEAR_COLOR, p_clear_color);
    p->index = ARG_I(1);
    p->mask = ARG_I(3);
    memcpy(p->rgba, arg_p(c, 2), sizeof p->rgba);
}
// void nvnCommandBufferClearDepthStencil(NVNcommandBuffer *cb, float depth, NVNboolean clear_depth, int stencil, int mask)
NVN_PROC(nvnCommandBufferClearDepthStencil) {
    p_clear_ds *p = RECORD(CB, OP_CLEAR_DS, p_clear_ds);
    p->depth = arg_s(c, 0);
    p->depth_mask = ARG_BOOL(1);
    p->stencil = ARG_I(2);
    p->stencil_mask = ARG_I(3);
}
// void nvnCommandBufferClearTexture(NVNcommandBuffer *cb, const NVNtexture *texture, const NVNtextureView *view,
//     const NVNcopyRegion *region, const float *rgba, int channels), and the same with unsigned integers
static void clear_texture(Cpu *c, uint8_t is_uint) {
    cmd_t *cb = CB;
    p_clear_tex *p = RECORD(cb, OP_CLEAR_TEX, p_clear_tex);
    pin(cb->rec, &p->tex, arg_p(c, 1));
    take_view(&p->view, &p->has_view, arg_p(c, 2));
    p->is_uint = is_uint;
    p->r = region(c, 3);
    p->mask = ARG_I(5);
    memcpy(&p->c, arg_p(c, 4), sizeof p->c);
}
NVN_PROC(nvnCommandBufferClearTexture) { clear_texture(c, 0); }
NVN_PROC(nvnCommandBufferClearTextureui) { clear_texture(c, 1); }

// ---- viewport, scissor, depth range. The replay has 16 viewports, and one scissor and depth range for all of them.
static void viewports(cmd_t *cb, int first, int n, const float *xywh) {
    p_viewports *p = RECORD(cb, OP_VIEWPORTS, p_viewports);
    p->first = first;
    p->n = n;
    for (int i = 0; i < n; i++) memcpy(p->v[i], xywh + 4 * i, 4 * sizeof *xywh);
}
// void nvnCommandBufferSetViewport(NVNcommandBuffer *cb, int x, int y, int width, int height)
NVN_PROC(nvnCommandBufferSetViewport) {
    viewports(CB, 0, 1, (const float[4]){ARG_PIXELS(1), ARG_PIXELS(2), ARG_PIXELS(3), ARG_PIXELS(4)});
}
// void nvnCommandBufferSetViewports(NVNcommandBuffer *cb, int first, int count, const float *xywh)
NVN_PROC(nvnCommandBufferSetViewports) {
    if (in_array(ARG_I(1), ARG_I(2), 16)) viewports(CB, ARG_I(1), ARG_I(2), arg_p(c, 3));
    else rt_log("nvn: SetViewports first %d n %d", ARG_I(1), ARG_I(2));
}

// The first element of an array of which the replay keeps only that one; NULL when it is not in this call. Another value
// later in the array matters only to a shader that chooses its viewport; it is reported once for the proc.
static const void *first_of(Cpu *c, const char *proc, size_t size, int *told) {
    int first = ARG_I(1), n = ARG_I(2);
    const uint8_t *v = arg_p(c, 3);
    if (!in_array(first, n, 16)) rt_fatal("nvn: %s first %d n %d", proc, first, n);
    for (int i = 1; i < n && !*told; i++)
        if (memcmp(v, v + size * (size_t)i, size)) {
            *told = 1;
            rt_log("nvn: %s: element %d differs from the first, which is used for all", proc, first + i);
        }
    return first || !n ? NULL : v;
}
static void scissor(cmd_t *cb, int x, int y, int w, int h) { *RECORD(cb, OP_SCISSOR, p_scissor) = (p_scissor){x, y, w, h}; }
NVN_PROC(nvnCommandBufferSetScissor) { scissor(CB, ARG_I(1), ARG_I(2), ARG_I(3), ARG_I(4)); }
NVN_PROC(nvnCommandBufferSetScissors) {
    static int told;
    const int32_t *v = first_of(c, "SetScissors", 4 * sizeof *v, &told);
    if (v) scissor(CB, v[0], v[1], v[2], v[3]);
}
static void depth_range(cmd_t *cb, float near, float far) { *RECORD(cb, OP_DEPTH_RANGE, p_depth_range) = (p_depth_range){near, far}; }
NVN_PROC(nvnCommandBufferSetDepthRange) { depth_range(CB, arg_s(c, 0), arg_s(c, 1)); }
NVN_PROC(nvnCommandBufferSetDepthRanges) {
    static int told;
    const float *v = first_of(c, "SetDepthRanges", 2 * sizeof *v, &told);
    if (v) depth_range(CB, v[0], v[1]);
}

// ---- state
static void bind_state(Cpu *c, int kind, size_t size) {
    p_bind_state *p = RECORD(CB, OP_BIND_STATE, p_bind_state);
    p->kind = kind;
    memcpy(p->bytes, arg_p(c, 1), size);
}
NVN_PROC(nvnCommandBufferBindBlendState) { bind_state(c, NVN_STATE_BLEND, sizeof(blend_st)); }
NVN_PROC(nvnCommandBufferBindColorState) { bind_state(c, NVN_STATE_COLOR, sizeof(color_st)); }
NVN_PROC(nvnCommandBufferBindChannelMaskState) { bind_state(c, NVN_STATE_CHMASK, sizeof(chmask_st)); }
NVN_PROC(nvnCommandBufferBindMultisampleState) { bind_state(c, NVN_STATE_MS, sizeof(ms_st)); }
NVN_PROC(nvnCommandBufferBindPolygonState) { bind_state(c, NVN_STATE_POLY, sizeof(poly_st)); }
NVN_PROC(nvnCommandBufferBindDepthStencilState) { bind_state(c, NVN_STATE_DS, sizeof(ds_st)); }
NVN_PROC(nvnCommandBufferSetPointSize) {         // reaches the vertex shaders, which write the size on Vulkan
    p_bind_state *p = RECORD(CB, OP_BIND_STATE, p_bind_state);
    float size = arg_s(c, 0);
    p->kind = NVN_STATE_POINT_SIZE;
    memcpy(p->bytes, &size, sizeof size);
}
#define FLAG_PROC(proc, op) NVN_PROC(proc) { RECORD(CB, op, p_flag)->value = ARG_BOOL(1); }
FLAG_PROC(nvnCommandBufferSetDepthClamp, OP_DEPTH_CLAMP)
FLAG_PROC(nvnCommandBufferSetRenderEnable, OP_RENDER_ENABLE)
FLAG_PROC(nvnCommandBufferSetRasterizerDiscard, OP_RASTER_DISCARD)   // without transform feedback: draw nothing
// void nvnCommandBufferSetRenderEnableConditional(NVNcommandBuffer *cb, NVNconditionalRenderMode mode, NVNbufferAddress)
NVN_PROC(nvnCommandBufferSetRenderEnableConditional) {
    uint32_t mode = ARG_U(1);
    if (mode > 1) rt_fatal("nvn: SetRenderEnableConditional: unknown mode %u", mode);
    p_render_cond *p = RECORD(CB, OP_RENDER_COND, p_render_cond);
    p->mode = (int32_t)mode;
    p->addr = arg_x(c, 2);
}
// void nvnCommandBufferSetPrimitiveRestart(NVNcommandBuffer *cb, NVNboolean enable, int index)
NVN_PROC(nvnCommandBufferSetPrimitiveRestart) {
    *RECORD(CB, OP_PRIM_RESTART, p_prim_restart) = (p_prim_restart){ARG_BOOL(1), ARG_U(2)};
}
NVN_PROC(nvnCommandBufferSetBlendColor) {
    memcpy(RECORD(CB, OP_BLEND_COLOR, p_blend_color)->rgba, arg_p(c, 1), sizeof(p_blend_color));
}
// void nvnCommandBufferSetStencil{ValueMask,Mask,Ref}(NVNcommandBuffer *cb, NVNface face, int value)
NVN_PROC(nvnCommandBufferSetStencilValueMask) {
    *RECORD(CB, OP_STENCIL, p_stencil) = (p_stencil){.face = ARG_I(1), .which = 0, .value_mask = ARG_I(2)};
}
NVN_PROC(nvnCommandBufferSetStencilMask) {
    *RECORD(CB, OP_STENCIL, p_stencil) = (p_stencil){.face = ARG_I(1), .which = 1, .mask = ARG_I(2)};
}
NVN_PROC(nvnCommandBufferSetStencilRef) {
    *RECORD(CB, OP_STENCIL, p_stencil) = (p_stencil){.face = ARG_I(1), .which = 2, .ref = ARG_I(2)};
}
NVN_PROC(nvnCommandBufferSetPolygonOffsetClamp) {
    *RECORD(CB, OP_POLY_OFFSET, p_poly_offset) = (p_poly_offset){arg_s(c, 0), arg_s(c, 1), arg_s(c, 2)};
}

// ---- programs
void nvn_bind_program(p_bind_program *b, const prog_t *p, int stages) {
    // The control section of a stage's binary says what it is; where these words lie is known from the shader compiler.
    enum { CODE_CONSTANTS = 0x700, CODE_LENGTH = 0x704, STAGE = 0x714 };
    *b = (p_bind_program){.prog = p, .stages = stages, .serial = p ? p->serial : 0};
    for (uint32_t i = 0; p && i < p->nstage && i < sizeof p->sd / sizeof *p->sd; i++) {
        const uint8_t *control = p->sd[i].control;
        if (!control || !p->sd[i].data) continue;
        uint32_t stage;
        memcpy(&stage, control + STAGE, sizeof stage);
        p_prog_stage *to = stage == NVN_SHADER_STAGE_VERTEX ? &b->st[0] : stage == NVN_SHADER_STAGE_FRAGMENT ? &b->st[1]
                         : stage == NVN_SHADER_STAGE_COMPUTE ? &b->st[2] : NULL;
        if (!to || to->ctl) continue;            // tessellation and geometry stages are not replayed
        to->ctl = control;
        to->code = (const uint8_t *)(uintptr_t)p->sd[i].data;
        memcpy(&to->len, control + CODE_LENGTH, sizeof to->len);
        memcpy(&to->c1, control + CODE_CONSTANTS, sizeof to->c1);
    }
}
// void nvnCommandBufferBindProgram(NVNcommandBuffer *cb, const NVNprogram *program, int stages)
NVN_PROC(nvnCommandBufferBindProgram) {
    nvn_bind_program(RECORD_HW(CB, OP_BIND_PROGRAM, p_bind_program, WORDS(6)), arg_p(c, 1), ARG_I(2));
}

// ---- vertex input
NVN_PROC(nvnCommandBufferBindVertexAttribState) {
    int n = ARG_I(1);
    if (!in_array(0, n, 16)) { rt_log("nvn: BindVertexAttribState n %d", n); return; }
    p_bind_vattr *p = RECORD_ARRAY(CB, OP_BIND_VATTR, p_bind_vattr, st, n, WORDS(1 + 16));   // always all 16
    p->n = n;
    memcpy(p->st, arg_p(c, 2), sizeof *p->st * (size_t)n);
}
NVN_PROC(nvnCommandBufferBindVertexStreamState) {
    int n = ARG_I(1);
    if (!in_array(0, n, 16)) { rt_log("nvn: BindVertexStreamState n %d", n); return; }
    p_bind_vstream *p = RECORD_ARRAY(CB, OP_BIND_VSTREAM, p_bind_vstream, st, n, WORDS(16 + n));
    p->n = n;
    memcpy(p->st, arg_p(c, 2), sizeof *p->st * (size_t)n);
}
static p_bind_vbuf *vertex_buffers(Cpu *c, int n) {
    int first = ARG_I(1);
    if (!in_array(first, n, 16)) { rt_log("nvn: BindVertexBuffers first %d n %d", first, n); return NULL; }
    cmd_t *cb = CB;
    uint64_t hw = cb->rec ? cb->rec->hw : 0;
    p_bind_vbuf *p = RECORD_ARRAY(cb, OP_BIND_VBUF, p_bind_vbuf, r, n, 0);
    cb->rec->hw = hw + WORDS(6 * n);             // nothing at all for an empty bind
    p->first = first;
    p->n = n;
    return p;
}
// void nvnCommandBufferBindVertexBuffer(NVNcommandBuffer *cb, int index, NVNbufferAddress address, size_t size)
NVN_PROC(nvnCommandBufferBindVertexBuffer) {
    p_bind_vbuf *p = vertex_buffers(c, 1);
    if (p) p->r[0] = (NVNbufferRange){arg_x(c, 2), arg_x(c, 3)};
}
// void nvnCommandBufferBindVertexBuffers(NVNcommandBuffer *cb, int first, int count, const NVNbufferRange *ranges)
NVN_PROC(nvnCommandBufferBindVertexBuffers) {
    p_bind_vbuf *p = vertex_buffers(c, ARG_I(2));
    if (p) memcpy(p->r, arg_p(c, 3), sizeof *p->r * (size_t)p->n);
}

// ---- uniform and storage buffers: one record for each, five words in the console's encoding
static inline void bind_buffer(cmd_t *cb, uint32_t op, int stage, int index, uint64_t addr, uint64_t size) {
    p_bind_buf *p = RECORD_HW(cb, op, p_bind_buf, WORDS(5));
    *p = (p_bind_buf){stage, index, addr, size};
    if (op == OP_BIND_UBO) recorder_mark(cb->rec, record_start(p), MARK_UBO);
}
static void bind_buffers(Cpu *c, uint32_t op) {
    const NVNbufferRange *r = arg_p(c, 4);
    for (int i = 0, n = ARG_I(3); i < n; i++) bind_buffer(CB, op, ARG_I(1), ARG_I(2) + i, r[i].address, r[i].size);
}
// void nvnCommandBufferBind*Buffer(NVNcommandBuffer *cb, NVNshaderStage stage, int index, NVNbufferAddress, size_t size)
NVN_PROC(nvnCommandBufferBindUniformBuffer) { bind_buffer(CB, OP_BIND_UBO, ARG_I(1), ARG_I(2), arg_x(c, 3), arg_x(c, 4)); }
NVN_PROC(nvnCommandBufferBindStorageBuffer) { bind_buffer(CB, OP_BIND_SSBO, ARG_I(1), ARG_I(2), arg_x(c, 3), arg_x(c, 4)); }
// void nvnCommandBufferBind*Buffers(NVNcommandBuffer *cb, NVNshaderStage stage, int first, int count, const NVNbufferRange *)
NVN_PROC(nvnCommandBufferBindUniformBuffers) { bind_buffers(c, OP_BIND_UBO); }
NVN_PROC(nvnCommandBufferBindStorageBuffers) { bind_buffers(c, OP_BIND_SSBO); }
// Deferred ones are to be read at the submit, but the game's ranges are final when it records them.
NVN_PROC(nvnCommandBufferBindUniformBuffersDeferred) { bind_buffers(c, OP_BIND_UBO); }
NVN_PROC(nvnCommandBufferBindStorageBuffersDeferred) { bind_buffers(c, OP_BIND_SSBO); }

// ---- textures, images, samplers: handles, that is numbers of descriptors (NVN_HANDLE_TEX, NVN_HANDLE_SAMP). A
// separate texture takes the slot of a combined one. What a bind takes on the console: four words and one per combined
// handle, two for the other kinds, and six for a single one of those.
enum { COMBINED, SEPARATE };
static void bind_handle(Cpu *c, uint32_t op, int kind) {   // (cb, stage, index, handle)
    p_bind_handles *p = RECORD_ARRAY(CB, op, p_bind_handles, h, 1, WORDS(kind == COMBINED ? 5 : 6));
    p->stage = ARG_I(1);
    p->first = ARG_I(2);
    p->n = 1;
    p->h[0] = arg_x(c, 3);
}
static void bind_handles(Cpu *c, uint32_t op, int kind, int deferred) {   // (cb, stage, first, count, handles)
    int n = ARG_I(3);
    const uint64_t *handles = arg_p(c, 4);
    if (!in_array(0, n, 32)) { rt_log("nvn: bind of %d handles", n); return; }
    cmd_t *cb = CB;
    p_bind_handles *p = RECORD_ARRAY(cb, op, p_bind_handles, h, n, WORDS(4 + (kind == COMBINED ? n : 2 * n)));
    p->stage = ARG_I(1);
    p->first = ARG_I(2);
    p->n = n;
    memcpy(p->h, handles, sizeof *handles * (size_t)n);
    if (!deferred) return;
    p->src = (uintptr_t)handles;                 // read again at the submit (nvn_recording.c)
    cb->rec->has.deferred++;
    recorder_mark(cb->rec, record_start(p), MARK_DEFERRED);
}
NVN_PROC(nvnCommandBufferBindTexture) { bind_handle(c, OP_BIND_TEX, COMBINED); }
NVN_PROC(nvnCommandBufferBindSeparateTexture) { bind_handle(c, OP_BIND_TEX, SEPARATE); }
NVN_PROC(nvnCommandBufferBindSeparateSampler) { bind_handle(c, OP_BIND_SAMP, SEPARATE); }
NVN_PROC(nvnCommandBufferBindImage) { bind_handle(c, OP_BIND_IMG, SEPARATE); }
#define HANDLE_PROCS(what, op, kind)                                                                                  \
    NVN_PROC(nvnCommandBufferBind##what) { bind_handles(c, op, kind, 0); }                                            \
    NVN_PROC(nvnCommandBufferBind##what##Deferred) { bind_handles(c, op, kind, 1); }
HANDLE_PROCS(Textures, OP_BIND_TEX, COMBINED)
HANDLE_PROCS(SeparateTextures, OP_BIND_TEX, SEPARATE)
HANDLE_PROCS(SeparateSamplers, OP_BIND_SAMP, SEPARATE)
HANDLE_PROCS(Images, OP_BIND_IMG, SEPARATE)
NVN_PROC(nvnCommandBufferSetTexturePool) { RECORD(CB, OP_SET_TEX_POOL, p_set_pool)->pool = arg_p(c, 1); }
NVN_PROC(nvnCommandBufferSetSamplerPool) { RECORD(CB, OP_SET_SAMP_POOL, p_set_pool)->pool = arg_p(c, 1); }

// ---- draws
static void draw_arrays(Cpu *c, int base_instance, int instances) {   // (cb, primitive, first, count, ...)
    if (instances > 0) *RECORD(CB, OP_DRAW, p_draw) = (p_draw){ARG_I(1), ARG_I(2), ARG_I(3), base_instance, instances};
}
NVN_PROC(nvnCommandBufferDrawArrays) { draw_arrays(c, 0, 1); }
NVN_PROC(nvnCommandBufferDrawArraysInstanced) { draw_arrays(c, ARG_I(4), ARG_I(5)); }
static void draw_elements(Cpu *c, int base_vertex, int base_instance, int instances, size_t hw) {
    // (cb, primitive, index type, count, indices, ...)
    *RECORD_HW(CB, OP_DRAW_IDX, p_draw_idx, hw) = (p_draw_idx){.prim = ARG_I(1), .itype = ARG_I(2), .count = ARG_I(3),
        .ibuf = arg_x(c, 4), .base_vertex = base_vertex, .base_instance = base_instance, .instances = instances};
}
NVN_PROC(nvnCommandBufferDrawElements) { draw_elements(c, 0, 0, 1, WORDS(12)); }
NVN_PROC(nvnCommandBufferDrawElementsBaseVertex) { draw_elements(c, ARG_I(5), 0, 1, WORDS(11)); }
NVN_PROC(nvnCommandBufferDrawElementsInstanced) { draw_elements(c, ARG_I(5), ARG_I(6), ARG_I(7), WORDS(11)); }
// void nvnCommandBufferDrawElementsIndirect(NVNcommandBuffer *cb, primitive, index type, NVNbufferAddress indices,
//     NVNbufferAddress arguments): often written by a compute shader just before
NVN_PROC(nvnCommandBufferDrawElementsIndirect) {
    *RECORD(CB, OP_DRAW_IDX_IND, p_draw_idx_ind) = (p_draw_idx_ind){ARG_I(1), ARG_I(2), arg_x(c, 3), arg_x(c, 4)};
}
NVN_PROC(nvnCommandBufferDispatchCompute) {
    *RECORD(CB, OP_DISPATCH, p_dispatch) = (p_dispatch){ARG_I(1), ARG_I(2), ARG_I(3), c->x[30]};
}
NVN_PROC(nvnCommandBufferDispatchComputeIndirect) {
    *RECORD(CB, OP_DISPATCH_IND, p_dispatch_ind) = (p_dispatch_ind){arg_x(c, 1), c->x[30]};
}

// ---- copies
// void nvnCommandBufferCopyBufferToTexture(NVNcommandBuffer *cb, NVNbufferAddress source, const NVNtexture *texture,
//     const NVNtextureView *view, const NVNcopyRegion *region, int flags). The other direction starts with the texture
// and has the address after the region.
static void copy_buffer_texture(Cpu *c, uint32_t op, uint64_t addr, int texture) {
    cmd_t *cb = CB;
    p_copy_b2t *p = RECORD(cb, op, p_copy_b2t);
    p->src = addr;
    pin(cb->rec, &p->tex, arg_p(c, texture));
    take_view(&p->view, &p->has_view, arg_p(c, texture + 1));
    p->r = region(c, texture + 2);
    p->flags = ARG_I(5);
}
NVN_PROC(nvnCommandBufferCopyBufferToTexture) { copy_buffer_texture(c, OP_COPY_B2T, arg_x(c, 1), 2); }
NVN_PROC(nvnCommandBufferCopyTextureToBuffer) { copy_buffer_texture(c, OP_COPY_T2B, arg_x(c, 4), 1); }
NVN_PROC(nvnCommandBufferSetCopyRowStride) { RECORD(CB, OP_COPY_STRIDE, p_copy_stride)->stride = (int64_t)arg_x(c, 1); }

static p_copy_t2t *copy_textures(Cpu *c, int from, int to, int flags) {
    cmd_t *cb = CB;
    p_copy_t2t *p = RECORD(cb, OP_COPY_T2T, p_copy_t2t);
    pin(cb->rec, &p->src, arg_p(c, from));
    pin(cb->rec, &p->dst, arg_p(c, to));
    p->flags = flags;
    return p;
}
// void nvnCommandBufferCopyTextureToTexture(NVNcommandBuffer *cb, source, its view, its region, destination, its view,
//     its region, int flags)
NVN_PROC(nvnCommandBufferCopyTextureToTexture) {
    p_copy_t2t *p = copy_textures(c, 1, 4, ARG_I(7));
    take_view(&p->sv, &p->has_sv, arg_p(c, 2));
    take_view(&p->dv, &p->has_dv, arg_p(c, 5));
    p->sr = region(c, 3);
    p->dr = region(c, 6);
}
// void nvnCommandBufferDownsample(NVNcommandBuffer *cb, const NVNtexture *source, const NVNtexture *destination): a
// filtered copy of all of level 0. Between equal sizes the copy resolves the samples of a multisample source.
static NVNcopyRegion whole(const tex_t *t) {
    return t ? (NVNcopyRegion){.width = (int)t->d.width, .height = (int)t->d.height, .depth = 1} : (NVNcopyRegion){0};
}
NVN_PROC(nvnCommandBufferDownsample) {
    p_copy_t2t *p = copy_textures(c, 1, 2, NVN_COPY_FLAGS_LINEAR_FILTER_BIT);
    p->sr = whole(p->src);
    p->dr = whole(p->dst);
}
// void nvnCommandBufferCopyBufferToBuffer(NVNcommandBuffer *cb, NVNbufferAddress source, destination, size_t size, flags)
NVN_PROC(nvnCommandBufferCopyBufferToBuffer) {
    *RECORD(CB, OP_COPY_B2B, p_copy_b2b) = (p_copy_b2b){arg_x(c, 1), arg_x(c, 2), arg_x(c, 3)};
}

// ---- writes in GPU order
static void clear_buffer(cmd_t *cb, uint64_t addr, uint64_t size, uint32_t value) {
    *RECORD(cb, OP_CLEAR_BUF, p_clear_buf) = (p_clear_buf){.addr = addr, .size = size, .value = value};
}
NVN_PROC(nvnCommandBufferClearBuffer) { clear_buffer(CB, arg_x(c, 1), arg_x(c, 2), ARG_U(3)); }
// void nvnCommandBufferReportValue(NVNcommandBuffer *cb, uint32_t value, NVNbufferAddress address): one word, which the
// game also sets with ClearBuffer; the same record keeps the two in order.
NVN_PROC(nvnCommandBufferReportValue) { clear_buffer(CB, arg_x(c, 2), sizeof(uint32_t), ARG_U(1)); }
// void nvnCommandBufferUpdateUniformBuffer(NVNcommandBuffer *cb, NVNbufferAddress buffer, size_t buffer_size,
//     ptrdiff_t offset, size_t size, const void *data)
NVN_PROC(nvnCommandBufferUpdateUniformBuffer) {
    uint64_t size = arg_x(c, 4);
    if (size > 16 << 20) rt_fatal("nvn: UpdateUniformBuffer of %#llx bytes", (unsigned long long)size);
    p_update_ub *p = RECORD_ARRAY(CB, OP_UPDATE_UB, p_update_ub, data, size, 0);
    p->dst = arg_x(c, 1) + arg_x(c, 3);
    p->size = size;
    memcpy(p->data, arg_p(c, 5), size);
}

// ---- order, and results for the CPU
NVN_PROC(nvnCommandBufferBarrier) { RECORD(CB, OP_BARRIER, p_barrier)->bits = ARG_I(1); }
// void nvnCommandBufferSignalEvent(NVNcommandBuffer *cb, const NVNevent *event, NVNeventSignalMode mode,
//     NVNeventSignalLocation location, int flags, uint32_t value)
NVN_PROC(nvnCommandBufferSignalEvent) {
    *RECORD(CB, OP_SIGNAL_EVENT, p_signal_event) = (p_signal_event){((const ev_t *)arg_p(c, 1))->val, ARG_U(2), ARG_U(5)};
}
NVN_PROC(nvnCommandBufferResetCounter) { RECORD(CB, OP_RESET_COUNTER, p_reset_counter)->type = ARG_U(1); }
NVN_PROC(nvnCommandBufferReportCounter) {
    *RECORD(CB, OP_REPORT_COUNTER, p_report_counter) = (p_report_counter){ARG_U(1), arg_x(c, 2)};
}
// void nvnCommandBufferFenceSync(NVNcommandBuffer *cb, NVNsync *sync, NVNsyncCondition condition, int flags)
NVN_PROC(nvnCommandBufferFenceSync) {
    cmd_t *cb = CB;
    p_fence_sync *p = RECORD(cb, OP_FENCE_SYNC, p_fence_sync);
    p->sync = arg_p(c, 1);
    cb->rec->has.fences++;
    recorder_mark(cb->rec, record_start(p), MARK_FENCE);
}
// All submissions run in order on one queue, so what a wait in it asks for has always happened.
NVN_NOP(nvnCommandBufferWaitSync)
NVN_NOP(nvnCommandBufferWaitEvent)

// ---- settings without a record. Those that change what is drawn are reported when the game asks for them.
NVN_PROC(nvnCommandBufferSetLineWidth) {
    if (arg_s(c, 0) != 1.0f) NVN_LOG_ONCE("line width %g: lines are drawn 1 pixel wide", arg_s(c, 0));
}
NVN_PROC(nvnCommandBufferSetSampleMask) {
    if (~ARG_U(1) & 0xffff) NVN_LOG_ONCE("sample mask %#x is not applied", ARG_U(1));
}
NVN_PROC(nvnCommandBufferSetDepthBounds) {       // (cb, NVNboolean enable, float min, float max)
    if (ARG_BOOL(1) && (arg_s(c, 0) > 0 || arg_s(c, 1) < 1))
        NVN_LOG_ONCE("depth bounds %g to %g are not applied", arg_s(c, 0), arg_s(c, 1));
}
NVN_PROC(nvnCommandBufferSetConservativeRasterEnable) {
    if (ARG_BOOL(1)) NVN_LOG_ONCE("conservative rasterisation is drawn as normal rasterisation");
}
NVN_PROC(nvnCommandBufferSetProvokingVertexMode) {
    if (ARG_I(1)) NVN_LOG_ONCE("provoking vertex mode %d: the last vertex is used", ARG_I(1));
}
NVN_NOP(nvnCommandBufferSetConservativeRasterDilate)
NVN_NOP(nvnCommandBufferSetAlphaRef)             // for the alpha test, which the replay reports
NVN_NOP(nvnCommandBufferSetPatchSize)            // for tessellation
NVN_NOP(nvnCommandBufferSetShaderScratchMemory)
NVN_NOP(nvnCommandBufferSetSubpixelPrecisionBias)
// Contents become undefined, which allows keeping them.
NVN_NOP(nvnCommandBufferDiscardColor)
NVN_NOP(nvnCommandBufferDiscardDepthStencil)
// Hints for the console's tile cache, colour compression and early depth rejection.
NVN_NOP(nvnCommandBufferSetTiledCacheAction)
NVN_NOP(nvnCommandBufferSetTiledCacheTileSize)
NVN_NOP(nvnCommandBufferOverrideSubtileSize)
NVN_NOP(nvnCommandBufferSetColorReductionEnable)
NVN_NOP(nvnCommandBufferSetColorReductionThresholds)
NVN_NOP(nvnCommandBufferSaveZCullData)
NVN_NOP(nvnCommandBufferRestoreZCullData)
NVN_NOP(nvnCommandBufferSetZCullZF32CompressionEnable)
