// Where the time goes (perf.c, prof_win.c): the lines of TOTK_TRACE=perf, the overlay, the flight recorder and the profile.
#pragma once
#include <stdint.h>

// ---- waits and work of the thread that draws, in kinds
enum {
    PERF_PACE,      // for a frame's turn
    PERF_FENCE,     // for the graphics card
    PERF_DRAIN,     // for the thread that replays
    PERF_PIPE,      // for a pipeline
    PERF_XLATE,     // for a shader
    PERF_TEX,       // textures on their way to the card, all of it
    PERF_ASTC,      // of that, the decoding of ASTC
    PERF_N
};
uint64_t perf_begin(void);
void perf_end(int kind, uint64_t since);     // since: what perf_begin returned. Counts on the drawing thread only
void perf_replay(uint64_t since);            // a replay, with the waits in it; on any thread
void perf_replay_thread(void);               // this thread replays for the one that draws, so its waits count too
void perf_gpu_wait(uint64_t since);          // for a fence, on any thread; on the one that draws also a PERF_FENCE

// ---- things that happened, counted per frame
enum {
    PERF_CNT_PIPE_ASYNC,      // a pipeline built in the background is there
    PERF_CNT_PIPE_SKIP,       // a draw left out, as its pipeline is not there yet
    PERF_CNT_TEX_UP,          // a texture uploaded for the first time
    PERF_CNT_TEX_REUP,        // and again, after the game wrote to it
    PERF_CNT_SHADER_SKIP,     // a draw left out, as its shader is being translated
    PERF_CNT_PIPE_WAIT,       // a draw that waited for its pipeline and got it
    PERF_CNT_ONESHOT_WAIT,    // a draw that waited, since its target is not drawn to every frame (vk_exec_draw.c prepare_draw)
    // For the flight recorder only
    PERF_CNT_PIPE_BUILT,      // a pipeline built, on any thread
    PERF_CNT_TEX_NEW,         // a texture's image made
    PERF_CNT_TEX_ALIAS,       // one at an address where another kind of image begins
    PERF_CNT_WB,              // an image written back to the game's memory
    PERF_CNT_WB_SKIP,         // or not, as the game had written there since (vk_texture.c)
    PERF_CNT_N
};
void perf_count(int what);
void perf_present(uint64_t frame);           // a frame is done
void perf_summary_flush(void);               // the summary so far, at the end of the run; meanwhile there is one every minute
void gfx_exit_log(void);                     // what the renderer adds to it

// ---- the graphics card
typedef struct {
    int have_gpu, have_vram, vram_exact;        // what is known at all
    uint64_t gpu_ns, gpu_parts, gpu_missed;     // time it worked since the last call, parts of submissions timed, and not timed
    uint64_t vram_used, vram_budget;
    int have_idle;                              // the rest is known: its clock can be compared with ours
    uint64_t idle_ns, starved_ns, queued_ns;    // time without work; of that, with nothing submitted; from a submission to its start
    uint64_t idle_gaps, max_gap_ns;             // pauses of more than half a millisecond, and the longest
} PerfGpu;
extern void (*perf_gpu_stats)(PerfGpu *out);    // the renderer's, if it can tell
int perf_gpu_timing(void);                      // someone wants the card's times
void perf_gpu_busy(uint64_t ns);                // it worked for so long; any thread
uint64_t perf_gpu_busy_total(void);

// ---- threads
void perf_main_thread(void);                 // this is the game's main thread
// Each frame depends on this thread, so on a processor with two kinds of cores it should get a fast one (main.c, TOTK_PCORE)
enum { PCORE_MAIN, PCORE_RENDER, PCORE_REPLAY, PCORE_RECORDER, PCORE_PRESENT, PCORE_N };
void perf_core_thread(int role);

// ---- the overlay (perfmon.c), and the profiler (TOTK_PROFILE)
void perf_set_overlay(int mode);             // 0 off, 1 frames per second, 2 all
void prof_start(void);
void prof_write(void);                       // before the program ends in a way that skips atexit; more than once does no harm

// ---- two variants in one run
// TOTK_AB=<seconds> cuts the game's time into spans of that length, A B B A and so on, or B A A B with TOTK_AB_ORDER=baab. A route is
// heavy in the same spans each time, so only two runs, one in each order, make a fair comparison (tools/ab_summary.py).
int rt_ab(void);                             // 1 in a B span
int rt_knob(const char *name, const char *otherwise);   // the setting TOTK_<name>: 0, 1, or 2 for "ab". Reads it at each call
#define RT_KNOB_ON(knob) ((knob) == 2 ? rt_ab() : (knob))
int rt_kwork(void);                          // the knob TOTK_KWORK
