// The actor spawner: makes enemies, weapons, materials, Zonai devices, animals and objects in front of Link with the
// game's own ActorMgr::requestCreateActorAsync, or at the free camera or at typed coordinates, in any size, optionally with
// the gear, the drop and other values a placed actor of the map carries, and takes them away again with BaseProc::requestDelete; armor goes into the inventory. The Cheats tab's Spawn group (ui/cheats_tab.cpp
// spawn_rows) picks the actor and its options, the spawn-again key (input.c, TOTK_SPAWN_AGAIN_KEY / _PAD) repeats the
// last spawn, and the input script's SPAWN line asks for one by name (input_script.c).
//
// The list of actors by category is spawn_list.c's. A name typed into the menu's Actor name row is spawned as typed when
// the list does not know it: that is the way to everything else, and the player's choice.
//
// The calls, on the game thread that reads the pad (ov_input.c npad_states), as the free camera's teleport and the
// quick save do: the menu and the key only queue a request. Addresses (1.2.1 / 1.4.3 main+):
//   - ActorMgr::requestCreateActorAsync 0xAB92CC / 0x599670 and the ActorMgr instance 0x4722920 / 0x3AD7450. The 1.2.1
//     pair and the call's arguments are those of the MIT-licensed totk-mods by HanSoloBlaster and afiaka87 (bivouac
//     ActorRuntime.cpp requestSpawn, cryonis CryonisWorld.cpp spawnPillar); both versions' create call and the 1.4.3
//     instance come from the per-version symbol table inside the Dream Home Limit++ 2.0 module (by Mindstormman),
//     which names ActorMgr_requestCreateActorAsync and sActorMgrPtrPtr for every game version.
//     bool create(ActorMgr *, const char *const *name, const CreateArg *, BaseProcHandle * (NULL), u32 priority (1),
//                 NULL, NULL, NULL, bool (false), u32 *result, PreActor **preactor): the last three on the stack.
//     CreateArg (0x98 bytes): position at +0x00, 3x3 rotation rows at +0x0C, scale at +0x30, a name ("") at +0x40, the
//     property overrides at +0x58 (below) and flags 7 at +0x90. The actor shows up at [preactor + 0x20] once made.
//   - BaseProc::requestDelete(actor, reason 0) 0x83AA68 / 0x63BAA8. The 1.2.1 address is the totk-mods' (cryonis
//     Totk121Offsets.hpp kBaseProcRequestDelete); the 1.4.3 one was found by matching its callers in both
//     versions and checked by hand: the same state test (+0x24 in 7..11), flag test (+0x28 bit 17) and reason
//     mask (0x159).
//   - The property overrides (the game's OverwriteParam, the same table the map's placed actors carry their "Dynamic"
//     values in): a count of 32 at +0, a pointer to the entries at +8 (the table's +0x18), the number used at +0x10;
//     entries of 0xC8 bytes: the type at +0 (1 a string pointer, 2 an int, 3 a float, 4 a bool byte), a pointer to the key at +8 (the entry's
//     inline 0x80-byte buffer at +0x14, its size at +0x10) and the value at +0x98. That is the layout the game's
//     OverwriteParam::setInt (1.2.1 0xD4270C, 1.4.3 0xAF2B90) and its inlined string setter (1.2.1 0xD41BF0, for
//     Equipment_Attachment) write; the spawner writes the entries itself, so no setter address is needed. The keys:
//     EquipmentUser_Weapon / _Shield / _Bow and EquipmentUser_Attachment_Weapon (an enemy's gear and the fuse on its
//     weapon), Equipment_Attachment (the fuse of a weapon spawned on the ground) and Drop__DropActor (what a defeated
//     enemy leaves; the game looks at it before the actor's own drop table).
//   - Health: the actor's life component is at [actor+0x228]+0x2f8, its owner at +0x18 and a pointer to the life value at
//     +0x1830: current at +8, maximum at +0x18, both ints. The same offsets in both versions. The game reads an actor's maximum from its own files and has no override that lowers it, so the spawner
//     writes both numbers once the actor has its life, and again while the actor is still setting itself up.
//
// Armor is no use on the ground: a spawned piece hangs in the air and cannot be picked up. So a piece of armor goes into
// the inventory instead (spawner_frame), through the function every pickup, chest and event of the game ends in, which finds the
// free place, marks the piece as obtained and keeps the save's lists. All three take the pouch manager (the pointer at
// 1.2.1 0x46CBC98, 1.4.3 0x3A81678) but the first, and names as a pointer to a char pointer:
//   - bool kind(u32 *out, name) 0x1706D80 / 0x2195A40: the item's place in the inventory (4 armor), false for an actor
//     that is no item (no row in RSDB/PouchActorInfo).
//   - bool has(pouch, name, s32 count, bool, bool) 0x12E39C8 / 0xD62B58: whether Link carries that many. Called with
//     (1, false, true), as the receiving function itself asks before a one-of-a-kind item.
//   - bool add(pouch, name, fused item's name, u32 kind, s32 count, bool, reason, bool wear, ...) 0xCE0EEC / 0x20986B0:
//     false when there is no free place. The values are those of the game's own scripts (OneShotAddOrRemovePouchContent
//     1.2.1 0x1E74DB0, and the pickup at 0x1706D24): true and reason 0 (picked up); on the stack a u64 0 and five s32
//     -1 (no effect, no durability of its own), the place's output (NULL) and a true. It needs 54 KB of stack.
// The pad is read on several threads of the game, so the pad read only tells armor apart; the main loop makes the last two
// calls between frames, from the armor sets' site (armor_sets.c host_frame), whose patch set the first piece turns on.
//
// Every argument the game reads sits in this file's static storage, which outlives the request: the actor and gear
// names in an append-only pool (the game may keep a name's pointer), the argument and overrides in a ring of 256 slots,
// with no more than 128 actors asked for and not yet there, so a slot is used again only when its actor is made. A large
// group is asked for a few actors per pad read, not in one frame. The spawner remembers the actors it made (up to 512) to take them away;
// before the delete it checks that the pointer still holds an actor of the name it made, since the game frees actors
// on its own (killed, picked up, out of range).
#include <ctype.h>
#include <math.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "armor_sets.h"
#include "cfg.h"
#include "cpu.h"
#include "garments.h"
#include "host.h"
#include "input.h"
#include "layout.h"
#include "platform/platform.h"
#include "player_cheats.h"
#include "spawner.h"

typedef struct {
    uint64_t create, manager, remove;
    uint64_t pouch, kind, has, add;
} Game;
static const Game g121 = {0xAB92CC, 0x4722920, 0x83AA68, 0x46CBC98, 0x1706D80, 0x12E39C8, 0xCE0EEC},
                  g143 = {0x599670, 0x3AD7450, 0x63BAA8, 0x3A81678, 0x2195A40, 0xD62B58, 0x20986B0};
static const Game *game(void) { return rt_game_version == 121 ? &g121 : rt_game_version == 143 ? &g143 : 0; }

int spawner_supported(void) { return game() != 0; }

// ---- names the game reads: an append-only pool, so every pointer handed to the game stays valid

static char pool[64 * 1024];
static size_t pool_used;

// Under req_lock. The pooled copy of s ("" for an empty s), or NULL when the pool is full.
static const char *intern(const char *s) {
    if (!*s) return "";
    for (size_t at = 0; at < pool_used; at += strlen(pool + at) + 1)
        if (!strcmp(pool + at, s)) return pool + at;
    size_t n = strlen(s) + 1;
    if (pool_used + n > sizeof pool) return NULL;
    memcpy(pool + pool_used, s, n);
    pool_used += n;
    return pool + pool_used - n;
}

// ---- requests (menu, key, script) and the actors made

typedef struct {
    SpawnSetup s;
    const char *actor, *weapon, *shield, *bow, *fuse, *drop, *prop[SPAWN_PROP_MAX];   // pooled
} Request;
#define QUEUE 8
static Request queue[QUEUE], last;
// The request being made, and where its group stands (fixed when it starts, so all of it is in one place)
static struct { Request r; int on, at, made; unsigned result; float pos[3], right[3], fwd[3]; } job;
static int queued, have_last, remove_asked, report_asked, hurt_asked;
static PlatMutex req_lock = PLAT_MUTEX_INIT;
static struct { int code, n; unsigned result; const char *actor; } st;

typedef struct {
    uint64_t preactor, actor, asked_ns;
    const char *name;
    int doomed;           // Take away was asked while it was on its way: it goes when it is there
    int health, settle;   // the health asked for (0 none), and for how many more pad reads it is checked
} Made;
#define MADE 512
static Made made[MADE];

// Under req_lock: the result the menu shows, also logged
static void set_status(int code, int n, unsigned result, const char *actor) {
    st.code = code, st.n = n, st.result = result, st.actor = actor;
    static const char *const what[] = {"", "made", "the game made none", "no save is loaded", "took away",
                                       "the game has no actor manager now", "put into the inventory",
                                       "already in the inventory", "no room in the inventory for"};
    rt_log("spawner: %s %s: %d (result %u)", actor ? actor : "", what[code], n, result);
}

void spawner_setup_from_settings(SpawnSetup *s) {
    static const char *const off[] = {"TOTK_SPAWN_OFFSET_RIGHT", "TOTK_SPAWN_OFFSET_UP", "TOTK_SPAWN_OFFSET_FORWARD"};
    spawn_setup_init(s);
#define CLAMP(v, lo, hi) ((v) < (lo) ? (lo) : (v) > (hi) ? (hi) : (v))
    int n = cfg_int("TOTK_SPAWN_COUNT"), size = cfg_int("TOTK_SPAWN_SIZE"), d = cfg_int("TOTK_SPAWN_DISTANCE"),
        h = cfg_int("TOTK_SPAWN_HEALTH");
    s->count = CLAMP(n, 1, SPAWN_COUNT_MAX), s->size = CLAMP(size, 10, 1000), s->distance = CLAMP(d, 1, 30);
    s->health = CLAMP(h, 0, SPAWN_HEALTH_MAX);
    if (!spawn_setup_field(s, "place", cfg_value("TOTK_SPAWN_PLACE"))) s->place = SPAWN_AT_LINK;
    if (!spawn_setup_field(s, "spot", cfg_value("TOTK_SPAWN_SPOT"))) memset(s->spot, 0, sizeof s->spot);
    for (int i = 0; i < 3; i++) {
        int v = cfg_int(off[i]);
        s->offset[i] = (float)CLAMP(v, -100, 100);
    }
#undef CLAMP
}

void spawner_setup_to_settings(const SpawnSetup *s) {
    static const char *const off[] = {"TOTK_SPAWN_OFFSET_RIGHT", "TOTK_SPAWN_OFFSET_UP", "TOTK_SPAWN_OFFSET_FORWARD"};
    static const char *const places[] = {"link", "camera", "spot"};
    char v[96];
#define SET(key, ...) (snprintf(v, sizeof v, __VA_ARGS__), cfg_set(key, v))
    SET("TOTK_SPAWN_COUNT", "%d", s->count);
    SET("TOTK_SPAWN_SIZE", "%d", s->size);
    SET("TOTK_SPAWN_DISTANCE", "%d", s->distance);
    SET("TOTK_SPAWN_HEALTH", "%d", s->health);
    SET("TOTK_SPAWN_PLACE", "%s", places[s->place]);
    if (s->place == SPAWN_AT_SPOT) SET("TOTK_SPAWN_SPOT", "%g %g %g", s->spot[0], s->spot[1], s->spot[2]);
    for (int i = 0; i < 3; i++) SET(off[i], "%d", (int)lrintf(s->offset[i]));
#undef SET
}

int spawner_command(const char *line) {
    char actor[64] = "", word[160];
    int at = 0, n = 0;
    if (sscanf(line, "%63s%n", actor, &n) != 1) return 0;
    const char *rest = line + n + strspn(line + n, " ");
    if (!strcmp(actor, "remove")) {   // Take away spawned actors
        spawner_remove_all();
        return 1;
    }
    if (!strcmp(actor, "report")) {
        __atomic_store_n(&report_asked, 1, __ATOMIC_RELEASE);
        return 1;
    }
    if (!strcmp(actor, "hurt")) {
        __atomic_store_n(&hurt_asked, atoi(rest), __ATOMIC_RELEASE);
        return atoi(rest) > 0;
    }
    SpawnSetup s;
    if (!strcmp(actor, "setup")) return !spawn_setup_load(rest, &s) && spawner_request(&s);
    spawner_setup_from_settings(&s);
    snprintf(s.actor, sizeof s.actor, "%s", actor);
    for (at = n; sscanf(line + at, "%159s%n", word, &n) == 1; at += n) {
        char *v = strchr(word, '=');
        if (!v) return 0;
        *v++ = 0;
        if (!strcmp(word, "spot") || !strcmp(word, "offset"))
            for (char *p = v; *p; p++)
                if (*p == ',') *p = ' ';
        if (!spawn_setup_field(&s, word, v)) return 0;
    }
    return spawner_request(&s);
}

// keep: the spawn-again key repeats this request
static int request(const SpawnSetup *setup, int keep) {
    if (!game()) return 0;
    Request r = {.s = *setup};
    const char *actor = spawner_find(setup->actor);
    if (!actor) actor = setup->actor;
    if (!spawn_name_ok(actor) || spawn_props_count(setup->props) < 0) return 0;
    const char *from[] = {actor, setup->weapon, setup->shield, setup->bow, setup->fuse, setup->drop};
    const char **to[] = {&r.actor, &r.weapon, &r.shield, &r.bow, &r.fuse, &r.drop};
    for (int i = 1; i < 6; i++)
        if (from[i][0] && !spawn_name_ok(from[i])) return 0;
    plat_mutex_lock(&req_lock);
    int ok = queued < QUEUE;
    for (int i = 0; i < 6 && ok; i++) ok = (*to[i] = intern(from[i])) != NULL;
    const char *at = r.s.props;
    SpawnProp p;
    for (int i = 0; ok && spawn_prop_next(&at, &p) > 0; i++) ok = (r.prop[i] = intern(p.text)) != NULL;
    if (ok) {
        queue[queued++] = r;
        if (keep) last = r, have_last = 1;
    }
    plat_mutex_unlock(&req_lock);
    return ok;
}

int spawner_request(const SpawnSetup *setup) { return request(setup, 1); }

int spawner_drop(const char *actor, const char *fuse, int count) {
    SpawnSetup s = {.count = count, .size = 100, .distance = 1, .place = SPAWN_AT_LINK};
    snprintf(s.actor, sizeof s.actor, "%s", actor);
    snprintf(s.fuse, sizeof s.fuse, "%s", fuse);
    return request(&s, 0);
}

#define MAP_SEA 105.5f   // the height the game's map shows as 0

int spawner_link_spot(float spot[3]) {
    float p[3];
    uint64_t player = frame_player_actor();
    if (!player || frame_step_world_us() < 0 || !plat_mem_read(player + 0x2b4, p, sizeof p) || !isfinite(p[0] + p[1] + p[2]))
        return 0;
    spot[0] = p[0], spot[1] = -p[2], spot[2] = p[1] - MAP_SEA;
    return 1;
}

int spawner_again(void) {
    plat_mutex_lock(&req_lock);
    int ok = have_last && queued < QUEUE;
    if (ok) queue[queued++] = last;
    plat_mutex_unlock(&req_lock);
    return ok;
}

void spawner_remove_all(void) { __atomic_store_n(&remove_asked, 1, __ATOMIC_RELEASE); }

static uint64_t read_ptr(uint64_t a) {
    uint64_t v = 0;
    return a && plat_mem_read(a, &v, 8) ? v : 0;
}

// 1 when actor still holds an actor named name (its name pointer at +0x218)
static int is_actor(uint64_t actor, const char *name) {
    char got[64] = {0};
    uint64_t p = read_ptr(actor + 0x218);
    if (!p || !plat_mem_read(p, got, sizeof got - 1)) return 0;
    return !strcmp(got, name);
}

int spawner_alive(void) {
    int n = 0;
    plat_mutex_lock(&req_lock);
    for (int i = 0; i < MADE; i++)
        if (made[i].name && !made[i].doomed && (made[i].preactor || is_actor(made[i].actor, made[i].name))) n++;
    plat_mutex_unlock(&req_lock);
    return n;
}

unsigned long long spawner_last(void) {
    uint64_t actor = 0, since = 0;
    plat_mutex_lock(&req_lock);
    for (int i = 0; i < MADE; i++)
        if (made[i].name && !made[i].preactor && made[i].asked_ns >= since && is_actor(made[i].actor, made[i].name))
            actor = made[i].actor, since = made[i].asked_ns;
    plat_mutex_unlock(&req_lock);
    return actor;
}

int spawner_status(int *n, unsigned *result, char *actor, unsigned cap) {
    plat_mutex_lock(&req_lock);
    int code = st.code;
    *n = st.n, *result = st.result;
    snprintf(actor, cap, "%s", st.actor ? st.actor : "");
    plat_mutex_unlock(&req_lock);
    return code;
}

// ---- the game thread

typedef struct {
    _Alignas(16) uint8_t arg[0x100];
    _Alignas(16) uint8_t over[0x1918];
} Slot;
#define RING 256
#define PENDING 128   // actors asked for and not there yet, at most
#define PER_READ 4
static Slot ring[RING];
static unsigned ring_next;

static void over_init(uint8_t *o) {
    memset(o, 0, 0x1918);
    *(uint32_t *)o = 32;
    *(uint64_t *)(o + 8) = (uint64_t)(uintptr_t)(o + 0x18);
    for (int i = 0; i < 32; i++) {
        uint8_t *e = o + 0x18 + 0xc8 * i;
        *(uint64_t *)(e + 8) = (uint64_t)(uintptr_t)(e + 0x14);
        *(uint32_t *)(e + 0x10) = 0x80;
    }
}

// One override, by its type (spawn_setup.h SPAWN_PROP_*). value: a string's pooled pointer, else the bits
static void over_add(uint8_t *o, const char *key, int type, uint64_t value) {
    uint32_t n = *(uint32_t *)(o + 0x10);
    if (n >= 32) return;
    uint8_t *e = o + 0x18 + 0xc8 * n;
    snprintf((char *)(e + 0x14), 0x80, "%s", key);
    if (type == SPAWN_PROP_BOOL) *(uint8_t *)(e + 0x98) = value != 0;
    else if (type != SPAWN_PROP_STRING) *(uint32_t *)(e + 0x98) = (uint32_t)value;
    else *(uint64_t *)(e + 0x98) = value;
    *(uint32_t *)e = (uint32_t)type;
    *(uint32_t *)(o + 0x10) = n + 1;
}

#define STR(s) ((uint64_t)(uintptr_t)(s))

// ---- armor, into the inventory

#define KIND_ARMOR 4
#define GIVES 16
static const char *gives[GIVES];   // under req_lock: pieces waiting for the main loop, pooled names
static int ngives;
static _Atomic int gives_used;

int spawner_gives(void) { return atomic_load(&gives_used); }

// Under req_lock: whether the game keeps actor with the armor. The scratch frame is make's.
static int is_armor(Cpu *c, const Game *g, const char *actor) {
    Cpu keep = *c;
    uint64_t sp = (c->sp - 0x400) & ~15ull;
    uint64_t *stack = (uint64_t *)(uintptr_t)sp;
    memset(stack, 0, 0x60);
    stack[8] = STR(actor);
    c->sp = sp;
    int armor = (rt_call(c, MOD_MAIN_BASE + g->kind, 2, sp + 0x50, sp + 0x40) & 1) && *(uint32_t *)&stack[10] == KIND_ARMOR;
    *c = keep;
    return armor;
}

void spawner_frame(Cpu *c) {
    const Game *g = game();
    if (!g || !atomic_load(&gives_used)) return;
    const char *actor = NULL;
    plat_mutex_lock(&req_lock);
    if (ngives) {
        actor = gives[0];
        memmove(gives, gives + 1, (size_t)(--ngives) * sizeof *gives);
    }
    plat_mutex_unlock(&req_lock);
    uint64_t pouch = actor && frame_step_world_us() >= 0 ? read_ptr(MOD_MAIN_BASE + g->pouch) : 0;
    if (!actor) return;
    int code = SPAWN_NO_SAVE;
    if (pouch) {
        // A scratch frame as in make: the stack arguments at +0, the two names at +0x40 and +0x48
        Cpu keep = *c;
        uint64_t sp = (c->sp - 0x400) & ~15ull, name = sp + 0x40, none = sp + 0x48;
        uint64_t *stack = (uint64_t *)(uintptr_t)sp;
        memset(stack, 0, 0x60);
        stack[8] = STR(actor), stack[9] = STR("");
        c->sp = sp;
        if (rt_call(c, MOD_MAIN_BASE + g->has, 5, pouch, name, 1ull, 0ull, 1ull) & 1) code = SPAWN_HAVE;
        else {
            for (int i = 1; i <= 5; i++) stack[i] = 0xffffffffu;
            stack[7] = 1;
            code = rt_call(c, MOD_MAIN_BASE + g->add, 8, pouch, name, none, (uint64_t)KIND_ARMOR, 1ull, 1ull, 0ull, 0ull) & 1
                       ? SPAWN_GIVEN : SPAWN_FULL;
        }
        *c = keep;
        if (code == SPAWN_GIVEN) armor_sets_refresh();
    }
    plat_mutex_lock(&req_lock);
    set_status(code, code == SPAWN_GIVEN, 0, actor);
    plat_mutex_unlock(&req_lock);
}

// Under req_lock: takes the next request and fixes its place. 0 when there is nothing to make, or when it is armor, which
// waits for the main loop instead (spawner_frame).
static int start_job(Cpu *c, const Game *g, uint64_t player) {
    if (!queued) return 0;
    memset(&job, 0, sizeof job);
    job.r = queue[0];
    memmove(queue, queue + 1, (size_t)(--queued) * sizeof *queue);
    const SpawnSetup *s = &job.r.s;
    float rot[9], look[3] = {0, 0, -1}, reach = (float)s->distance;
    if (!player || frame_step_world_us() < 0 || !plat_mem_read(player + 0x2b4, job.pos, sizeof job.pos) ||
        !plat_mem_read(player + 0x2c0, rot, sizeof rot)) {
        set_status(SPAWN_NO_SAVE, 0, 0, job.r.actor);
        return 0;
    }
    if (is_armor(c, g, job.r.actor)) {
        if (ngives < GIVES) {
            gives[ngives++] = job.r.actor;
            atomic_store(&gives_used, 1);
        }
        return 0;
    }
    FreecamTelemetry t = {0};
    if (s->place == SPAWN_AT_CAMERA) freecam_get_telemetry(&t);
    if (s->place == SPAWN_AT_SPOT) {
        job.pos[0] = s->spot[0], job.pos[1] = s->spot[2] + MAP_SEA, job.pos[2] = -s->spot[1], reach = 0;
    } else if (t.state != FREECAM_OFF && t.started) {
        double yaw = t.yaw_deg * M_PI / 180.0, pitch = t.pitch_deg * M_PI / 180.0;
        look[0] = (float)(sin(yaw) * cos(pitch)), look[1] = (float)sin(pitch), look[2] = (float)(cos(yaw) * cos(pitch));
        for (int a = 0; a < 3; a++) job.pos[a] = (float)t.pos[a];
    } else {
        for (int a = 0; a < 3; a++) look[a] = isfinite(rot[2 + 3 * a]) ? rot[2 + 3 * a] : 0;   // his third column
        look[1] = 0;
        job.pos[1] += 0.5f;   // a little above the ground, so nothing starts inside it
    }
    spawn_basis(look[0], look[2], job.right, job.fwd);
    for (int a = 0; a < 3; a++) {
        job.pos[a] += look[a] * reach + job.right[a] * s->offset[0] + job.fwd[a] * s->offset[2];
        if (!isfinite(job.pos[a])) return 0;
    }
    job.pos[1] += s->offset[1];
    job.on = 1;
    return 1;
}

// Under req_lock: asks the game for the next actors of the job, facing the way the group is looked at from
static void make(Cpu *c, const Game *g, int pending) {
    const Request *r = &job.r;
    uint64_t manager = read_ptr(MOD_MAIN_BASE + g->manager);
    if (!manager) {
        set_status(SPAWN_NO_MANAGER, job.made, 0, r->actor);
        job.on = 0;
        return;
    }
    // the rotation's columns: across, up, forward; forward is against the group's
    const float *f = job.fwd, facing[9] = {-f[2], 0, -f[0], 0, 1, 0, f[0], 0, -f[2]}, big = (float)r->s.size / 100.f;
    int weapon_itself = !strncmp(r->actor, "Weapon_", 7);
    for (int n = 0; n < PER_READ && job.at < r->s.count && pending < PENDING; n++, job.at++) {
        Slot *s = &ring[ring_next++ % RING];
        memset(s->arg, 0, sizeof s->arg);
        float side, away, *p = (float *)s->arg, size[3] = {big, big, big};
        spawn_grid(job.at, r->s.count, big, &side, &away);
        for (int a = 0; a < 3; a++) p[a] = job.pos[a] + job.right[a] * side + job.fwd[a] * away;
        memcpy(s->arg + 0x0c, facing, sizeof facing);
        memcpy(s->arg + 0x30, size, sizeof size);
        *(uint64_t *)(s->arg + 0x40) = STR("");
        *(uint8_t *)(s->arg + 0x90) = 7;
        over_init(s->over);
        if (*r->weapon) over_add(s->over, "EquipmentUser_Weapon", 1, STR(r->weapon));
        if (*r->shield) over_add(s->over, "EquipmentUser_Shield", 1, STR(r->shield));
        if (*r->bow) over_add(s->over, "EquipmentUser_Bow", 1, STR(r->bow));
        if (*r->fuse)
            over_add(s->over, weapon_itself ? "Equipment_Attachment" : "EquipmentUser_Attachment_Weapon", 1, STR(r->fuse));
        if (*r->drop) over_add(s->over, "Drop__DropActor", 1, STR(r->drop));
        const char *at = r->s.props;
        SpawnProp v;
        for (int i = 0; i < SPAWN_PROP_MAX && spawn_prop_next(&at, &v) > 0; i++) {
            uint32_t bits = (uint32_t)v.i;
            if (v.type == SPAWN_PROP_FLOAT) memcpy(&bits, &v.f, 4);
            over_add(s->over, v.key, v.type, v.type == SPAWN_PROP_STRING ? STR(r->prop[i]) : bits);
        }
        if (*(uint32_t *)(s->over + 0x10)) *(uint64_t *)(s->arg + 0x58) = STR(s->over);
        // The call on a scratch frame below the guest's sp: the three stack arguments at +0, the result and the preactor
        // at +0x40 and +0x48, the name's pointer at +0x50. Every register is put back afterwards.
        Cpu keep = *c;
        uint64_t sp = (c->sp - 0x400) & ~15ull;
        uint64_t *stack = (uint64_t *)(uintptr_t)sp;
        memset(stack, 0, 0x60);
        stack[1] = sp + 0x40, stack[2] = sp + 0x48;
        stack[10] = STR(r->actor);
        c->sp = sp;
        int ok = (int)(rt_call(c, MOD_MAIN_BASE + g->create, 8, manager, sp + 0x50, STR(s->arg), 0ull, 1ull, 0ull, 0ull,
                               0ull) & 1);
        job.result = *(uint32_t *)(uintptr_t)(sp + 0x40);
        uint64_t preactor = stack[9];
        *c = keep;
        if (!ok || !preactor) continue;
        job.made++, pending++;
        int slot = -1, oldest = 0;   // a free place, else the oldest
        for (int i = 0; i < MADE && slot < 0; i++) {
            if (!made[i].name) slot = i;
            else if (made[i].asked_ns < made[oldest].asked_ns) oldest = i;
        }
        if (slot < 0) slot = oldest;
        made[slot] = (Made){preactor, 0, plat_now_ns(), r->actor, 0, r->s.health, 0};
    }
    if (job.at < r->s.count) return;
    job.on = 0;
    if (job.made) set_status(SPAWN_MADE, job.made, 0, r->actor);
    else set_status(SPAWN_REFUSED, 0, job.result, r->actor);
}

// The actor's life component, or 0 when it has none (yet); *value the address of its life value
static uint64_t life_of(uint64_t actor, uint64_t *value) {
    uint64_t parts = read_ptr(actor + 0x228), life = parts ? read_ptr(parts + 0x2f8) : 0;
    if (!life || read_ptr(life + 0x18) != actor) return 0;
    *value = read_ptr(life + 0x1830);
    return *value ? life : 0;
}

// Under req_lock: the health the spawn asked for, written when the actor has its life and again when its own set-up
// puts its usual one back
static void keep_health(Made *m) {
    uint64_t v;
    int32_t max;
    m->settle--;
    if (!life_of(m->actor, &v) || !plat_mem_read(v + 0x18, &max, 4) || max <= 0 || max == m->health) return;
    *(volatile int32_t *)(uintptr_t)(v + 0x18) = m->health;
    *(volatile int32_t *)(uintptr_t)(v + 8) = m->health;
}

// Under req_lock: the made actors that have appeared, and those that never will. How many are still to come.
static int follow_made(void) {
    uint64_t now = plat_now_ns();
    int pending = 0;
    for (int i = 0; i < MADE; i++) {
        Made *m = &made[i];
        if (!m->name) continue;
        if (m->preactor) {
            uint64_t a = read_ptr(m->preactor + 0x20);
            if (a && is_actor(a, m->name)) m->actor = a, m->preactor = 0, m->settle = m->health ? 300 : 0;
            else if (now - m->asked_ns > 20000000000ull) {
                rt_log("spawner: %s never appeared", m->name);
                m->name = NULL;
            } else pending++;
        } else if (m->settle) {
            if (is_actor(m->actor, m->name)) keep_health(m);
            else m->name = NULL;
        }
    }
    return pending;
}

// Under req_lock: the SPAWN line's report and hurt
static void look_at_made(int report, int hurt) {
    for (int i = 0; i < MADE; i++) {
        Made *m = &made[i];
        if (!m->name || m->preactor || !is_actor(m->actor, m->name)) continue;
        int32_t now = -1, max = -1;
        uint64_t v = 0, life = life_of(m->actor, &v);
        if (hurt && life && plat_mem_read(v + 8, &now, 4))
            *(volatile int32_t *)(uintptr_t)(v + 8) = now > hurt ? now - hurt : 0;
        if (!report) continue;
        float p[3] = {0}, size[3] = {0};
        plat_mem_read(m->actor + 0x2b4, p, sizeof p);
        plat_mem_read(m->actor + 0x2e4, size, sizeof size);
        if (life) plat_mem_read(v + 8, &now, 4), plat_mem_read(v + 0x18, &max, 4);
        rt_log("spawner: %s at %.2f %.2f %.2f size %.2f %.2f %.2f life %d of %d", m->name, p[0], p[1], p[2], size[0], size[1],
               size[2], now, max);
    }
}

// Under req_lock: takes away all of them, or only the doomed ones that have come since
static void remove_made(Cpu *c, const Game *g, int all) {
    int n = 0;
    for (int i = 0; i < MADE; i++) {
        Made *m = &made[i];
        if (!m->name || (!all && !m->doomed)) continue;
        if (m->preactor) {
            m->doomed = 1;
            n += all;
            continue;
        }
        if (is_actor(m->actor, m->name)) {
            Cpu keep = *c;
            c->sp = (c->sp - 0x400) & ~15ull;
            int ok = (int)(rt_call(c, MOD_MAIN_BASE + g->remove, 2, m->actor, 0ull) & 1);
            *c = keep;
            n += ok && all;
        }
        m->name = NULL;
    }
    if (all) set_status(SPAWN_REMOVED, n, 0, NULL);
}

void spawner_guest(Cpu *c) {
    player_cheats_drops();
    const Game *g = game();
    if (!g) return;
    int removing = __atomic_load_n(&remove_asked, __ATOMIC_ACQUIRE);
    int report = __atomic_load_n(&report_asked, __ATOMIC_ACQUIRE), hurt = __atomic_load_n(&hurt_asked, __ATOMIC_ACQUIRE);
    static int busy;   // actors on their way or being set up; this thread only
    if (!queued && !job.on && !removing && !busy && !report && !hurt) return;
    plat_mutex_lock(&req_lock);
    int pending = follow_made();
    if (report || hurt) {
        __atomic_store_n(&report_asked, 0, __ATOMIC_RELEASE), __atomic_store_n(&hurt_asked, 0, __ATOMIC_RELEASE);
        look_at_made(report, hurt);
    }
    if (removing) {
        __atomic_store_n(&remove_asked, 0, __ATOMIC_RELEASE);
        job.on = 0;
    }
    if (removing || busy) remove_made(c, g, removing);
    if (job.on || start_job(c, g, frame_player_actor())) make(c, g, pending);
    busy = 0;
    for (int i = 0; i < MADE && !busy; i++) busy = made[i].name && (made[i].preactor || made[i].settle);
    plat_mutex_unlock(&req_lock);
}
