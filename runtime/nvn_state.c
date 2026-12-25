// The fixed-function state objects: small values the game fills in, copies around and binds (nvn_cmd.c copies the bytes
// into a record, the back end's pipeline reads them). Setters store, getters answer what was stored. A setting the
// replay cannot honour either is stored for its report there, or stops here when drawing on would be wrong.
#include "nvn_call.h"

// ---- blending
NVN_PROC(nvnBlendStateSetDefaults) {
    *ARG_OBJ(blend_st) = (blend_st){.src_rgb = NVN_BLEND_FUNC_ONE, .dst_rgb = NVN_BLEND_FUNC_ZERO,
                                    .src_a = NVN_BLEND_FUNC_ONE, .dst_a = NVN_BLEND_FUNC_ZERO,
                                    .eq_rgb = NVN_BLEND_EQUATION_ADD, .eq_a = NVN_BLEND_EQUATION_ADD};
}
NVN_SET(nvnBlendStateSetBlendTarget, blend_st, target)
NVN_GET(nvnBlendStateGetBlendTarget, blend_st, target)
NVN_PROC(nvnBlendStateSetBlendFunc) {            // (source, destination) for colour, then for alpha
    blend_st *b = ARG_OBJ(blend_st);
    b->src_rgb = ARG_U(1), b->dst_rgb = ARG_U(2);
    b->src_a = ARG_U(3), b->dst_a = ARG_U(4);
}
NVN_PROC(nvnBlendStateGetBlendFunc) {
    const blend_st b = *ARG_OBJ(blend_st);
    OUT_I(1, b.src_rgb), OUT_I(2, b.dst_rgb);
    OUT_I(3, b.src_a), OUT_I(4, b.dst_a);
}
NVN_PROC(nvnBlendStateSetBlendEquation) {
    blend_st *b = ARG_OBJ(blend_st);
    b->eq_rgb = ARG_U(1), b->eq_a = ARG_U(2);
}
NVN_PROC(nvnBlendStateGetBlendEquation) {
    const blend_st b = *ARG_OBJ(blend_st);
    OUT_I(1, b.eq_rgb), OUT_I(2, b.eq_a);
}
// Advanced blend modes would need shader support; the settings that refine them mean nothing without one.
NVN_PROC(nvnBlendStateSetAdvancedMode) {
    if (ARG_U(1)) rt_fatal("nvn: advanced blend mode %u is not implemented", ARG_U(1));
}
NVN_ZERO(nvnBlendStateGetAdvancedMode)
NVN_NOP(nvnBlendStateSetAdvancedOverlap)
NVN_NOP(nvnBlendStateSetAdvancedPremultipliedSrc)
NVN_NOP(nvnBlendStateSetAdvancedNormalizedDst)

// ---- colour: blending per target, logic op, alpha test
NVN_PROC(nvnColorStateSetDefaults) {
    *ARG_OBJ(color_st) = (color_st){.logic_op = NVN_LOGIC_OP_COPY, .alpha_func = NVN_ALPHA_FUNC_ALWAYS};
}
NVN_PROC(nvnColorStateSetBlendEnable) {          // (state, target, enable)
    color_st *s = ARG_OBJ(color_st);
    uint32_t target = ARG_U(1);
    if (target < 8) s->blend_en = (s->blend_en & ~(1u << target)) | (uint32_t)ARG_BOOL(2) << target;
}
NVN_PROC(nvnColorStateGetBlendEnable) {
    uint32_t target = ARG_U(1);
    ret_x(c, target < 8 ? ARG_OBJ(color_st)->blend_en >> target & 1 : 0);
}
// Both fields have four bits; a larger number would become another valid one.
static uint32_t four_bits(uint32_t v, const char *what) {
    if (v > 15) rt_fatal("nvn: %s %u", what, v);
    return v;
}
NVN_PROC(nvnColorStateSetLogicOp) { ARG_OBJ(color_st)->logic_op = four_bits(ARG_U(1), "logic op"); }
NVN_PROC(nvnColorStateSetAlphaTest) { ARG_OBJ(color_st)->alpha_func = four_bits(ARG_U(1), "alpha func"); }
NVN_GET(nvnColorStateGetLogicOp, color_st, logic_op)
NVN_GET(nvnColorStateGetAlphaTest, color_st, alpha_func)

// ---- channel masks
NVN_PROC(nvnChannelMaskStateSetDefaults) { ARG_OBJ(chmask_st)->mask = ~0u; }
NVN_PROC(nvnChannelMaskStateSetChannelMask) {    // (state, target, r, g, b, a)
    uint32_t target = ARG_U(1), channels = 0;
    if (target > 7) return;
    for (int i = 0; i < 4; i++) channels |= (uint32_t)ARG_BOOL(2 + i) << i;
    uint32_t *mask = &ARG_OBJ(chmask_st)->mask, shift = 4 * target;
    *mask = (*mask & ~(15u << shift)) | channels << shift;
}
NVN_PROC(nvnChannelMaskStateGetChannelMask) {
    uint32_t target = ARG_U(1), channels = target > 7 ? 0 : ARG_OBJ(chmask_st)->mask >> 4 * target;
    for (int i = 0; i < 4; i++) *(NVNboolean *)arg_p(c, 2 + i) = channels >> i & 1;
}

// ---- multisampling
NVN_PROC(nvnMultisampleStateSetDefaults) { *ARG_OBJ(ms_st) = (ms_st){.enable = 1}; }
NVN_SETB(nvnMultisampleStateSetMultisampleEnable, ms_st, enable)
NVN_SET(nvnMultisampleStateSetSamples, ms_st, samples)
NVN_SETB(nvnMultisampleStateSetAlphaToCoverageEnable, ms_st, a2c)
NVN_SETB(nvnMultisampleStateSetAlphaToCoverageDither, ms_st, a2c_dither)
NVN_SETB(nvnMultisampleStateSetSampleLocationsEnable, ms_st, sl_en)
NVN_NOP(nvnMultisampleStateSetSampleLocations)   // (state, first, n, positions): the replay uses the standard ones
NVN_PROC(nvnMultisampleStateSetRasterSamples) {
    if (ARG_U(1) > 16) rt_fatal("nvn: raster samples %d", ARG_I(1));
    ARG_OBJ(ms_st)->raster_samples = ARG_U(1);
}
NVN_GET(nvnMultisampleStateGetMultisampleEnable, ms_st, enable)
NVN_GET(nvnMultisampleStateGetSamples, ms_st, samples)
NVN_GET(nvnMultisampleStateGetAlphaToCoverageEnable, ms_st, a2c)
NVN_GET(nvnMultisampleStateGetAlphaToCoverageDither, ms_st, a2c_dither)
NVN_GET(nvnMultisampleStateGetSampleLocationsEnable, ms_st, sl_en)
NVN_GET(nvnMultisampleStateGetRasterSamples, ms_st, raster_samples)

// ---- polygons
NVN_PROC(nvnPolygonStateSetDefaults) {
    *ARG_OBJ(poly_st) = (poly_st){.cull = NVN_FACE_NONE, .front = NVN_FRONT_FACE_CCW, .mode = NVN_POLYGON_MODE_FILL};
}
NVN_SET(nvnPolygonStateSetCullFace, poly_st, cull)
NVN_SET(nvnPolygonStateSetFrontFace, poly_st, front)
NVN_SET(nvnPolygonStateSetPolygonMode, poly_st, mode)
NVN_SET(nvnPolygonStateSetPolygonOffsetEnables, poly_st, offset_en)
NVN_GET(nvnPolygonStateGetCullFace, poly_st, cull)
NVN_GET(nvnPolygonStateGetFrontFace, poly_st, front)
NVN_GET(nvnPolygonStateGetPolygonMode, poly_st, mode)
NVN_GET(nvnPolygonStateGetPolygonOffsetEnables, poly_st, offset_en)

// ---- depth and stencil. Setters take a mask of faces, getters one face, where anything but BACK reads the front.
NVN_PROC(nvnDepthStencilStateSetDefaults) {
    enum { KEEP = NVN_STENCIL_OP_KEEP, ALWAYS = NVN_STENCIL_FUNC_ALWAYS };
    *ARG_OBJ(ds_st) = (ds_st){.dw = 1, .df = NVN_DEPTH_FUNC_LESS, .sf_f = ALWAYS, .sf_b = ALWAYS, .fail_f = KEEP,
                              .zfail_f = KEEP, .zpass_f = KEEP, .fail_b = KEEP, .zfail_b = KEEP, .zpass_b = KEEP};
}
NVN_SETB(nvnDepthStencilStateSetDepthTestEnable, ds_st, dt)
NVN_SETB(nvnDepthStencilStateSetDepthWriteEnable, ds_st, dw)
NVN_SET(nvnDepthStencilStateSetDepthFunc, ds_st, df)
NVN_SETB(nvnDepthStencilStateSetStencilTestEnable, ds_st, st)
NVN_GET(nvnDepthStencilStateGetDepthTestEnable, ds_st, dt)
NVN_GET(nvnDepthStencilStateGetDepthWriteEnable, ds_st, dw)
NVN_GET(nvnDepthStencilStateGetDepthFunc, ds_st, df)
NVN_GET(nvnDepthStencilStateGetStencilTestEnable, ds_st, st)
NVN_PROC(nvnDepthStencilStateSetStencilFunc) {   // (state, faces, function)
    ds_st *s = ARG_OBJ(ds_st);
    uint32_t faces = ARG_U(1), func = ARG_U(2);
    if (faces & NVN_FACE_FRONT) s->sf_f = func;
    if (faces & NVN_FACE_BACK) s->sf_b = func;
}
NVN_PROC(nvnDepthStencilStateGetStencilFunc) {
    const ds_st s = *ARG_OBJ(ds_st);
    ret_x(c, ARG_U(1) == NVN_FACE_BACK ? s.sf_b : s.sf_f);
}
NVN_PROC(nvnDepthStencilStateSetStencilOp) {     // (state, faces, stencil fails, depth fails, both pass)
    ds_st *s = ARG_OBJ(ds_st);
    uint32_t faces = ARG_U(1), fail = ARG_U(2), depth_fail = ARG_U(3), pass = ARG_U(4);
    if (faces & NVN_FACE_FRONT) s->fail_f = fail, s->zfail_f = depth_fail, s->zpass_f = pass;
    if (faces & NVN_FACE_BACK) s->fail_b = fail, s->zfail_b = depth_fail, s->zpass_b = pass;
}
NVN_PROC(nvnDepthStencilStateGetStencilOp) {
    const ds_st s = *ARG_OBJ(ds_st);
    int back = ARG_U(1) == NVN_FACE_BACK;
    OUT_I(2, back ? s.fail_b : s.fail_f);
    OUT_I(3, back ? s.zfail_b : s.zfail_f);
    OUT_I(4, back ? s.zpass_b : s.zpass_f);
}

// ---- vertex input
NVN_CLEAR(nvnVertexAttribStateSetDefaults, va_st)
NVN_PROC(nvnVertexAttribStateSetFormat) {        // (state, format, offset in the vertex)
    uint64_t offset = arg_x(c, 2);
    if (offset >> 19) rt_fatal("nvn: vertex attribute offset %lld outside the packed range", (long long)offset);
    va_st *s = ARG_OBJ(va_st);
    s->fmt = ARG_U(1), s->offset = (uint32_t)offset;
}
NVN_PROC(nvnVertexAttribStateGetFormat) {
    const va_st s = *ARG_OBJ(va_st);
    OUT_I(1, s.fmt);
    *(int64_t *)arg_p(c, 2) = s.offset;
}
NVN_SET(nvnVertexAttribStateSetStreamIndex, va_st, stream)
NVN_GET(nvnVertexAttribStateGetStreamIndex, va_st, stream)
NVN_CLEAR(nvnVertexStreamStateSetDefaults, vs_st)
NVN_SET(nvnVertexStreamStateSetStride, vs_st, stride)
NVN_SET(nvnVertexStreamStateSetDivisor, vs_st, divisor)
NVN_GET(nvnVertexStreamStateGetStride, vs_st, stride)
NVN_GET(nvnVertexStreamStateGetDivisor, vs_st, divisor)
