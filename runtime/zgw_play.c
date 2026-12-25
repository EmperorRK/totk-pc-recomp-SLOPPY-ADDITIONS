// ZGW patches that change how the mod plays: switches under ZGW in the Mods tab (mods_patches.c code_patches_scan), each off by default
// and live. The pose menu on the ability wheel is in zgw_wheel.c, the chest mimics are in randomizer.c.
//
// - the body pose picked in ZGW's pose menu, held in normal play (MOD_PATCH_POSE_PLAY)
// - the expression picked there, in normal play (MOD_PATCH_FACE_PLAY)
// - a pose now and then while the player is left alone (MOD_PATCH_IDLE_POSES)
// - the gear Link carries hides while nothing is going on (MOD_PATCH_AUTO_GEAR)
// - the Hylian Hood goes up in rain, snow and cold and down after it (MOD_PATCH_AUTO_HOOD)
// - a key or combo that steps through the favorite poses (TOTK_ZGW_POSE_KEY, TOTK_ZGW_POSE_PAD, TOTK_ZGW_POSES)
//
// A pose is held by the animation player (anim_player.c anim_pose) while the character stands still with nothing in his
// hands. Which one: the key's, else the one picked in ZGW's menu, else the idle one.
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "actors.h"
#include "anim_player.h"
#include "armor_sets.h"
#include "cfg.h"
#include "dispatch.h"
#include "garments.h"
#include "host.h"
#include "layout.h"
#include "mods.h"
#include "platform/platform.h"
#include "world_state.h"
#include "zgw_play.h"

#if __has_include("patches.h")
#include "patches.h"
#endif

// ---- what was picked in ZGW's menu
//
// ZGW keeps the body pose that was picked, until it is picked again, and puts it into the selfie camera's animation. The
// name of a pose is the name of its animation, which is loaded with the player's others, so the animation player can
// show it in play (anim_player.c anim_pose: while the character stands still).
//
// Where ZGW keeps it: the plugin has one text "SelfCameraPose", the state of the selfie camera it looks for. The code
// that uses the text has loaded the picked pose just before:
//     adrp Xa, page / add Xa, Xa, #low / ldar Xp, [Xa] / cbz or cbnz Xp      Xp: the pose, NULL for none
// and a pose starts with a pointer to its name. The place is looked up by that code, so it holds for other builds of ZGW;
// where it is not found, the patches that need it do nothing and say so in the log. The expression picked is kept the
// same way, in the eight bytes before it.
#define POSE_STATE "SelfCameraPose"
#define POSE_PREFIX "ZGW_Selfie_SP_"
#define FACE_PREFIX "ZGW_Selfie_Face_SP_"

static int adrp_add(const uint32_t *i, uint64_t pc, unsigned *reg, uint64_t *at) {
    if ((i[0] & 0x9f000000u) != 0x90000000u || (i[1] & 0xffc00000u) != 0x91000000u) return 0;
    *reg = i[0] & 31;
    if ((i[1] >> 5 & 31) != *reg || (i[1] & 31) != *reg) return 0;
    int64_t pages = (int64_t)((uint64_t)((i[0] >> 5 & 0x7ffff) << 2 | (i[0] >> 29 & 3)) << 43) >> 43;
    *at = (pc & ~0xfffull) + (uint64_t)(pages * 4096) + (i[1] >> 10 & 0xfff);
    return 1;
}

static uint64_t pose_place(const RtLoaded *m) {
    uint64_t text = 0;
    size_t len = sizeof POSE_STATE;
    if (!plat_mem_readable(m->base, m->size)) return 0;
    const uint8_t *p = (const uint8_t *)(uintptr_t)m->base;
    for (uint64_t i = 1; i + len <= m->size && !text; i++)   // a text of its own, not the end of FaceSelfCameraPose
        if (p[i] == POSE_STATE[0] && !p[i - 1] && !memcmp(p + i, POSE_STATE, len)) text = m->base + i;
    if (!text) return 0;
    for (uint64_t o = 0; o + 8 <= m->text_end; o += 4) {
        unsigned reg;
        uint64_t at;
        if (!adrp_add((const uint32_t *)(uintptr_t)(m->base + o), m->base + o, &reg, &at) || at != text) continue;
        for (uint64_t back = 4; back <= 160 && back <= o; back += 4) {
            const uint32_t *i = (const uint32_t *)(uintptr_t)(m->base + o - back);
            if (back < 16 || !adrp_add(i, m->base + o - back, &reg, &at)) continue;
            if ((i[2] & 0xfffffc00u) == 0xc8dffc00u && (i[2] >> 5 & 31) == reg &&   // ldar Xp, [Xa]
                (i[3] & 0xfe000000u) == 0xb4000000u && (i[3] & 31) == (i[2] & 31) && at > m->base && at < m->base + m->size)
                return at;
        }
    }
    return 0;
}

static uint64_t place;   // of the picked pose, 0 not found

static void find_place(void) {
    static int looked;
    if (looked) return;
    looked = 1;
    for (int i = 0; !place && i < ldr_count(); i++)
        if (ldr_module(i)->plugin) place = pose_place(ldr_module(i));
    rt_log("zgw poses: %s", place ? "the picked pose and expression are found" : "this ZGW keeps the picked pose elsewhere; it stays in the selfie camera");
}

// The name of what is picked at that place, "" for none
static void picked(uint64_t at, const char *prefix, char name[ANIM_NAME]) {
    uint64_t entry = 0, text = 0;
    memset(name, 0, ANIM_NAME);
    if (!at || !plat_mem_read(at, &entry, 8) || !entry || !plat_mem_read(entry, &text, 8) || !text) return;
    for (size_t i = 0; i + 1 < ANIM_NAME && plat_mem_read(text + i, &name[i], 1) && name[i]; i++) {}
    name[ANIM_NAME - 1] = 0;
    if (strncmp(name, prefix, strlen(prefix))) name[0] = 0;
}

// ---- the poses ZGW has, and the favorites among them

#define POSES_MAX 256
typedef struct { char id[12]; } PoseId;    // what follows POSE_PREFIX: "001"
static PoseId poses[POSES_MAX];
static int nposes;                         // set once, before `listed`
static _Atomic int listed;                 // 0 not read yet, 1 there, -1 none
static _Atomic int current = -1;           // the pose held or waiting for the character to stand still, -1 none

static int list_poses(void) {
    int is = atomic_load(&listed);
    if (is) return is > 0;
    static _Atomic int reading;
    if (atomic_exchange(&reading, 1)) return 0;
    const char *path = mods_zgw_poses();
    uint64_t n = 0;
    char *txt = path ? (char *)plat_file_read(path, &n) : NULL;   // NUL-terminated
    for (const char *p = txt; p && nposes < POSES_MAX && (p = strstr(p, "\"" POSE_PREFIX));) {
        p += sizeof POSE_PREFIX;
        size_t len = strcspn(p, "\"");
        if (!len || len >= sizeof poses[0].id || strcspn(p, "|\"\n") != len) continue;
        memcpy(poses[nposes].id, p, len);
        nposes++;
    }
    free(txt);
    atomic_store(&listed, nposes ? 1 : -1);
    return nposes > 0;
}

static int pose_index(const char *name) {
    if (strncmp(name, POSE_PREFIX, sizeof POSE_PREFIX - 1) || !list_poses()) return -1;
    for (int i = 0; i < nposes; i++)
        if (!strcmp(poses[i].id, name + sizeof POSE_PREFIX - 1)) return i;
    return -1;
}

// Whether TOTK_ZGW_POSES ("001|014") names the pose
static int in_list(const char *list, const char *id) {
    size_t n = strlen(id);
    for (const char *p = list; *p; p += strcspn(p, "|"), p += *p == '|')
        if (strcspn(p, "|") == n && !strncmp(p, id, n)) return 1;
    return 0;
}

// The favorites' indices in ZGW's order; every pose while there is none
static int choices(uint8_t out[POSES_MAX]) {
    const char *list = cfg_value("TOTK_ZGW_POSES");
    int n = 0;
    for (int i = 0; i < nposes; i++)
        if (in_list(list, poses[i].id)) out[n++] = (uint8_t)i;
    for (int i = 0; !n && i < nposes; i++) out[i] = (uint8_t)i;
    return n ? n : nposes;
}

int zgw_poses_available(void) { return anim_available() && mods_zgw_poses() && list_poses(); }

const char *zgw_pose_shown(void) {
    int i = atomic_load(&current);
    return i >= 0 ? poses[i].id : "";
}

int zgw_pose_favorites(void) {
    int n = 0;
    for (int i = 0; list_poses() && i < nposes; i++) n += in_list(cfg_value("TOTK_ZGW_POSES"), poses[i].id);
    return n;
}

int zgw_pose_is_favorite(const char *id) { return in_list(cfg_value("TOTK_ZGW_POSES"), id); }

void zgw_pose_favorite(const char *id, int on) {
    char out[POSES_MAX * 5] = "";
    size_t n = 0;
    for (int i = 0; list_poses() && i < nposes; i++) {
        int keep = !strcmp(poses[i].id, id) ? on : in_list(cfg_value("TOTK_ZGW_POSES"), poses[i].id);
        if (keep && n + strlen(poses[i].id) + 2 < sizeof out) n += (size_t)snprintf(out + n, sizeof out - n, "%s%s", n ? "|" : "", poses[i].id);
    }
    cfg_set("TOTK_ZGW_POSES", out);
}

// ---- the pose held in play

static int stepped = -1;    // the key's pose, -1 none (the pad read's thread, as all below)

void zgw_pose_next(void) {
    if (!zgw_poses_available()) return;
    uint8_t pick[POSES_MAX];
    int n = choices(pick), to = 0;
    if (stepped >= 0) {     // on to the next one, and after the last back to the game's own standing
        while (to < n && pick[to] <= stepped) to++;
    }
    stepped = to < n ? pick[to] : -1;
    rt_log("zgw poses: the key: %s", stepped >= 0 ? poses[stepped].id : "none");
}

enum { IDLE_FIRST_MS = 20000, IDLE_HOLD_MS = 12000, IDLE_REST_MS = 15000 };

// The idle pose: after a while without a button and without a step, a random one, a rest, another one
static int idle_pose(const WorldState *w, uint64_t now, int buttons) {
    static float at[3];
    static uint64_t since;   // of this stretch of standing or posing
    static int pose = -1, last = -1, rested;
    static uint32_t rnd;
    float dx = w->player[0] - at[0], dy = w->player[1] - at[1], dz = w->player[2] - at[2];
    if (!mods_code_patch_on(MOD_PATCH_IDLE_POSES) || !w->ok || w->covered || w->paused || buttons ||
        dx * dx + dy * dy + dz * dz > 0.05f * 0.05f || !since || !zgw_poses_available()) {
        memcpy(at, w->player, sizeof at);
        since = now, pose = -1, rested = 0;
        return -1;
    }
    uint64_t t = now - since;
    if (pose >= 0) {
        if (t >= IDLE_HOLD_MS) pose = -1, since = now, rested = 1;
    } else if (t >= (rested ? IDLE_REST_MS : IDLE_FIRST_MS)) {
        uint8_t pick[POSES_MAX];
        int n = choices(pick);
        rnd = (rnd ^ (uint32_t)now) * 1664525u + 1013904223u;
        int k = (int)((rnd >> 8) % (uint32_t)n);
        if (n > 1 && pick[k] == last) k = (k + 1) % n;
        pose = last = pick[k], since = now;
        rt_log("zgw poses: idle: %s", poses[pose].id);
    }
    return pose;
}

static void poses_step(const WorldState *w, uint64_t now, int buttons) {
    static char was[ANIM_NAME], face_was[ANIM_NAME];
    static int shown = -1;
    static uint64_t looked;
    static int chosen = -1;
    int idle = idle_pose(w, now, buttons);
    if (now - looked >= 100) {
        looked = now;
        int body = mods_code_patch_on(MOD_PATCH_POSE_PLAY), face = mods_code_patch_on(MOD_PATCH_FACE_PLAY);
        if ((body || face) && anim_available()) find_place();
        char name[ANIM_NAME] = "";
        if (body || stepped >= 0) picked(place, POSE_PREFIX, name);
        if (strcmp(name, was) && *name) stepped = -1;   // a new pick in ZGW's menu ends the key's
        memcpy(was, name, sizeof was);
        chosen = body ? pose_index(name) : -1;
        if (face) picked(place ? place - 8 : 0, FACE_PREFIX, name);
        else name[0] = 0;
        if (strcmp(name, face_was)) {
            AnimStatus s;
            anim_status(ANIM_FACE, &s);
            if (*name) anim_play(ANIM_FACE, name);
            else if (!strcmp(s.name, face_was)) anim_stop(ANIM_FACE);   // not one chosen on the Poses page since
            memcpy(face_was, name, sizeof face_was);
        }
    }
    int want = stepped >= 0 ? stepped : chosen >= 0 ? chosen : idle;
    if (want == shown) return;
    shown = want;
    atomic_store(&current, want);
    char name[ANIM_NAME] = "";
    if (want >= 0) snprintf(name, sizeof name, "%s%s", POSE_PREFIX, poses[want].id);
    anim_pose(name);
}

// ---- the gear hides by itself
//
// ZGW has a switch for each part of the gear in its menu (battery, pouch, weapon, bow, shield, sheaths). Its drawing code
// looks at the six bits in its memory, and a weapon in use shows whatever they say. The save has the player's own
// choice, which ZGW reads into them every frame. While nothing is going on this patch answers that one read with all six;
// otherwise, and for every other read (ZGW's menu), the save's own value goes through.

enum { GEAR_ALL = 63, GEAR_STAY_MS = 5000 };
#define GEAR_ENEMY_M 20.0f

static uint64_t read_ptr(uint64_t a) {
    uint64_t p = 0;
    return a && plat_mem_read(a, &p, 8) && p >= 0x100000000ull ? p : 0;
}

// Whether the weapon, bow or shield is in Link's hands. The offsets are fuse_hide.c's; the state is what ZGW looks at
// (piece +0x3d0 bit 0: it has one, +0x3d4: 2 and 4 put away).
static int gear_drawn(void) {
    uint64_t parts = read_ptr(frame_player_actor() ? frame_player_actor() + 0x228 : 0), gear = read_ptr(parts ? parts + 0x230 : 0);
    static const uint8_t places[] = {0, 3, 4};
    for (int k = 0; gear && k < 3; k++) {
        uint64_t link = gear + 0x20 + 0x18ull * places[k], data = read_ptr(link + 8);
        uint32_t want = 0, id = 0, state[2] = {0};
        if (!data || !plat_mem_read(link + 0x10, &want, 4) || !plat_mem_read(data + 0x48, &id, 4) || id != want) continue;
        uint64_t actor = read_ptr(data + 0x40), own = read_ptr(actor ? actor + 0x228 : 0), piece = read_ptr(own ? own + 0x208 : 0);
        if (!piece || read_ptr(piece + 0x18) != actor || !plat_mem_read(piece + 0x3d0, state, sizeof state)) continue;
        if ((state[0] & 1) && state[1] != 2 && state[1] != 4) return 1;
    }
    return 0;
}

static int enemy_near(void) {
    ActorInfo e[ACTORS_NEAR];
    if (!actors_supported()) return 0;
    actors_want(ACTORS_ENEMIES);
    int n = actors_enemies(e, NULL);
    for (int i = 0; i < n; i++)   // a chest mimic is not given away
        if (e[i].hp > 0 && e[i].dist < GEAR_ENEMY_M && !strstr(e[i].name, "Mimic")) return 1;
    return 0;
}

#ifdef RT_PATCH_PAGE
static _Atomic int gear_hidden;
static uint64_t gear_read, gear_back;   // the game's function, and where ZGW's read of the mask returns to; set before the hook

// In place of the game's function ZGW reads a number from the save with: x1 the result, w0 whether there is one
static void host_gear(Cpu *c) {
    uint64_t out = c->x[1];
    int mine = c->x[30] == gear_back && atomic_load_explicit(&gear_hidden, memory_order_relaxed);
    rt_call(c, gear_read, 0);
    if (!mine) return;
    *(uint32_t *)(uintptr_t)out = GEAR_ALL;
    c->x[0] = 1;
}

__attribute__((constructor)) static void gear_register(void) { rt_register_host(RT_PATCH_PAGE + 0x7c0, host_gear); }

static int gear_hook(void) {
    static int is;   // 0 not tried yet, 1 in place, -1 cannot
    if (is) return is > 0;
    uint64_t *at = plugins_zgw_gear_read(&gear_back), fn = 0;
    if (at && (!plat_mem_read((uint64_t)(uintptr_t)at, &fn, 8) || !fn)) return 0;   // ZGW has not looked it up yet
    if (at) {
        gear_read = fn;
        __atomic_store_n(at, RT_PATCH_PAGE + 0x7c0, __ATOMIC_RELEASE);
    } else {
        rt_log("zgw gear: not this ZGW; nothing hides by itself");
    }
    is = at ? 1 : -1;
    return is > 0;
}

static void gear_step(const WorldState *w, uint64_t now) {
    static uint64_t looked, busy_at;
    static int hides;
    int on = mods_code_patch_on(MOD_PATCH_AUTO_GEAR);
    if ((!on && !hides) || now - looked < 100) return;
    looked = now;
    if (!gear_hook()) return;
    int why = !on || !w->ok ? 0 : gear_drawn() ? 1 : enemy_near() ? 2 : 0;
    if (why || !on || !w->ok) busy_at = now;
    int hide = now - busy_at >= GEAR_STAY_MS;
    if (hide == hides) return;
    hides = hide;
    atomic_store(&gear_hidden, hide);
    rt_log("zgw gear: %s", hide ? "hidden" : why == 1 ? "shown, in hand" : why == 2 ? "shown, an enemy is near" : "the player's own choice");
}
#else
static void gear_step(const WorldState *w, uint64_t now) { (void)w, (void)now; }
#endif

// ---- the hood follows the weather

enum { HOOD_UP_MS = 3000, HOOD_DOWN_MS = 10000 };

static void hood_step(const WorldState *w, uint64_t now) {
    static int is = -1, next = -1;
    static uint64_t since, looked;
    if (now - looked < 500) return;
    looked = now;
    if (!mods_code_patch_on(MOD_PATCH_AUTO_HOOD) || !w->ok) {
        is = next = -1;
        return;
    }
    if (w->covered || w->paused) return;
    int wet = w->cave < 0.5f && w->weather >= WS_RAIN && w->weather != WS_CAVE_RAIN;
    int want = wet || armor_cold();
    if (want != next) next = want, since = now;
    if (want == is || now - since < (want ? HOOD_UP_MS : HOOD_DOWN_MS)) return;
    is = want;   // once for each change: the hood key's choice stays until the weather changes again
    rt_log("zgw hood: %s (weather %d, cold %d)", want ? "up" : "down", w->weather, armor_cold());
    armor_hood_put(want);
}

void zgw_play_step(int buttons) {
    if (!mods_zgw_poses()) return;
    WorldState w = {0};
    world_state_get(&w);
    uint64_t now = plat_now_ms();
    poses_step(&w, now, buttons);
    gear_step(&w, now);
    hood_step(&w, now);
}
