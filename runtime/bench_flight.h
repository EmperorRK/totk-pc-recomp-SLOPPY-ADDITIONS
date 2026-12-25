// Benchmark flights (bench_flight.c): the same camera flight over the same place at the same hour and weather, every time.
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct Cpu;
int bench_flight_supported(void);         // 1 where the free camera, the clock and the teleport work (1.2.1, 1.4.3)
int bench_flight_active(void);            // from the start until Link is back where he was; any thread
int bench_flight_toggle(void);            // starts TOTK_BENCH_FLIGHT, or stops the one under way; 0 when it cannot start
void bench_flight_status(char *out, size_t cap);   // "Kakariko 2/3, 12/60 s" for the menu, empty when idle
void bench_flight_guest(struct Cpu *c);   // once per game pad read (ov_input.c npad_states)
// The camera's pose now, in freecam.c's terms (yaw and pitch in radians, 0 fov the game's own); 0 when it is the player's
int bench_flight_pose(double pos[3], double *yaw, double *pitch);

#ifdef __cplusplus
}
#endif
