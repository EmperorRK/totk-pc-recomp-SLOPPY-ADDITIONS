// How fast frames come (frame_rate.c), how far the game goes with each (frame_step.c), and where Link is (player_actor.c).
#pragma once
#include <stdint.h>

// ---- the limit. All of these follow the settings while the game runs
uint64_t frame_step_cap_ns(void);          // the shortest time from one of the game's frames to the next, with the real-time step
uint64_t frame_bg_period_ns(void);         // the same while the window is not in front (TOTK_BG_FPS), 0 for no such limit; any thread
double frame_step_limit_hz(void);          // pictures per second at most, for the player and the driver; 0 before the start; any thread
void frame_limit_look(void);               // applies changed settings; the presenting thread
double frame_speed(void);                  // how fast the game's time goes: 1, or less or more in slow motion (TOTK_FREECAM_TIME_SCALE)

enum { FRAME_LIMIT_LOW = 30, FRAME_LIMIT_HIGH = 240 };   // frame_step.c has the reason for the high one

// ---- the step and the clocks
void frame_step_init(void);                // after rt_patches_init and before the game starts
void frame_step_present(uint64_t display_ns, int interval);   // a frame will be shown at that time; interval: what the game asked for,
                                                              // in 60ths of a second
int frame_step_realtime(void);             // the step follows the time that passes, not the interval
double frame_step_now_s(void);             // the step in effect
uint64_t frame_step_ticks(void);           // the game's time since the first frame, in 60ths of a second
int64_t frame_step_world_us(void);         // the game's time since a world is there, in microseconds; -1 before

// ---- Link
uint64_t frame_player_actor(void);         // his actor, 0 without a world; the title screen has one too
int frame_step_player_pos(float xyz[3]);   // where he is; 0 without one
