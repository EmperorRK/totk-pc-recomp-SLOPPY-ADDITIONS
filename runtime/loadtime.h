// In-game loading screens timed (loadtime.c): one log line per load and a running list in <profile>/loading-screens.txt.
#pragma once
#include <stdint.h>

// Once per presented frame, on the presenting guest thread (frame_rate.c frame_step_present).
void loadtime_frame(void);
// The loading fade is visible, excluding the HUD confirmation period.
int loadtime_active(void);
// The counters a load reports, totals since the start: RomFS files opened and bytes read (romfs.c), host zstd calls,
// bytes out and time (guest_zstd.c).
void romfs_read_totals(uint64_t *files, uint64_t *bytes);
void ov_zstd_totals(uint64_t *calls, uint64_t *out, uint64_t *ns);
