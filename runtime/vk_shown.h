// When pictures reach the screen: the spacing of the two pictures of a generated pair, and the numbers the log gives
// about even motion. vk_presenter.c reports what happens; nothing here talks to the GPU.
#pragma once
#include <stdint.h>

// Lengths of time in ms, as many as come, in bins of 0.05 ms (the last one also holds what is longer).
#define SERIES_BINS 2000
#define SERIES_BIN_MS 0.05
typedef struct {
    uint32_t bin[SERIES_BINS];
    uint64_t n;
    double sum, squares, most;
} Series;
void series_add(Series *s, double ms);
double series_mean(const Series *s);
double series_spread(const Series *s);   // the standard deviation
double series_high(const Series *s);     // 99 % are no longer

// Frame generation: a generated picture and the game's own come off the GPU within a millisecond of each other, so the
// second one is held back by half the time between generated pictures, smoothed.
typedef struct { uint64_t last; double apart; } PairPace;   // ns; last 0: no pair right before
uint64_t pair_second_at(PairPace *p, uint64_t now);         // the first is shown now; 0: show the second at once

// Pictures shown while frame generation is on, in the world only: a summary line every 2400 and one over the run.
enum { SHOWN_ALONE, SHOWN_GENERATED, SHOWN_SECOND };   // the game's frame alone; a generated one; the game's after it
void shown_picture(int kind, uint64_t now);
void shown_pair_waited(double gpu_ms, double late_ms);   // for the GPU before the pair; the second past its time
void shown_log_run(void);

// The way of each frame to the screen (TOTK_TRACE=perf: a line for 120 frames, =present: a line for each). A frame is
// on the screen once it was handed to the window system and the GPU drew it, whichever comes last. Motion is even when
// the frames follow each other as evenly as the time steps the game moved the world by.
typedef struct {
    uint64_t frame, slot;       // the game's count; when it should be shown, 0: at once
    uint64_t called;            // the game's present call
    uint64_t queued, ready;     // its picture was given to the GPU; the wait for the GPU was over
    uint64_t handed, drawn;     // given to the window system; finished by the GPU. 0: not yet
    double step;                // seconds the game moved the world by for this frame
} FrameWay;
int way_wanted(void);
uint64_t way_open(const FrameWay *w);    // the present thread: a new frame, handed and drawn still open; its number
void way_handed(uint64_t number, uint64_t queued, uint64_t ready, uint64_t now);
void way_drawn(void *number);            // the completion thread
