// The performance overlay's numbers (perfmon.c). -1 stands for a number this machine does not give.
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#else
#include "perf_frame.h"
void perfmon_frame(const PerfFrame *f);   // perf.c, every present while the overlay is on
#endif

#define PERF_HISTORY 120   // frames in the overlay's plot

typedef struct {
    // The presents of the last second; the lows are of the last ten, once there are enough of them
    float fps, frame_ms_avg, frame_ms_max, low1_fps, low01_fps;
    float frame_ms[PERF_HISTORY];   // the last frames, newest last, 0 where there was none
    // Per frame over the last half second, on the render thread but for gpu_ms (-1 without GPU timestamps)
    float replay_ms, gpu_ms, pipe_wait_ms, xlate_ms, tex_ms, tex_uploads;
    // The machine, twice a second in mode 2: load in percent, degrees Celsius, watts, MHz and MiB
    char cpu_name[64], gpu_name[96];
    float cpu_total_pct, cpu_game_pct, cpu_temp_c;
    float gpu_pct, gpu_temp_c, gpu_power_w, gpu_clock_mhz;
    float ram_used_mb, ram_total_mb, ram_game_mb, vram_used_mb, vram_total_mb;
} PerfStats;

void perfmon_mode(int mode);              // 0 off (forgets the frames), 1 the frame rate only, 2 everything
// The GPU the game renders on: its name, Vulkan's 8-byte device LUID (NULL: none), PCI bus (-1: unknown), own memory
void perfmon_set_gpu(const char *name, const uint8_t *luid, int pci_bus, float vram_total_mb);
void perfmon_snapshot(PerfStats *out);    // the numbers as they are now, any thread

#ifdef __cplusplus
}
#endif
