// Actors that travel along a path (actor_path.c): the Camera paths page's last group.
#pragma once
#include "freecam_path.h"

struct Cpu;
#ifdef __cplusplus
extern "C" {
#endif

enum { ACTOR_PATHS = 8 };
enum { ACTOR_PATH_SPAWNED, ACTOR_PATH_LINK, ACTOR_PATH_CENTRE };   // whom: the last spawned actor, Link, the one in the picture's middle

int  actor_path_supported(void);
// The camera path as it is now becomes that actor's, in place of one it had. The next pad read does it and tells the
// player with a toast. ground: he keeps to the floor below the path. walk: his legs go with it (actor_walk.c).
void actor_path_give(int whom, int ground, int walk);
void actor_path_forget(void);                    // no actor has a path any more
int  actor_path_count(char *names, size_t cap);  // how many have one, with their names
void actor_path_play(int on);                    // on their own; they also run whenever the camera path plays
int  actor_path_playing(void);
int  actor_path_running(void);                   // 1 while an actor travels, on his own or with the camera path
void actor_path_guest(struct Cpu *c);            // once per pad read (ov_input.c npad_states)

int  freecam_path_sequence(FcKey keys[FCP_MAX_KEYS], FcPlan *plan);   // freecam_seq.inc: a copy of the camera path; its keys

#ifdef __cplusplus
}
#endif
