// The walking animation of an actor that travels along a path (actor_walk.c, called by actor_path.c).
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

int  actor_walk_available(void);   // 1 when this build has the site (1.2.1 and 1.4.3)
// He travelled moved metres since the last call and travels at speed m/s now: his legs follow. Once per pad read.
void actor_walk_step(uint64_t actor, const char *name, double moved, double speed);
void actor_walk_end_step(void);    // after the steps of a pad read: who got none goes back to the game's animation
void actor_walk_list(uint64_t controller);   // the site: the controller's list of clips is ready

#ifdef __cplusplus
}
#endif
