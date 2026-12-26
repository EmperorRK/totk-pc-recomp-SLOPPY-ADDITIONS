// The mouse that turns the game's cameras itself, between the files that do it: mouse_direct.c takes the mouse once a
// camera step, mouse_orbit.c and mouse_cameras.c add its degrees where the game's cameras keep their angles, and
// mouse_player.c knows what Link is doing. What the rest of the port may ask is in input.h.
#pragma once
#include <stdint.h>
#include <string.h>

#include "host.h"
#include "platform/platform.h"

enum { YAW, PITCH };   // the two axes everywhere below: left and right with the stick's x, up and down with its y

// What the player did in one step of the game's camera input.
typedef struct {
    uint64_t input;       // the game's object the step belongs to; its cameras know it by this address
    uint64_t number, when;
    int counts;           // the game takes camera input now: no menu, no wheel
    int moved;            // the mouse moved
    int shaking;          // the right stick is the mouse's shake, so the cameras must not see it
    float pad[2];         // the right stick alone, as the game keeps it: after dead zone, curve and inversion
    float degrees[2];     // how far the mouse turns the camera
    float hand[2];        // how far it moves what Ultrahand holds, in full tilts
    uint32_t player;      // PLAYER_*, looked up when the mouse moved
    int turned;           // a hook has added the degrees
    const char *seen_by;  // a camera that takes the mouse as stick had it, by this name
} MouseStep;

// A step is good for this long; without a new one the game's camera stands still, behind a menu for one.
#define MOUSE_FRESH_NS 150000000ull

// What is known about one of the game's camera objects. Several live at a time, as the game fades from one to another.
typedef struct {
    uint64_t object, used;
    uint64_t turned_by[2];   // the number of the step that last turned this axis: each turns a camera once
    // mouse_cameras.c: from the read of the stick to the read of the angle
    struct { const void *turn; uint64_t step; float degrees; } left[2];
    struct { const void *turn; float pad, all; } squared;
    float range[2];
    // mouse_orbit.c
    uint64_t input, seen;
    enum { PITCH_FREE, PITCH_HELD, PITCH_LATER } hold;
    float pitch;
    MouseStep step;
    int step_waits;
} MouseCamera;

extern PlatMutex mouse_lock;                    // the newest step and all cameras
MouseStep *mouse_step(void);                    // the newest; mouse_lock held
MouseCamera *mouse_camera(uint64_t object);     // mouse_lock held; the longest unused one makes room for a new one
void mouse_step_turned(uint64_t number);        // mouse_lock held: a hook used the degrees of that step

int mouse_direct_on(void);                      // mouse_mode = direct, and the hooks are in the game
void mouse_hook_ran(int context, int pitch_is_squared);   // a hook of the camera the game runs now: INPUT_CAM_*

// ---- the hooks' places. Everything is an address or a register of the game's code (recomp/patches-*.txt)
typedef struct {
    uint8_t input_x;                            // s register with the stick's x at the camera input
    uint8_t activity_sp;                        // where that function saved d9 and d8
    uint8_t orbit_pitch_sp, orbit_yaw_sp, orbit_reg;
    uint8_t hand_x_sp, hand_x_reg;              // Ultrahand's x: on the stack, or in this register when hand_x_sp is 0
    uint8_t hand_store_reg, hand_store_sp;
    uint32_t main_size, player_slot;            // player_slot: 0 where it is not known
} MousePlaces;
const MousePlaces *mouse_places(void);

// Hooks: called in place of one instruction, which they carry out too. The caller's code goes on with every register.
void mouse_orbit_begin(Cpu *c);
void mouse_orbit_state(Cpu *c);
void mouse_orbit_angles(Cpu *c);
void mouse_camera_load(Cpu *c);

// ---- mouse_player.c
enum { PLAYER_FOUND = 1, PLAYER_ABILITY = 2, PLAYER_BOW = 4 };
uint32_t mouse_player(void);                    // a look no older than 50 ms

// ---- the game's memory and registers
#define GUEST_READ(name, type) static inline type name(uint64_t at) { type v; memcpy(&v, (const void *)(uintptr_t)at, sizeof v); return v; }
GUEST_READ(guest_f32, float)
GUEST_READ(guest_u32, uint32_t)
GUEST_READ(guest_u64, uint64_t)
static inline void guest_f32_set(uint64_t at, float v) { memcpy((void *)(uintptr_t)at, &v, sizeof v); }
static inline float reg_f32(const Cpu *c, unsigned s) { float v; memcpy(&v, &c->v[s], sizeof v); return v; }
static inline void reg_f32_set(Cpu *c, unsigned s, float v) { c->v[s] = 0; memcpy(&c->v[s], &v, sizeof v); }   // clears the rest, as the CPU does
