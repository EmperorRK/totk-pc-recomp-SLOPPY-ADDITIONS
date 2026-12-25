// The performance overlay's numbers (perfmon.h). The render thread keeps the frames of the last ten seconds, the menu
// thread asks for a summary of them, and in mode 2 a thread of its own reads the machine's sensors twice a second, as
// a reading can take milliseconds.
#include "perfmon.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "frame_stats.h"
#include "gpu_sensors.h"
#include "platform/platform.h"
#include "sysinfo.h"

#define SECOND 1000000000ull
enum { KEEP = 4096, LOWS_FROM = 100 };   // frames kept (ten seconds at 400 fps), and needed before a low says anything

typedef struct { uint64_t at, ns; } Shown;

static PlatMutex lock = PLAT_MUTEX_INIT;   // everything below
static PlatCond wake = PLAT_COND_INIT;     // the sensor thread: the mode changed

static Shown frames[KEEP];
static uint64_t newest, oldest;            // frames[oldest % KEEP] up to, not including, frames[newest % KEEP]
static FrameBins bins;                     // of exactly those

static struct {                            // since the last half-second summary
    uint64_t begun, frames, gpu_busy;      // gpu_busy: the running total when it began
    PerfSums of;
} half;

static struct { char name[96]; uint8_t luid[8]; int has_luid, pci_bus; float vram_mb; } gpu = {.pci_bus = -1, .vram_mb = -1};
static PerfStats stats;
static int sensors_wanted, sensors_run;

// ---- frames
static void forget_until(uint64_t limit) {
    for (; oldest < newest && (newest - oldest == KEEP || frames[oldest % KEEP].at < limit); oldest++)
        frame_bins_drop(&bins, frames[oldest % KEEP].ns);
}

void perfmon_frame(const PerfFrame *f) {
    plat_mutex_lock(&lock);
    if (f->interval) {
        forget_until(f->now > 10 * SECOND ? f->now - 10 * SECOND : 0);
        frames[newest++ % KEEP] = (Shown){f->now, f->interval};
        frame_bins_add(&bins, f->interval);
    }
    half.frames++;
    half.of.replay += f->of.replay;
    for (int i = 0; i < PERF_N; i++) half.of.wait[i] += f->of.wait[i];
    half.of.count[PERF_CNT_TEX_UP] += f->of.count[PERF_CNT_TEX_UP];
    plat_mutex_unlock(&lock);
}

static float ms(uint64_t ns) { return (float)((double)ns / 1e6); }

static void last_second(uint64_t now) {
    uint64_t time = 0, longest = 0, n = 0;
    memset(stats.frame_ms, 0, sizeof stats.frame_ms);
    for (uint64_t i = newest; i-- > oldest;) {
        const Shown *s = &frames[i % KEEP];
        uint64_t back = newest - 1 - i;
        int recent = now < s->at || now - s->at <= SECOND;
        if (back >= PERF_HISTORY && !recent) break;
        if (back < PERF_HISTORY) stats.frame_ms[PERF_HISTORY - 1 - back] = ms(s->ns);
        if (!recent) continue;
        n++, time += s->ns;
        if (s->ns > longest) longest = s->ns;
    }
    stats.fps = time ? (float)((double)n * 1e9 / (double)time) : 0;
    stats.frame_ms_avg = n ? ms(time) / (float)n : 0;
    stats.frame_ms_max = ms(longest);
}

static float low_fps(unsigned share) {
    return bins.all < LOWS_FROM ? -1 : (float)(1e9 / (double)frame_bins_low(&bins, share));
}

static void last_half(uint64_t now) {
    if (now - half.begun < SECOND / 2) return;
    uint64_t busy = perf_gpu_busy_total();
    stats.low1_fps = low_fps(100), stats.low01_fps = low_fps(1000);
    if (half.begun && half.frames) {
        float n = (float)half.frames;
        stats.replay_ms = ms(half.of.replay) / n;
        stats.pipe_wait_ms = ms(half.of.wait[PERF_PIPE]) / n;
        stats.xlate_ms = ms(half.of.wait[PERF_XLATE]) / n;
        stats.tex_ms = ms(half.of.wait[PERF_TEX]) / n;
        stats.tex_uploads = (float)half.of.count[PERF_CNT_TEX_UP] / n;
        stats.gpu_ms = busy > half.gpu_busy ? ms(busy - half.gpu_busy) / n : -1;
    }
    memset(&half, 0, sizeof half);
    half.begun = now, half.gpu_busy = busy;
}

void perfmon_snapshot(PerfStats *out) {
    uint64_t now = plat_now_ns();
    plat_mutex_lock(&lock);
    last_second(now);
    last_half(now);
    *out = stats;
    plat_mutex_unlock(&lock);
}

// ---- the machine
static void machine_unknown(PerfStats *s) {
    float *all[] = {&s->cpu_total_pct, &s->cpu_game_pct, &s->cpu_temp_c, &s->gpu_pct, &s->gpu_temp_c, &s->gpu_power_w,
                    &s->gpu_clock_mhz, &s->ram_used_mb, &s->ram_total_mb, &s->ram_game_mb, &s->vram_used_mb, &s->vram_total_mb};
    for (size_t i = 0; i < sizeof all / sizeof *all; i++) *all[i] = -1;
}

// The system's own GPU numbers come first; the maker's library fills in what they leave open and knows the rest
static void machine_read(PerfStats *s, PlatLoad *load, float vram_mb) {
    GpuSensors g;
    machine_unknown(s);
    plat_cpu_load(load, &s->cpu_total_pct, &s->cpu_game_pct, &s->cpu_temp_c);
    plat_mem_info(&s->ram_used_mb, &s->ram_total_mb, &s->ram_game_mb);
    plat_gpu_load(load, &s->gpu_pct, &s->vram_used_mb);
    gpu_sensors_read(&g);
    if (s->gpu_pct < 0) s->gpu_pct = g.load_pct;
    if (s->vram_used_mb < 0) s->vram_used_mb = g.vram_used_mb;
    s->vram_total_mb = g.vram_total_mb >= 0 ? g.vram_total_mb : vram_mb;
    s->gpu_temp_c = g.temp_c, s->gpu_power_w = g.power_w, s->gpu_clock_mhz = g.clock_mhz;
}

static void sensor_thread(void *arg) {
    (void)arg;
    plat_mutex_lock(&lock);
    typeof(gpu) card = gpu;
    plat_mutex_unlock(&lock);
    PerfStats mine = {0};
    snprintf(mine.gpu_name, sizeof mine.gpu_name, "%s", card.name);
    sysinfo_cpu_name(mine.cpu_name, sizeof mine.cpu_name);
    gpu_sensors_open(card.name, card.pci_bus);
    PlatLoad *load = plat_load_open(card.has_luid ? card.luid : NULL, card.pci_bus);
    plat_mutex_lock(&lock);
    while (sensors_wanted) {
        plat_mutex_unlock(&lock);
        machine_read(&mine, load, card.vram_mb);
        plat_mutex_lock(&lock);
        // The names and everything after them are the machine's; what comes before belongs to the frames
        memcpy(stats.cpu_name, mine.cpu_name, sizeof stats - offsetof(PerfStats, cpu_name));
        if (sensors_wanted) plat_cond_wait_ns(&wake, &lock, SECOND / 2);
    }
    sensors_run = 0;
    plat_mutex_unlock(&lock);
    plat_load_close(load);
}

void perfmon_set_gpu(const char *name, const uint8_t *luid, int pci_bus, float vram_total_mb) {
    plat_mutex_lock(&lock);
    snprintf(gpu.name, sizeof gpu.name, "%s", name ? name : "");
    if ((gpu.has_luid = luid != NULL)) memcpy(gpu.luid, luid, sizeof gpu.luid);
    gpu.pci_bus = pci_bus, gpu.vram_mb = vram_total_mb > 0 ? vram_total_mb : -1;
    plat_mutex_unlock(&lock);
}

void perfmon_mode(int mode) {
    perf_set_overlay(mode);
    plat_mutex_lock(&lock);
    sensors_wanted = mode == 2;
    plat_cond_signal(&wake);
    if (sensors_wanted && !sensors_run) {
        machine_unknown(&stats);
        sensors_run = plat_thread_spawn(sensor_thread, NULL, "perfmon", 0);
        if (!sensors_run) rt_log("perfmon: failed to start hardware telemetry thread");
    }
    if (!mode) {
        newest = oldest = 0;
        memset(&bins, 0, sizeof bins);
        memset(&half, 0, sizeof half);
    }
    plat_mutex_unlock(&lock);
}
