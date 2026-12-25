// Actor sequences: a spawned actor, Link, or a creature or person in view travels along a path, by itself or while the
// camera travels along another one.
//
// A path is recorded with the free camera and given to an actor (the Camera paths page); the camera path is then free
// for the next one. While it runs, the actor is put at the path's place for that moment at every pad read, with the
// call the free camera's teleport moves Link with (freecam.c force_set_matrix), looking the way he travels. His legs
// follow with his own walking or running clip (actor_walk.c); his mind stays his own. When it ends he stands where the
// path ended.
//
// Which actor: the spawner's last one, Link, or the creature or person nearest to the middle of the picture, looked up
// in the game's table of live actors (a record of 0x60 bytes each: +0x40 the actor, +0x48 its id). An actor is
// remembered by its pointer, id and name and looked at again before every move, as the game frees actors on its own.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "actor_path.h"
#include "actor_walk.h"
#include "cfg.h"
#include "cpu.h"
#include "garments.h"
#include "host.h"
#include "input.h"
#include "layout.h"
#include "map_travel.h"
#include "platform/platform.h"
#include "spawner.h"
#include "true_pause.h"
#include "ui/menu.h"
#include "ui_text.h"

typedef struct { uint64_t move, records, count; } Game;
static const Game g121 = {0x6BA86C, 0x47222A0, 0x4722298}, g143 = {0x45CE70, 0x3AD6DB8, 0x3AD6DB0};
static const Game *game(void) { return rt_game_version == 121 ? &g121 : rt_game_version == 143 ? &g143 : 0; }

int actor_path_supported(void) { return game() != 0; }

typedef struct {
    uint64_t actor;
    uint32_t id;
    char name[64];
    int ground, walk;
    int moving;            // on his way: last is where he was put before
    float last[3];
    double speed;          // m/s along the path
    float facing[2];   // sine and cosine of the way he last travelled
    FcKey keys[FCP_MAX_KEYS];
    FcPlan plan;
} Track;

static PlatMutex lock = PLAT_MUTEX_INIT;
static Track tracks[ACTOR_PATHS];
static int count, give_whom = -1, give_ground, give_walk;
static int playing;           // on their own
static uint64_t play_since;

static int actor_name(uint64_t actor, char out[64]) {   // +0x218 points to it
    uint64_t p = 0;
    memset(out, 0, 64);
    return plat_mem_read(actor + 0x218, &p, 8) && p && plat_mem_read(p, out, 63) && *out;
}

static int still_there(const Track *t) {
    uint32_t id = 0;
    char name[64];
    return plat_mem_read(t->actor + 0x10, &id, 4) && id == t->id && actor_name(t->actor, name) && !strcmp(name, t->name);
}

// The creature or person nearest to the middle of the free camera's picture, up to 80 m away and 15 degrees off it
static uint64_t in_the_middle(const Game *g) {
    static const char *const kinds[] = {"Enemy_", "Npc_", "Animal_", "GameRomHorse", "UMii_"};
    FreecamTelemetry tm;
    freecam_get_telemetry(&tm);
    if (tm.state == FREECAM_OFF || !tm.started) return 0;
    const double yaw = tm.yaw_deg * FCP_PI / 180, pitch = tm.pitch_deg * FCP_PI / 180;
    const double fwd[3] = {sin(yaw) * cos(pitch), sin(pitch), cos(yaw) * cos(pitch)};
    uint64_t records = 0, best = 0;
    uint32_t n = 0;
    double best_cos = cos(15 * FCP_PI / 180);
    if (!plat_mem_read(MOD_MAIN_BASE + g->records, &records, 8) || !plat_mem_read(MOD_MAIN_BASE + g->count, &n, 4) || n > 65536) return 0;
    for (uint32_t i = 0; i < n; i++) {
        struct { uint64_t actor; uint32_t id; } r;
        float at[3];
        char name[64];
        if (!plat_mem_read(records + i * 0x60ull + 0x40, &r, 12) || !r.actor || r.id == ~0u) continue;
        if (!plat_mem_read(r.actor + 0x2b4, at, sizeof at) || !isfinite(at[0] + at[1] + at[2])) continue;
        double d[3] = {at[0] - tm.pos[0], at[1] + 0.8 - tm.pos[1], at[2] - tm.pos[2]};
        double len = sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (len < 0.5 || len > 80) continue;
        double c = (d[0] * fwd[0] + d[1] * fwd[1] + d[2] * fwd[2]) / len;
        if (c <= best_cos || !actor_name(r.actor, name)) continue;
        for (size_t k = 0; k < sizeof kinds / sizeof *kinds; k++)
            if (!strncmp(name, kinds[k], strlen(kinds[k]))) best = r.actor, best_cos = c;
    }
    return best;
}

static void give(const Game *g, int whom, int ground, int walk) {   // under lock
    uint64_t actor = whom == ACTOR_PATH_LINK ? frame_player_actor() : whom == ACTOR_PATH_CENTRE ? in_the_middle(g) : spawner_last();
    char name[64];
    uint32_t id = 0;
    if (!actor || !actor_name(actor, name) || !plat_mem_read(actor + 0x10, &id, 4)) {
        menu_toast(UI_ACTOR_PATH_NOBODY, 2500);
        return;
    }
    int i = 0;
    while (i < count && (tracks[i].actor != actor || tracks[i].id != id)) i++;
    if (i == ACTOR_PATHS) {
        menu_toast(UI_ACTOR_PATH_FULL, 2500);
        return;
    }
    Track *t = &tracks[i];
    if (freecam_path_sequence(t->keys, &t->plan) < 2) {
        if (i < count) *t = tracks[--count];
        menu_toast(UI_FREECAM_PATH_SHORT, 2500);
        return;
    }
    t->actor = actor, t->id = id, t->ground = ground, t->walk = walk, t->moving = 0, t->speed = 0;
    t->facing[0] = 0, t->facing[1] = 1;
    memcpy(t->name, name, sizeof t->name);
    if (i == count) count++;
    rt_log("actor path: %s takes a path of %d keyframes, %.1f s", name, t->plan.n, t->plan.seconds);
    menu_toast(UI_ACTOR_PATH_GIVEN, 2000);
}

void actor_path_give(int whom, int ground, int walk) {
    plat_mutex_lock(&lock);
    give_ground = ground, give_walk = walk;
    __atomic_store_n(&give_whom, whom, __ATOMIC_RELEASE);
    plat_mutex_unlock(&lock);
}

void actor_path_forget(void) {
    plat_mutex_lock(&lock);
    count = playing = 0;
    plat_mutex_unlock(&lock);
}

int actor_path_count(char *names, size_t cap) {
    if (cap) *names = 0;
    plat_mutex_lock(&lock);
    int n = count;
    for (int i = 0; i < n; i++) {
        size_t len = strlen(names);
        if (len < cap) snprintf(names + len, cap - len, "%s%s", i ? ", " : "", tracks[i].name);
    }
    plat_mutex_unlock(&lock);
    return n;
}

void actor_path_play(int on) {
    plat_mutex_lock(&lock);
    playing = on && count;
    play_since = plat_now_ns();
    plat_mutex_unlock(&lock);
}

int actor_path_playing(void) {
    plat_mutex_lock(&lock);
    int p = playing;
    plat_mutex_unlock(&lock);
    return p;
}

static int running;   // atomic: as of the last pad read
int actor_path_running(void) { return __atomic_load_n(&running, __ATOMIC_ACQUIRE); }

static void put(Cpu *c, const Game *g, Track *t, double second) {
    FcKey at, next;
    double end = t->plan.seconds, ahead = fmin(second + 0.05, end), from = ahead - 0.05;
    fcp_sequence_at(t->keys, &t->plan, second, &at);
    FcKey a;
    fcp_sequence_at(t->keys, &t->plan, from, &a), fcp_sequence_at(t->keys, &t->plan, ahead, &next);
    double dx = next.pos[0] - a.pos[0], dz = next.pos[2] - a.pos[2], len = sqrt(dx * dx + dz * dz);
    if (len > 0.005) t->facing[0] = (float)(dx / len), t->facing[1] = (float)(dz / len);   // a tenth of a metre a second
    float to[3] = {(float)at.pos[0], (float)at.pos[1], (float)at.pos[2]}, hit[3];
    if (t->ground) {
        const float top[3] = {to[0], to[1] + 1.5f, to[2]}, down[3] = {to[0], to[1] - 80.f, to[2]};
        if (map_travel_ray(c, top, down, hit)) to[1] = hit[1];
    }
    if (t->walk) {
        // In the air he has nothing to walk on: his own height more than half a metre over the floor
        const float top[3] = {to[0], to[1] + 0.5f, to[2]}, down[3] = {to[0], to[1] - 0.5f, to[2]};
        const int stands = t->ground || map_travel_ray(c, top, down, hit);
        const double v = len / 0.05, moved = t->moving ? hypot(to[0] - t->last[0], to[2] - t->last[2]) : 0;
        if (v < 40) t->speed = v;   // more is a cut from one place to the next
        actor_walk_step(t->actor, t->name, moved < 2 ? moved : 0, stands && second < end ? t->speed : 0);
        memcpy(t->last, to, sizeof to);
        t->moving = 1;
    }
    // upright, facing (sin, 0, cos): the columns are his right, up and forward
    const float s = t->facing[0], k = t->facing[1];
    const float m[12] = {k, 0, s, to[0], 0, 1, 0, to[1], -s, 0, k, to[2]};
    Cpu keep = *c;
    uint64_t frame = (c->sp - 0x100) & ~15ull;
    memcpy((void *)(uintptr_t)frame, m, sizeof m);
    c->sp = frame;
    rt_call(c, MOD_MAIN_BASE + g->move, 3, t->actor, frame, (uint64_t)0);
    *c = keep;
}

void actor_path_guest(Cpu *c) {
    const Game *g = game();
    if (!g) return;
    if (__atomic_load_n(&give_whom, __ATOMIC_ACQUIRE) < 0 && !__atomic_load_n(&count, __ATOMIC_ACQUIRE)) {
        __atomic_store_n(&running, 0, __ATOMIC_RELEASE);
        actor_walk_end_step();
        return;
    }
    static FreecamPathInfo pi;
    plat_mutex_lock(&lock);
    if (give_whom >= 0) {
        give(g, give_whom, give_ground, give_walk);
        __atomic_store_n(&give_whom, -1, __ATOMIC_RELEASE);
    }
    freecam_path_info(&pi);
    // With the camera path they run on its clock, so pausing it, going to a second and repeating it take them along.
    double second = pi.playing ? pi.at : playing ? (plat_now_ns() - play_since) / 1e9 : -1.0, longest = 0;
    for (int i = 0; i < count; i++) {
        Track *t = &tracks[i];
        if (!still_there(t)) {
            rt_log("actor path: %s is gone", t->name);
            *t = tracks[--count];
            i--;
            continue;
        }
        longest = fmax(longest, t->plan.seconds);
        if (second < 0) t->moving = 0;
        else if (!true_pause_active()) put(c, g, t, fmin(second, t->plan.seconds));
    }
    if (playing && (!count || second > longest)) playing = 0;
    __atomic_store_n(&running, count && (pi.playing ? !pi.paused : playing), __ATOMIC_RELEASE);
    plat_mutex_unlock(&lock);
    if (!true_pause_active()) actor_walk_end_step();
}
