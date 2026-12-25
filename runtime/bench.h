// Player-facing 60-second community benchmark recorder (runtime/bench.c).
// Triggered by Ctrl+F11 or the Screen tab's "Run 60 s benchmark" row. Zero sampling while idle:
// perf_present() checks one relaxed atomic flag. Writes a privacy-safe plain-text report
// `totk-bench-<YYYYMMDD-HHMMSS>.txt` beside totk.exe without overwriting earlier runs.
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// 1 while a benchmark recording is in progress (any thread).
int bench_is_active(void);

// Start a new benchmark run (default 60 s, or TOTK_BENCH_SECONDS for testing), or cancel an active run.
// Safe to call from the window thread (Ctrl+F11) or the present thread (F1 menu).
void bench_toggle(void);

// The same for a benchmark flight (bench_flight.c): the report names the flight and its version, and no toast asks the
// player to stand still. bench_cancel stops a run; bench_runs counts the runs that finished with a report.
void bench_start_route(const char *route, int version);
void bench_cancel(void);
unsigned bench_runs(void);
double bench_progress(void);   // 0..1 of the run's time now, any thread

// Elapsed and target duration in seconds while active (0 when idle).
float bench_elapsed_s(void);
float bench_target_s(void);

// Called once per game present from perf_present() (render thread).
// Idle fast-path is a single relaxed atomic load.
void bench_frame(uint64_t frame, uint64_t now_ns, uint64_t interval_ns, const uint64_t *wait_ns);

#ifdef __cplusplus
}
#endif
