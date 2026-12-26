// Where the GPU was when the device was lost. The command streams carry numbers that the GPU leaves behind as it goes:
// "got here" when it reaches one, "done up to here" when all work before it is over. After a loss the last two bracket
// the work that hung. Two sorts, in the words of one small buffer the CPU can read (VK_AMD_buffer_marker):
//   crumbs      coarse: parts of submissions, upload batches, presents
//   pass marks  every render pass and dispatch, with a record here of what it was; on NVIDIA as checkpoints, which only
//               the driver can read back, after the loss
// A mark costs its record and two commands. A full barrier stands before each pass and dispatch anyway, so "all work
// before it is over" makes nothing wait.
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "vk.h"

typedef struct { uint32_t reached, finished; } Trail;   // as the GPU writes them
typedef struct { Trail crumb, mark; } Words;

static struct {
    VkBuffer buf;
    VmaAllocation mem;
    volatile Words *words;                      // NULL: no trail
    PFN_vkCmdWriteBufferMarkerAMD write;
    int marks;                                  // pass marks go there too
} amd;
static PFN_vkCmdSetCheckpointNV nv_checkpoint;   // NULL: no checkpoints

int vk_pass_marks_on;
static VkPassMark records[VK_PASS_MARKS];        // record id % VK_PASS_MARKS
static uint32_t marks_made;                      // by all recording threads

// TOTK_PASS_CRUMBS. Unset: on AMD's cards, where the marks are free and their driver's hangs need them; 1: on all, with
// NVIDIA's checkpoints, for which NVIDIA names a cost; 0: never.
enum { MARKS_AMD, MARKS_ALL, MARKS_NONE };
static int marks_setting(void) {
    const char *v = cfg_get("TOTK_PASS_CRUMBS");
    return !v || !*v ? MARKS_AMD : strcmp(v, "0") == 0 ? MARKS_NONE : MARKS_ALL;
}
int vk_pass_marks_want_nv(void) { return marks_setting() == MARKS_ALL; }

// ---- start and end
static void trail_open(VkCtx *c) {
    const VkBufferCreateInfo b = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = sizeof(Words), .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    const VmaAllocationCreateInfo a = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                                       .flags = VMA_ALLOCATION_CREATE_MAPPED_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT,
                                       .requiredFlags = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT};
    VmaAllocationInfo got = {0};
    amd.write = (PFN_vkCmdWriteBufferMarkerAMD)vkGetDeviceProcAddr(c->device, "vkCmdWriteBufferMarkerAMD");
    if (amd.write && vmaCreateBuffer(c->vma, &b, &a, &amd.buf, &amd.mem, &got) == VK_SUCCESS) {
        memset(got.pMappedData, 0, sizeof(Words));
        amd.words = got.pMappedData;
    }
    rt_log(amd.words ? "vk: GPU breadcrumbs on (VK_AMD_buffer_marker)" : "vk: GPU breadcrumbs unavailable");
}

void vk_crumbs_init(VkCtx *c) {
    const int setting = marks_setting();
    if (c->has_buffer_marker) trail_open(c);
    amd.marks = amd.words && (setting == MARKS_ALL || (setting == MARKS_AMD && vk_caps.amd));
    if (c->has_nv_checkpoints) nv_checkpoint = (PFN_vkCmdSetCheckpointNV)vkGetDeviceProcAddr(c->device, "vkCmdSetCheckpointNV");
    vk_pass_marks_on = amd.marks || nv_checkpoint;
    if (vk_pass_marks_on)
        rt_log("vk: pass marks on (%s%s%s; TOTK_PASS_CRUMBS=0 turns them off%s)", amd.marks ? "VK_AMD_buffer_marker" : "",
               amd.marks && nv_checkpoint ? " and " : "", nv_checkpoint ? "VK_NV_device_diagnostic_checkpoints" : "",
               nv_checkpoint ? "" : ", =1 adds NVIDIA checkpoints where the driver has them");
    else
        rt_log("vk: pass marks off (%s)", setting == MARKS_NONE ? "TOTK_PASS_CRUMBS=0"
                                          : amd.words ? "not an AMD GPU; TOTK_PASS_CRUMBS=1 turns them on"
                                                      : "no VK_AMD_buffer_marker; TOTK_PASS_CRUMBS=1 asks for NVIDIA checkpoints");
    vk_pass_times_init(c);
}

void vk_crumbs_release(void) {
    const VkCtx *c = vk_ctx();
    vk_pass_times_release();
    if (c && amd.buf) vmaDestroyBuffer(c->vma, amd.buf, amd.mem);
    memset(&amd, 0, sizeof amd);
    nv_checkpoint = NULL;
    vk_pass_marks_on = 0;
}

// ---- leaving numbers behind
static void leave(VkCommandBuffer cb, size_t word, int finished, uint32_t number) {
    amd.write(cb, finished ? VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, amd.buf, word, number);
}

// A crumb's number: its kind in the highest 4 bits, the count in the rest.
enum { COUNT_BITS = 28, COUNT_MASK = (1 << COUNT_BITS) - 1 };

void vk_crumb(VkCommandBuffer cb, int kind, uint64_t n) {
    if (!amd.words || !cb) return;
    const uint32_t number = (uint32_t)kind << COUNT_BITS | (uint32_t)(n & COUNT_MASK);
    leave(cb, offsetof(Words, crumb.reached), 0, number);
    leave(cb, offsetof(Words, crumb.finished), 1, number);
}

VkPassMark *vk_pass_mark_begin(VkCommandBuffer cb, int kind, uint64_t fence) {
    uint32_t id;
    if (!cb || (!vk_pass_marks_on && !__atomic_load_n(&vk_pass_times_on, __ATOMIC_RELAXED))) return NULL;
    do id = __atomic_add_fetch(&marks_made, 1, __ATOMIC_RELAXED); while (!id);   // 0 is "none"
    VkPassMark *m = &records[id % VK_PASS_MARKS];
    m->id = id;
    m->kind = (uint8_t)kind;
    m->fence = fence;
    m->draws = UINT32_MAX;
    rec_pass_mark(cb, id, 0);
    return m;
}

void vk_pass_mark_end(VkCommandBuffer cb, const VkPassMark *m) {
    if (!cb || !m) return;
    rec_pass_mark(cb, m->id, 1);
    vk_pass_times_end(m);
}

// A start tells that the GPU got there, an end that all before it is over. A checkpoint is one number for both: twice
// the mark, plus 1 for its end.
void vk_pass_mark_cmd(VkCommandBuffer cb, uint32_t id, int end) {
    if (amd.marks) leave(cb, end ? offsetof(Words, mark.finished) : offsetof(Words, mark.reached), end, id);
    if (nv_checkpoint) nv_checkpoint(cb, (const void *)(uintptr_t)(2 * (uint64_t)id + !!end));
    vk_pass_times_cmd(cb, id, end);
}

int vk_pass_marks_read(uint32_t *started, uint32_t *finished) {
    if (!amd.marks) return 0;
    *started = amd.words->mark.reached;
    *finished = amd.words->mark.finished;
    return 1;
}

const VkPassMark *vk_pass_mark_record(uint32_t id) {
    const VkPassMark *m = &records[id % VK_PASS_MARKS];
    return id && m->id == id ? m : NULL;
}

// ---- in words
typedef struct { char *at, *end; } Text;

__attribute__((format(printf, 2, 3))) static void say(Text *t, const char *f, ...) {
    va_list a;
    const size_t room = (size_t)(t->end - t->at);
    va_start(a, f);
    const int n = vsnprintf(t->at, room, f, a);
    va_end(a);
    if (n > 0 && room) t->at += (size_t)n < room ? (size_t)n : room - 1;
}

// A shader by the first 8 bytes of its input id: the file it is stored in starts with them (<cache>/in/<id>.in), and
// the skip_cs setting takes them.
static void say_shader(Text *t, const char *what, const GfxShader *s) {
    const uint8_t *id = s ? gfx_shader_input_id(s) : (const uint8_t[8]){0};
    say(t, "%s ", what);
    for (int i = 0; i < 8; i++) say(t, "%02x", id[i]);
}

static void say_dispatch(Text *t, const VkPassMark *m) {
    say(t, "dispatch %u of submission %llu: %ux%ux%u groups%s,", m->step, (unsigned long long)m->fence, m->w, m->h, m->d,
        m->w ? "" : " (indirect)");
    say_shader(t, " cs", m->first[0]);
}

static void say_pass(Text *t, const VkPassMark *m) {
    say(t, "pass %u of submission %llu: %ux%u, %u layer%s, colour formats", m->step, (unsigned long long)m->fence, m->w, m->h,
        m->d, &"s"[m->d == 1]);
    for (int i = 0; i < m->ncolor && i < 8; i++) say(t, "%c%d", i ? ',' : ' ', (int)m->color[i]);
    say(t, "%s, depth format %d", m->ncolor ? "" : " none", (int)m->depth);
    if (!m->draws) {
        say(t, ", no draws");
        return;
    }
    if (m->draws == UINT32_MAX) say(t, ", still recording; first draw");
    else say(t, ", %u draws; first", m->draws);
    say_shader(t, " vs", m->first[0]), say_shader(t, " fs", m->first[1]);
    if (m->draws != UINT32_MAX) say_shader(t, ", last vs", m->last[0]), say_shader(t, " fs", m->last[1]);
}

static void say_mark(Text *t, const char *what, uint32_t id) {
    const VkPassMark *m = vk_pass_mark_record(id);
    say(t, "\nvk:   last %s %u: ", what, id);
    if (!id) say(t, "nothing yet");
    else if (!m) say(t, "no record (a later mark took its slot)");
    else if (m->kind == VK_MARK_DISPATCH) say_dispatch(t, m);
    else say_pass(t, m);
}

void vk_pass_marks_format(const char *source, uint32_t started, uint32_t finished, char *o, size_t size) {
    Text t = {o, o + size};
    say(&t, "vk: pass marks (%s, %u made): the GPU last started mark %u and last finished mark %u", source,
        __atomic_load_n(&marks_made, __ATOMIC_RELAXED), started, finished);
    say_mark(&t, "started", started);
    say_mark(&t, "finished", finished);
}

// ---- the report after a loss
static void log_marks(const char *source, uint32_t started, uint32_t finished) {
    char text[2048], *rest = text;
    vk_pass_marks_format(source, started, finished, text, sizeof text);
    while (rest) {   // the log takes one line at a time
        char *line = rest, *stop = strchr(line, '\n');
        if (stop) *stop = 0;
        rest = stop ? stop + 1 : NULL;
        rt_log("%s", line);
    }
}

static const char *crumb_words(uint32_t number, char out[96]) {
    static const char *const kinds[16] = {
        [VK_CRUMB_SUBMIT] = "the start of a part of submission", [VK_CRUMB_SUBMIT_END] = "the end of submission",
        [VK_CRUMB_UPLOAD] = "the start of upload batch", [VK_CRUMB_UPLOAD_END] = "the end of upload batch",
        [VK_CRUMB_ASTC] = "ASTC decode chunk", [VK_CRUMB_PRESENT] = "the start of present",
        [VK_CRUMB_PRESENT_END] = "the end of present"};
    const char *kind = kinds[number >> COUNT_BITS];
    if (!number) return "nothing yet";
    if (kind) snprintf(out, 96, "%s %u", kind, number & COUNT_MASK);
    else snprintf(out, 96, "unknown code %#x", number);
    return out;
}

void vk_crumbs_report(void) {
    char a[96], b[96];
    if (!amd.words) return;
    rt_log("vk: GPU breadcrumbs: the GPU last reached %s; everything before %s had finished", crumb_words(amd.words->crumb.reached, a),
           crumb_words(amd.words->crumb.finished, b));
}

// The driver keeps, for each stage of the pipeline, the last checkpoint that stage went over.
typedef struct { uint64_t stage, number; } Checkpoint;
enum { STAGES = 32 };

static int checkpoints(const VkCtx *c, Checkpoint *out) {   // how many, -1 when the driver has no way to ask
    PFN_vkGetQueueCheckpointData2NV ask2 = (PFN_vkGetQueueCheckpointData2NV)vkGetDeviceProcAddr(c->device, "vkGetQueueCheckpointData2NV");
    PFN_vkGetQueueCheckpointDataNV ask1 = (PFN_vkGetQueueCheckpointDataNV)vkGetDeviceProcAddr(c->device, "vkGetQueueCheckpointDataNV");
    VkCheckpointData2NV d2[STAGES];
    VkCheckpointDataNV d1[STAGES];
    uint32_t n = STAGES;
    for (int i = 0; i < STAGES; i++) {
        d2[i] = (VkCheckpointData2NV){.sType = VK_STRUCTURE_TYPE_CHECKPOINT_DATA_2_NV};
        d1[i] = (VkCheckpointDataNV){.sType = VK_STRUCTURE_TYPE_CHECKPOINT_DATA_NV};
    }
    if (ask2) ask2(c->gfx_queue, &n, d2);
    else if (ask1) ask1(c->gfx_queue, &n, d1);
    else return -1;
    for (uint32_t i = 0; i < n; i++)
        out[i] = ask2 ? (Checkpoint){d2[i].stage, (uintptr_t)d2[i].pCheckpointMarker} : (Checkpoint){d1[i].stage, (uintptr_t)d1[i].pCheckpointMarker};
    return (int)n;
}

static void report_checkpoints(void) {
    const VkCtx *c = vk_ctx();
    Checkpoint at[STAGES];
    uint32_t started = 0, finished = 0;
    if (!c) return;
    const int n = checkpoints(c, at);
    if (n <= 0) rt_log("vk: pass marks: %s", n ? "no vkGetQueueCheckpointDataNV entry point" : "the driver reported no checkpoints");
    if (n < 0) return;
    for (int i = 0; i < n; i++) {
        const uint32_t id = (uint32_t)(at[i].number / 2);
        const int end = at[i].number & 1;
        rt_log("vk: checkpoint of stage %#llx: the %s of mark %u", (unsigned long long)at[i].stage, end ? "end" : "start", id);
        if (at[i].stage == VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT) started = id;
        // the end of the pipe went over the start of a mark: everything up to the mark before it is over
        if (at[i].stage == VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT) finished = id - (id && !end);
    }
    log_marks("VK_NV_device_diagnostic_checkpoints", started, finished);
}

void vk_pass_marks_report(void) {
    uint32_t started, finished;
    if (vk_pass_marks_read(&started, &finished)) log_marks("VK_AMD_buffer_marker", started, finished);
    if (nv_checkpoint) report_checkpoints();
}
