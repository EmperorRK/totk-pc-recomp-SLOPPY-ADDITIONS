// What frame generation costs, for the log: the GPU's time for each of its steps and the replay's time to record them.
// vk_fg.h has vk_fg_mark and vk_fg_cpu, which bring the numbers. One thread at a time.
#pragma once
void fg_times_frame(void);      // the frame is over
void fg_times_log(int whole);   // the frames since the last log (0), or all of the run (1)
void fg_times_release(void);
