// Where every player's Link is, and moving this game's (coop_places.c). The kinds of place: coop_player.h.
#pragma once
#include <stddef.h>
#include <stdint.h>
typedef struct Cpu Cpu;

void coop_places_line(const char *line);   // the network: "f <player> <ground> <map> <x y z>"; the map and the
                                           // place where he went into it only without a ground, each only when it is known
size_t coop_places_say(char *out, size_t cap, int id);   // the network thread: that line for this game's Link; 0 nothing to say
void coop_places_left(int id);
void coop_places_tick(Cpu *c, double t);   // the game thread, every frame in the world
void coop_teleport_to(const float pos[3], double hold_s);   // the game thread: he stands there from the next frame on, for so long
