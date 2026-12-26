// The camera behind Link, which circles them freely (mouse_direct.h). It squares the stick's y, filters its speed and follows
// Link by itself, so the mouse's degrees go in at its end, where the final angles are on the stack.
#include "mouse_direct.h"

#include <math.h>

#include "first_person.h"
#include "input.h"
#include "input_map.h"

// The camera's fields: the player's camera (+0x20), whose input object is what a MouseStep belongs to; the pitch before
// its extra (+0x108) and yaw (+0x120) it goes on from in the next step; its limits (+0xf8, +0xfc); the extra pitch
// (+0x10c) with the share that is left out (+0x88). +0x15c is the pitch it wants. That one must stay the game's:
// main+0x191534 also finds the distance by it, and a changed one kept the camera close after aiming.
static float extra_pitch(uint64_t camera) { return (1 - guest_f32(camera + 0x88)) * guest_f32(camera + 0x10c); }
static float turn_within(float degrees) { return remainderf(degrees, 360); }

// The game turns the camera itself: it goes back behind Link or locks on, or it aims.
static int game_turns(uint64_t input) {
    return (guest_u64(input + 0x148) & 0x20) != 0 || (guest_u32(input + 0x15c) & 0x40) != 0;
}

// After the mouse the pitch stays where it was put, while the game would let it drift back to the one it wants. The
// stick's y gives it back to the game at once. While the game turns the camera it has the pitch too, and what it leaves
// behind is held from then on; the same when this camera was away for a while.
static void hold_pitch(MouseCamera *cam, const MouseStep *s, uint64_t now) {
    if (cam->input != s->input || s->pad[PITCH] != 0) cam->hold = PITCH_FREE;
    else if (game_turns(s->input)) cam->hold = cam->hold == PITCH_FREE ? PITCH_FREE : PITCH_LATER;
    else if (cam->hold == PITCH_LATER || (cam->hold == PITCH_HELD && now - cam->seen > 100000000)) {
        cam->pitch = turn_within(guest_f32(cam->object + 0x108) + extra_pitch(cam->object));
        cam->hold = PITCH_HELD;
    }
    cam->seen = now;
}

// In place of ldr x8, [x0, #8] at the begin of the camera's step.
void mouse_orbit_begin(Cpu *c) {
    uint64_t object = c->x[0], input = guest_u64(object + 0x20);
    first_person_on_orbit(input);
    mouse_hook_ran(INPUT_CAM_FREE_ROAM, 1);
    plat_mutex_lock(&mouse_lock);
    MouseCamera *cam = mouse_camera(object);
    MouseStep s = *mouse_step();
    int on = mouse_direct_on(), ours = on && s.input == input && s.counts;
    if (!on) cam->hold = PITCH_FREE;
    if (ours) hold_pitch(cam, &s, plat_now_ns());
    cam->step_waits = ours && (s.moved || cam->hold == PITCH_HELD);   // a player without a mouse has the game's camera
    if (cam->step_waits) {
        cam->step = s;
        cam->input = input;
    }
    plat_mutex_unlock(&mouse_lock);
    if (ours && s.moved)   // this camera's stick is the stick alone
        for (int axis = 0; axis < 2; axis++) guest_f32_set(input + 0x420 + 4 * (uint64_t)axis, s.pad[axis]);
    c->x[8] = guest_u64(object + 8);
}

// In place of ldr w8, [x20, #0x188], where the camera chooses its next state (1.4.3 main+0x18ea34; w10). In state 4 the
// stick decides about pitch and distance, in 3 the game's own curve about the distance. The stick rests while the mouse
// turns, so state 4 after aiming would keep the distance of the aim.
void mouse_orbit_state(Cpu *c) {
    uint64_t object = c->x[20], input = guest_u64(object + 0x20);
    uint32_t forced = guest_u32(object + 0x188);
    if ((uint32_t)c->x[10] == 4 && !forced && mouse_direct_on() && !(input_buttons_last() & (1ull << B_ZR | 1ull << B_R))) {
        plat_mutex_lock(&mouse_lock);
        const MouseStep *s = mouse_step();
        const MouseCamera *cam = mouse_camera(object);
        int ours = s->input == input && s->counts && plat_now_ns() - s->when < MOUSE_FRESH_NS && !s->pad[YAW] && !s->pad[PITCH] &&
                   cam->input == input && cam->hold == PITCH_HELD;
        plat_mutex_unlock(&mouse_lock);
        static int told;
        if (ours && !game_turns(input)) {
            c->x[10] = 3;
            if (!told++) rt_log("mouse: native distance transition retained for direct orbit");
        }
    }
    c->x[8] = forced;
}

// The view from Link's eyes turns with them (first_person.c), a little each step, unless the player turned or the game does.
static float follow_link(uint64_t object) {
    plat_mutex_lock(&mouse_lock);
    int turned = mouse_step()->pad[YAW] != 0 || mouse_step()->degrees[YAW] != 0;
    plat_mutex_unlock(&mouse_lock);
    uint64_t input = guest_u64(object + 0x20);
    int known = input >= 0x10000 && input % 8 == 0 && mem_guest_readable(input, 0x160);
    return first_person_follow_yaw(turned, known && game_turns(input));
}

// In place of the load of the final pitch at the end of the step; the final yaw is next to it.
void mouse_orbit_angles(Cpu *c) {
    const MousePlaces *p = mouse_places();
    uint64_t object = c->x[20], pitch_at = c->sp + p->orbit_pitch_sp, yaw_at = c->sp + p->orbit_yaw_sp;
    float yaw = follow_link(object), pitch = 0;   // to add
    plat_mutex_lock(&mouse_lock);
    MouseCamera *cam = mouse_camera(object);
    MouseStep *s = &cam->step;
    if (cam->step_waits && plat_now_ns() - s->when < MOUSE_FRESH_NS && cam->turned_by[YAW] != s->number) {
        cam->turned_by[YAW] = s->number;
        yaw += s->degrees[YAW];
        pitch = s->degrees[PITCH];
        if (s->degrees[YAW] || pitch) mouse_step_turned(s->number);
        cam->pitch = cam->hold == PITCH_HELD ? cam->pitch : guest_f32(pitch_at);
        if (s->degrees[YAW] || pitch) cam->hold = PITCH_HELD;
    }
    if (cam->step_waits && cam->hold == PITCH_HELD) {
        // Also while nothing moves: following, other states and the filter changed the pitch since the step began.
        float low = guest_f32(object + 0xf8), high = guest_f32(object + 0xfc);
        if (!(isfinite(low) && isfinite(high) && low < high)) low = -90, high = 90;
        cam->pitch = fminf(fmaxf(cam->pitch + pitch, fmaxf(low, -89.9f)), fminf(high, 89.9f));
        guest_f32_set(pitch_at, cam->pitch);
        guest_f32_set(object + 0x108, turn_within(cam->pitch - extra_pitch(object)));
    }
    cam->step_waits = 0;
    plat_mutex_unlock(&mouse_lock);
    if (yaw != 0) {
        guest_f32_set(yaw_at, turn_within(guest_f32(yaw_at) + yaw));
        guest_f32_set(object + 0x120, turn_within(guest_f32(object + 0x120) + yaw));
    }
    reg_f32_set(c, p->orbit_reg, guest_f32(pitch_at));
}
