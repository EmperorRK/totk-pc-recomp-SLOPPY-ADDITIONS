// The flight recorder (TOTK_FLIGHT=1, flight.c): the last frames' times and counts with a small picture of each, saved
// when F8 is pressed, after a slow frame, at chosen frames, and when the game crashes.
#pragma once
#include <stdint.h>

#include "perf_frame.h"

extern int flight_on;                     // set by flight_init, before the first present
void flight_init(void);
void flight_frame(const PerfFrame *f);    // perf.c, every present while it is on; the render thread
// The crash reporter: writes the frames without their pictures. Takes no lock, allocates nothing, calls no printf.
// Returns the folder, NULL when the recorder is off or nothing could be written.
const char *flight_crash(void);
// The game ends as it should: removes the file kept open for a crash. A run that was killed leaves it behind, empty.
void flight_end(void);

// ---- the pictures (gfx_present.c): the present thread scales each frame into a ring in memory the CPU can read
enum { FLIGHT_THUMB_W = 320, FLIGHT_THUMB_H = 180 };
void vk_thumbs_enable(int n);             // n pictures, before the first present
void vk_thumbs_frame(uint64_t frame);     // the frame the next vk_present_image shows
// The picture of a frame as RGBA; 0 when the ring does not have it (not finished yet, or written over). Any thread;
// holds the present lock for about 20 us.
int vk_thumbs_read(uint64_t frame, uint8_t *rgba);
