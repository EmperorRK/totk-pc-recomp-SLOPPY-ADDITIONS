// mouse_mode = direct: the mouse turns the game's cameras by degrees instead of tilting the right stick, on 1.1.0, 1.2.1
// and 1.4.3. The game goes on deciding everything else about its cameras: aiming, collision, lock-on, scenes.
//
// Once a step the game's camera input (1.4.3 main+0x874c1c, 1.2.1 main+0xd18088, 1.1.0 main+0xd2286c) makes numbers of
// the right stick, with dead zone and curve. The hook at its end takes the mouse, and adds it to those numbers too, for
// what only looks whether there is input and for cameras without a hook. The cameras with one (mouse_orbit.c,
// mouse_cameras.c) get the stick without the mouse and the mouse's degrees at the angle itself.
//
// The hooks sit on the page after the game's main module, which is why this file is built for each game version.
#include "mouse_direct.h"

#include <math.h>

#include "cfg.h"
#include "first_person.h"
#include "input.h"
#include "input_map.h"
#include "layout.h"
#include "menu_cam.h"
#include "world_tune.h"
#if __has_include("patches.h")
#include "patches.h"
#endif

// How far one count turns every camera at mouse_sens 1. It has been this since the direct mode came, so players'
// sensitivities keep their meaning.
#define DEGREES_A_COUNT 0.08f
// Ultrahand's object, in full tilts of the stick a count, and at most.
#define HAND_A_COUNT 0.01f
#define HAND_MOST 3.0f

// ---- what the hooks share

PlatMutex mouse_lock = PLAT_MUTEX_INIT;
static MouseStep newest;
static MouseCamera cameras[16];

MouseStep *mouse_step(void) { return &newest; }

void mouse_step_turned(uint64_t number) {
    if (newest.number == number) newest.turned = 1;
}

MouseCamera *mouse_camera(uint64_t object) {
    static uint64_t uses;
    MouseCamera *found = cameras;
    for (int i = 0; i < 16 && found->object != object; i++)
        if (cameras[i].object == object || cameras[i].used < found->used) found = &cameras[i];
    if (found->object != object) *found = (MouseCamera){.object = object};
    found->used = ++uses;
    return found;
}

static const MousePlaces places_143 = {
    .input_x = 9, .activity_sp = 8, .orbit_pitch_sp = 0x44, .orbit_yaw_sp = 0x48, .orbit_reg = 12, .hand_x_sp = 0x60,
    .hand_store_reg = 8, .hand_store_sp = 0x48, .main_size = 0x3adf000, .player_slot = 0x3969918};
static const MousePlaces places_121 = {
    .input_x = 11, .activity_sp = 0x10, .orbit_pitch_sp = 0x3c, .orbit_yaw_sp = 0x40, .orbit_reg = 13, .hand_x_reg = 9,
    .hand_store_reg = 9, .hand_store_sp = 0x18, .main_size = 0x472b000};
static const MousePlaces places_110 = {
    .input_x = 11, .activity_sp = 0x10, .orbit_pitch_sp = 0x3c, .orbit_yaw_sp = 0x40, .orbit_reg = 13, .hand_x_reg = 9,
    .hand_store_reg = 9, .hand_store_sp = 0x10, .main_size = 0x472d000};
const MousePlaces *mouse_places(void) { return RT_V143 ? &places_143 : RT_V110 ? &places_110 : &places_121; }

// Asked several times a step, so the setting's text is compared only after a setting changed. The set of patches can be
// turned off while the game runs.
static int patched(void) {
    static volatile int32_t set = -1;
    if (set < 0) plat_xchg32(&set, rt_patch_set("mouse_direct"));
    return rt_patch_enabled(set);
}
int mouse_direct_on(void) {
    static volatile uint32_t known;   // twice the settings' version plus one, and the answer in the lowest bit
    uint32_t version = (uint32_t)cfg_version() * 2 + 2, k = __atomic_load_n(&known, __ATOMIC_RELAXED);
    if ((k & ~1u) != version) {
        k = version | !strcmp(cfg_value("TOTK_MOUSE_MODE"), "direct");
        __atomic_store_n(&known, k, __ATOMIC_RELAXED);
    }
    return (k & 1) && patched();
}
int input_direct_mouse_enabled(void) { return mouse_direct_on(); }

// ---- what the game does with its camera, for the rest of the port

static volatile uint64_t input_at, hand_at, camera_at;   // when the camera input, Ultrahand and a hooked camera last ran
static volatile int32_t input_counts, input_blocked, camera_context, squared = 1;

static void stamp(volatile uint64_t *when) { __atomic_store_n(when, plat_now_ns(), __ATOMIC_RELEASE); }
static int recent(volatile uint64_t *when) {
    uint64_t t = __atomic_load_n(when, __ATOMIC_ACQUIRE);
    return t && plat_now_ns() - t < MOUSE_FRESH_NS;
}

// A camera may have no hook, Autobuild's while it places something for one. The mouse turns such a camera only as the
// right stick, so after two steps without any hook input.c gets it back, until a hook runs again.
static volatile int32_t hook_ran, steps_without;
static int no_hook(void) { return steps_without >= 2; }

void mouse_hook_ran(int context, int pitch_is_squared) {
    plat_xchg32(&hook_ran, 1);
    if (context == INPUT_CAM_ULTRAHAND_OBJECT) return stamp(&hand_at);
    plat_xchg32(&squared, pitch_is_squared);
    plat_xchg32(&camera_context, context);
    stamp(&camera_at);
}

static void count_hooks(void) {
    static int told;
    int before = no_hook();
    if (plat_xchg32(&hook_ran, 0)) plat_xchg32(&steps_without, 0);
    else if (!before) plat_add32(&steps_without, 1);
    if (mouse_direct_on() && no_hook() != before && told++ < 6)
        rt_log(before ? "mouse: the camera runs a direct hook again; the mouse turns it directly"
                      : "mouse: the camera runs no direct hook; the mouse acts as the right stick");
}

int input_direct_mouse_active(void) {
    return mouse_direct_on() && recent(&input_at) && (input_counts || recent(&hand_at)) && !no_hook();
}

int input_camera_context(void) {
    if (!patched()) return INPUT_CAM_UNCLASSIFIED;
    int steps = recent(&input_at), context = recent(&camera_at) ? camera_context : INPUT_CAM_UNCLASSIFIED;
    if (recent(&hand_at)) return INPUT_CAM_ULTRAHAND_OBJECT;
    if (context == INPUT_CAM_SCOPE || context == INPUT_CAM_AIM) return context;   // they block the input now and then
    if (steps && input_blocked) return INPUT_CAM_MENU_WHEEL;
    return context == INPUT_CAM_UNCLASSIFIED && steps ? INPUT_CAM_FREE_ROAM : context;
}

// ---- a shake
//
// A part comes off what Ultrahand holds when the right stick goes left and right a few times. The mouse is not on that
// stick, so while it shakes the stick follows it: full tilt to the side it moves to, for at least two frames of a game
// at 30, and back to the middle when it rests. It shakes once it changed direction twice within the time, each time
// after a real swing. Turning an object to and fro by hand is slower than that.
#define SWING_DEGREES 10.0f
#define SWINGS_WITHIN_NS 350000000ull
#define SIDE_NS 66666667ull
#define REST_NS 150000000ull
enum { ENOUGH_TURNS = 2 };
typedef struct { int way, turns, side; float swing; uint64_t first_turn, side_since, moved; } Shake;

static int shake_side(Shake *s, float degrees, uint64_t now) {   // -1, 1, or 0
    int way = (degrees > 0) - (degrees < 0);
    if (s->turns < ENOUGH_TURNS && now - s->first_turn > SWINGS_WITHIN_NS) s->turns = 0;
    if (way) {
        if (way != s->way) {
            if (s->turns < ENOUGH_TURNS && s->swing < SWING_DEGREES) s->turns = 0;
            else if (s->turns++ == 0) s->first_turn = now;
            s->way = way;
            s->swing = 0;
        }
        s->swing += fabsf(degrees);
        s->moved = now;
    } else if (s->turns >= ENOUGH_TURNS && now - s->moved >= REST_NS) {
        *s = (Shake){0};
    }
    if (s->turns >= ENOUGH_TURNS && way != s->side && (!s->side || now - s->side_since >= SIDE_NS)) {
        s->side = way;
        s->side_since = now;
    }
    return s->side;
}

static volatile int32_t side_now;
int input_direct_mouse_shake(void) { return side_now; }

// ---- the camera input

// The game multiplies its input by the length of the step, in thirtieths of a second. Divided by the same number, a way
// of the mouse is worth the same at every frame rate.
static float step_length(void) {
    double hz = frame_step_realtime() ? 0 : frame_step_limit_hz();
    float length = frame_step_realtime() ? guest_f32((uintptr_t)rt_patch_page()) : hz > 0 ? (float)(30 / hz) : 1;
    return isfinite(length) && length > 0 ? length : 0;
}

// The mouse as stick, for a camera that has no hook: all but the free orbit turn 70 degrees a second at full x and 51 at
// full y. The ability camera has other rates, 0.8 times the first and 1.5 times the second.
static float as_stick(int axis, float degrees, float length, int ability) {
    float rate = axis == YAW ? (ability ? 0.8f * 70 : 70) : (ability ? 1.5f * 51 : 51);
    return degrees * 30 / (rate * length * cam_speed_applied());   // stick_sens raises the game's rates, not the mouse's
}

static float between(float v, float low, float high) { return fminf(fmaxf(v, low), high); }

// Takes the mouse for this step. stick: the numbers of the right stick, before inversion.
static void take_mouse(MouseStep *s, float stick[2], const float speed[2], const float sign[2]) {
    int32_t d[2];
    uint64_t now = plat_now_ns();
    int holding = recent(&hand_at);
    input_direct_mouse_sample(!input_direct_mouse_selector_active() && (s->counts || holding), &d[0], &d[1]);
    s->player = d[0] || d[1] ? mouse_player() : 0;
    float sens = between((float)cfg_double("TOTK_MOUSE_SENS"), 0, 10);
    if (s->player & PLAYER_BOW && input_buttons_last() & 1ull << B_ZR) sens *= between((float)cfg_double("TOTK_MOUSE_AIM_SCALE"), 0.1f, 3);

    static Shake shake;
    int before = side_now, side = 0;
    if (holding) side = shake_side(&shake, (float)d[0] * DEGREES_A_COUNT * sens, now);
    else shake = (Shake){0};
    plat_xchg32(&side_now, side);
    s->shaking = side || before;                // the stick is read a step late
    if (s->shaking) s->pad[YAW] = 0;            // the mouse turns the camera by degrees already
    static int told_shake, told;
    if (side && !told_shake++) rt_log("mouse: a shake while Ultrahand holds an object swings the right stick with it");

    float length = step_length();
    if (!(d[0] || d[1]) || !(sens > 0) || !length) return;
    s->moved = 1;
    for (int axis = 0; axis < 2; axis++) {
        float way = (float)(axis == YAW ? d[0] : -d[1]) * sens;   // to the right, and up
        s->hand[axis] = between(way * sign[axis] * HAND_A_COUNT / length, -HAND_MOST, HAND_MOST);
        s->degrees[axis] = -way * sign[axis] * DEGREES_A_COUNT * speed[axis];   // the cameras count to the left, and down
        if (s->counts) stick[axis] += as_stick(axis, way * DEGREES_A_COUNT * speed[axis], length, (s->player & PLAYER_ABILITY) != 0);
    }
    if (!told++) rt_log("mouse: direct camera input after the stick dead zone, clamp and exponent");
}

// A step whose motion no hook took: which cameras still have the mouse as stick shows in the log as a player meets them.
static void tell_untaken(const MouseStep *s) {
    static unsigned steps;
    if (!s->counts || s->turned || (!s->degrees[YAW] && !s->degrees[PITCH]) || (++steps > 30 && steps % 600)) return;
    rt_log("mouse: step %u with mouse motion took the stick path (no direct camera hook): camera %s, player %s%s%s", steps,
           s->seen_by ? s->seen_by : "not a watched one", s->player & PLAYER_FOUND ? "found" : "not found",
           s->player & PLAYER_ABILITY ? ", using an ability" : "", s->player & PLAYER_BOW ? ", bow in hand" : "");
}

static volatile uint64_t moved_input;   // the input object of a step the mouse moved in, for camera_activity

// In place of the store of x at +0x420 of the input object, x20. y is in s10. w21: bit 0 the game takes no camera input,
// bits 1 and 2 the player's inversion of x and y, which the game applies next.
static void camera_input(Cpu *c) {
    first_person_before_camera_step();
    menu_cam_before_camera_step();
    const unsigned reg[2] = {mouse_places()->input_x, 10};
    const uint32_t flags = (uint32_t)c->x[21];
    const float sign[2] = {flags & 2 ? -1 : 1, flags & 4 ? -1 : 1};
    MouseStep s = {.input = c->x[20], .when = plat_now_ns(), .counts = !(flags & 1) && !input_direct_mouse_selector_active()};
    plat_xchg32(&input_blocked, flags & 1);
    plat_xchg32(&input_counts, s.counts);
    stamp(&input_at);

    // cam_speed_x and _y, for the stick here and for the mouse below. A camera that squares the stick's y gets the root.
    float speed[2], stick[2];
    world_tune_camera(speed);
    for (int axis = 0; axis < 2; axis++) {
        stick[axis] = reg_f32(c, reg[axis]) * (axis == PITCH && squared ? sqrtf(speed[axis]) : speed[axis]);
        s.pad[axis] = stick[axis] * sign[axis];
    }
    count_hooks();
    if (mouse_direct_on() && !no_hook()) take_mouse(&s, stick, speed, sign);
    else plat_xchg32(&side_now, 0);   // nobody would end the shake, and the stick would stay tilted
    __atomic_store_n(&moved_input, s.moved && s.counts ? s.input : 0, __ATOMIC_RELAXED);

    plat_mutex_lock(&mouse_lock);
    MouseStep last = newest;
    s.number = last.number + 1;
    newest = s;
    plat_mutex_unlock(&mouse_lock);
    tell_untaken(&last);
    for (int axis = 0; axis < 2; axis++) reg_f32_set(c, reg[axis], stick[axis]);
    guest_f32_set(c->x[20] + 0x420, stick[YAW]);
}

// In place of the load of d9 and d8 before the same function ends. It then stores w8, what kind of input there was: any
// (bits 0 and 4), or too little to count (bits 3 and 5). The game wants a tenth of a full tilt; for the mouse one count
// is enough.
static void camera_activity(Cpu *c) {
    if (moved_input && moved_input == c->x[20]) c->x[8] = ((uint32_t)c->x[8] & ~0x28u) | 0x11;
    moved_input = 0;
    uint64_t saved = c->sp + mouse_places()->activity_sp;
    c->v[9] = guest_u64(saved);
    c->v[8] = guest_u64(saved + 8);
}

// ---- Ultrahand (1.4.3 main+0x1d59460, 1.2.1 main+0x176949c)
//
// In place of a store after the curves for moving the held object (x19): x is on the stack or in a register, y in s15.
static void hand_input(Cpu *c) {
    const MousePlaces *p = mouse_places();
    static uint64_t object, step;   // mouse_lock
    static int told;
    mouse_hook_ran(INPUT_CAM_ULTRAHAND_OBJECT, 0);
    plat_mutex_lock(&mouse_lock);
    MouseStep s = newest;
    int news = mouse_direct_on() && (object != c->x[19] || step != s.number);
    if (news) object = c->x[19], step = s.number;
    plat_mutex_unlock(&mouse_lock);
    if (news && s.moved) {
        if (p->hand_x_sp) guest_f32_set(c->sp + p->hand_x_sp, guest_f32(c->sp + p->hand_x_sp) + s.hand[0]);
        else reg_f32_set(c, p->hand_x_reg, reg_f32(c, p->hand_x_reg) + s.hand[0]);
        reg_f32_set(c, 15, reg_f32(c, 15) + s.hand[1]);
        if (!told++) rt_log("mouse: held-object input after the manipulation controller's power curves");
    }
    uint32_t w = (uint32_t)c->x[p->hand_store_reg];
    memcpy((void *)(uintptr_t)(c->sp + p->hand_store_sp), &w, sizeof w);
}

#ifdef RT_PATCH_PAGE
__attribute__((constructor)) static void hooks(void) {   // the addresses in recomp/patches-*.txt, set mouse_direct
    rt_register_host(RT_PATCH_PAGE + 0xfd0, camera_input);
    rt_register_host(RT_PATCH_PAGE + 0xfc0, camera_activity);
    rt_register_host(RT_PATCH_PAGE + 0xfb0, mouse_orbit_begin);
    rt_register_host(RT_PATCH_PAGE + 0xfa0, mouse_orbit_angles);
    rt_register_host(RT_PATCH_PAGE + 0xf90, hand_input);
    rt_register_host(RT_PATCH_PAGE + 0xf80, mouse_camera_load);
    if (RT_V143) rt_register_host(RT_PATCH_PAGE + 0xf70, mouse_orbit_state);
}
#endif

// ---- the game's selections, for input.c

// A wheel: the mouse moves a point that stays where it is left, 200 counts from the middle to the rim.
void input_direct_mouse_radial(int32_t dx, int32_t dy, float sensitivity, float cursor[2], int32_t out[2]) {
    double x = sensitivity > 0 ? cursor[0] + dx * (double)sensitivity / 200 : 0;
    double y = sensitivity > 0 ? cursor[1] - dy * (double)sensitivity / 200 : 0, far = fmax(hypot(x, y), 1);
    cursor[0] = (float)(x / far);
    cursor[1] = (float)(y / far);
    for (int i = 0; i < 2; i++) out[i] = (int32_t)lrint(cursor[i] * 32767.0);
}

// A row: 32 counts are one item. The game takes a step for each push of the stick, so there is one short push for each,
// with the stick back in the middle between two. What is left over never goes past the next item, and a mouse that
// stands still never pushes.
void input_direct_mouse_row(int32_t dx, float sensitivity, uint64_t now, InputMouseRow *row, int32_t out[2]) {
    const float item = 32;
    const uint64_t push = 32000000;
    int way = (dx > 0) - (dx < 0);
    out[0] = out[1] = 0;
    if (!(sensitivity > 0)) {
        *row = (InputMouseRow){0};
        return;
    }
    if (way) row->left = between((row->left * (float)way < 0 ? 0 : row->left) + (float)dx * sensitivity, -2 * item, 2 * item);
    if (row->pushes) {
        if (now >= row->until || way == -row->pushes) row->pushes = 0, row->until = now + push;
    } else if (way && now >= row->until && fabsf(row->left) >= item) {
        row->pushes = row->left > 0 ? 1 : -1;
        row->left = fmodf(row->left, item);
        row->until = now + push;
    }
    out[0] = row->pushes * 32767;
}
