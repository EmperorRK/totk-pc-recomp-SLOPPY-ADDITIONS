// Pictures of presented frames for tools and tests (the player's own screenshots are in screenshot.c)
#pragma once
#include "gfx.h"

void shot_save(const tex_t *t, const char *path);      // --shot: the picture as it is; fatal if it cannot be had
void shots_presented(const tex_t *t, uint64_t n);      // TOTK_SHOTS: saves the n-th present if it is one of the series

// The series, as text: "<first>-<last>:<step>" counts presents, "w<first>-<last>:<step>" seconds of the world clock
typedef struct { int by_clock; uint64_t first, last, step, next; } ShotSeries;   // step 0: none. The clock in microseconds
ShotSeries shot_series(const char *text, const char **wrong);
int shot_due(ShotSeries *s, uint64_t n, int64_t clock_us);
void shot_shrink(const uint8_t *in, uint32_t w, uint32_t h, uint8_t *out, uint32_t to_w, uint32_t to_h);   // RGBA, by averages
