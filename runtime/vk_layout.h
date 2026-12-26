// Which descriptors the shaders of a pipeline take, and where. Pipelines with the same ones share a layout, so what is
// bound stays bound from one to the next. Not thread-safe: vk_pipeline.c calls it under its lock.
#pragma once
#include "gfx.h"
#include "vk.h"

enum { VKL_MOST = 128, VKL_WHY = 128 };
typedef struct { uint32_t n; VkPipeBinding b[VKL_MOST]; } VklBindings;      // by set, then by binding

typedef struct {
    VkPipelineLayout all;
    int sets;
    struct { VkDescriptorSetLayout layout; VkDescriptorUpdateTemplate fill; int push; } set[2];     // fill: reads a VkDescSlot per descriptor
} VklLayout;

typedef struct {
    VkDevice device;
    uint32_t most_pushed;           // descriptors a pushed set may have, 0: none is pushed
    int pushed_stage;               // of a pipeline with two sets only one may be: GFX_STAGE_VS or GFX_STAGE_FS
    PFN_vkCreateDescriptorUpdateTemplate create_template;       // NULL: no templates
    PFN_vkDestroyDescriptorUpdateTemplate destroy_template;
    int push_templates;             // for pushed sets too
} VklRules;
void vkl_open(const VklRules *r);
void vkl_close(void);

// apart: each stage has its set, vertex 0 and fragment 1, and libraries of one stage can be made for it; either shader may be
// missing. Otherwise all is in set 0, the fragment shader's bindings raised by *raised so that they come after the
// vertex shader's. The support buffer is binding 0 of every set. NULL with why: there is no layout for them.
const VklLayout *vkl_graphics(const GfxShader *vs, const GfxShader *fs, int apart, VklBindings *b, uint32_t *raised, char why[VKL_WHY]);
const VklLayout *vkl_compute(const GfxShader *cs, VklBindings *b, char why[VKL_WHY]);
VkPipelineLayout vkl_alone(const VklLayout *l, int set);        // apart: of a library that knows this set only
void vkl_counts(uint64_t *layouts, uint64_t *with_push);
