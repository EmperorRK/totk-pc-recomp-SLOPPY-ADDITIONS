// vk_pipeline_selftest (--probe-vkexec): real pipelines from the game's shaders, as tools/shader_census.py collected
// them: vertex and fragment shaders of the same file, and compute ones. All must be found again by what they were
// asked for with, and the validation layer must have nothing to say.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gfx.h"
#include "host.h"
#include "platform/platform.h"
#include "vk.h"

typedef struct { const char *at; size_t n; } Text;          // in the census, not ended by 0
typedef struct { Text key, stage, c1, source; uint32_t local[3]; } Job;
typedef struct { char folder[PLAT_PATH_MAX * 2]; char *text; Job *job; size_t jobs; } Census;

static int is(Text t, const char *s) { return t.n == strlen(s) && !memcmp(t.at, s, t.n); }

static const char *text_at(const char *p, Text *t) {        // p: its opening quote; returns what comes after the closing one
    const char *end = p + 1;
    while (*end && *end != '"') end += end[0] == '\\' && end[1] ? 2 : 1;
    *t = (Text){p + 1, (size_t)(end - p - 1)};
    return *end ? end + 1 : end;
}

// jobs.json: {id: {"job": {"key": .., "stage": .., "c1": .., "local": [..]}, "source": ..}, ..}. Only the names count, not how
// deep they are; "key" is a job's first.
static int census_open(Census *c) {
    char path[sizeof c->folder + 16];
    if (!probe_census_dir(c->folder, sizeof c->folder)) return 0;
    snprintf(path, sizeof path, "%s/jobs.json", c->folder);
    uint64_t n;
    char *raw = (char *)plat_file_read(path, &n);
    if (!raw || !(c->text = malloc(n + 1))) return free(raw), 0;
    memcpy(c->text, raw, n), c->text[n] = 0, free(raw);
    size_t room = 0;
    for (const char *p = c->text; (p = strchr(p, '"'));) {
        Text name, value = {0};
        p = text_at(p, &name), p += strspn(p, " \r\n");
        if (*p != ':') continue;
        p++, p += strspn(p, " \r\n");
        const char *list = *p == '[' ? p + 1 : NULL;
        if (*p == '"') p = text_at(p, &value);
        if (is(name, "key")) {
            if (c->jobs == room) {
                Job *more = realloc(c->job, (room = room ? room * 2 : 4096) * sizeof *more);
                if (!more) return 0;
                c->job = more;
            }
            c->job[c->jobs++] = (Job){.key = value, .local = {1, 1, 1}};
        }
        Job *j = c->jobs ? &c->job[c->jobs - 1] : NULL;
        if (!j) continue;
        if (is(name, "stage")) j->stage = value;
        if (is(name, "c1")) j->c1 = value;
        if (is(name, "source")) j->source = value;
        if (is(name, "local") && list)
            for (int i = 0; i < 3; i++) j->local[i] = (uint32_t)strtoul(list, (char **)&list, 10), list += strspn(list, ", \r\n");
    }
    return c->jobs != 0;
}

static unsigned digit(char c) { return (unsigned)(c <= '9' ? c - '0' : (c | 32) - 'a' + 10); }

// The job's shader, from what the game would hand over: its code, for a drawing stage behind a header, the constants it
// was compiled with at its end, and a control block that says where those are.
static const GfxShader *shader_of(const Census *c, const Job *j) {
    static uint8_t constants[8192];
    int stage = is(j->stage, "vs") ? GFX_STAGE_VS : is(j->stage, "ps") ? GFX_STAGE_FS : GFX_STAGE_CS;
    char path[sizeof c->folder + 128];
    uint64_t body;
    snprintf(path, sizeof path, "%s/code/%.*s.code", c->folder, (int)j->key.n, j->key.at);
    uint8_t *read = plat_file_read(path, &body);
    uint32_t header = stage == GFX_STAGE_CS ? 0 : 0x30, n = (uint32_t)(j->c1.n / 2), size = header + (uint32_t)body;
    uint8_t *code = read && n <= sizeof constants && n <= size ? calloc(1, size) : NULL;
    const GfxShader *s = NULL;
    if (code) {
        uint8_t control[0x880] = {0};
        const uint32_t place[2] = {size - n, size};
        GfxShaderAnswers answers = {0};
        memcpy(code + header, read, body), memcpy(control + 0x700, place, sizeof place);
        for (uint32_t i = 0; i < n; i++) constants[i] = (uint8_t)(digit(j->c1.at[2 * i]) << 4 | digit(j->c1.at[2 * i + 1]));
        for (int i = 0; stage == GFX_STAGE_CS && i < 3; i++) answers.local[i] = (uint16_t)j->local[i];
        s = gfx_shader_get(stage, control, code, size, constants, &answers);
    }
    free(code), free(read);
    return s;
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

static void try_draw(const Census *c, const Job *v, const Job *f, Tally *t) {
    const GfxShader *vs = shader_of(c, v), *fs = shader_of(c, f);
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

static void try_compute(const Census *c, const Job *j, Tally *t) {
    const GfxShader *cs = shader_of(c, j);
    const VkPipeInfo *info, *again;
    t->asked++;
    if (!cs) { t->untranslated++; return; }
    VkPipeline p = vk_pipeline_compute(cs, &info);
    if (!p) return;
    t->built++;
    t->lost += vk_pipeline_compute(cs, &again) != p || again != info;
}

static int pair(const Job *v, const Job *f) { return is(v->stage, "vs") && v->source.n == f->source.n && !memcmp(v->source.at, f->source.at, f->source.n); }

// A vertex shader of the file that f is from: the nth, counted round.
static const Job *partner(const Census *c, const Job *f, size_t nth) {
    size_t all = 0;
    for (size_t i = 0; i < c->jobs; i++) all += (size_t)pair(&c->job[i], f);
    for (size_t i = 0, left = all ? nth % all : 0; all; i++)
        if (pair(&c->job[i], f) && !left--) return &c->job[i];
    return NULL;
}

// Takes want jobs of a stage from all over the census.
static void sample(const Census *c, const char *stage, int want, Tally *t) {
    size_t of_stage = 0, seen = 0;
    for (size_t i = 0; i < c->jobs; i++) of_stage += is(c->job[i].stage, stage);
    for (size_t i = 0; i < c->jobs && t->asked < want; i++) {
        const Job *j = &c->job[i], *v;
        if (!is(j->stage, stage) || seen++ < (size_t)t->asked * of_stage / (size_t)want) continue;
        if (stage[0] == 'c') try_compute(c, j, t);
        else if ((v = partner(c, j, i))) try_draw(c, v, j, t);
    }
}

int vk_pipeline_selftest(void) {
    Census c = {0};
    Tally draws = {0}, dispatches = {0};
    long errors = vk_validation_errors_total();
    int ready = vk_pipeline_ready(), found = ready && census_open(&c);
    if (found) sample(&c, "ps", 64, &draws), sample(&c, "cs", 16, &dispatches), vk_pipeline_save();
    free(c.job), free(c.text);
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
