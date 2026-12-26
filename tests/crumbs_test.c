// Test of runtime/vk_crumbs.c on a pretended GPU that works through the recorded markers and stops at a random one: the
// report must bracket the work it stopped in. For AMD's markers, for NVIDIA's checkpoints (both ways to read them), for
// both and for neither, with each value of TOTK_PASS_CRUMBS.
//   crumbs_test [random <seed>] [trace]
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "vk.h"

#define CHECK(c, ...) do { if (!(c)) { printf("line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n%s", said); exit(1); } } while (0)
static char said[1 << 16];
static size_t said_n;
static uint32_t seed = 1;
static uint32_t rnd(uint32_t n) { seed = seed * 1664525u + 1013904223u; return (seed >> 8) % n; }

void rt_log(const char *f, ...) {
    va_list a;
    va_start(a, f);
    said_n += (size_t)vsnprintf(said + said_n, sizeof said - said_n, f, a);
    va_end(a);
    said[said_n++] = '\n', said[said_n] = 0;
}
static const char *setting;
const char *cfg_get(const char *n) { return !strcmp(n, "TOTK_PASS_CRUMBS") ? setting : NULL; }
static VkCtx ctx;
VkCtx *vk_ctx(void) { return &ctx; }
VkCaps vk_caps;
struct GfxShader { uint8_t id[32]; };
const uint8_t *gfx_shader_input_id(const GfxShader *s) { return s->id; }

#ifdef CRUMBS_SRC   // another file in place of runtime/vk_crumbs.c
#include CRUMBS_SRC
#endif

// ---- the recorded commands
typedef struct { int stage_top, word; uint32_t value; int nv; uint64_t nv_value; } Cmd;
static Cmd cmd[1 << 16];
static int cmds, times_on, timed, buffers, no_buffer, nv_ways = 2;
int vk_pass_times_on;
void vk_pass_times_init(VkCtx *c) { (void)c; times_on = 1; }
void vk_pass_times_release(void) { times_on = 0; }
void vk_pass_times_cmd(VkCommandBuffer cb, uint32_t id, int end) { (void)cb, (void)id, (void)end; timed++; }
void vk_pass_times_end(const VkPassMark *m) { (void)m; timed += 100; }
void rec_pass_mark(VkCommandBuffer cb, uint32_t id, int end) { vk_pass_mark_cmd(cb, id, end); }
#define CB ((VkCommandBuffer)(uintptr_t)3)
static uint32_t gpu_words[4];
static VKAPI_ATTR void VKAPI_CALL marker(VkCommandBuffer cb, VkPipelineStageFlagBits st, VkBuffer b, VkDeviceSize o, uint32_t v) {
    CHECK(cb == CB && b == (VkBuffer)(uintptr_t)8 && o < 16 && !(o & 3) && (st == VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT || st == VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT), "a marker command");
    cmd[cmds++] = (Cmd){st == VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, (int)o / 4, v};
}
static VKAPI_ATTR void VKAPI_CALL checkpoint(VkCommandBuffer cb, const void *p) { (void)cb; cmd[cmds++] = (Cmd){.nv = 1, .nv_value = (uintptr_t)p}; }
static uint64_t nv_top, nv_bottom;
static int nv_none;
#define FILL(T) { const uint32_t have = nv_none ? 0 : 3; uint32_t i = 0; if (!d) { *n = have; return; } \
    const uint64_t s[3] = {VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT}, v[3] = {nv_top, nv_top, nv_bottom}; \
    for (; i < have && i < *n; i++) { CHECK(d[i].sType == T, "sType"); d[i].stage = (typeof(d[i].stage))s[i]; d[i].pCheckpointMarker = (void *)(uintptr_t)v[i]; } *n = i; }
static VKAPI_ATTR void VKAPI_CALL ask2(VkQueue q, uint32_t *n, VkCheckpointData2NV *d) { (void)q; FILL(VK_STRUCTURE_TYPE_CHECKPOINT_DATA_2_NV) }
static VKAPI_ATTR void VKAPI_CALL ask1(VkQueue q, uint32_t *n, VkCheckpointDataNV *d) { (void)q; FILL(VK_STRUCTURE_TYPE_CHECKPOINT_DATA_NV) }
PFN_vkVoidFunction vkGetDeviceProcAddr(VkDevice d, const char *n) {
    (void)d;
    if (!strcmp(n, "vkCmdWriteBufferMarkerAMD")) return (PFN_vkVoidFunction)marker;
    if (!strcmp(n, "vkCmdSetCheckpointNV")) return (PFN_vkVoidFunction)checkpoint;
    if (!strcmp(n, "vkGetQueueCheckpointData2NV") && nv_ways > 1) return (PFN_vkVoidFunction)ask2;
    if (!strcmp(n, "vkGetQueueCheckpointDataNV") && nv_ways) return (PFN_vkVoidFunction)ask1;
    return NULL;
}
VkResult vmaCreateBuffer(VmaAllocator v, const VkBufferCreateInfo *b, const VmaAllocationCreateInfo *a, VkBuffer *o, VmaAllocation *m, VmaAllocationInfo *i) {
    (void)v;
    if (no_buffer) return VK_ERROR_OUT_OF_HOST_MEMORY;
    CHECK(b->size == 16 && b->usage == VK_BUFFER_USAGE_TRANSFER_DST_BIT && a->requiredFlags == (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) &&
          a->flags & VMA_ALLOCATION_CREATE_MAPPED_BIT, "the buffer");
    memset(gpu_words, 0xee, sizeof gpu_words);
    *o = (VkBuffer)(uintptr_t)8, *m = NULL, i->pMappedData = gpu_words, buffers++;
    return VK_SUCCESS;
}
void vmaDestroyBuffer(VmaAllocator v, VkBuffer b, VmaAllocation m) { (void)v, (void)m; CHECK(b == (VkBuffer)(uintptr_t)8, "which buffer"); buffers--; }

// ---- a run: marks and crumbs in the order of the command stream, the GPU stops inside one
static GfxShader shader[4];
typedef struct { int crumb, kind; uint64_t n; VkPassMark m; int at_begin, at_end; } Work;
static Work work[9000];
static uint32_t newest;   // mark id

static void run(int amd, int nv, int works, int trace) {
    const int asked = setting && *setting && strcmp(setting, "0"), off = setting && !strcmp(setting, "0");
    const int marks = amd && !no_buffer && !off && (asked || vk_caps.amd);
    CHECK(vk_pass_marks_want_nv() == asked, "NVIDIA's checkpoints are asked for");
    ctx.has_buffer_marker = amd, ctx.has_nv_checkpoints = nv;
    cmds = 0, said_n = 0, said[0] = 0;
    vk_crumbs_init(&ctx);
    CHECK(times_on && vk_pass_marks_on == (marks || nv), "pass marks on %d", vk_pass_marks_on);
    CHECK(strstr(said, vk_pass_marks_on ? "vk: pass marks on" : "vk: pass marks off"), "the log does not say it");
    int w = 0;
    for (; w < works; w++) {
        Work *k = &work[w];
        memset(k, 0, sizeof *k);
        k->crumb = !rnd(4), k->at_begin = cmds;
        if (k->crumb) {
            k->kind = 1 + (int)rnd(7), k->n = rnd(1 << 20) + ((uint64_t)rnd(3) << 28);
            vk_crumb(CB, k->kind, k->n);
            k->at_end = cmds;
            continue;
        }
        k->kind = rnd(3) ? VK_MARK_PASS : VK_MARK_DISPATCH;
        VkPassMark *m = vk_pass_mark_begin(CB, k->kind, 1000 + (uint64_t)w);
        CHECK(!!m == (vk_pass_marks_on || vk_pass_times_on), "a mark");
        if (!m) { k->at_end = cmds; continue; }
        m->step = rnd(50), m->w = rnd(5) ? rnd(4000) + 1 : 0, m->h = rnd(4000), m->d = 1 + rnd(3), m->ncolor = (uint8_t)rnd(4);
        for (int i = 0; i < m->ncolor; i++) m->color[i] = (VkFormat)(30 + rnd(60));
        m->depth = (VkFormat)rnd(130), m->first[0] = &shader[rnd(4)], m->first[1] = rnd(4) ? &shader[rnd(4)] : NULL;
        m->last[0] = &shader[rnd(4)], m->last[1] = &shader[rnd(4)];
        const int t = timed;
        if (rnd(20)) {
            m->draws = rnd(3) ? rnd(900) : 0;
            vk_pass_mark_end(CB, m);
            CHECK(timed == t + 101, "the pass is timed");
        }
        k->m = *m, k->at_end = cmds, newest = m->id;
        CHECK(vk_pass_mark_record(m->id) == m && !vk_pass_mark_record(0), "the record");
    }
    vk_pass_mark_end(CB, NULL), vk_pass_mark_begin(NULL, 1, 1), vk_crumb(NULL, 1, 1);
    // the GPU: tops run ahead of bottoms
    const int bottom = cmds ? (int)rnd((uint32_t)cmds + 1) : 0, top = bottom + (cmds > bottom ? (int)rnd((uint32_t)(cmds - bottom) + 1) : 0);
    uint32_t want[4] = {0};
    nv_top = nv_bottom = 0;
    for (int i = 0; i < cmds; i++) {
        const Cmd *c = &cmd[i];
        if (c->nv) { if (i < top) nv_top = c->nv_value; if (i < bottom) nv_bottom = c->nv_value; }
        else if (i < (c->stage_top ? top : bottom)) want[c->word] = c->value;
    }
    if (amd && !no_buffer) { CHECK(!gpu_words[0] && !gpu_words[1] && !gpu_words[2] && !gpu_words[3], "the words start at 0"); memcpy(gpu_words, want, sizeof gpu_words); }
    // what the report must say, from the works
    uint32_t reached = 0, over = 0;
    char line[1024] = "";
    const Work *hung = NULL;
    for (int i = 0; i < works; i++) {
        const Work *k = &work[i];
        if (k->crumb || !k->m.id || !(marks || nv)) continue;
        if (k->at_begin < top) reached = k->m.id, hung = k;
        if (k->m.draws != UINT32_MAX && k->at_end - (marks && nv ? 2 : 1) < bottom)   // the checkpoint follows the marker
            over = k->m.id;
    }
    said_n = 0, said[0] = 0;
    vk_crumbs_report();
    static const char *const kinds[] = {"", "the start of a part of submission", "the end of submission", "the start of upload batch", "the end of upload batch", "ASTC decode chunk", "the start of present", "the end of present"};
    if (amd && !no_buffer) {
        char a[100] = "nothing yet", b[100] = "nothing yet";
        for (int i = 0; i < works; i++) {
            if (!work[i].crumb) continue;
            char *o = work[i].at_begin < top ? a : NULL;
            if (o) snprintf(o, 100, "%s %u", kinds[work[i].kind], (uint32_t)work[i].n & 0xfffffff);
            if (work[i].at_begin + 1 < bottom) snprintf(b, 100, "%s %u", kinds[work[i].kind], (uint32_t)work[i].n & 0xfffffff);
        }
        snprintf(line, sizeof line, "the GPU last reached %s; everything before %s had finished", a, b);
        CHECK(strstr(said, line), "expected: %s", line);
    } else CHECK(!said_n, "crumbs without a trail");
    if (trace) fputs(said, stdout);
    said_n = 0, said[0] = 0;
    uint32_t s, f;
    CHECK(vk_pass_marks_read(&s, &f) == marks, "reading the marks");
    vk_pass_marks_report();
    if (trace) fputs(said, stdout);
    if (!marks && !nv) CHECK(!said_n, "a report without marks");
    if (marks) CHECK(s == reached && f == over, "the GPU started %u and finished %u, expected %u and %u", s, f, reached, over);
    if (marks || nv_ways) if (marks || nv) {
        if (nv && !marks) {   // a start the end of the pipe went over: the mark before it is over
            const uint32_t id = (uint32_t)(nv_bottom >> 1);
            over = nv_none ? 0 : nv_bottom & 1 ? id : id ? id - 1 : 0, reached = nv_none ? 0 : reached;
        }
        snprintf(line, sizeof line, "the GPU last started mark %u and last finished mark %u\n", reached, over);
        CHECK(strstr(said, line), "expected: %s", line);
        if (hung && reached) {
            const VkPassMark *m = &hung->m, *kept = newest - m->id < VK_PASS_MARKS ? m : NULL;
            snprintf(line, sizeof line, "vk:   last started %u: ", m->id);
            char *at = strstr(said, line);
            CHECK(at, "expected: %s", line);
            at += strlen(line);
            if (!kept) snprintf(line, sizeof line, "no record (a later mark took its slot)\n");
            else if (m->kind == VK_MARK_DISPATCH)
                snprintf(line, sizeof line, "dispatch %u of submission %llu: %ux%ux%u groups%s, cs %02x010203040506%02x\n", m->step, (unsigned long long)m->fence, m->w, m->h, m->d, m->w ? "" : " (indirect)",
                         m->first[0]->id[0], m->first[0]->id[7]);
            else {
                int k = snprintf(line, sizeof line, "pass %u of submission %llu: %ux%u, %u layer%s, colour formats", m->step, (unsigned long long)m->fence, m->w, m->h, m->d, m->d == 1 ? "" : "s");
                for (int i = 0; i < m->ncolor; i++) k += sprintf(line + k, "%s%d", i ? "," : " ", m->color[i]);
                k += sprintf(line + k, "%s, depth format %d, ", m->ncolor ? "" : " none", m->depth);
                if (m->draws == UINT32_MAX) sprintf(line + k, "still recording; first draw vs %02x01", m->first[0]->id[0]);
                else if (!m->draws) sprintf(line + k, "no draws\n");
                else sprintf(line + k, "%u draws; first vs %02x010203040506%02x fs %02x", m->draws, m->first[0]->id[0], m->first[0]->id[7], m->first[1] ? m->first[1]->id[0] : 0);
            }
            CHECK(!strncmp(at, line, strlen(line)), "expected: %s", line);
        }
    }
    vk_crumbs_release();
    CHECK(!buffers && !times_on && !vk_pass_marks_on, "something stays after the end");
    CHECK(!vk_pass_marks_read(&s, &f), "marks after the end");
}

int main(int argc, char **argv) {
    const int trace = !strcmp(argv[argc - 1], "trace");
    if (argc > 2) seed = (uint32_t)atoi(argv[2]) * 7919u;
    for (int i = 0; i < 4; i++) for (int k = 0; k < 8; k++) shader[i].id[k] = (uint8_t)(k == 0 ? 0xa0 + i : k == 7 ? 0xf0 + i : k);
    static const char *const settings[] = {NULL, "", "0", "1"};
    for (int round = 0; round < 60; round++) {
        setting = settings[rnd(4)], vk_caps.amd = (int)rnd(2), no_buffer = !rnd(6), nv_ways = 1 + (int)rnd(2), nv_none = !rnd(8), vk_pass_times_on = !rnd(4);
        const int asked = setting && *setting && strcmp(setting, "0");
        run((int)rnd(3) > 0, asked && rnd(2), rnd(10) ? (int)rnd(60) : 0, trace);
    }
    setting = "1", vk_caps.amd = 1, no_buffer = nv_none = vk_pass_times_on = 0, nv_ways = 0;
    run(1, 1, 8000, trace);   // more marks than records
    CHECK(vk_pass_mark_record(newest) && !vk_pass_mark_record(newest - VK_PASS_MARKS), "a record whose slot a later mark took");
    CHECK(strstr(said, "no vkGetQueueCheckpointDataNV entry point"), "a driver that cannot be asked");
    char small[40];
    memset(small, 7, sizeof small);
    vk_pass_marks_format("x", 1, 2, small, 30);
    CHECK(strlen(small) == 29 && small[30] == 7, "a report longer than its room");
    if (!trace) printf("ok\n");
    return 0;
}
