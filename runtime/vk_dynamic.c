#include "vk_dynamic.h"

#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "memx.h"
#include "vk_rec.h"

static VkdySet set;
static VkDynamicState list[32];
static uint32_t n_list;

void vkdy_open(const VkdySet *s) {
    set = *s, n_list = 0;
    const struct { int on; VkDynamicState state; } all[] = {
        {1, VK_DYNAMIC_STATE_VIEWPORT_WITH_COUNT}, {1, VK_DYNAMIC_STATE_SCISSOR_WITH_COUNT}, {1, VK_DYNAMIC_STATE_DEPTH_BIAS},
        {1, VK_DYNAMIC_STATE_BLEND_CONSTANTS}, {1, VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK}, {1, VK_DYNAMIC_STATE_STENCIL_WRITE_MASK},
        {1, VK_DYNAMIC_STATE_STENCIL_REFERENCE}, {1, VK_DYNAMIC_STATE_CULL_MODE}, {1, VK_DYNAMIC_STATE_FRONT_FACE},
        {1, VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY}, {1, VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE}, {1, VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE},
        {1, VK_DYNAMIC_STATE_DEPTH_COMPARE_OP}, {1, VK_DYNAMIC_STATE_STENCIL_TEST_ENABLE}, {1, VK_DYNAMIC_STATE_STENCIL_OP},
        {1, VK_DYNAMIC_STATE_DEPTH_BIAS_ENABLE}, {1, VK_DYNAMIC_STATE_RASTERIZER_DISCARD_ENABLE}, {1, VK_DYNAMIC_STATE_PRIMITIVE_RESTART_ENABLE},
        {1, set.inputs ? VK_DYNAMIC_STATE_VERTEX_INPUT_EXT : VK_DYNAMIC_STATE_VERTEX_INPUT_BINDING_STRIDE},
        {!!set.clamp, VK_DYNAMIC_STATE_DEPTH_CLAMP_ENABLE_EXT}, {!!set.polygon, VK_DYNAMIC_STATE_POLYGON_MODE_EXT},
        {!!set.blends, VK_DYNAMIC_STATE_COLOR_BLEND_ENABLE_EXT}, {!!set.blend, VK_DYNAMIC_STATE_COLOR_BLEND_EQUATION_EXT},
        {!!set.writes, VK_DYNAMIC_STATE_COLOR_WRITE_MASK_EXT}, {!!set.a2c, VK_DYNAMIC_STATE_ALPHA_TO_COVERAGE_ENABLE_EXT}};
    for (size_t i = 0; i < sizeof all / sizeof *all; i++)
        if (all[i].on) list[n_list++] = all[i].state;
}

uint32_t vkdy_list(const VkDynamicState **states) { return *states = list, n_list; }

void vkdy_fixed(VkfState *s) {
    VkfState f = {.topology = (uint8_t)vkf_topology_class(s->topology), .targets = s->targets, .logic = s->logic};
    if (!set.clamp) f.clamp = s->clamp;
    if (!set.polygon) f.polygon = s->polygon;
    if (!set.a2c) f.a2c = s->a2c;
    if (!set.writes) f.writes = s->writes;
    if (!set.blends) f.blends = s->blends;
    if (!set.blend) memcpy(f.blend, s->blend, sizeof f.blend);
    *s = f;
}

// Sets what of `s` is not in `had`, NULL for a command buffer nothing is known of; the number of commands. Of the
// targets had->targets are known: a state with more sets them all, one with fewer leaves the others, which no draw of
// it reads.
static uint32_t record(VkCommandBuffer cb, const VkfState *s, const VkfState *had) {
    uint32_t n = 0;
#define MOVED(field) (!had || memcmp(&s->field, &had->field, sizeof s->field))
#define SET(field, call) do { if (MOVED(field)) call, n++; } while (0)
    SET(cull, vkCmdSetCullMode(cb, s->cull));
    SET(front, vkCmdSetFrontFace(cb, (VkFrontFace)s->front));
    SET(topology, vkCmdSetPrimitiveTopology(cb, (VkPrimitiveTopology)s->topology));
    SET(depth_test, vkCmdSetDepthTestEnable(cb, s->depth_test));
    SET(depth_write, vkCmdSetDepthWriteEnable(cb, s->depth_write));
    SET(depth_op, vkCmdSetDepthCompareOp(cb, (VkCompareOp)s->depth_op));
    SET(stencil_test, vkCmdSetStencilTestEnable(cb, s->stencil_test));
    for (int i = 0; i < 2; i++) {
        const uint8_t *o = s->stencil[i];
        SET(stencil[i], vkCmdSetStencilOp(cb, i ? VK_STENCIL_FACE_BACK_BIT : VK_STENCIL_FACE_FRONT_BIT, (VkStencilOp)o[0], (VkStencilOp)o[1], (VkStencilOp)o[2], (VkCompareOp)o[3]));
    }
    SET(bias, vkCmdSetDepthBiasEnable(cb, s->bias));
    SET(discard, vkCmdSetRasterizerDiscardEnable(cb, s->discard));
    SET(restart, vkCmdSetPrimitiveRestartEnable(cb, s->restart));
    if (set.clamp) SET(clamp, rec_bool(set.clamp, cb, s->clamp));
    if (set.polygon) SET(polygon, rec_polygon_mode(set.polygon, cb, (VkPolygonMode)s->polygon));
    if (set.a2c) SET(a2c, rec_bool((PFN_vkCmdSetDepthClampEnableEXT)set.a2c, cb, s->a2c));     // of the same type
#undef SET
#undef MOVED
    uint32_t targets = s->targets;
    if (!targets) return n;
    if (had && had->targets < targets) had = NULL;
    if (set.blends && (!had || (s->blends ^ had->blends) & ((1u << targets) - 1))) {
        VkBool32 on[8];
        for (uint32_t i = 0; i < targets; i++) on[i] = s->blends >> i & 1;
        rec_blend_enable(set.blends, cb, 0, targets, on), n++;
    }
    if (set.blend && (!had || memcmp(s->blend, had->blend, targets * sizeof *s->blend))) {
        VkColorBlendEquationEXT e[8];
        for (uint32_t i = 0; i < targets; i++) {
            const uint8_t *b = s->blend[i];
            e[i] = (VkColorBlendEquationEXT){(VkBlendFactor)b[0], (VkBlendFactor)b[1], (VkBlendOp)b[2], (VkBlendFactor)b[3], (VkBlendFactor)b[4], (VkBlendOp)b[5]};
        }
        rec_blend_equation(set.blend, cb, 0, targets, e), n++;
    }
    if (set.writes && (!had || (s->writes ^ had->writes) << (32 - 4 * targets))) {
        VkColorComponentFlags w[8];
        for (uint32_t i = 0; i < targets; i++) w[i] = s->writes >> 4 * i & 15;
        rec_write_mask(set.writes, cb, 0, targets, w), n++;
    }
    return n;
}

// ---- vertex input

struct VkVtxIn { uint32_t n_attr, n_bind, streams; VkVertexInputAttributeDescription2EXT a[]; };    // the bindings follow a
static VkVertexInputBindingDescription2EXT *bindings(VkVtxIn *k) { return (void *)(k->a + k->n_attr); }

static VkVtxIn *inputs_of(const VkPipeState *s) {
    VkfInputs in;
    vkf_inputs(s, &in);
    VkVtxIn *k = malloc(sizeof *k + in.n_attr * sizeof *in.a + in.n_bind * sizeof *in.b);
    if (!k) rt_fatal("vk: out of memory (vertex input)");
    k->n_attr = in.n_attr, k->n_bind = in.n_bind, k->streams = in.streams;
    memcpy(k->a, in.a, in.n_attr * sizeof *in.a), memcpy(bindings(k), in.b, in.n_bind * sizeof *in.b);
    return k;
}

static uint32_t record_inputs(VkCommandBuffer cb, VkVtxIn *k) {
    if (set.inputs) rec_vertex_input(set.inputs, cb, k->n_bind, bindings(k), k->n_attr, k->a);
    return set.inputs != NULL;
}

// ---- what a command buffer holds

// By thread: each that records has a command buffer of its own.
static _Thread_local struct {
    VkfState state;
    const GfxShader *vs;                        // the vertex input follows from the shader and the two tables
    uint32_t attributes[16], streams;
    vs_st stream[16];
} held;

uint32_t vk_pipeline_set_dynamic_delta(VkCommandBuffer cb, const VkPipeState *s, int valid, VkVtxIn **keep, uint32_t *commands) {
    if (!vk_pipeline_ready()) return *commands = 0, VK_PIPE_ALL_BINDINGS;
    VkfState now;
    vkf_state(s, &now);
    uint32_t n = record(cb, &now, valid ? &held.state : NULL);
    MX_CPY(&held.state, &now, sizeof now);
    if (!valid || s->vs != held.vs || MX_NE(s->vattr, held.attributes, sizeof held.attributes) || MX_NE(s->vstream, held.stream, sizeof held.stream)) {
        held.streams = VK_PIPE_ALL_BINDINGS;
        if (s->vs) {
            if (!*keep) *keep = inputs_of(s);
            n += record_inputs(cb, *keep), held.streams = (*keep)->streams;
        }
        held.vs = s->vs;
        MX_CPY(held.attributes, s->vattr, sizeof held.attributes), MX_CPY(held.stream, s->vstream, sizeof held.stream);
    }
    *commands = n;
    return held.streams;
}

uint32_t vk_pipeline_set_dynamic(VkCommandBuffer cb, const VkPipeState *s) {
    if (!vk_pipeline_ready()) return VK_PIPE_ALL_BINDINGS;
    VkfState now;
    vkf_state(s, &now), record(cb, &now, NULL);
    if (!s->vs) return VK_PIPE_ALL_BINDINGS;
    VkVtxIn *in = inputs_of(s);
    uint32_t streams = in->streams;
    record_inputs(cb, in), free(in);
    return streams;
}

int vk_pipeline_vertex_input_dynamic(void) { return vk_pipeline_ready() && set.inputs; }
