// Problem reports (runtime/problem_report.c): Ctrl+F8 or the Advanced tab's button saves one zip in reports/ beside
// totk.exe with what a developer needs to see a bug: the last seconds as a video (when the problem recorder,
// TOTK_PROBLEM_REC, is on), a full-size screenshot, the frame times and controller input of the last seconds, the log,
// the settings and the machine, with the Windows user and computer names taken out.
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// The video frames: at most this size (the picture's aspect ratio kept), PROBLEM_VID_FPS a second.
#define PROBLEM_VID_MAX_W 854
#define PROBLEM_VID_MAX_H 480
#define PROBLEM_VID_FPS 15
#define PROBLEM_VID_SLOTS 6   // gfx_present.c's ring of frames waiting for the encoder

// Ctrl+F8 or the menu (from_menu: the menu closes first, so the screenshot shows the game). Any thread.
void problem_report_request(int from_menu);
int problem_report_busy(void);                         // a report is being written
void problem_report_folder(char *out, size_t cap);     // reports/ beside totk.exe

// gfx_present.c, present thread. problem_rec_due: 1 when the recorder wants this present as its next frame.
int problem_rec_due(uint64_t now_ns);
int problem_rec_active(void);                          // 1 when TOTK_PROBLEM_REC is on; any thread
int problem_report_shot_wanted(void);                  // the report waits for a full-size screenshot of this present
void problem_report_shot(uint8_t *rgba, int w, int h); // takes the malloc'd RGBA (NULL: none); any thread
// gfx_present.c's ring of recorded frames, read by the encoder thread. vk_recvid_newest: the newest complete sequence
// number (0 none). vk_recvid_read: 1 when frame seq is still in the ring, written as sRGB RGBA into rgba
// (PROBLEM_VID_MAX_W x PROBLEM_VID_MAX_H x 4 bytes), with its size, present time and game frame.
uint32_t vk_recvid_newest(void);
int vk_recvid_read(uint32_t seq, uint8_t *rgba, int *w, int *h, uint64_t *t_ns, uint64_t *frame);

// snd_out.c, render thread: interleaved float32 output frames (2 or 6 channels) when problem_rec_active() is 1.
void problem_report_audio(const float *samples, int frames, int channels, int sample_rate, uint64_t now_ns);

// perf.c perf_present, once per game frame on the render thread (as bench_frame).
void problem_report_frame(uint64_t frame, uint64_t now_ns, uint64_t interval_ns, const uint64_t *wait_ns);
// input.c, every input poll with the merged buttons and sticks the game gets.
void problem_report_input(uint64_t buttons, const int32_t sl[2], const int32_t sr[2]);

#ifdef __cplusplus
}
#endif
