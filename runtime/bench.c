// Player-facing 60-second community benchmark recorder (runtime/bench.h).
// Records game frames vs generated frames, exact 1% / 0.1% lows over the full run via a 0.25 ms
// histogram, frame-time spikes (>= 50.0 ms), shader warm-up activity, and peak VRAM via
// VK_EXT_memory_budget (falling back to VMA allocator usage). Writes a pasteable plain-text report
// `totk-bench-<YYYYMMDD-HHMMSS>.txt` beside totk.exe with no usernames, paths or hardware serials.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "bench.h"
#include "bench_flight.h"
#include "cfg.h"
#include "gfx.h"
#include "host.h"
#include "mods.h"
#include "platform/platform.h"
#include "sysinfo.h"
#include "ui/menu.h"
#include "ui_text.h"
#include "vk.h"

#define BENCH_BINS 2048               // 0.25 ms bins up to 512 ms
#define BENCH_SPIKE_MS 50.0           // matches perf.c TOTK_PERF_SLOW_MS default
#define BENCH_SPIKE_NS 50000000ull
#define BENCH_WARMUP_WAIT_NS 50000000ull
#define BENCH_VRAM_POLL_NS 500000000ull

static volatile int g_active;         // 0 idle, 1 active
static volatile int g_want_start;     // 1: start requested from hotkey/menu
static volatile int g_want_cancel;    // 1: cancel requested while active
static volatile uint32_t g_elapsed_ms;
static volatile uint32_t g_target_ms = 60000;
static volatile uint64_t g_start_ns;  // of the run under way
static volatile uint32_t g_runs;      // finished with a report
static struct { char id[48]; int version; } g_route;   // set before g_want_start; empty for a free run

static struct {
    int running;
    uint64_t start_ns;
    uint64_t target_ns;
    uint64_t last_vram_ns;
    uint64_t game_frames;
    uint64_t gen_frames;
    uint64_t sum_ns;
    uint64_t max_ns;
    uint64_t spikes;
    uint64_t pipe_wait_ns;
    uint64_t xlate_wait_ns;
    uint64_t shader_keys0;
    uint64_t shader_xlated0;
    uint64_t peak_vram_bytes;
    int vram_exact;
    int vram_seen;
    uint32_t hist[BENCH_BINS];
} g_run;

static uint32_t configured_seconds(void) {
    const char *e = getenv("TOTK_BENCH_SECONDS");
    if (e && *e) {
        int s = atoi(e);
        if (s >= 1 && s <= 600) return (uint32_t)s;
    }
    return 60u;
}

static uint64_t configured_auto_frame(void) {
    static int checked;
    static uint64_t auto_frame;
    if (!checked) {
        checked = 1;
        const char *e = getenv("TOTK_BENCH_AUTO");
        if (e && *e) {
            long long v = atoll(e);
            if (v > 0) auto_frame = (uint64_t)v;
        }
    }
    return auto_frame;
}

int bench_is_active(void) {
    return __atomic_load_n(&g_active, __ATOMIC_RELAXED) != 0;
}

float bench_elapsed_s(void) {
    return __atomic_load_n(&g_elapsed_ms, __ATOMIC_RELAXED) / 1000.0f;
}

float bench_target_s(void) {
    return __atomic_load_n(&g_target_ms, __ATOMIC_RELAXED) / 1000.0f;
}

unsigned bench_runs(void) { return __atomic_load_n(&g_runs, __ATOMIC_ACQUIRE); }
void bench_cancel(void) { __atomic_store_n(&g_want_cancel, 1, __ATOMIC_RELEASE); }

double bench_progress(void) {
    uint64_t t0 = __atomic_load_n(&g_start_ns, __ATOMIC_ACQUIRE), now = plat_now_ns();
    uint32_t ms = __atomic_load_n(&g_target_ms, __ATOMIC_RELAXED);
    if (!bench_is_active() || !ms || now <= t0) return 0;
    double t = (double)(now - t0) / 1e6 / ms;
    return t > 1 ? 1 : t;
}

void bench_start_route(const char *route, int version) {
    if (bench_is_active()) return;
    snprintf(g_route.id, sizeof g_route.id, "%s", route);
    g_route.version = version;
    __atomic_store_n(&g_want_start, 1, __ATOMIC_RELEASE);
}

void bench_toggle(void) {
    if (bench_flight_active()) {   // a flight owns the recorder: the same key stops it all
        bench_flight_toggle();
        return;
    }
    if (__atomic_load_n(&g_active, __ATOMIC_ACQUIRE)) {
        __atomic_store_n(&g_want_cancel, 1, __ATOMIC_RELEASE);
    } else {
        g_route.id[0] = 0;
        __atomic_store_n(&g_want_start, 1, __ATOMIC_RELEASE);
    }
}

typedef struct {
    char *buf;
    size_t cap;
    size_t at;
} StrBuf;

static void sb_put(StrBuf *b, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void sb_put(StrBuf *b, const char *fmt, ...) {
    if (b->at + 1 >= b->cap) return;
    va_list ap;
    va_start(ap, fmt);
    int k = vsnprintf(b->buf + b->at, b->cap - b->at, fmt, ap);
    va_end(ap);
    if (k > 0) b->at = b->at + (size_t)k < b->cap ? b->at + (size_t)k : b->cap - 1;
}

// Sanitize a single-line field so it cannot inject newlines into the key: value report.
static void clean_line(const char *src, char *dst, size_t cap) {
    if (!cap) return;
    if (!src) { dst[0] = 0; return; }
    size_t j = 0;
    for (size_t i = 0; src[i] && j + 1 < cap; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == '\r' || c == '\n' || c == '\t') c = ' ';
        if (c >= 0x20 && c != 0x7f) dst[j++] = (char)c;
    }
    while (j > 0 && dst[j - 1] == ' ') j--;
    dst[j] = 0;
}

static void sample_vram(uint64_t now_ns) {
    if (g_run.last_vram_ns && now_ns - g_run.last_vram_ns < BENCH_VRAM_POLL_NS) return;
    g_run.last_vram_ns = now_ns;
    uint64_t used = 0, budget = 0;
    int exact = 0;
    if (vk_mem_vram(&used, &budget, &exact)) {
        g_run.vram_seen = 1;
        if (exact) g_run.vram_exact = 1;
        if (used > g_run.peak_vram_bytes) g_run.peak_vram_bytes = used;
    }
}

static void compute_lows(double *low1_fps, double *low01_fps) {
    *low1_fps = -1.0;
    *low01_fps = -1.0;
    uint64_t total = g_run.game_frames;
    if (total < 10) return;
    uint64_t cut1 = (total + 99) / 100;
    uint64_t cut01 = (total + 999) / 1000;
    uint64_t acc = 0;
    for (int b = BENCH_BINS - 1; b >= 0 && *low1_fps < 0.0; b--) {
        acc += g_run.hist[b];
        double fps = 1000.0 / ((b + 1) * 0.25);
        if (*low01_fps < 0.0 && acc >= cut01) *low01_fps = fps;
        if (acc >= cut1) *low1_fps = fps;
    }
}

static void format_utc_now(char *iso, size_t iso_cap, char *stamp, size_t stamp_cap) {
    time_t t = time(NULL);
    struct tm tm_utc;
#ifdef _WIN32
    gmtime_s(&tm_utc, &t);
#else
    gmtime_r(&t, &tm_utc);
#endif
    strftime(iso, iso_cap, "%Y-%m-%dT%H:%M:%SZ", &tm_utc);
    strftime(stamp, stamp_cap, "%Y%m%d-%H%M%S", &tm_utc);
}

static int has_zgw_active(int *active_mods) {
    int zgw = mods_zgw_on();
    int enabled = 0;
    int n = mods_count();
    for (int i = 0; i < n; i++) {
        const ModInfo *m = mods_at(i);
        if (m && m->enabled) enabled++;
    }
    if (active_mods) *active_mods = enabled;
    return zgw;
}

static void finish_run(uint64_t now_ns) {
    double duration_s = (now_ns > g_run.start_ns) ? (double)(now_ns - g_run.start_ns) / 1e9 : 0.0;
    double avg_fps = (duration_s > 0.0 && g_run.game_frames > 0) ? (double)g_run.game_frames / duration_s : 0.0;
    double shown_fps = (duration_s > 0.0 && g_run.game_frames > 0)
                           ? (double)(g_run.game_frames + g_run.gen_frames) / duration_s
                           : 0.0;
    double avg_ms = g_run.game_frames > 0 ? ((double)g_run.sum_ns / 1e6) / (double)g_run.game_frames : 0.0;
    double max_ms = (double)g_run.max_ns / 1e6;
    double low1_fps = -1.0, low01_fps = -1.0;
    compute_lows(&low1_fps, &low01_fps);

    sample_vram(now_ns + BENCH_VRAM_POLL_NS);

    uint64_t keys1 = 0, xlated1 = 0;
    gfx_shader_counts(&keys1, &xlated1);
    uint64_t shaders_delta = xlated1 >= g_run.shader_xlated0 ? (xlated1 - g_run.shader_xlated0) : 0;
    uint64_t total_shader_wait = g_run.pipe_wait_ns + g_run.xlate_wait_ns;
    int shader_warmup = (shaders_delta > 0 || total_shader_wait >= BENCH_WARMUP_WAIT_NS) ? 1 : 0;

    char iso[32], stamp[32];
    format_utc_now(iso, sizeof iso, stamp, sizeof stamp);

    char os_raw[128] = "", os_clean[128] = "unavailable";
    if (plat_os_version(os_raw, sizeof os_raw) && os_raw[0]) clean_line(os_raw, os_clean, sizeof os_clean);

    char cpu_raw[128] = "", cpu_clean[128] = "unavailable";
    sysinfo_cpu_name(cpu_raw, sizeof cpu_raw);
    if (cpu_raw[0]) clean_line(cpu_raw, cpu_clean, sizeof cpu_clean);
    unsigned threads = plat_cpu_count();

    float ram_used = -1.0f, ram_total = -1.0f, ram_proc = -1.0f;
    plat_mem_info(&ram_used, &ram_total, &ram_proc);

    char gpu_clean[128] = "unavailable";
    char drv_clean[192] = "unavailable";
    uint64_t vram_total_bytes = 0;
    VkCtx *c = vk_ctx();
    if (c) {
        VkPhysicalDeviceDriverProperties dp = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
        VkPhysicalDeviceProperties2 p2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &dp};
        vkGetPhysicalDeviceProperties2(c->phys, &p2);
        clean_line(p2.properties.deviceName, gpu_clean, sizeof gpu_clean);
        char drv_tmp[192];
        snprintf(drv_tmp, sizeof drv_tmp, "%s %s (Vulkan %u.%u.%u)", dp.driverName, dp.driverInfo,
                 VK_API_VERSION_MAJOR(p2.properties.apiVersion), VK_API_VERSION_MINOR(p2.properties.apiVersion),
                 VK_API_VERSION_PATCH(p2.properties.apiVersion));
        clean_line(drv_tmp, drv_clean, sizeof drv_clean);
        for (uint32_t h = 0; h < c->mem_props.memoryHeapCount; h++) {
            if (c->mem_props.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
                vram_total_bytes += c->mem_props.memoryHeaps[h].size;
        }
    }

    int mw = 0, mh = 0;
    gfx_window_monitor_size(&mw, &mh);
    char preset_lbl[96] = "unavailable";
    cfg_recommended_preset(strcmp(gpu_clean, "unavailable") ? gpu_clean : "", mw, mh, preset_lbl, sizeof preset_lbl, 0);
    if (!preset_lbl[0]) snprintf(preset_lbl, sizeof preset_lbl, "unavailable");

    const char *out_res = cfg_value("TOTK_OUTPUT_RES");
    const char *rscale = cfg_value("TOTK_RENDER_SCALE");
    const char *scene_up = cfg_value("TOTK_SCENE_UPSCALER");
    const char *dlss_mode = cfg_value("TOTK_DLSS");
    const char *pres_up = cfg_value("TOTK_UPSCALER");
    const char *fgen = cfg_value("TOTK_FRAME_GEN");
    const char *fps_cap = cfg_value("TOTK_FPS_LIMIT");
    const char *vsync = cfg_value("TOTK_VK_PRESENT");
    char up_desc[64];
    if (scene_up && strcmp(scene_up, "off") != 0)
        snprintf(up_desc, sizeof up_desc, "%s (%s)", scene_up, (dlss_mode && *dlss_mode) ? dlss_mode : "default");
    else
        snprintf(up_desc, sizeof up_desc, "%s", (pres_up && *pres_up) ? pres_up : "off");

    int active_mods = 0;
    int zgw = has_zgw_active(&active_mods);

    char report[4096];
    StrBuf sb = {report, sizeof report, 0};
    sb_put(&sb, "# TotK Recomp Community Performance Report\n");
    sb_put(&sb, "report_format: 1\n");
    sb_put(&sb, "timestamp_utc: %s\n", iso);
    sb_put(&sb, "build: %s\n", rt_port_version);
    sb_put(&sb, "game_version: %d.%d.%d\n", rt_game_version / 100, rt_game_version / 10 % 10, rt_game_version % 10);
    sb_put(&sb, "os: %s\n", os_clean);
    sb_put(&sb, "gpu: %s\n", gpu_clean);
    sb_put(&sb, "driver: %s\n", drv_clean);
    if (threads > 0) sb_put(&sb, "cpu: %s (%u threads)\n", cpu_clean, threads);
    else sb_put(&sb, "cpu: %s\n", cpu_clean);
    if (ram_total > 0.0f) sb_put(&sb, "ram_gb: %.1f\n", ram_total / 1024.0f);
    else sb_put(&sb, "ram_gb: unavailable\n");
    sb_put(&sb, "output_resolution: %s\n", (out_res && *out_res) ? out_res : "unavailable");
    sb_put(&sb, "render_scale: %s\n", (rscale && *rscale) ? rscale : "unavailable");
    sb_put(&sb, "preset: %s\n", preset_lbl);
    sb_put(&sb, "upscaler: %s\n", up_desc);
    sb_put(&sb, "frame_gen: %s\n", (fgen && *fgen) ? fgen : "off");
    sb_put(&sb, "fps_cap: %s\n", (fps_cap && *fps_cap) ? fps_cap : "unavailable");
    sb_put(&sb, "vsync: %s\n", (vsync && *vsync) ? vsync : "unavailable");
    sb_put(&sb, "zgw: %s\n", zgw ? "yes" : "no");
    if (active_mods == 0) sb_put(&sb, "mods: none\n");
    else sb_put(&sb, "mods: %d active%s\n", active_mods, zgw ? " (includes ZGW)" : "");
    if (g_route.id[0]) {
        sb_put(&sb, "route: %s\n", g_route.id);
        sb_put(&sb, "route_version: %d\n", g_route.version);
    }
    sb_put(&sb, "duration_s: %.1f\n", duration_s);
    sb_put(&sb, "game_frames: %llu\n", (unsigned long long)g_run.game_frames);
    sb_put(&sb, "generated_frames: %llu\n", (unsigned long long)g_run.gen_frames);
    sb_put(&sb, "avg_fps: %.1f\n", avg_fps);
    sb_put(&sb, "shown_fps: %.1f\n", shown_fps);
    if (low1_fps > 0.0) sb_put(&sb, "low_1_fps: %.1f\n", low1_fps);
    else sb_put(&sb, "low_1_fps: unavailable\n");
    if (low01_fps > 0.0) sb_put(&sb, "low_01_fps: %.1f\n", low01_fps);
    else sb_put(&sb, "low_01_fps: unavailable\n");
    sb_put(&sb, "avg_frame_ms: %.2f\n", avg_ms);
    sb_put(&sb, "max_frame_ms: %.2f\n", max_ms);
    sb_put(&sb, "spike_threshold_ms: %.1f\n", BENCH_SPIKE_MS);
    sb_put(&sb, "spikes: %llu\n", (unsigned long long)g_run.spikes);
    if (g_run.vram_seen) sb_put(&sb, "peak_vram_mb: %llu\n", (unsigned long long)(g_run.peak_vram_bytes / (1024ull * 1024ull)));
    else sb_put(&sb, "peak_vram_mb: unavailable\n");
    if (vram_total_bytes > 0) sb_put(&sb, "vram_total_mb: %llu\n", (unsigned long long)(vram_total_bytes / (1024ull * 1024ull)));
    else sb_put(&sb, "vram_total_mb: unavailable\n");
    sb_put(&sb, "vram_source: %s\n", !g_run.vram_seen ? "unavailable" : (g_run.vram_exact ? "vk_memory_budget" : "vma_allocator"));
    sb_put(&sb, "shader_warmup: %s\n", shader_warmup ? "yes" : "no");
    sb_put(&sb, "shaders_translated: %llu\n", (unsigned long long)shaders_delta);
    sb_put(&sb, "shader_wait_ms: %.1f\n", (double)total_shader_wait / 1e6);

    char exe_dir[1024];
    int wrote = 0;
    char out_path[1200] = "";
    if (plat_exe_path(exe_dir, sizeof exe_dir)) {
        char *sep = plat_last_sep(exe_dir);
        if (sep) *sep = 0;
        for (int attempt = 0; attempt < 100; attempt++) {
            if (attempt == 0)
                snprintf(out_path, sizeof out_path, "%s/totk-bench-%s.txt", exe_dir, stamp);
            else
                snprintf(out_path, sizeof out_path, "%s/totk-bench-%s-%d.txt", exe_dir, stamp, attempt + 1);
            if (!plat_file_exists(out_path)) {
                wrote = plat_file_write_atomic(out_path, report, sb.at);
                break;
            }
        }
    }
    if (wrote) {
        rt_log("bench: saved %.1f s run (%llu game frames, avg %.1f fps, 1%% low %.1f fps, spikes %llu, warmup %s) to %s",
               duration_s, (unsigned long long)g_run.game_frames, avg_fps, low1_fps > 0 ? low1_fps : 0.0,
               (unsigned long long)g_run.spikes, shader_warmup ? "yes" : "no", out_path);
        menu_toast(shader_warmup ? UI_BENCH_TOAST_DONE_WARMUP : UI_BENCH_TOAST_DONE, 5000);
    } else {
        rt_log("bench: failed to write benchmark report (%s)", out_path[0] ? out_path : "exe path unavailable");
        menu_toast(UI_BENCH_TOAST_FAIL, 5000);
    }

    g_run.running = 0;
    __atomic_store_n(&g_elapsed_ms, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&g_active, 0, __ATOMIC_RELEASE);
    __atomic_add_fetch(&g_runs, 1, __ATOMIC_RELEASE);
}

void bench_frame(uint64_t frame, uint64_t now_ns, uint64_t interval_ns, const uint64_t *wait_ns) {
    uint64_t auto_f = configured_auto_frame();
    if (auto_f && frame == auto_f && !g_run.running) {
        g_route.id[0] = 0;
        __atomic_store_n(&g_want_start, 1, __ATOMIC_RELEASE);
    }

    if (__atomic_load_n(&g_want_cancel, __ATOMIC_ACQUIRE)) {
        __atomic_store_n(&g_want_cancel, 0, __ATOMIC_RELAXED);
        if (g_run.running) {
            g_run.running = 0;
            __atomic_store_n(&g_elapsed_ms, 0, __ATOMIC_RELAXED);
            __atomic_store_n(&g_active, 0, __ATOMIC_RELEASE);
            rt_log("bench: cancelled");
            if (!g_route.id[0]) menu_toast(UI_BENCH_TOAST_CANCELLED, 3000);
        }
        return;
    }

    if (__atomic_load_n(&g_want_start, __ATOMIC_ACQUIRE)) {
        __atomic_store_n(&g_want_start, 0, __ATOMIC_RELAXED);
        if (!g_run.running) {
            memset(&g_run, 0, sizeof g_run);
            uint32_t secs = configured_seconds();
            g_run.running = 1;
            g_run.start_ns = now_ns;
            g_run.target_ns = (uint64_t)secs * 1000000000ull;
            gfx_shader_counts(&g_run.shader_keys0, &g_run.shader_xlated0);
            sample_vram(now_ns);
            __atomic_store_n(&g_target_ms, secs * 1000u, __ATOMIC_RELAXED);
            __atomic_store_n(&g_elapsed_ms, 0, __ATOMIC_RELAXED);
            __atomic_store_n(&g_start_ns, plat_now_ns(), __ATOMIC_RELEASE);
            __atomic_store_n(&g_active, 1, __ATOMIC_RELEASE);
            rt_log("bench: started %u s run%s%s", secs, g_route.id[0] ? ", flight " : "", g_route.id);
            if (!g_route.id[0]) menu_toast(UI_BENCH_TOAST_START, 4000);
            return;   // first present marks t0; intervals accumulate from the next present
        }
    }

    if (!g_run.running) return;

    if (interval_ns > 0) {
        g_run.game_frames++;
        if (gfx_frame_gen_live()) g_run.gen_frames++;
        g_run.sum_ns += interval_ns;
        if (interval_ns > g_run.max_ns) g_run.max_ns = interval_ns;
        if (interval_ns >= BENCH_SPIKE_NS) g_run.spikes++;
        uint64_t bin = interval_ns / 250000ull;
        if (bin >= BENCH_BINS) bin = BENCH_BINS - 1;
        g_run.hist[bin]++;
    }
    if (wait_ns) {
        g_run.pipe_wait_ns += wait_ns[PERF_PIPE];
        g_run.xlate_wait_ns += wait_ns[PERF_XLATE];
    }
    sample_vram(now_ns);

    uint64_t elapsed = now_ns > g_run.start_ns ? (now_ns - g_run.start_ns) : 0;
    __atomic_store_n(&g_elapsed_ms, (uint32_t)(elapsed / 1000000ull), __ATOMIC_RELAXED);
    if (elapsed >= g_run.target_ns) {
        finish_run(now_ns);
    }
}
