#include "vk_pipebuild.h"

#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "platform/platform.h"
#include "vk_dynamic.h"
#include "vk_hwrt.h"
#include "vk_rt_shader.h"
#include "vk_spirv.h"
#include "vk_varying.h"

#define LOG_ONCE(...) do { static volatile int32_t once_; if (!plat_xchg32(&once_, 1)) rt_log(__VA_ARGS__); } while (0)

static VkpbRules R;
void vkpb_open(const VkpbRules *r) { R = *r; }

// ---- keys

_Static_assert(sizeof(VkpbKey) == 16 + sizeof(VkfState) + 40 + 8 + 12 + 256 + 4 + 96 + 4, "padding in a key");

void vkpb_key(const VkPipeState *s, int apart, VkpbKey *k) {
    int depth, stencil;
    VkFormat f = vkf_target(s->depth_fmt, &depth, &stencil);
    *k = (VkpbKey){.vs = s->vs, .fs = s->fs, .depth = depth ? f : VK_FORMAT_UNDEFINED, .stencil = stencil ? f : VK_FORMAT_UNDEFINED,
                   .samples = s->samples ? s->samples : 1, .minus_w = !!s->depth_minus_w, .part = VKPB_WHOLE, .apart = (uint8_t)apart};
    if (s->fs) k->two_sources = (uint8_t)vkf_two_sources(s), k->feedback = s->feedback;
    k->each_sample = s->samples > 1 && s->sample_shading && vk_ctx()->has_sample_shading;
    vkf_state(s, &k->state);
    for (int i = 0; i < k->state.targets; i++) {
        k->color[i] = vkf_target(s->color_fmt[i], &depth, &stencil);
        if (!k->color[i] && vk_caps.null_attach) k->color[i] = VK_EXEC_NULL_ATTACH_FMT;     // the placeholder's (vk_exec.c)
    }
    vkdy_fixed(&k->state);
    if (vk_pipeline_vertex_input_dynamic()) return;
    VkfInputs in;
    vkf_inputs(s, &in);
    k->streams = in.streams;
    for (uint32_t i = 0; i < in.n_attr; i++) {
        const VkVertexInputAttributeDescription2EXT *a = &in.a[i];
        k->attributes |= 1u << a->location, k->format[a->location] = a->format, k->from[a->location] = a->binding << 24 | a->offset;
    }
    for (uint32_t i = 0; i < in.n_bind; i++)
        if (in.b[i].inputRate == VK_VERTEX_INPUT_RATE_INSTANCE) k->by_instance |= 1u << in.b[i].binding;
}

// What is only known when the vertex shader is built
static void complete(VkpbKey *k, const GfxShader *fs) {
    if (fs) {
        VkRtPipeInfo rt;
        vk_rt_shader_info(k->vs, fs, &rt);
        k->uv = (uint8_t)(rt.uv_loc < 32 ? rt.uv_loc + 1 : 0);
    }
    k->added = k->apart ? vkvy_for_all(k->vs, fs, k->io) : vkvy_for_pair(k->vs, fs, k->io);
}

void vkpb_part(const VkpbKey *w, int part, VkpbKey *k) {
    *k = (VkpbKey){.part = (uint8_t)part, .apart = 1};
    switch (part) {
    case VKPB_INPUTS:
        k->state.topology = w->state.topology, k->streams = w->streams, k->by_instance = w->by_instance, k->attributes = w->attributes;
        memcpy(k->format, w->format, sizeof k->format), memcpy(k->from, w->from, sizeof k->from);
        break;
    case VKPB_VERTEX:
        k->vs = w->vs, k->minus_w = w->minus_w, k->state.clamp = w->state.clamp, k->state.polygon = w->state.polygon;
        complete(k, w->fs);
        break;
    case VKPB_FRAGMENT:
        k->fs = w->fs, k->two_sources = w->two_sources;
        k->samples = w->samples, k->each_sample = w->each_sample, k->state.a2c = w->state.a2c;
        break;
    case VKPB_OUTPUT:
        k->samples = w->samples, k->each_sample = w->each_sample, k->state = w->state;
        k->state.topology = k->state.clamp = k->state.polygon = 0;
        memcpy(k->color, w->color, sizeof k->color), k->depth = w->depth, k->stencil = w->stencil;
    }
}

// ---- shaders

// On AMD's own drivers unless TOTK_DEMOTE says otherwise: only their pictures show what a killed fragment leaves behind.
static int demotes(void) {
    static int on = -1;
    if (on < 0) {
        on = vk_caps.demote && rt_knob("DEMOTE", vk_caps.amd && !vk_caps.mesa ? "1" : "0");
        rt_log("vk_pipeline: discard as demote: %s, for discards a derivative follows (shaderDemoteToHelperInvocation "
               "%d, TOTK_DEMOTE)", on ? "on" : "off", vk_caps.demote);
    }
    return on;
}

typedef struct { VkPipelineShaderStageCreateInfo info; VkPipelineShaderStageRequiredSubgroupSizeCreateInfo lanes; } Stage;

static int stage(Stage *to, VkShaderStageFlagBits which, const GfxShader *s, VkspAsk ask) {
    static uint32_t with_discard, demoted;
    uint64_t n;
    const uint32_t *code = gfx_shader_spirv(s, &n);
    if (!code) return 0;
    *to = (Stage){{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = which, .pName = "main"},
                  {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_REQUIRED_SUBGROUP_SIZE_CREATE_INFO, .requiredSubgroupSize = vk_caps.sg_size}};
    // Group operations take the lanes their masks are made for, where the driver lets us say how many
    if (vk_caps.sg_pin_stages & which && vksp_uses_subgroups(code, n)) to->info.pNext = &to->lanes;
    ask.demote = demotes(), ask.distances = vk_ctx()->props.limits.maxCombinedClipAndCullDistances, ask.mark = R.mark;
    int told;
    uint32_t *w = vksp_module(code, n, &ask, &n, &told);
    if (told & VKSP_NO_OUTPUTS) LOG_ONCE("vk_pipeline: cannot add missing vertex outputs (mask %#x)", ask.outputs);
    if (told & VKSP_NO_SECOND_SOURCE) LOG_ONCE("vk_pipeline: SRC1 blend factors but the fragment shader writes no colour output 1");
    if (told & VKSP_DISCARDS) {
        uint32_t d = __atomic_add_fetch(&demoted, !!(told & VKSP_DEMOTED), __ATOMIC_RELAXED), all = __atomic_add_fetch(&with_discard, 1, __ATOMIC_RELAXED);
        if (!(all & (all - 1))) rt_log("vk_pipeline: discard as demote: %u of %u shaders with a discard demote it", d, all);
    }
    VkShaderModuleCreateInfo c = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = (size_t)n * sizeof *w, .pCode = w};
    VkResult r = vkCreateShaderModule(R.device, &c, NULL, &to->info.module);
    free(w);
    return r == VK_SUCCESS;
}

// ---- pipelines

VkPipeline vkpb_build(const VkpbKey *key, VkPipelineLayout layout, uint32_t raised) {
    static const VkGraphicsPipelineLibraryFlagsEXT PART[] = {
        VK_GRAPHICS_PIPELINE_LIBRARY_VERTEX_INPUT_INTERFACE_BIT_EXT, VK_GRAPHICS_PIPELINE_LIBRARY_PRE_RASTERIZATION_SHADERS_BIT_EXT,
        VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_SHADER_BIT_EXT, VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_OUTPUT_INTERFACE_BIT_EXT};
    static const VkPrimitiveTopology TOPOLOGY[] = {[VKF_POINTS] = VK_PRIMITIVE_TOPOLOGY_POINT_LIST, [VKF_LINES] = VK_PRIMITIVE_TOPOLOGY_LINE_LIST,
                                                   [VKF_TRIANGLES] = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, [VKF_PATCHES] = VK_PRIMITIVE_TOPOLOGY_PATCH_LIST};
    int whole = key->part == VKPB_WHOLE;
    VkpbKey completed;
    if (whole) completed = *key, complete(&completed, key->fs), key = &completed;
    const VkpbKey *k = key;
    const VkfState *f = &k->state;
#define HAS(p) (whole || k->part == (p))

    VkVertexInputAttributeDescription a[32];
    VkVertexInputBindingDescription b[32];
    VkPipelineVertexInputStateCreateInfo inputs = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, .pVertexBindingDescriptions = b, .pVertexAttributeDescriptions = a};
    for (uint32_t left = k->attributes; left; left &= left - 1) {
        uint32_t i = (uint32_t)__builtin_ctz(left);
        a[inputs.vertexAttributeDescriptionCount++] = (VkVertexInputAttributeDescription){i, k->from[i] >> 24, (VkFormat)k->format[i], k->from[i] & 0xffffff};
    }
    for (uint32_t left = k->streams; left; left &= left - 1) {      // the strides are set with the buffers
        uint32_t i = (uint32_t)__builtin_ctz(left);
        b[inputs.vertexBindingDescriptionCount++] = (VkVertexInputBindingDescription){i, 0, k->by_instance >> i & 1 ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX};
    }
    VkPipelineInputAssemblyStateCreateInfo assembly = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = TOPOLOGY[f->topology]};

    VkPipelineViewportDepthClipControlCreateInfoEXT clip = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_DEPTH_CLIP_CONTROL_CREATE_INFO_EXT, .negativeOneToOne = k->minus_w};
    VkPipelineViewportStateCreateInfo viewport = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .pNext = &clip};
    VkPipelineRasterizationProvokingVertexStateCreateInfoEXT flat = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_PROVOKING_VERTEX_STATE_CREATE_INFO_EXT,
                                                                     .provokingVertexMode = VK_PROVOKING_VERTEX_MODE_LAST_VERTEX_EXT};
    VkPipelineRasterizationStateCreateInfo raster = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .pNext = R.last_vertex ? &flat : NULL,
                                                     .depthClampEnable = f->clamp, .polygonMode = (VkPolygonMode)f->polygon, .lineWidth = 1};
    VkPipelineMultisampleStateCreateInfo samples = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = (VkSampleCountFlagBits)k->samples,
                                                    .sampleShadingEnable = k->each_sample, .minSampleShading = k->each_sample, .alphaToCoverageEnable = f->a2c};
    VkPipelineDepthStencilStateCreateInfo depth = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO, .maxDepthBounds = 1};

    VkPipelineColorBlendAttachmentState target[8];
    for (int i = 0; i < f->targets; i++) {
        const uint8_t *v = f->blend[i];
        target[i] = (VkPipelineColorBlendAttachmentState){f->blends >> i & 1, (VkBlendFactor)v[0], (VkBlendFactor)v[1], (VkBlendOp)v[2],
                                                          (VkBlendFactor)v[3], (VkBlendFactor)v[4], (VkBlendOp)v[5], f->writes >> 4 * i & 15};
    }
    VkPipelineColorBlendStateCreateInfo blend = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .logicOpEnable = f->logic != 0,
                                                 .logicOp = f->logic ? (VkLogicOp)(f->logic - 1) : VK_LOGIC_OP_COPY, .attachmentCount = f->targets, .pAttachments = target};
    VkGraphicsPipelineLibraryCreateInfoEXT library = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_LIBRARY_CREATE_INFO_EXT, .flags = whole ? 0 : PART[k->part]};
    VkPipelineRenderingCreateInfo targets = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, .pNext = whole ? NULL : &library, .colorAttachmentCount = f->targets,
                                             .pColorAttachmentFormats = (const VkFormat *)k->color, .depthAttachmentFormat = (VkFormat)k->depth, .stencilAttachmentFormat = (VkFormat)k->stencil};
    const VkDynamicState *states;
    VkPipelineDynamicStateCreateInfo dynamic = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = vkdy_list(&states)};
    dynamic.pDynamicStates = states;

    Stage s[2] = {0};
    int ok = 1;
    if (HAS(VKPB_VERTEX))
        ok = stage(&s[0], VK_SHADER_STAGE_VERTEX_BIT, k->vs, (VkspAsk){.outputs = k->added, .io = k->io, .stream = vk_hwrt_xfb_enabled(), .uv = k->uv - 1});
    if (ok && HAS(VKPB_FRAGMENT) && k->fs)
        ok = stage(&s[1], VK_SHADER_STAGE_FRAGMENT_BIT, k->fs, (VkspAsk){.uv = -1, .second_source = k->two_sources, .set = k->apart, .bindings = raised});
    VkPipelineShaderStageCreateInfo stages[2];
    uint32_t n = 0;
    for (int i = 0; i < 2; i++)
        if (s[i].info.module) stages[n++] = s[i].info;

    VkGraphicsPipelineCreateInfo c = {
        VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &targets, .stageCount = n, .pStages = n ? stages : NULL, .layout = layout, .pDynamicState = &dynamic,
        .flags = (whole ? 0 : VK_PIPELINE_CREATE_LIBRARY_BIT_KHR) | (k->feedback & 1 ? VK_PIPELINE_CREATE_COLOR_ATTACHMENT_FEEDBACK_LOOP_BIT_EXT : 0) |
                 (k->feedback & 2 ? VK_PIPELINE_CREATE_DEPTH_STENCIL_ATTACHMENT_FEEDBACK_LOOP_BIT_EXT : 0)};
    if (HAS(VKPB_INPUTS)) c.pVertexInputState = &inputs, c.pInputAssemblyState = &assembly;
    if (HAS(VKPB_VERTEX)) c.pViewportState = &viewport, c.pRasterizationState = &raster;
    if (HAS(VKPB_FRAGMENT)) c.pMultisampleState = &samples, c.pDepthStencilState = &depth;
    if (HAS(VKPB_OUTPUT)) c.pMultisampleState = &samples, c.pColorBlendState = &blend;
#undef HAS
    VkPipeline p = VK_NULL_HANDLE;
    if (ok) {
        R.enter();
        VkResult r = vkCreateGraphicsPipelines(R.device, R.cache, 1, &c, NULL, &p);
        R.leave();
        if (r != VK_SUCCESS) p = VK_NULL_HANDLE, rt_log("vk_pipeline: vkCreateGraphicsPipelines failed (%d), part %d", (int)r, k->part);
    }
    for (int i = 0; i < 2; i++)
        if (s[i].info.module) vkDestroyShaderModule(R.device, s[i].info.module, NULL);
    return p;
}

VkPipeline vkpb_link(const VkPipeline part[4], VkPipelineLayout layout) {
    VkPipelineLibraryCreateInfoKHR parts = {VK_STRUCTURE_TYPE_PIPELINE_LIBRARY_CREATE_INFO_KHR, .libraryCount = 4, .pLibraries = part};
    VkGraphicsPipelineCreateInfo c = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &parts, .layout = layout};
    VkPipeline p;
    return vkCreateGraphicsPipelines(R.device, VK_NULL_HANDLE, 1, &c, NULL, &p) == VK_SUCCESS ? p : VK_NULL_HANDLE;
}

VkPipeline vkpb_compute(const GfxShader *cs, VkPipelineLayout layout) {
    Stage s;
    if (!stage(&s, VK_SHADER_STAGE_COMPUTE_BIT, cs, (VkspAsk){.uv = -1})) return VK_NULL_HANDLE;
    VkComputePipelineCreateInfo c = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .stage = s.info, .layout = layout};
    VkPipeline p;
    R.enter();
    VkResult r = vkCreateComputePipelines(R.device, R.cache, 1, &c, NULL, &p);
    R.leave();
    vkDestroyShaderModule(R.device, s.info.module, NULL);
    return r == VK_SUCCESS ? p : VK_NULL_HANDLE;
}
