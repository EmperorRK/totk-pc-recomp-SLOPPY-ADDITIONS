// The legs of an actor that travels along a path: his own walking or running clip in place of what his mind plays.
//
// The game's animation controller of an actor hands a list of clips to the skeleton each step, and the site of the set
// `anim_player` is at that hand-over (the comment of recomp/patches-v121.txt). For an actor on a path the list's entries
// of the whole body (slot 0) give way to his walking and running clips. His mind, his physics and the state machine run
// on, and the list is made afresh every step, so leaving it alone is all it takes to give him back.
// With a weapon in hand slot 0 moves only his legs: his upper body has slots of its own (1 to 3), where the pose of the
// weapon's arm lies over the clip of slot 0. There the walk takes that clip's place and the pose stays.
//
// The frame shown follows the metres he travelled, not a clock, so a foot on the ground stays where it is. Most clips say
// how far one round of them goes: the bone Root moves that much forward from the first frame to the last. Bokoblins and
// some others walk on the spot; for those `gaits` has the speed measured from the foot that stands on the ground.
//
//   controller  +0x28 the clip registry, +0xf8 the list
//   list        +0 the number and +8 the pointers of the entries
//   registry    [[registry+8]+0x40]: +0x90 the number and +0x98 the array (0x28 apart) of clips, each begins with a pointer
//               to the clip's file data (FSKA): +8 its name, +0x28 its bones (0x38 apart), +0x40 its frames
//   bone        +0 name, +8 its curves (0x30 apart), +0x28 flags: bits 6 to 15 say which of the ten values have a curve,
//               15 is the way forward; a curve's +0x28 is its last value less its first
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "actor_walk.h"
#include "host.h"
#include "layout.h"
#include "platform/platform.h"

#if __has_include("patches.h")
#include "patches.h"
#endif

#ifdef RT_PATCH_PAGE

#define FPS 30.0f
#define FADE_S 0.2f
#define STAND 0.12       // m/s: slower than this he stands, in the game's own animation
#define CADENCE_MAX 2.0  // his legs go at most this many times as fast as the clip was made for; past that he glides a bit
#define LIST_CAP 0x300

typedef struct Entry {
    uint16_t clip;
    int16_t unk02;
    float weight, ratio, unk0c, frame;
    uint32_t unk14;
    uint16_t flags, event;
    int8_t slot, result, unk1e, unk1f;
    uint64_t owner, unk28;
    uint16_t kind, unk32;
    int16_t bone;
    int8_t blend, unk37;
    float frames, unk3c, unk40, unk44;
} Entry;
_Static_assert(sizeof(Entry) == 0x48 && offsetof(Entry, kind) == 0x30, "the game's entry layout");
enum { F_DONE = 0x40, F_SKIP = 0x80, F_ADDED = 0x400, F_SAME = 0x800 };

enum { WALK, RUN, GAITS };
static const char *const clips[GAITS][10] = {
    {"Nml_Move_Walk", "Default_Move_Walk", "Positive_Move_Walk", "Negative_Move_Walk", "Move_Walk", "Walk", "Move_Gear_1",
     "Body_Move_Gear_1", "Walk_Sword"},
    {"Nml_Move_Run", "Common_Move_Run", "Move_Run", "Run", "Move_Gear_2", "Body_Move_Gear_2", "Run_Sword"},
};

// Metres a second of the clips that walk on the spot, by the start of the actor's name; the first that fits
static const struct { const char *name; float speed[GAITS]; } gaits[] = {
    {"Enemy_Bokoblin_Boss", {2.8f, 8.4f}}, {"Enemy_Bokoblin", {2.3f, 5.9f}},
    {"Enemy_Moriblin", {2.1f, 5.2f}},      {"Enemy_Lizalfos", {2.9f, 11.0f}},
    {"Enemy_Horablin", {1.8f, 10.0f}},     {"Enemy_Zombie", {1.2f, 8.3f}},
    {"Enemy_Golem", {2.2f, 4.5f}},         {"Enemy_Drake", {3.0f, 6.0f}},
    {"Enemy_Toby", {1.6f, 4.0f}},          {"Enemy_Assassin", {2.5f, 10.5f}},
    {"Animal_Kokko", {0.66f, 0.9f}},       {"Animal_Crow", {0.81f, 2.0f}},
    {"Animal_Egret", {0.62f, 2.0f}},       {"Animal_Pigeon", {0.35f, 1.0f}},
    {"", {1.5f, 4.0f}},
};

typedef struct Walker {
    uint64_t actor, ctl;     // 0 actor: free
    char name[64];
    int stepped, going;      // got a step in this pad read; does the list
    double moved, speed;     // metres not walked yet
    float weight, run;       // of the walk against the game's animation, of the run in the walk
    float phase;             // 0 to 1 through a round
    int fast, told;
    int clip[GAITS];
    float frames[GAITS], round[GAITS];   // round: metres
    int64_t last_us;
    Entry mine[GAITS];       // the game reads them until its next step
} Walker;

enum { WALKERS = 12 };       // the paths' eight, and some that are still fading out
static PlatMutex lock = PLAT_MUTEX_INIT;
static Walker walkers[WALKERS];
static int busy;             // atomic: how many are in use

#define RD(T, a) (*(volatile T *)(uintptr_t)(a))

static int set_index(void) {
    static int set = -2;
    if (set == -2) set = rt_patch_set("anim_player");
    return set;
}

int actor_walk_available(void) { return set_index() >= 0; }

static uint64_t read_ptr(uint64_t a) {
    uint64_t p = 0;
    return a && plat_mem_read(a, &p, 8) ? p : 0;
}

static uint64_t controller_of(uint64_t actor) {
    return read_ptr(read_ptr(read_ptr(read_ptr(actor + 0x228) + 0x40) + 0x18) + 0x18);
}

void actor_walk_step(uint64_t actor, const char *name, double moved, double speed) {
    if (set_index() < 0) return;
    plat_mutex_lock(&lock);
    Walker *w = 0, *empty = 0;
    for (int i = 0; i < WALKERS; i++) {
        if (walkers[i].actor == actor) w = &walkers[i];
        else if (!walkers[i].actor && !empty) empty = &walkers[i];
    }
    if (!w && empty && speed > STAND) {
        w = empty;
        *w = (Walker){.actor = actor};
        strncpy(w->name, name, sizeof w->name - 1);
        __atomic_add_fetch(&busy, 1, __ATOMIC_ACQ_REL);
    }
    if (w) {
        w->ctl = controller_of(actor);   // a new one when the game made his model anew
        w->stepped = 1, w->going = speed > STAND, w->speed = speed;
        w->moved += moved;
    }
    plat_mutex_unlock(&lock);
    if (w && !rt_patch_enabled(set_index())) rt_patch_switch(set_index(), 1);
}

void actor_walk_end_step(void) {
    if (!__atomic_load_n(&busy, __ATOMIC_ACQUIRE)) return;
    const int64_t now = frame_step_world_us();
    plat_mutex_lock(&lock);
    for (int i = 0; i < WALKERS; i++) {
        Walker *w = &walkers[i];
        if (!w->actor) continue;
        if (!w->stepped) w->going = 0;
        // faded out, or the game has not asked for his list for two seconds (he is gone, or another place is loaded)
        if (!w->stepped && (w->weight <= 0 || now < w->last_us || now - w->last_us > 2000000)) {
            w->actor = 0;
            __atomic_sub_fetch(&busy, 1, __ATOMIC_ACQ_REL);
        }
        w->stepped = 0;
    }
    plat_mutex_unlock(&lock);
}

// ---- his clips (the game's thread, in the site: the registry is in use, so its tables are there)

static uint64_t clip_data(uint64_t t, unsigned i) { return RD(uint64_t, RD(uint64_t, RD(uint64_t, t + 0x98) + i * 0x28ull)); }
static const char *text(uint64_t s) { return s ? (const char *)(uintptr_t)(s + 2) : ""; }   // after its length

static int is_one_of(const char *name, int gait) {
    for (int k = 0; k < 10 && clips[gait][k]; k++)
        if (!strcmp(clips[gait][k], name)) return k;
    return 99;
}

// Metres one round of the clip goes, 0 when it walks on the spot
static float root_travel(uint64_t data) {
    uint64_t bone = RD(uint64_t, data + 0x28);
    if (!bone || strcmp(text(RD(uint64_t, bone)), "Root")) return 0;
    uint32_t with_curve = RD(uint32_t, bone + 0x28) >> 6 & 0x3ff;
    if (!(with_curve & 0x200)) return 0;
    return fabsf(RD(float, RD(uint64_t, bone + 8) + 0x30ull * (unsigned)__builtin_popcount(with_curve & 0x1ff) + 0x28));
}

static int find_clips(Walker *w, uint64_t t) {
    unsigned n = RD(uint32_t, t + 0x90);
    if (n > 0x7fff) return 0;
    int kept = w->told;
    for (int g = 0; g < GAITS && kept; g++)   // the table changes with what is loaded
        if (w->clip[g] >= 0 && (w->clip[g] >= (int)n || is_one_of(text(RD(uint64_t, clip_data(t, (unsigned)w->clip[g]) + 8)), g) == 99))
            kept = 0;
    if (kept) return w->clip[WALK] >= 0 || w->clip[RUN] >= 0;
    int rank[GAITS] = {99, 99}, at_all = 0;
    w->clip[WALK] = w->clip[RUN] = -1;
    for (unsigned i = 0; i < n; i++) {
        const char *name = text(RD(uint64_t, clip_data(t, i) + 8));
        for (int g = 0; g < GAITS; g++) {
            int k = is_one_of(name, g);
            if (k < rank[g]) rank[g] = k, w->clip[g] = (int)i;
        }
    }
    size_t row = 0;
    while (strncmp(w->name, gaits[row].name, strlen(gaits[row].name))) row++;
    for (int g = 0; g < GAITS; g++) {
        if (w->clip[g] < 0) continue;
        uint64_t data = clip_data(t, (unsigned)w->clip[g]);
        w->frames[g] = (float)RD(int32_t, data + 0x40);
        w->round[g] = root_travel(data);
        if (w->frames[g] < 1) { w->clip[g] = -1; continue; }
        if (w->round[g] < 0.05f) w->round[g] = gaits[row].speed[g] * w->frames[g] / FPS;
        at_all = 1;
    }
    if (!w->told)
        rt_log("actor path: %s %s%s%s%s%s (%.2f and %.2f m/s, %u clips)", w->name, at_all ? "has" : "has no walking animation and glides",
               w->clip[WALK] >= 0 ? " " : "", w->clip[WALK] >= 0 ? clips[WALK][rank[WALK]] : "", w->clip[RUN] >= 0 ? " " : "",
               w->clip[RUN] >= 0 ? clips[RUN][rank[RUN]] : "", w->clip[WALK] >= 0 ? (double)(w->round[WALK] * FPS / w->frames[WALK]) : 0,
               w->clip[RUN] >= 0 ? (double)(w->round[RUN] * FPS / w->frames[RUN]) : 0, n);
    w->told = 1;
    return at_all;
}

static float towards(float v, float to, float step) { return v < to ? fminf(v + step, to) : fmaxf(v - step, to); }

static void walk(Walker *w, uint64_t ctl) {
    uint64_t reg = RD(uint64_t, ctl + 0x28), in = reg ? RD(uint64_t, reg + 8) : 0, t = in ? RD(uint64_t, in + 0x40) : 0;
    uint64_t list = RD(uint64_t, ctl + 0xf8);
    if (!t || !list || RD(uint32_t, list) > LIST_CAP) return;
    const int64_t us = frame_step_world_us();
    const float dt = us > w->last_us && us - w->last_us < 250000 ? (float)(us - w->last_us) / 1e6f : 0;
    w->last_us = us;
    const double moved = w->moved;
    w->moved = 0;
    if (!find_clips(w, t)) { w->weight = 0; return; }

    // Walk or run: the change is where both would have to be stretched as much, with some slack against flicker
    float speed[GAITS];
    for (int g = 0; g < GAITS; g++) speed[g] = w->clip[g] >= 0 ? w->round[g] * FPS / w->frames[g] : 0;
    if (w->clip[RUN] < 0) w->fast = 0;
    else if (w->clip[WALK] < 0) w->fast = 1;
    else w->fast = w->speed > sqrt((double)speed[WALK] * speed[RUN]) * (w->fast ? 0.9 : 1.1);
    const float target = w->fast ? 1 : 0;
    w->run = w->weight <= 0 ? target : towards(w->run, target, dt / FADE_S);
    w->weight = towards(w->weight, w->going ? 1 : 0, dt / FADE_S);
    if (w->weight <= 0) return;

    // Both clips start on the same foot, so one phase does for both
    const float round = w->clip[WALK] < 0 ? w->round[RUN] : w->clip[RUN] < 0 ? w->round[WALK]
                      : w->round[WALK] + (w->round[RUN] - w->round[WALK]) * w->run;
    const float natural = w->fast ? speed[RUN] : speed[WALK];
    double go = moved;
    if (dt > 0) go = fmin(go, natural * CADENCE_MAX * dt);
    w->phase = fmodf(w->phase + (float)(go / round), 1.f);

    uint32_t n = RD(uint32_t, list), kept = 0;
    uint64_t *at = (uint64_t *)(uintptr_t)RD(uint64_t, list + 8);
    const Entry *like = 0;
    for (uint32_t i = 0; i < n; i++) {
        const Entry *e = (const Entry *)(uintptr_t)at[i];
        if (e->slot == 0 && !(e->flags & F_ADDED) && (!like || e->weight > like->weight)) like = e;
    }
    if (!like) return;
    const Entry as = *like;
    for (uint32_t i = 0; i < n; i++) {
        Entry *e = (Entry *)(uintptr_t)at[i];
        if (e->slot == 0) {
            if (w->weight >= 1) continue;
            e->weight *= 1 - w->weight;
        } else if (e->slot > 0 && e->slot <= 3 && w->weight >= 0.5f &&   // changes over halfway
                   (e->clip == as.clip || e->clip == w->clip[WALK] || e->clip == w->clip[RUN])) {
            // the walk's own clips too: the game may keep a slot's entries for another step
            const int g = w->clip[RUN] >= 0 && (w->run >= 0.5f || w->clip[WALK] < 0) ? RUN : WALK;
            e->clip = (uint16_t)w->clip[g];
            e->frames = w->frames[g], e->ratio = w->phase, e->frame = w->phase * w->frames[g];
            e->flags &= (uint16_t)~(F_DONE | F_SAME);
        }
        at[kept++] = at[i];
    }
    for (int g = 0; g < GAITS; g++) {
        const float share = g == RUN ? w->run : 1 - w->run;
        if (w->clip[g] < 0 || share <= 0 || kept >= LIST_CAP) continue;
        Entry *e = &w->mine[g];
        *e = as;
        e->clip = (uint16_t)w->clip[g];
        e->weight = w->weight * share;
        e->frames = w->frames[g], e->ratio = w->phase, e->frame = w->phase * w->frames[g];
        e->flags &= (uint16_t)~(F_DONE | F_SKIP | F_ADDED | F_SAME);
        e->slot = 0, e->bone = -1, e->blend = -1;
        at[kept++] = (uint64_t)(uintptr_t)e;
    }
    RD(uint32_t, list) = kept;
}

void actor_walk_list(uint64_t ctl) {
    if (!ctl || !__atomic_load_n(&busy, __ATOMIC_ACQUIRE)) return;
    plat_mutex_lock(&lock);
    for (int i = 0; i < WALKERS; i++)
        if (walkers[i].actor && walkers[i].ctl == ctl) walk(&walkers[i], ctl);
    plat_mutex_unlock(&lock);
}

#else
int actor_walk_available(void) { return 0; }
void actor_walk_step(uint64_t actor, const char *name, double moved, double speed) { (void)actor, (void)name, (void)moved, (void)speed; }
void actor_walk_end_step(void) {}
void actor_walk_list(uint64_t controller) { (void)controller; }
#endif
