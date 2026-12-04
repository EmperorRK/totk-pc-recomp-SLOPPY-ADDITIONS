// Phase 10B Hardware Ray Tracing — what one graphics pipeline's stages tell the ray tracer.
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct GfxShader GfxShader;

typedef struct {
    uint8_t alpha;        // the fragment stage can discard: OpKill or OpDemoteToHelperInvocation
    uint8_t uv_loc;       // vertex Output Location whose value the alpha texture is sampled with (0xff: none)
    uint8_t tex_binding;  // the fragment stage's module binding of that texture (0: none)
    uint8_t stride;       // transform-feedback bytes per vertex the patch writes (16, or 32 with a UV)
    uint8_t uv_off;       // XFB byte offset of the UV output (0xff: not captured)
    uint8_t has_tex;      // tex_binding is valid
    uint16_t reserved;
} VkRtPipeInfo;

// Fills *out from the fragment stage's SPIR-V (the alpha texture and the varying its UV comes from) and the vertex
// stage's outputs (whether that varying is streamed by the XFB patch). Cached per (vs, fs) pair; NULL is allowed for
// either stage and yields an all-off result.
void vk_rt_shader_info(const GfxShader *vs, const GfxShader *fs, VkRtPipeInfo *out);

// The same scan on a raw module: no caching, no vertex stage. For tests and probes.
void vk_rt_shader_fs_scan(const uint32_t *w, uint64_t words, VkRtPipeInfo *out);

// Counters of the scan (TOTK_TRACE-style log evidence): unique pipeline stages scanned, and those whose fragment stage
// carries OpKill / OpDemoteToHelperInvocation and a cutout-capable (uv_loc + texture) result.
void vk_rt_shader_stats(uint64_t *scanned, uint64_t *kill, uint64_t *cuttable);

#ifdef __cplusplus
}
#endif
