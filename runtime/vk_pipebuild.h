// The building of a pipeline: whole, or one of the four parts that a driver can link later. A key holds all that the
// result depends on, so equal keys are the same pipeline; a part's key holds only what that part depends on.
#pragma once
#include "vk_fixedfn.h"

enum { VKPB_INPUTS, VKPB_VERTEX, VKPB_FRAGMENT, VKPB_OUTPUT, VKPB_WHOLE };

typedef struct {                                // no padding: compared as bytes
    const GfxShader *vs, *fs;
    VkfState state;                             // what no command sets (vkdy_fixed)
    uint32_t color[8], depth, stencil;          // formats of the targets
    uint8_t samples, each_sample, minus_w, two_sources, feedback, part, apart, zero;
    uint32_t streams, by_instance, attributes;  // bits: bindings, those of them that step by instance, locations
    uint32_t format[32], from[32];              // of each attribute; from: its binding << 24 and its offset
    // The vertex shader's outputs that its code lacks, and the one whose texture coordinates ray tracing takes, plus one.
    // Zero in the key of a whole pipeline: they are found when it is built, and may be more for a later one.
    uint32_t added;
    GfxShaderIo io[32];
    uint8_t uv, zero2[3];
} VkpbKey;
void vkpb_key(const VkPipeState *s, int apart, VkpbKey *k);         // apart: each shader has a descriptor set of its own
void vkpb_part(const VkpbKey *whole, int part, VkpbKey *k);

typedef struct {
    VkDevice device;
    VkPipelineCache cache;
    int last_vertex;                            // flat values come from the last vertex, as in NVN
    uint32_t mark;                              // vk_spirv.h
    void (*enter)(void), (*leave)(void);        // around the driver's use of the cache
} VkpbRules;
void vkpb_open(const VkpbRules *rules);

// Not under the pipelines' lock. raised: what the fragment shader's bindings are raised by (vk_layout.h). NULL: failed.
VkPipeline vkpb_build(const VkpbKey *k, VkPipelineLayout layout, uint32_t raised);
VkPipeline vkpb_link(const VkPipeline part[4], VkPipelineLayout layout);
VkPipeline vkpb_compute(const GfxShader *cs, VkPipelineLayout layout);
