// vk_pipeline_selftest (--probe-vkexec): real pipelines from the game's shaders, as tools/shader_census.py collected
// them: vertex and fragment shaders of the same file, and compute ones. All must be found again by what they were
// asked for with, and the validation layer must have nothing to say.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gfx.h"
#include "host.h"
#include "probe_census.h"
#include "vk.h"

static const GfxShader *census_shader(const Census *c, const CensusShader *j) {
    const prog_t *p = census_program(c, &j, 1);
    GfxShaderAnswers a = {0};
    uint32_t place[2];                  // of its constants, and its end
    if (!p) return NULL;
    const uint8_t *control = (const uint8_t *)(uintptr_t)p->sd[0].control, *code = (const uint8_t *)(uintptr_t)p->sd[0].data;
    memcpy(place, control + 0x700, sizeof place);
    for (int i = 0; j->stage == GFX_STAGE_CS && i < 3; i++) a.local[i] = (uint16_t)j->group[i];
    return gfx_shader_get(j->stage, control, code, place[1], NULL, &a);
}

static int format_for(int type, int is_signed, int is_unsigned, int is_float) {
    return type == GFX_TYPE_SINT ? is_signed : type == GFX_TYPE_UINT ? is_unsigned : is_float;
}

// A draw with a target for all that fs writes, depth, blending, and an attribute of 16 bytes for all that vs reads.
static void draw_of(const GfxShader *vs, const GfxShader *fs, VkPipeState *s) {
    GfxShaderIo io[32];
    vk_pipe_state_defaults(s);
    s->vs = vs, s->fs = fs;
    uint32_t all = gfx_shader_outputs(fs, io);
    for (int i = 0; i < 8; i++)
        if (all & 1u << i) s->color_fmt[i] = format_for(io[i].type, NVN_FORMAT_RGBA8I, NVN_FORMAT_RGBA8UI, NVN_FORMAT_RGBA8);
    all = gfx_shader_inputs(vs, io);
    uint32_t stride = 0;
    for (int i = 0; i < 16; i++) {
        if (!(all & 1u << i)) continue;
        va_st a = {.fmt = (uint32_t)format_for(io[i].type, NVN_FORMAT_RGBA32I, NVN_FORMAT_RGBA32UI, NVN_FORMAT_RGBA32F), .offset = stride};
        memcpy(&s->vattr[i], &a, sizeof a), stride += 16;
    }
    s->vstream[0].stride = stride ? stride : 16;
    s->depth_fmt = NVN_FORMAT_DEPTH32F_STENCIL8, s->ds.dt = 1;
    s->poly.cull = NVN_FACE_BACK;
    s->color.blend_en = 1;
    s->blend[0].src_rgb = NVN_BLEND_FUNC_SRC_ALPHA, s->blend[0].dst_rgb = NVN_BLEND_FUNC_ONE_MINUS_SRC_ALPHA;
}

// The commands for the state that is not in the pipeline, for the validation layer to look at. They are never run.
static int commands(const VkPipeState *s, VkPipeline pipeline) {
    const VkCtx *c = vk_ctx();
    VkCommandPool pool;
    VkCommandBuffer cb;
    if (vkCreateCommandPool(c->device, &(VkCommandPoolCreateInfo){.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                                                  .queueFamilyIndex = c->gfx_family}, NULL, &pool)) return 0;
    VkCommandBufferAllocateInfo one = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool, .commandBufferCount = 1};
    int ok = !vkAllocateCommandBuffers(c->device, &one, &cb) &&
             !vkBeginCommandBuffer(cb, &(VkCommandBufferBeginInfo){.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO});
    if (ok) {
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        vk_pipeline_set_dynamic(cb, s);
        ok = !vkEndCommandBuffer(cb);
    }
    vkDestroyCommandPool(c->device, pool, NULL);
    return ok;
}

typedef struct { int asked, built, untranslated, lost, unwritten, recorded; } Tally;

static void try_draw(const Census *c, const CensusShader *v, const CensusShader *f, Tally *t) {
    const GfxShader *vs = census_shader(c, v), *fs = census_shader(c, f);
    t->asked++;
    if (!vs || !fs) { t->untranslated++; return; }
    t->unwritten += (gfx_shader_inputs(fs, NULL) & ~gfx_shader_outputs(vs, NULL)) != 0;
    VkPipeState s;
    const VkPipeInfo *info, *again;
    draw_of(vs, fs, &s);
    VkPipeline p = vk_pipeline_graphics(&s, &info);
    if (!p) return;
    t->built++;
    t->lost += vk_pipeline_graphics(&s, &again) != p || again != info;
    if (!t->recorded) t->recorded = commands(&s, p);
}

static void try_compute(const Census *c, const CensusShader *j, Tally *t) {
    const GfxShader *cs = census_shader(c, j);
    const VkPipeInfo *info, *again;
    t->asked++;
    if (!cs) { t->untranslated++; return; }
    VkPipeline p = vk_pipeline_compute(cs, &info);
    if (!p) return;
    t->built++;
    t->lost += vk_pipeline_compute(cs, &again) != p || again != info;
}

static int pair(const CensusShader *v, const CensusShader *f) { return v->stage == GFX_STAGE_VS && v->source_len == f->source_len && !memcmp(v->source, f->source, (size_t)f->source_len); }

// A vertex shader of the file that f is from: the nth, counted round.
static const CensusShader *partner(const Census *c, const CensusShader *f, size_t nth) {
    size_t all = 0;
    for (size_t i = 0; i < (size_t)c->n; i++) all += (size_t)pair(&c->shader[i], f);
    for (size_t i = 0, left = all ? nth % all : 0; all; i++)
        if (pair(&c->shader[i], f) && !left--) return &c->shader[i];
    return NULL;
}

// Takes want jobs of a stage from all over the census.
static void sample(const Census *c, int stage, int want, Tally *t) {
    size_t of_stage = 0, seen = 0;
    for (size_t i = 0; i < (size_t)c->n; i++) of_stage += c->shader[i].stage == stage;
    for (size_t i = 0; i < (size_t)c->n && t->asked < want; i++) {
        const CensusShader *j = &c->shader[i], *v;
        if (j->stage != stage || seen++ < (size_t)t->asked * of_stage / (size_t)want) continue;
        if (stage == GFX_STAGE_CS) try_compute(c, j, t);
        else if ((v = partner(c, j, i))) try_draw(c, v, j, t);
    }
}

int vk_pipeline_selftest(void) {
    Census c = {0};
    Tally draws = {0}, dispatches = {0};
    long errors = vk_validation_errors_total();
    int ready = vk_pipeline_ready(), found = ready && census_open(&c);
    if (found) sample(&c, GFX_STAGE_FS, 64, &draws), sample(&c, GFX_STAGE_CS, 16, &dispatches), vk_pipeline_save();
    if (found) census_close(&c);
    if (!found) {
        printf("vk_pipeline selftest: FAILED: %s\n", ready ? "no shaders in build/<version>/shaders above the exe (tools/shader_census.py)" : "no Vulkan device");
        return 1;
    }
    VkPipeStats s;
    char validation[64];
    vk_pipeline_stats(&s);
    errors = vk_validation_errors_total() - errors;
    vk_validation_summary(validation, errors);
    printf("vk_pipeline selftest: %d of %d graphics pipelines built (%d with inputs the vertex shader does not write), %d of %d compute ones; "
           "%d shaders not translated, %d pipelines not found again; %llu layouts, %llu with a pushed set; commands %s; %s\n",
           draws.built, draws.asked, draws.unwritten, dispatches.built, dispatches.asked, draws.untranslated + dispatches.untranslated,
           draws.lost + dispatches.lost, (unsigned long long)s.layouts, (unsigned long long)s.push_layouts, draws.recorded ? "recorded" : "NOT RECORDED", validation);
    int ok = draws.built && dispatches.built && draws.recorded && !draws.lost && !dispatches.lost && !errors;
    printf("vk_pipeline selftest: %s\n", ok ? "passed" : "FAILED");
    return !ok;
}
