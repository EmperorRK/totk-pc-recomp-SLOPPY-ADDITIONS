// The actors the game has loaded, read for the actor watcher, the enemy health display, the damage counter and the
// stamina and durability displays (actors.c). Nothing is read while nobody asks, and nothing here changes the game.
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

struct Cpu;

typedef struct { uint32_t slot, id; } ActorRef;   // a loaded actor; id ACTOR_NO_ID: none. Safe to keep: it resolves to
#define ACTOR_NO_ID 0xffffffffu                   // 0 once that actor is gone, also when another took its place

enum { ACTOR_ENEMY, ACTOR_NPC, ACTOR_ANIMAL, ACTOR_GEAR, ACTOR_ITEM, ACTOR_ZONAI, ACTOR_OBJECT, ACTOR_OTHER, ACTOR_KINDS };

typedef struct {
    ActorRef ref;
    char name[64];       // the game's name of it, "Enemy_Bokoblin_Junior"
    uint8_t kind, state, asleep;   // state: the game's own (2..6 alive); asleep: 5 or 6, the game does not run it
    float pos[3], dist;  // dist: metres from Link
    int hp, hp_max;      // hp_max 0: it has no life. A weapon's, bow's or shield's are its uses
} ActorInfo;

// name "": none. extra: uses a fused material adds, worn off before the item's own; the game keeps no maximum of it
typedef struct { char name[64]; int uses, uses_max, extra; } ActorGear;
typedef struct {
    float stamina, stamina_extra, stamina_max;   // 1000 a wheel; extra: the yellow part; max 0: not known
    int life, life_max, life_extra, broken;      // quarter hearts; extra: the yellow ones; broken: taken by gloom; max 0: not known
    ActorGear gear[3];                           // the weapon, bow and shield Link carries
} ActorLink;

int actors_supported(void);        // 1 on game versions 1.2.1 and 1.4.3

// What to read, each kept up for a second after the last call asking for it. The answers below are of the last read.
enum { ACTORS_LIST = 1, ACTORS_ENEMIES = 2, ACTORS_LINK = 4 };
void actors_want(int what);
int actors_list(ActorInfo *out, int max);      // every loaded actor, up to ten times a second; -1 when none was read yet
uint64_t actors_list_ns(void);                 // when that list was read, 0 before the first
#define ACTORS_NEAR 64
int actors_enemies(ActorInfo out[ACTORS_NEAR], double *seconds);   // enemies with life within 150 m, each frame.
                                               // seconds: the world clock at that read
int actors_link(ActorLink *out);               // 0 when Link is not in the world
int actors_find(ActorRef r, ActorInfo *out);   // one actor as it is now; 0 when it is gone. Any thread

// Under the game's own threads only (the pad read, ov_input.c npad_states): the actor's address, 0 when it is gone or
// being deleted. Never keep it past the call.
uint64_t actor_resolve(ActorRef r);
uint64_t actor_part(uint64_t actor, int offset);   // its component at that offset of its table, 0 when not its own
void actors_each_part(int offset, void (*each)(uint64_t part));   // that component of every loaded actor that has it
int actor_link_ref(uint64_t link, ActorRef *out);  // the actor a link in the game's memory names
void actors_guest(struct Cpu *c);

#ifdef __cplusplus
}
#endif
