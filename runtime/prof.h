// The threads every frame goes through, and the sampling profiler (prof_win.c; other systems have none).
#pragma once
#include <stdint.h>

// Thread ids, 0 until known; perf.c sets them.
extern volatile uint32_t prof_main_tid;     // the game's main thread
extern volatile uint32_t prof_render_tid;   // presents the frames
extern volatile uint32_t prof_replay_tid;   // replays the game's commands for the render thread, when that is its own thread

int prof_sampler_start(void);    // 1 when TOTK_PROFILE asks for a profile and sampling runs
void prof_sampler_write(void);   // stops sampling and writes the profile; later calls do nothing
void prof_sampler_frame(uint64_t frame, uint64_t now, uint64_t interval);   // every present; interval 0 on the first
