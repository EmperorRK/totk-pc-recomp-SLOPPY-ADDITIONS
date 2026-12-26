// See fg_times.h.
#include "fg_times.h"

#include <string.h>

#include "cfg.h"
#include "host.h"
#include "vk.h"
#include "vk_fg.h"
#include "vk_rec.h"

enum { STEPS = FG_T_N / 2, FRAMES = 8 };   // so many frames later the GPU has long written a frame's times
static const char *const STEP[STEPS] = {"motion", "AMD's preparation", "picture before the HUD", "optical flow and the frame"};

// The recording times by length, in steps of 20 microseconds; the last one takes all that is longer
enum { WIDTH_US = 20, BINS = 1000 };
typedef struct {
    double gpu_ms[STEPS];
    uint64_t gpu_frames, frames;
    uint32_t longest_us, bin[BINS];
} Sum;
static Sum sums[2];                        // since the last log; of the run

static struct {
    VkQueryPool pool;
    int tried;
    uint32_t frame, marked[FRAMES];        // which marks each frame made
    uint64_t cpu_ns;
} t;

static int ready(void) {
    if (!t.tried) {                        // TOTK_FG_TIMES=0: none
        t.tried = 1;
        const VkQueryPoolCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_TIMESTAMP, .queryCount = FRAMES * FG_T_N};
        if (rt_knob("FG_TIMES", "1") && vkCreateQueryPool(vk_ctx()->device, &ci, NULL, &t.pool) != VK_SUCCESS) t.pool = VK_NULL_HANDLE;
    }
    return t.pool != VK_NULL_HANDLE;
}

static void read_frame(void) {
    uint64_t at[FG_T_N];
    if (t.marked[t.frame] != (1u << FG_T_N) - 1 ||
        vkGetQueryPoolResults(vk_ctx()->device, t.pool, t.frame * FG_T_N, FG_T_N, sizeof at, at, sizeof *at, VK_QUERY_RESULT_64_BIT) != VK_SUCCESS)
        return;
    for (int k = 0; k < 2; k++) {
        for (int i = 0; i < STEPS; i++) sums[k].gpu_ms[i] += (double)(at[2 * i + 1] - at[2 * i]) * vk_ctx()->props.limits.timestampPeriod / 1e6;
        sums[k].gpu_frames++;
    }
}

void vk_fg_mark(VkCommandBuffer cb, int which) {
    if (!ready()) return;
    if (which == FG_T_MV0) {
        t.frame = (t.frame + 1) % FRAMES;
        read_frame();
        t.marked[t.frame] = 0;
        vkCmdResetQueryPool(cb, t.pool, t.frame * FG_T_N, FG_T_N);
    }
    vkCmdWriteTimestamp2(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, t.pool, t.frame * FG_T_N + (uint32_t)which);
    t.marked[t.frame] |= 1u << which;
}

void vk_fg_cpu(uint64_t ns) { t.cpu_ns += ns; }

void fg_times_frame(void) {
    if (!t.cpu_ns) return;
    const uint32_t us = (uint32_t)(t.cpu_ns / 1000), bin = us / WIDTH_US;
    for (int k = 0; k < 2; k++) {
        sums[k].bin[bin < BINS ? bin : BINS - 1]++, sums[k].frames++;
        if (us > sums[k].longest_us) sums[k].longest_us = us;
    }
    t.cpu_ns = 0;
}

static double within(const Sum *s, double share) {   // so many of the frames took at most this long, ms
    uint64_t n = 0;
    int i = 0;
    while (i < BINS - 1 && (double)(n += s->bin[i]) < share * (double)s->frames) i++;
    return i == BINS - 1 ? s->longest_us / 1e3 : (i + 1) * WIDTH_US / 1e3;
}

void fg_times_log(int whole) {
    Sum *s = &sums[!!whole];
    const char *of = whole ? "the run" : "the last frames";
    if (s->gpu_frames)
        rt_log("fg: GPU times over %s: %s %.3f ms, %s %.3f ms, %s %.3f ms, %s %.3f ms (%llu frames)", of, STEP[0], s->gpu_ms[0] / (double)s->gpu_frames,
               STEP[1], s->gpu_ms[1] / (double)s->gpu_frames, STEP[2], s->gpu_ms[2] / (double)s->gpu_frames, STEP[3],
               s->gpu_ms[3] / (double)s->gpu_frames, (unsigned long long)s->gpu_frames);
    if (s->frames)
        rt_log("fg: recording it over %s: half of the frames within %.2f ms, 99 of 100 within %.2f ms, the longest %.2f ms (%llu frames)", of,
               within(s, 0.5), within(s, 0.99), s->longest_us / 1e3, (unsigned long long)s->frames);
    if (!whole) memset(s, 0, sizeof *s);
}

void fg_times_release(void) {
    if (t.pool) vkDestroyQueryPool(vk_ctx()->device, t.pool, NULL);
    memset(&t, 0, sizeof t);
}
