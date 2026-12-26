// Runs runtime/vk_pipebuild.c on a pretend driver that notes everything a pipeline is created with. A whole pipeline must
// have what the game's state says, its four parts together must have the same, and nothing may be left when a call fails.
// Compile with a runtime file's flags: clang <flags> tests/pipebuild_test.c runtime/vk_pipebuild.c runtime/vk_fixedfn.c
//   runtime/vk_varying.c <platform files> -o t && ./t
#include "vk_pipebuild.h"
#include "host.h"
#include "tex.h"
#include "vk_dynamic.h"
#include "vk_hwrt.h"
#include "vk_rt_shader.h"
#include "vk_spirv.h"
#include "vk_varying.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) ((c) ? (void)0 : wrong(__LINE__, #c))
static int step;
static void wrong(int line, const char *what) { printf("line %d, step %d: %s\n", line, step, what), fflush(stdout), _Exit(1); }
static uint64_t x = 88172645463325252ull;
static uint32_t rnd(uint32_t n) { x ^= x << 13, x ^= x >> 7, x ^= x << 17; return (uint32_t)(x >> 24) % n; }

// ---- the rest of the program
VkCaps vk_caps;
static VkCtx ctx;
static int dyn_inputs, stream, knob;
VkCtx *vk_ctx(void) { return &ctx; }
int vk_pipeline_vertex_input_dynamic(void) { return dyn_inputs; }
int vk_hwrt_xfb_enabled(void) { return stream; }
int rt_knob(const char *n, const char *d) { (void)n, (void)d; return knob; }
int rt_ab(void) { return 0; }
void rt_log(const char *f, ...) { (void)f; }
void rt_fatal(const char *f, ...) { puts(f); fflush(stdout); _Exit(2); }
void vkGetPhysicalDeviceFormatProperties(VkPhysicalDevice d, VkFormat f, VkFormatProperties *p) { (void)d, (void)f; *p = (VkFormatProperties){~0u, ~0u, ~0u}; }
int tex_vk_format(int f, TexVkFormat *o) {
    *o = (TexVkFormat){.vk = f == NVN_FORMAT_DEPTH24_STENCIL8 ? VK_FORMAT_D32_SFLOAT_S8_UINT : f == NVN_FORMAT_DEPTH16 ? VK_FORMAT_D16_UNORM : f == NVN_FORMAT_RGBA8 ? VK_FORMAT_R8G8B8A8_UNORM : f == NVN_FORMAT_RG16F ? VK_FORMAT_R16G16_SFLOAT : 0};
    o->depth = f == NVN_FORMAT_DEPTH24_STENCIL8 || f == NVN_FORMAT_DEPTH16, o->stencil = f == NVN_FORMAT_DEPTH24_STENCIL8;
    return o->vk != 0;
}
static const VkDynamicState STATES[] = {VK_DYNAMIC_STATE_CULL_MODE, VK_DYNAMIC_STATE_FRONT_FACE};
uint32_t vkdy_list(const VkDynamicState **s) { return *s = STATES, 2; }
static VkfState asked;                  // what vkdy_fixed left
void vkdy_fixed(VkfState *s) {
    s->topology = (uint8_t)vkf_topology_class(s->topology);
    s->cull = s->front = s->depth_test = s->depth_write = s->depth_op = s->stencil_test = s->bias = s->discard = s->restart = 0;
    memset(s->stencil, 0, sizeof s->stencil), asked = *s;
}

// ---- shaders: a module's code says what was asked of it
typedef struct { _Alignas(16) uint32_t in, out, code[4]; GfxShaderIo io[32]; int groups; uint8_t uv; } Sh;
static Sh sh[24];
uint32_t gfx_shader_inputs(const GfxShader *s, GfxShaderIo io[32]) { if (io) memcpy(io, ((const Sh *)s)->io, sizeof sh[0].io); return ((const Sh *)s)->in; }
uint32_t gfx_shader_outputs(const GfxShader *s, GfxShaderIo io[32]) { if (io) memcpy(io, ((const Sh *)s)->io, sizeof sh[0].io); return ((const Sh *)s)->out; }
const uint32_t *gfx_shader_spirv(const GfxShader *s, uint64_t *n) { *n = 4; return ((const Sh *)s)->code; }
void vk_rt_shader_info(const GfxShader *vs, const GfxShader *fs, VkRtPipeInfo *o) { CHECK(vs && fs); memset(o, 0, sizeof *o), o->uv_loc = ((const Sh *)fs)->uv; }
int vksp_uses_subgroups(const uint32_t *w, uint64_t n) { CHECK(n == 4); return sh[w[0]].groups; }
typedef struct { uint32_t shader; VkspAsk ask; GfxShaderIo io[32]; } Code;
static int copies;
uint32_t *vksp_module(const uint32_t *w, uint64_t n, const VkspAsk *a, uint64_t *words, int *told) {
    CHECK(n == 4);
    Code *c = calloc(1, sizeof *c);
    c->shader = w[0], memcpy(&c->ask, a, sizeof *a), c->ask.io = NULL;
    if (a->io) memcpy(c->io, a->io, sizeof c->io);
    *words = sizeof *c / 4, *told = (int)rnd(16), copies++;
    return (uint32_t *)c;
}

// Blocks in use: what a pipeline leaves behind shows here
#ifdef _WIN32
#include <malloc.h>
static int blocks(void) {
    int n = 0;
    for (_HEAPINFO h = {0}; _heapwalk(&h) == _HEAPOK;) n += h._useflag == _USEDENTRY;
    return n;
}
#else
static int blocks(void) { return 0; }
#endif

// ---- the driver
typedef struct {                        // everything of a pipeline, zeros for what is not given
    int stages, inputs, viewport, multi, depth, blend, dynamic;
    VkPipelineCreateFlags flags;
    VkGraphicsPipelineLibraryFlagsEXT part;
    VkPipelineLayout layout;
    Code code[2];
    uint32_t lanes[2], n_attr, n_bind, topology;
    VkVertexInputAttributeDescription a[32];
    VkVertexInputBindingDescription b[17];
    uint32_t minus_w, last_vertex, clamp, polygon, samples, each, a2c, logic_on, logic, targets, colors[8], d, s;
    VkPipelineColorBlendAttachmentState target[8];
} Made;
static Made made;
static int modules, inside, fail_in, link_n;
static VkPipeline parts_seen[4];
static int fails(void) { return fail_in > 0 && !--fail_in; }
VkResult vkCreateShaderModule(VkDevice d, const VkShaderModuleCreateInfo *c, const VkAllocationCallbacks *a, VkShaderModule *o) {
    (void)a;
    CHECK(d == (VkDevice)7 && c->sType == VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO && c->codeSize == sizeof(Code) && !inside);
    if (fails()) return VK_ERROR_OUT_OF_HOST_MEMORY;
    Code *k = malloc(sizeof *k);
    memcpy(k, c->pCode, sizeof *k), modules++;
    *o = (VkShaderModule)k;
    return VK_SUCCESS;
}
void vkDestroyShaderModule(VkDevice d, VkShaderModule m, const VkAllocationCallbacks *a) { (void)d, (void)a; CHECK(m); free((void *)m), modules--; }

static void note_stage(Made *m, const VkPipelineShaderStageCreateInfo *s, int i) {
    CHECK(s->sType == VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO && !strcmp(s->pName, "main") && s->module);
    m->stages |= (int)s->stage, m->code[i] = *(const Code *)s->module;
    if (s->pNext) m->lanes[i] = ((const VkPipelineShaderStageRequiredSubgroupSizeCreateInfo *)s->pNext)->requiredSubgroupSize;
}
VkResult vkCreateGraphicsPipelines(VkDevice d, VkPipelineCache cache, uint32_t n, const VkGraphicsPipelineCreateInfo *c, const VkAllocationCallbacks *al, VkPipeline *o) {
    (void)al;
    CHECK(d == (VkDevice)7 && n == 1 && c->sType == VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO);
    const VkPipelineLibraryCreateInfoKHR *link = c->pNext;
    if (link->sType == VK_STRUCTURE_TYPE_PIPELINE_LIBRARY_CREATE_INFO_KHR) {
        CHECK(!inside && !cache && link->libraryCount == 4 && !c->stageCount && !c->pDynamicState), link_n++;
        memcpy(parts_seen, link->pLibraries, sizeof parts_seen);
        *o = VK_NULL_HANDLE;
        if (fails()) return VK_ERROR_OUT_OF_HOST_MEMORY;
        *o = (VkPipeline)c->layout;
        return VK_SUCCESS;
    }
    CHECK(inside && cache == (VkPipelineCache)9);
    *o = VK_NULL_HANDLE;
    if (fails()) return VK_ERROR_OUT_OF_HOST_MEMORY;
    Made *m = &made;
    memset(m, 0, sizeof *m);
    m->flags = c->flags, m->layout = c->layout;
    const VkPipelineRenderingCreateInfo *r = c->pNext;
    CHECK(r->sType == VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO);
    if (r->pNext) m->part = ((const VkGraphicsPipelineLibraryCreateInfoEXT *)r->pNext)->flags;
    m->targets = r->colorAttachmentCount, m->d = r->depthAttachmentFormat, m->s = r->stencilAttachmentFormat;
    memcpy(m->colors, r->pColorAttachmentFormats, m->targets * 4);
    for (uint32_t i = 0; i < c->stageCount; i++) note_stage(m, &c->pStages[i], c->pStages[i].stage == VK_SHADER_STAGE_FRAGMENT_BIT);
    if (c->pVertexInputState) {
        const VkPipelineVertexInputStateCreateInfo *v = c->pVertexInputState;
        CHECK(c->pInputAssemblyState);
        m->inputs = 1, m->topology = c->pInputAssemblyState->topology;
        m->n_attr = v->vertexAttributeDescriptionCount, m->n_bind = v->vertexBindingDescriptionCount;
        memcpy(m->a, v->pVertexAttributeDescriptions, m->n_attr * sizeof *m->a), memcpy(m->b, v->pVertexBindingDescriptions, m->n_bind * sizeof *m->b);
    }
    if (c->pRasterizationState) {
        const VkPipelineRasterizationStateCreateInfo *v = c->pRasterizationState;
        CHECK(c->pViewportState && v->lineWidth == 1);
        m->viewport = 1, m->clamp = v->depthClampEnable, m->polygon = v->polygonMode;
        m->minus_w = ((const VkPipelineViewportDepthClipControlCreateInfoEXT *)c->pViewportState->pNext)->negativeOneToOne;
        if (v->pNext) m->last_vertex = ((const VkPipelineRasterizationProvokingVertexStateCreateInfoEXT *)v->pNext)->provokingVertexMode;
    }
    if (c->pMultisampleState) {
        const VkPipelineMultisampleStateCreateInfo *v = c->pMultisampleState;
        m->multi = 1, m->samples = v->rasterizationSamples, m->each = v->sampleShadingEnable, m->a2c = v->alphaToCoverageEnable;
        CHECK(v->minSampleShading == (float)v->sampleShadingEnable);
    }
    if (c->pDepthStencilState) CHECK(c->pDepthStencilState->maxDepthBounds == 1), m->depth = 1;
    if (c->pColorBlendState) {
        const VkPipelineColorBlendStateCreateInfo *v = c->pColorBlendState;
        CHECK(v->attachmentCount == m->targets);
        m->blend = 1, m->logic_on = v->logicOpEnable, m->logic = v->logicOp;
        memcpy(m->target, v->pAttachments, m->targets * sizeof *m->target);
    }
    CHECK(c->pDynamicState->dynamicStateCount == 2 && c->pDynamicState->pDynamicStates == STATES);
        m->dynamic = 1;
    *o = (VkPipeline)(uint64_t)(1000 + step);
    return VK_SUCCESS;
}
VkResult vkCreateComputePipelines(VkDevice d, VkPipelineCache cache, uint32_t n, const VkComputePipelineCreateInfo *c, const VkAllocationCallbacks *al, VkPipeline *o) {
    (void)al;
    CHECK(d == (VkDevice)7 && n == 1 && inside && cache == (VkPipelineCache)9);
    *o = VK_NULL_HANDLE;
    if (fails()) return VK_ERROR_OUT_OF_HOST_MEMORY;
    memset(&made, 0, sizeof made), made.layout = c->layout, note_stage(&made, &c->stage, 0);
    *o = (VkPipeline)5;
    return VK_SUCCESS;
}
static void enter(void) { CHECK(!inside), inside = 1; }
static void leave(void) { CHECK(inside), inside = 0; }

// ---- states
static void change(VkPipeState *s) {
    int t = (int)rnd(8);
    va_st a = {.fmt = rnd(5) ? 0x22 + rnd(0xf) : 0, .offset = rnd(2000), .stream = rnd(16)};
    static const int F[] = {0, NVN_FORMAT_RGBA8, NVN_FORMAT_RG16F}, D[] = {0, NVN_FORMAT_DEPTH16, NVN_FORMAT_DEPTH24_STENCIL8};
    switch (rnd(18)) {
    case 0: s->vs = (const GfxShader *)&sh[rnd(10)]; break;
    case 1: s->fs = rnd(9) ? (const GfxShader *)&sh[10 + rnd(10)] : NULL; break;
    case 2: case 3: s->color_fmt[t] = F[rnd(3)]; break;
    case 4: s->depth_fmt = D[rnd(3)]; break;
    case 5: s->color.blend_en ^= 1u << t; break;
    case 6: case 7: s->blend[t] = (blend_st){(uint64_t)t, 1 + rnd(9), 1 + rnd(9), 1 + rnd(9), rnd(4) ? 1 + rnd(9) : 0x11, 1 + rnd(5), 1 + rnd(5)}; break;
    case 8: s->chmask.mask ^= 1u << rnd(32); break;
    case 9: s->poly.mode = rnd(3); break;
    case 10: s->samples = (uint8_t[]){0, 1, 2, 4}[rnd(4)], s->sample_shading = (uint8_t)rnd(2); break;
    case 11: s->ms.a2c ^= 1; break;
    case 12: s->depth_minus_w ^= 1; break;
    case 13: s->feedback = (uint8_t)rnd(4); break;
    case 14: s->depth_clamp ^= 1; break;
    case 15: s->color.logic_op = rnd(16), s->prim = (uint8_t)rnd(14); break;
    case 16: memcpy(&s->vattr[rnd(16)], &a, sizeof a); break;
    case 17: s->vstream[rnd(16)] = (vs_st){rnd(64), rnd(3)}; break;
    }
}

static void is_the_state(const Made *m, const VkPipeState *s, int apart, uint32_t raised, const VkpbRules *r) {
    static const uint32_t BASE[] = {VK_PRIMITIVE_TOPOLOGY_POINT_LIST, VK_PRIMITIVE_TOPOLOGY_LINE_LIST, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    const Sh *v = (const Sh *)s->vs, *f = (const Sh *)s->fs;
    CHECK(m->stages == (VK_SHADER_STAGE_VERTEX_BIT | (f ? VK_SHADER_STAGE_FRAGMENT_BIT : 0)) && m->inputs && m->viewport && m->multi && m->depth && m->blend);
    CHECK(m->flags == ((f && s->feedback & 1 ? VK_PIPELINE_CREATE_COLOR_ATTACHMENT_FEEDBACK_LOOP_BIT_EXT : 0u) | (f && s->feedback & 2 ? VK_PIPELINE_CREATE_DEPTH_STENCIL_ATTACHMENT_FEEDBACK_LOOP_BIT_EXT : 0u)) && !m->part);
    GfxShaderIo io[32];
    uint32_t added = apart ? vkvy_for_all(s->vs, s->fs, io) : vkvy_for_pair(s->vs, s->fs, io);
    const VkspAsk *a = &m->code[0].ask, *b = &m->code[1].ask;
    CHECK(m->code[0].shader == (uint32_t)(v - sh) && a->outputs == added && !memcmp(m->code[0].io, io, sizeof io) && a->stream == stream && a->uv == (f && f->uv < 32 ? f->uv : -1));
    CHECK(!a->second_source && a->demote == knob && a->distances == 8 && a->mark == r->mark && m->lanes[0] == (v->groups && vk_caps.sg_pin_stages & VK_SHADER_STAGE_VERTEX_BIT ? 32u : 0));
    if (f) {
        CHECK(m->code[1].shader == (uint32_t)(f - sh) && !b->outputs && b->uv == -1 && b->second_source == vkf_two_sources(s) && b->set == (uint32_t)apart && b->bindings == raised);
        CHECK(b->demote == knob && b->distances == 8 && b->mark == r->mark && m->lanes[1] == (f->groups && vk_caps.sg_pin_stages & VK_SHADER_STAGE_FRAGMENT_BIT ? 32u : 0));
    }
    VkfInputs in = {0};
    if (!dyn_inputs) vkf_inputs(s, &in);
    CHECK(m->n_attr == in.n_attr && m->n_bind == in.n_bind && m->topology == BASE[vkf_topology_class(vk_pipeline_topology(s->prim))]);
    for (uint32_t i = 0; i < in.n_attr; i++) CHECK(m->a[i].location == in.a[i].location && m->a[i].binding == in.a[i].binding && m->a[i].format == in.a[i].format && m->a[i].offset == in.a[i].offset);
    for (uint32_t i = 0; i < in.n_bind; i++) CHECK(m->b[i].binding == in.b[i].binding && m->b[i].inputRate == in.b[i].inputRate);
    CHECK(m->minus_w == s->depth_minus_w && m->last_vertex == (r->last_vertex ? VK_PROVOKING_VERTEX_MODE_LAST_VERTEX_EXT : 0u) && m->clamp == asked.clamp && m->polygon == asked.polygon);
    CHECK(m->samples == (s->samples > 1 ? s->samples : 1u) && m->each == (s->samples > 1 && s->sample_shading && ctx.has_sample_shading) && m->a2c == asked.a2c);
    CHECK(m->targets == asked.targets && m->logic_on == (asked.logic != 0) && m->logic == (asked.logic ? asked.logic - 1u : VK_LOGIC_OP_COPY));
    CHECK(m->d == (s->depth_fmt == NVN_FORMAT_DEPTH16 ? VK_FORMAT_D16_UNORM : s->depth_fmt ? VK_FORMAT_D32_SFLOAT_S8_UINT : 0u) && m->s == (s->depth_fmt == NVN_FORMAT_DEPTH24_STENCIL8 ? VK_FORMAT_D32_SFLOAT_S8_UINT : 0u));
    for (uint32_t i = 0; i < m->targets; i++) {
        uint32_t c = s->color_fmt[i] == NVN_FORMAT_RGBA8 ? VK_FORMAT_R8G8B8A8_UNORM : s->color_fmt[i] ? VK_FORMAT_R16G16_SFLOAT : vk_caps.null_attach ? VK_EXEC_NULL_ATTACH_FMT : 0u;
        CHECK(m->colors[i] == c && m->target[i].blendEnable == (asked.blends >> i & 1u) && m->target[i].colorWriteMask == (asked.writes >> 4 * i & 15));
        for (int k = 0; k < 6; k++) CHECK((&m->target[i].srcColorBlendFactor)[k] == asked.blend[i][k]);
    }
}

int main(void) {
    int before = blocks();
    int failed = 0, built = 0;
    ctx.props.limits.maxCombinedClipAndCullDistances = 8, vk_caps.sg_size = 32;
    for (int i = 0; i < 24; i++) {
        sh[i] = (Sh){.in = i < 10 ? rnd(1 << 16) & rnd(1 << 16) : rnd(1 << 20) & rnd(1 << 20), .out = i < 10 ? rnd(1 << 12) : rnd(256) | rnd(256), .code = {(uint32_t)i}, .groups = rnd(4) == 0, .uv = (uint8_t)(rnd(2) ? rnd(8) : 0xff)};
        for (int k = 0; k < 32; k++) sh[i].io[k] = (GfxShaderIo){(uint8_t)(rnd(6) ? 0 : rnd(3)), (uint8_t)(1 + rnd(4)), rnd(16) == 0};
    }
    VkPipeState s;
    vk_pipe_state_defaults(&s);
    s.vs = (const GfxShader *)&sh[0], s.fs = (const GfxShader *)&sh[10];
    VkpbRules r = {0};
    knob = vk_caps.demote = 1;
    for (; step < 60000; step++) {
        if (step % 2000 == 0) {
            vk_caps.null_attach = rnd(2), vk_caps.sg_pin_stages = rnd(2) ? VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_COMPUTE_BIT : rnd(2) ? VK_SHADER_STAGE_FRAGMENT_BIT : 0;
            ctx.has_sample_shading = rnd(2), dyn_inputs = rnd(2), stream = rnd(2);
            r = (VkpbRules){(VkDevice)7, (VkPipelineCache)9, rnd(2), rnd(2) ? 99 : 0, enter, leave};
            vkpb_open(&r), vkf_open(&(VkfHas){1, 1, (uint8_t)rnd(2), (uint8_t)rnd(2)}), vkvy_open((step / 2000) % 4 == 3);
        }
        for (int k = 1 + (int)rnd(3); k; k--) change(&s);
        int apart = (int)rnd(2);
        uint32_t raised = apart ? 0 : rnd(50);
        VkpbKey k, again, part[4];
        memset(&k, 0xee, sizeof k), memset(&again, 0x11, sizeof again), memset(part, 0x77, sizeof part);
        vkpb_key(&s, apart, &k), vkpb_key(&s, apart, &again);
        CHECK(!memcmp(&k, &again, sizeof k));
        VkPipeState t = s;                        // what commands set is not in a key
        t.poly.cull ^= 1, t.ds.dt ^= 1, t.prim_restart ^= 1, t.vstream[3].stride += 4;
        vkpb_key(&t, apart, &again);
        CHECK(!memcmp(&k, &again, sizeof k));
        fail_in = rnd(8) ? 0 : 1 + (int)rnd(3);
        int will = fail_in && fail_in <= 2 + (s.fs != NULL);
        VkPipeline p = vkpb_build(&k, (VkPipelineLayout)33, raised);
        CHECK(!modules && !inside && (p == VK_NULL_HANDLE) == will);
        fail_in = 0;
        if (!p) { failed++; continue; }
        CHECK(made.layout == (VkPipelineLayout)33);
        is_the_state(&made, &s, apart, raised, &r), built++;
        if (!apart || s.feedback) continue;
        Made whole = made, sum = {0};
        for (int i = 0; i < 4; i++) {
            static const uint32_t PART[] = {VK_GRAPHICS_PIPELINE_LIBRARY_VERTEX_INPUT_INTERFACE_BIT_EXT, VK_GRAPHICS_PIPELINE_LIBRARY_PRE_RASTERIZATION_SHADERS_BIT_EXT,
                                            VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_SHADER_BIT_EXT, VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_OUTPUT_INTERFACE_BIT_EXT};
            vkpb_part(&k, i, &part[i]);
            CHECK(vkpb_build(&part[i], (VkPipelineLayout)33, 0) && !modules);
            CHECK(made.part == PART[i] && made.flags == VK_PIPELINE_CREATE_LIBRARY_BIT_KHR);
            CHECK(made.inputs == (i == VKPB_INPUTS) && made.viewport == (i == VKPB_VERTEX) && made.multi == (i >= VKPB_FRAGMENT) && made.depth == (i == VKPB_FRAGMENT) && made.blend == (i == VKPB_OUTPUT));
            if (i >= VKPB_FRAGMENT) CHECK(made.samples == whole.samples && made.each == whole.each && made.a2c == whole.a2c);     // both parts have it
            made.part = 0, made.flags = 0;
            for (size_t j = 0; j < sizeof made / 4; j++) ((uint32_t *)&sum)[j] |= ((uint32_t *)&made)[j];
        }
        CHECK(!memcmp(&sum, &whole, sizeof sum));
        for (int i = 0; i < 4; i++) {             // a part does not change with what belongs to another
            VkpbKey q = k, h;
            if (i != VKPB_VERTEX) q.vs = (const GfxShader *)&sh[20], q.minus_w ^= 1, q.state.clamp ^= 1, q.state.polygon ^= 1;
            if (i != VKPB_INPUTS) q.streams ^= 1, q.format[2] ^= 1, q.state.topology ^= 1;
            if (i != VKPB_OUTPUT) q.color[1] ^= 1, q.depth ^= 1, q.state.writes ^= 1, q.state.blend[2][2] ^= 1, q.state.logic ^= 1;
            if (i != VKPB_FRAGMENT && i != VKPB_VERTEX) q.fs = (const GfxShader *)&sh[21], q.two_sources ^= 1;
            if (i < VKPB_FRAGMENT) q.samples ^= 6, q.each_sample ^= 1, q.state.a2c ^= 1;
            vkpb_part(&q, i, &h);
            CHECK(!memcmp(&h, &part[i], sizeof h));
        }
        VkPipeline four[4] = {(VkPipeline)1, (VkPipeline)2, (VkPipeline)3, (VkPipeline)4};
        fail_in = rnd(5) == 0;
        int no = fail_in;
        CHECK(vkpb_link(four, (VkPipelineLayout)44) == (no ? VK_NULL_HANDLE : (VkPipeline)44) && !memcmp(parts_seen, four, sizeof four));
        const Sh *c = &sh[20 + rnd(4)];
        fail_in = (int)rnd(8), no = fail_in && fail_in <= 2;
        CHECK((vkpb_compute((const GfxShader *)c, (VkPipelineLayout)55) == VK_NULL_HANDLE) == no && !modules && !inside), fail_in = 0;
        if (!no) CHECK(made.layout == (VkPipelineLayout)55 && made.stages == VK_SHADER_STAGE_COMPUTE_BIT && made.code[0].shader == (uint32_t)(c - sh) && made.code[0].ask.uv == -1 && !made.code[0].ask.outputs && !made.code[0].ask.stream &&
                       made.lanes[0] == (c->groups && vk_caps.sg_pin_stages & VK_SHADER_STAGE_COMPUTE_BIT ? 32u : 0));
    }
    CHECK(blocks() < before + 100);
    printf("ok: %d pipelines, %d failed, %d linked\n", built, failed, link_n);
    return 0;
}
