// Link's movement settings (the Cheats page's "Movement" and "Stamina" groups): real multipliers, read live, on 1.2.1
// and 1.4.3. All rest at the game's own value, and each patch set below is on only while one of its settings is not.
//
// Speeds (TOTK_SPEED_RUN, _WALK, _CLIMB, _SWIM, _GLIDER; patch set move_speed)
//   Link walks, runs, climbs and swims by his animations' root motion, and one function (1.2.1 main+0x65afb0, 1.4.3
//   main+0x47f4c0; he is its only caller's actor) works out how fast those play each step: food, armour, rain and gloom
//   all end in its result s8. ENTER, on its first instruction, notes what Link is doing; SPEED, where it returns s8,
//   multiplies it by the slider of that. Swimming moves him by a factor of its own (main+0x171e910 / main+0x1cfcfe0,
//   SWIM). The swim dash is one animation played once: played faster it carries him as far in less time. So it keeps
//   the game's rate, and SWIM_DASH, in ExecutePlayerSwimDash (main+0x1d87224 / main+0x2412b90), multiplies the way it
//   carries him in a step, which the game makes his speed. The glider speeds up and slows down towards a target from
//   the speed it has: GLIDER, in ExecutePlayerParasailGlide (main+0x1d6ede0 / main+0x23f9f94), multiplies that target
//   and both rates, and GLIDER_CAP (main+0x1d6ee08 / main+0x23f9fbc) the limit after them, so it flies as the game's
//   own does, only faster. (Its result multiplied would come back as the next step's speed and grow.)
//
// Stamina (TOTK_STAMINA_DRAIN, TOTK_STAMINA_RECOVERY, TOTK_STAMINA_FREE_SPRINT, _GLIDE, _CLIMB, _SWIM; patch set
// stamina_cost)
//   Every action pays through two functions, one for a cost per second and one for a cost at once (main+0x1623bc4 and
//   main+0x1623cb0 / main+0x1bd10a0 and main+0x1bd1154; s0 the amount, positive for a cost). COST, on their first
//   instruction, multiplies it, or makes it zero when the action is free: both functions then return at once, as they
//   do for the game's own free actions, so the wheel refills. The action is the behaviour node that calls (its return
//   address in x30). RECOVER, in the stamina update (main+0x9f1ca8 / main+0x31d2c8), multiplies what a step refills.
//
// Moon jump (TOTK_MOON_JUMP, TOTK_MOON_JUMP_SPEED)
//   While its button is held, ENTER sets the vertical part of the velocity Link's physics controller moves by, in the
//   vector its virtual function +0x118 points to (QueryPhysicsCctGetLinearVelocity reads it there). The function
//   ExecutePhysicsCctSetLinearVelocityMps calls sets only the speed the controller wants to reach, along the ground.
//   The button is read from the game's own input.
//
// Gravity and size (TOTK_GRAVITY_LINK, TOTK_GRAVITY_WORLD, TOTK_GLIDER_FLOAT, TOTK_LINK_SIZE)
//   Applied by ENTER too, which runs once a step on the thread that updates Link. Each is a value the game keeps and
//   some of its own code sets, so ours multiplies the last value the game wrote (Scaled below).
//   Link's gravity is the gravity scale of his physics controller, set as ExecutePhysicsSetCharacterGravityScale does
//   (main+0x1d25380 / main+0x23b2748): the controller is [[[[actor+0x228]+0x50]+0x20]+0x10]+8, its virtual functions at
//   +0x1e8 and +0x1f0 read and set the scale. A level glider has none, and its vertical speed fades out. The world's is
//   the physics system's master scale, which TriggerSetGravityMasterScale lowers in the Water Temple and on the sky
//   islands around it: it scales every actor's gravity, and below 1 the game treats Link's moves as low gravity ones.
//   The size is the actor's scale, set by the function OneShotChangeScale calls (main+0xe4d1f4 / main+0x2af599c), which
//   tells every part of the actor.
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "input.h"
#include "movement.h"

#if __has_include("patches.h")
#include "patches.h"
#endif

#ifdef RT_PATCH_PAGE

// Guest calls (@call) name their C function by its guest address, which differs per version; X makes both
#define HOST_FN(at, fn) \
    void f_700472b##at(Cpu *c) { fn(c); } \
    void f_7003adf##at(Cpu *c) { fn(c); }

#define G8(a) (*(volatile uint8_t *)(uintptr_t)(a))
#define G32(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define G64(a) (*(volatile uint64_t *)(uintptr_t)(a))

#define MAIN_BASE 0x7000000000ull

enum { GO_NONE, GO_WALK, GO_RUN, GO_CLIMB, GO_SWIM, GO_GLIDE, GO_COUNT };
static const char *const go_names[GO_COUNT] = {"other", "walk", "run", "climb", "swim", "glide"};

// The settings in use; written by the present thread, read by the game's. Each is one aligned word.
static struct {
    float speed[GO_COUNT];
    float drain, recovery;
    float gravity_link, gravity_world, size;
    int glider_float;
    uint64_t moon_button;   // moon jump: the button held, 0 off
    float moon_speed;
    int free_of[GO_COUNT];   // free: sprinting (GO_RUN), gliding, climbing, swimming
    int log;
} g = {.speed = {1, 1, 1, 1, 1, 1}, .drain = 1, .recovery = 1, .gravity_link = 1, .gravity_world = 1, .size = 1};

static float getf(const Cpu *c, int r) {
    float f;
    memcpy(&f, &c->v[r], 4);
    return f;
}

// A write to s<r>: the rest of the register is zero, as on the console
static void setf(Cpu *c, int r, float f) {
    memset(&c->v[r], 0, sizeof c->v[r]);
    memcpy(&c->v[r], &f, 4);
}

// ---- speeds

#define VERB_INVOKER 0x11c   // the action is an invoker's; its own verb is at +0x4c
enum { VERB_DASH_UP = 0x45, VERB_CLIMB = 0x46, VERB_LADDER = 0x47,
       VERB_PARASAIL = 0x5e, VERB_SWIM = 0x61 };

static _Thread_local int going;   // what Link does in the speed function that runs now
static int dash_steps;            // over 0 while he does a swim dash
static int last_verb = -1, last_going = -1;
static int glide_brake;           // the glider slider went down during this glide (host_glider)

static uint32_t verb_of(uint64_t actor) {
    uint64_t parts = G64(actor + 0x228);
    uint64_t invoker = parts ? G64(parts + 0x158) : 0, action = invoker ? G64(invoker + 0x1f0) : 0;
    if (!action) return 0;
    uint32_t verb = G32(action + 0x28);
    return verb == VERB_INVOKER ? G32(action + 0x4c) : verb;
}

// The verbs the function itself applies the moving factors to (its bit mask), beside climbing and swimming
static int on_foot(uint32_t verb) {
    return verb == 1 || verb == 0xc || verb == 0x28 || verb == 0x3f || verb == 0x41 || verb == 0x42;
}

// ---- gravity and size

// A value of the game's that we multiply: the last one it set itself, and what we put in its place
typedef struct { uint64_t of; float game, ours; int on; } Scaled;

// The value to put for `now`, which is what the owner holds: 1 when it has to be written to *out
static int scaled(Scaled *s, uint64_t of, float now, float times, float *out) {
    if (s->of != of || !s->on || now != s->ours) s->of = of, s->game = now;   // a new owner, or the game set it
    *out = s->ours = s->game * times;
    s->on = times != 1;
    return *out != now;
}

static Scaled link_gravity, world_gravity;
static uint64_t sized;   // the actor we gave a size

static uint64_t chain(uint64_t a, const uint16_t *off, int n) {
    for (int i = 0; i < n && a; i++) a = G64(a + off[i]);
    return a;
}

static const uint16_t to_body[] = {0x228, 0x50, 0x20, 0x10, 8};   // from Link to his physics controller

// Moon jump: Link's vertical speed while the button is held. His run and air control keep the other two parts.
static void moon_jump(Cpu *c, uint64_t actor) {
    static int rising;
    int held = g.moon_button && input_buttons_last() & g.moon_button;
    uint64_t body = held ? chain(actor, to_body, 5) : 0;
    if (!body) {
        rising = 0;
        return;
    }
    Cpu keep = *c;
    rt_call(c, G64(G64(body) + 0x118), 1, body);
    volatile float *v = (volatile float *)(uintptr_t)c->x[0];
    if (g.log && rising++ % 30 == 0) rt_log("movement: moon jump, vertical speed %.2f", (double)v[1]);
    v[1] = g.moon_speed;
    *c = keep;
}

static void bodies(Cpu *c, uint64_t actor, uint32_t verb) {
    float to;
    static const uint16_t to_scale[] = {0, 0, 0xc8, 0xc0};
    if (g.gravity_world != 1 || world_gravity.on) {
        uint64_t physics = chain(MAIN_BASE + (RT_V143 ? 0x395dac0 : 0x462e038), to_scale, 4);
        volatile float *master = (volatile float *)(uintptr_t)(physics + 0x70);
        if (physics && scaled(&world_gravity, physics, *master, g.gravity_world, &to)) *master = to;
    }
    int level = g.glider_float && verb == VERB_PARASAIL;
    float mine = level ? 0 : g.gravity_link;
    int gravity = mine != 1 || link_gravity.on;
    volatile float *size = (volatile float *)(uintptr_t)(actor + 0x2e4);
    int resize = g.size != 1 ? *size != g.size : sized == actor && *size != 1;
    if (!gravity && !resize) return;
    Cpu keep = *c;   // Link's update goes on with its registers as it left them
    uint64_t body = gravity ? chain(actor, to_body, 5) : 0;
    if (body) {
        uint64_t vt = G64(body);
        rt_call(c, G64(vt + 0x1e8), 1, body);
        float now = getf(c, 0);
        if (isfinite(now) && scaled(&link_gravity, body, now, mine, &to)) {
            setf(c, 0, to);
            rt_call(c, G64(vt + 0x1f0), 1, body);
        }
        if (level) {   // the glider's own lift, a little each step, would carry him up in time: rise and sink fade out
            rt_call(c, G64(vt + 0x118), 1, body);
            ((volatile float *)(uintptr_t)c->x[0])[1] *= 0.85f;
        }
    }
    if (resize) {
        uint64_t at = (keep.sp - 0x100) & ~15ull;   // the vector, on a frame below the guest's stack
        float v[3] = {g.size, g.size, g.size};
        memcpy((void *)(uintptr_t)at, v, sizeof v);
        c->sp = at;
        rt_call(c, MAIN_BASE + (RT_V143 ? 0x2af599c : 0xe4d1f4), 2, actor, at);
        sized = g.size != 1 ? actor : 0;
        if (g.log) rt_log("movement: Link's size %.2f", (double)g.size);
    }
    *c = keep;
}

static void host_enter(Cpu *c) {
    uint64_t actor = c->x[0], parts = G64(actor + 0x228), state = parts ? G64(parts + 0x3a8) : 0;
    going = GO_NONE;
    if (parts) bodies(c, actor, verb_of(actor)), moon_jump(c, actor);
    if (!state) return;
    uint32_t verb = verb_of(actor), flags = G32(state + 0xad8);
    if (verb != VERB_PARASAIL) glide_brake = 0;
    if (flags >> 19 & 1 || verb == VERB_SWIM) going = GO_SWIM;   // the function's own test; the dash has another flag
    else if (verb == VERB_CLIMB || verb == VERB_LADDER || verb == VERB_DASH_UP) going = GO_CLIMB;
    else if (on_foot(verb)) going = flags & 1 ? GO_RUN : GO_WALK;
    if (g.log && ((int)verb != last_verb || going != last_going)) {
        last_verb = (int)verb, last_going = going;
        rt_log("movement: verb %#x flags %#x: %s", verb, flags, go_names[going]);
    }
}

static void host_speed(Cpu *c) {   // the original mov s0, s8
    float k = g.speed[going];
    if (dash_steps > 0 && dash_steps--) k = going == GO_SWIM ? 1 : k;   // host_swim_dash has it
    setf(c, 0, getf(c, 8) * k);
}

// The way the dash's animation carries him in this step, a vector at sp+0x18 of ExecutePlayerSwimDash
static void host_swim_dash(Cpu *c) {
    volatile float *move = (volatile float *)(uintptr_t)(c->sp + 0x18);
    dash_steps = 2;
    for (int i = 0; i < 3; i++) move[i] *= g.speed[GO_SWIM];
}

static void host_swim(Cpu *c) { setf(c, 8, getf(c, 8) * g.speed[GO_SWIM]); }

// s0 the speed the glider goes for, s11 how fast it gets there, s2 how slowly it loses what is above it. The rate it
// loses speed at is a tenth of the other, so a slider turned down would take most of a minute: then it brakes instead.
static void host_glider(Cpu *c) {
    float k = g.speed[GO_GLIDE], rate = getf(c, 11) * k;
    setf(c, 0, getf(c, 0) * k);
    setf(c, 2, glide_brake ? rate * 10 : getf(c, 2) * k);
    setf(c, 11, rate);   // the original fmov s1, s11 follows
}

static void host_glider_cap(Cpu *c) { setf(c, 1, getf(c, 1) * g.speed[GO_GLIDE]); }

// ---- stamina

// The code of the behaviour nodes that pay stamina, by main offsets [from, to): the functions of ExecutePlayer<Name>
typedef struct { uint32_t from, to; uint8_t go; } Payer;
static const Payer payers_121[] = {
    {0x107e000, 0x107e9c4, GO_RUN}, {0x11e0700, 0x11e0c00, GO_RUN},   // Jump: out of a sprint
    {0x1d29e64, 0x1d2ae00, GO_GLIDE},                                 // AnimalGlide
    {0x1d2c468, 0x1d2ceec, GO_RUN},                                   // AutoBuilderMove
    {0x1d565e4, 0x1d5aacc, GO_CLIMB},                                 // Climb, ClimbLadder
    {0x1d5bd74, 0x1d5c5b4, GO_RUN},                                   // CrouchMove
    {0x1d69304, 0x1d69858, GO_RUN},                                   // LockOnMove
    {0x1d6aa04, 0x1d6be8c, GO_RUN},                                   // Move
    {0x1d6e42c, 0x1d6f2a0, GO_GLIDE},                                 // ParasailGlide
    {0x1d866fc, 0x1d87a6c, GO_SWIM},                                  // SwimAttack, SwimDamage, SwimDash, SwimMove
    {0x1d8bb6c, 0x1d8c880, GO_RUN},                                   // UltraHandMove
};
static const Payer payers_143[] = {
    {0xbd3400, 0xbd3788, GO_RUN}, {0xcdc300, 0xcdc6e0, GO_RUN},
    {0x23b7100, 0x23b7e00, GO_GLIDE},
    {0x23b9458, 0x23b9e14, GO_RUN},
    {0x23e18d0, 0x23e5bfc, GO_CLIMB},
    {0x23e783c, 0x23e7fe4, GO_RUN},
    {0x23f4a48, 0x23f4e4c, GO_RUN},
    {0x23f5f78, 0x23f6d18, GO_RUN},
    {0x23f9638, 0x23fa700, GO_GLIDE},
    {0x24121f0, 0x2413328, GO_SWIM},
    {0x24173b0, 0x2417e14, GO_RUN},
};

static int payer_of(uint64_t ret) {
    const Payer *p = RT_V143 ? payers_143 : payers_121;
    int n = RT_V143 ? (int)(sizeof payers_143 / sizeof *payers_143) : (int)(sizeof payers_121 / sizeof *payers_121);
    uint64_t off = ret - MAIN_BASE;
    for (int i = 0; i < n; i++)
        if (off > p[i].from && off <= p[i].to) return p[i].go;
    return GO_NONE;
}

static void host_cost(Cpu *c) {
    float cost = getf(c, 0);
    if (!(cost > 0)) return;
    int go = payer_of(c->x[30]);
    // SwimMove ends in the call, so its caller is any node's: what Link does tells
    if (go == GO_NONE && G64(c->x[0] + 0x18) && G64(G64(c->x[0] + 0x18) + 0x228) && verb_of(G64(c->x[0] + 0x18)) == VERB_SWIM) go = GO_SWIM;
    float pay = g.free_of[go] ? 0 : cost * g.drain;
    static int logged;
    if (g.log && logged++ % 30 == 0)
        rt_log("movement: stamina cost %.2f from main+%#llx (%s) -> %.2f", (double)cost,
               (unsigned long long)(c->x[30] - MAIN_BASE), go_names[go], (double)pay);
    setf(c, 0, pay);
}

static void host_recover(Cpu *c) {
    int r = RT_V143 ? 0 : 1;   // the register the refill of this step is in
    float step = getf(c, r);
    if (step > 0) setf(c, r, step * g.recovery);
}

HOST_FN(700, host_enter)
HOST_FN(720, host_swim)
HOST_FN(7b0, host_swim_dash)
HOST_FN(730, host_glider)
HOST_FN(760, host_glider_cap)
HOST_FN(740, host_cost)
HOST_FN(750, host_recover)

__attribute__((constructor)) static void movement_register(void) { rt_register_host(RT_PATCH_PAGE + 0x710, host_speed); }

// ---- the settings

static int set_speed = -1, set_stamina = -1;
static unsigned seen;

static float ranged(const char *key, double lo, double hi) {
    double v = cfg_double(key);
    return (float)(v < lo ? lo : v > hi ? hi : v);
}

static void apply(void) {
    static const struct { int go; const char *key; } speeds[] = {{GO_WALK, "TOTK_SPEED_WALK"}, {GO_RUN, "TOTK_SPEED_RUN"},
        {GO_CLIMB, "TOTK_SPEED_CLIMB"}, {GO_SWIM, "TOTK_SPEED_SWIM"}, {GO_GLIDE, "TOTK_SPEED_GLIDER"}};
    static const struct { int go; const char *key; } frees[] = {{GO_RUN, "TOTK_STAMINA_FREE_SPRINT"},
        {GO_GLIDE, "TOTK_STAMINA_FREE_GLIDE"}, {GO_CLIMB, "TOTK_STAMINA_FREE_CLIMB"}, {GO_SWIM, "TOTK_STAMINA_FREE_SWIM"}};
    const char *lg = cfg_get("TOTK_MOVEMENT_LOG");   // environment only
    g.log = lg && !strcmp(lg, "1");
    int speed = g.log, stamina = g.log;
    float glide = g.speed[GO_GLIDE];
    for (int i = 0; i < 5; i++)
        speed |= (g.speed[speeds[i].go] = ranged(speeds[i].key, 0.25, speeds[i].go == GO_GLIDE ? 10 : 5)) != 1;
    if (g.speed[GO_GLIDE] != glide) glide_brake = g.speed[GO_GLIDE] < glide;
    speed |= glide_brake;
    for (int i = 0; i < 4; i++) stamina |= g.free_of[frees[i].go] = cfg_bool(frees[i].key);
    g.drain = ranged("TOTK_STAMINA_DRAIN", 0, 5), g.recovery = ranged("TOTK_STAMINA_RECOVERY", 0, 5);
    g.gravity_link = ranged("TOTK_GRAVITY_LINK", 0, 5), g.gravity_world = ranged("TOTK_GRAVITY_WORLD", 0, 5);
    g.size = ranged("TOTK_LINK_SIZE", 0.2, 5), g.glider_float = cfg_bool("TOTK_GLIDER_FLOAT");
    static const struct { const char *name; int bit; } buttons[] = {{"x", 2}, {"y", 3}, {"b", 1}, {"l", 6}, {"r", 7},
        {"zl", 8}, {"zr", 9}, {"lclick", 4}, {"rclick", 5}};   // HidNpadButton
    const char *moon = cfg_value("TOTK_MOON_JUMP");
    uint64_t button = 0;
    for (int i = 0; i < 9; i++)
        if (!strcmp(moon, buttons[i].name)) button = 1ull << buttons[i].bit;
    g.moon_speed = ranged("TOTK_MOON_JUMP_SPEED", 1, 50), g.moon_button = button;
    // the values once changed go back at the next step, which only runs while the set is on
    speed |= g.gravity_link != 1 || g.gravity_world != 1 || g.size != 1 || g.glider_float || button || link_gravity.on ||
             world_gravity.on || sized;
    stamina |= g.drain != 1 || g.recovery != 1;
    if (speed != rt_patch_enabled(set_speed) || stamina != rt_patch_enabled(set_stamina))
        rt_log("movement: speeds %s, stamina %s", speed ? "changed" : "the game's", stamina ? "changed" : "the game's");
    rt_patch_switch(set_speed, speed);
    rt_patch_switch(set_stamina, stamina);
}

int movement_live(void) { return set_speed >= 0 && set_stamina >= 0; }

void movement_init(void) {
    set_speed = rt_patch_set("move_speed"), set_stamina = rt_patch_set("stamina_cost");
    if (movement_live()) apply();
    seen = cfg_version();
}

void movement_frame(void) {
    unsigned v = cfg_version();
    if (v == seen) return;
    seen = v;
    if (movement_live()) apply();
}

int movement_hides(const char *core) {
    static const struct { int go; const char *start; } same[] = {
        {GO_CLIMB, "climbing speed"}, {GO_SWIM, "swimming speed"}, {GO_GLIDE, "glider speed"}};
    if (movement_live())
        for (int i = 0; i < 3; i++)
            if (g.speed[same[i].go] != 1 && !strncmp(core, same[i].start, strlen(same[i].start))) return 1;
    return 0;
}

#else
void movement_init(void) {}
void movement_frame(void) {}
int movement_live(void) { return 0; }
int movement_hides(const char *core) { return (void)core, 0; }
#endif
