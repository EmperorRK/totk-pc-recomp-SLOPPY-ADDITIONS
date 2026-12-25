// The true pause (TOTK_PAUSE_KEY / TOTK_PAUSE_PAD on the Keybinds tab, and the Free camera page's row): Link, enemies,
// physics, weather, effects and sound stop where they are, and the camera, the free camera and this menu do not.
//
// Nothing here touches the game's time step. A step near zero makes the physics engine divide by it (frame_rate.c keeps
// every step at 1/240 s or more for that reason), so the steps stay as they are and the systems that would use them are
// skipped, the way the game does it for its own pauses. Its pause manager holds a table of pause types (GamePause for
// the inventory, LoadingPause, GameOverPause, ...). Each type has a reference count and a mask with a bit per system;
// every frame a system asks whether any type with a count above zero has its bit, and skips its update if so. A type
// comes and goes with one call each, and systems resume with the state they had: that is what closing the inventory
// does.
//
// The table has a type no code of the retail game uses, DebugPause. The pause takes it over: it writes its own set of
// systems (kRows) into that type's mask once, then requests and releases it with the game's two functions. The
// inventory's GamePause would not do, as it stops the camera too and leaves far actors and effects moving.
//
// The manager, the same layout on both versions (found in the two functions below and in the readers of the masks):
//   +0x00 u32 number of types   +0x08 the types, 0x20 bytes each: +0x08 the hash of the name, +0x0C four u32 mask
//         words, +0x1C the count
//   +0x10 system name hashes (open addressing, slot = hash % capacity, then the next ones; 0 empty)
//   +0x18 u8 per slot: the system's bit   +0x24 u32 capacity
// Names are hashed with 32-bit MurmurHash3, seed 0.
//
// The calls run on a game thread between two of the game's own calls, at the pad read, as the free camera's teleport
// does. The pause ends by itself when Link's actor is gone or another one (a load, a death, a travel), so nothing stays
// frozen that the player cannot reach.
//
// TOTK_FREECAM_PAUSE lets the free camera ask for the pause as well (camera_asks): the world stands still while the view
// flies and goes on when the flight ends, also while the view is locked, as Link has the controls then. The player's own
// pause and the camera's are two wishes and the world stands still for either, so leaving the camera never undoes a
// pause the player made. What the player or a teleport ends stays ended until the free camera is opened again.
#include <stdint.h>
#include <string.h>

#include "actor_path.h"
#include "bench_flight.h"
#include "cfg.h"
#include "cpu.h"
#include "garments.h"
#include "host.h"
#include "input.h"
#include "layout.h"
#include "platform/platform.h"
#include "true_pause.h"
#include "ui_text.h"

typedef struct { uint64_t manager, request, release; } Game;
static const Game g121 = {0x4728688, 0x102361C, 0xF48498}, g143 = {0x3ADD388, 0x9A8A7C, 0x10A9184};
static const Game *game(void) { return rt_game_version == 121 ? &g121 : rt_game_version == 143 ? &g143 : 0; }

int true_pause_supported(void) { return game() != 0; }

// The systems that stop. Actors do as they do while Recall and Autobuild hold the world: Recall skips the update of every
// actor but Link (Custom_ActorCalcExceptPlayer), Autobuild of every one but its own, and both together leave none, while
// each is still drawn and follows the camera. The system Actor itself must keep going: it hands the models to the
// renderer, and without it the ground and Link vanish and the game crashes. Left running on purpose too: Camera and
// Custom_Controller_Camera (the free camera moves the game's own), Controller (this pad read), UI, Resource, Scene and
// LOD (what the moving camera needs drawn), and Custom_ActorCalcDrawExceptPouchActor (the actors' pose upload).
// Custom_GameEffect is left out as it hides most effects (a shrine's swirl); Custom_EffectSystem holds them in place.
static const char *const kRows[] = {
    "Blackboard", "CSharp", "Custom_ASGlobalFrame", "Custom_ActorCalcExceptAutoBuilderActor",
    "Custom_ActorCalcExceptPlayer", "Custom_AllowStartScript", "Custom_AmiiboMgr", "Custom_AttentionSystem",
    "Custom_AutoPlacementMgr", "Custom_AutoSave", "Custom_AutoSaveCount", "Custom_BancLoadMgrCheckGameData",
    "Custom_ChallengeFollowerMgr", "Custom_Chemical", "Custom_CompanionMgrSummon", "Custom_Controller_Player",
    "Custom_CraftSignboardMgr", "Custom_DragonMgr", "Custom_EffectSystem", "Custom_EnergyGaugeMgr",
    "Custom_Footprint", "Custom_GameBalance", "Custom_LaunchParameterMgr", "Custom_LightBallBudMgr",
    "Custom_PerceptionCalc", "Custom_PhysicsUpdateWorld", "Custom_PlayReportCount", "Custom_SoundBgm",
    "Custom_SoundPauseAll", "Custom_SpecialPowerFilter", "Custom_StopCotrollerRumble", "Custom_TimerMgr",
    "Custom_WorldMgr", "Dengu", "Ecpp", "Event", "Graphics", "Reaction",
};

static uint32_t name_hash(const char *s) {
    uint32_t h = 0;
    size_t n = strlen(s);
    for (size_t i = 0; i < n / 4; i++) {
        uint32_t k;
        memcpy(&k, s + i * 4, 4);
        k *= 0xcc9e2d51u, k = k << 15 | k >> 17, k *= 0x1b873593u;
        h ^= k, h = h << 13 | h >> 19, h = h * 5 + 0xe6546b64u;
    }
    uint32_t t = 0;
    for (size_t i = n & ~(size_t)3; i < n; i++) t |= (uint32_t)(uint8_t)s[i] << (i & 3) * 8;
    t *= 0xcc9e2d51u, t = t << 15 | t >> 17, t *= 0x1b873593u;
    h ^= t, h ^= (uint32_t)n;
    h ^= h >> 16, h *= 0x85ebca6bu, h ^= h >> 13, h *= 0xc2b2ae35u, h ^= h >> 16;
    return h;
}

static int read_mem(uint64_t a, void *to, size_t n) { return a && plat_mem_read(a, to, n); }

typedef struct { uint64_t types, keys, bits; uint32_t count, capacity; } Table;

static int table_read(const Game *g, Table *t) {
    uint64_t m = 0;
    return read_mem(MOD_MAIN_BASE + g->manager, &m, 8) && read_mem(m, &t->count, 4) && read_mem(m + 0x08, &t->types, 8) &&
           read_mem(m + 0x10, &t->keys, 8) && read_mem(m + 0x18, &t->bits, 8) && read_mem(m + 0x24, &t->capacity, 4) &&
           t->types && t->keys && t->bits && t->count && t->count < 256 && t->capacity && t->capacity < 4096;
}

static uint64_t type_find(const Table *t, uint32_t hash) {
    for (uint32_t i = 0; i < t->count; i++) {
        uint32_t h = 0;
        if (!read_mem(t->types + i * 0x20ull + 8, &h, 4)) return 0;
        if (h == hash) return t->types + i * 0x20ull;
    }
    return 0;
}

static int row_bit(const Table *t, uint32_t hash) {
    for (uint32_t i = 0, at = hash % t->capacity; i < t->capacity; i++, at = (at + 1) % t->capacity) {
        uint32_t key = 0;
        uint8_t bit = 0;
        if (!read_mem(t->keys + at * 4ull, &key, 4) || !key) return -1;
        if (key == hash) return read_mem(t->bits + at, &bit, 1) && bit < 128 ? bit : -1;
    }
    return -1;
}

// The mask of kRows, or 0 when the table lacks a system the pause cannot do without.
static int mask_build(const Table *t, uint32_t mask[4]) {
    memset(mask, 0, 16);
    int have = 0;
    for (size_t i = 0; i < sizeof kRows / sizeof *kRows; i++) {
        int bit = row_bit(t, name_hash(kRows[i]));
        if (bit < 0) {
            rt_log("pause: the game has no system %s", kRows[i]);
            if (!strncmp(kRows[i], "Custom_ActorCalc", 16) || !strcmp(kRows[i], "Custom_PhysicsUpdateWorld")) return 0;
            continue;
        }
        mask[bit >> 5] |= 1u << (bit & 31);
        have++;
    }
    return have;
}

// The game's own pauses during which this one must not start: name, and the game is already standing still
static const char *const kOthers[] = {"GamePause", "PreGamePause", "LoadingPause", "GameOverPause", "EventPlayMovie"};

static const char *other_pause(const Table *t) {
    for (size_t i = 0; i < sizeof kOthers / sizeof *kOthers; i++) {
        uint64_t e = type_find(t, name_hash(kOthers[i]));
        int32_t n = 0;
        if (e && read_mem(e + 0x1c, &n, 4) && n > 0) return kOthers[i];
    }
    return NULL;
}

const char *true_pause_other(void) {
    const Game *g = game();
    Table t;
    return g && table_read(g, &t) ? other_pause(&t) : NULL;
}

static int want;           // atomic: the player asks for the pause
static int held;           // atomic: the game was told to pause. Changed by the pad-reading thread under lock
static uint64_t player;    // Link's actor when it began; under lock
static int by_hand;        // it began because the player asked; under lock
static unsigned skip;      // atomic: the flight (freecam_flight) that asks for no pause any more
static int flying;         // atomic: camera_asks has seen this stretch of flying, which began with Link's actor below
static uint64_t flying_player;   // under lock
static PlatMutex lock = PLAT_MUTEX_INIT;

static void skip_flight(void) { __atomic_store_n(&skip, freecam_flight(), __ATOMIC_RELEASE); }

void true_pause_toggle(void) {
    int own = __atomic_load_n(&want, __ATOMIC_ACQUIRE);
    if (!own && true_pause_active() && __atomic_load_n(&skip, __ATOMIC_ACQUIRE) != freecam_flight()) {
        skip_flight();   // the camera's pause: the press ends it
        return;
    }
    if (!__atomic_xor_fetch(&want, 1, __ATOMIC_ACQ_REL)) skip_flight();
}

void true_pause_end(void) {
    skip_flight();
    __atomic_store_n(&want, 0, __ATOMIC_RELEASE);
}

int true_pause_active(void) { return __atomic_load_n(&held, __ATOMIC_ACQUIRE); }

static void call(Cpu *c, uint64_t fn, uint32_t hash) {
    Cpu keep = *c;
    c->sp = (c->sp - 0x400) & ~15ull;
    rt_call(c, MOD_MAIN_BASE + fn, 1, (uint64_t)hash);
    *c = keep;
}

// 1 while the free camera wants the world to stand still. Under lock.
static int camera_asks(void) {
    // The benchmark flight measures a running world
    if (freecam_state() != FREECAM_MOVE || !cfg_bool("TOTK_FREECAM_PAUSE") || bench_flight_active()) {
        __atomic_store_n(&flying, 0, __ATOMIC_RELEASE);
        return 0;
    }
    uint64_t now = frame_player_actor();
    if (!flying) {
        flying_player = now;
        __atomic_store_n(&flying, 1, __ATOMIC_RELEASE);
    }
    if (__atomic_load_n(&skip, __ATOMIC_ACQUIRE) == freecam_flight()) return 0;
    if (now != flying_player) {   // a load, a death or a travel under the flying camera: the new place has to settle
        rt_log("pause: Link's actor changed: this flight pauses no more");
        skip_flight();
        return 0;
    }
    return !actor_path_running();   // an actor on a path needs a world that runs
}

// hand: the player asked. The camera's wish waits for the game's own pause to end, without a word.
static void begin(Cpu *c, const Game *g, int hand) {
    Table t;
    uint32_t mask[4], own = name_hash("DebugPause");
    uint64_t entry;
    int32_t count = -1;
    const char *other = NULL;
    player = frame_player_actor();
    if (!player || frame_step_world_us() < 0) {
        if (!hand) return;
        rt_log("pause: refused: no save is loaded");
    } else if (!table_read(g, &t) || !(entry = type_find(&t, own)) || !read_mem(entry + 0x1c, &count, 4) || count) {
        rt_log("pause: refused: the game's pause table is not as expected (count %d)", count);
    } else if ((other = other_pause(&t))) {
        if (!hand) return;
        rt_log("pause: refused: the game has its own pause (%s)", other);
    } else if (mask_build(&t, mask)) {
        memcpy((void *)(uintptr_t)(entry + 0x0c), mask, sizeof mask);
        call(c, g->request, own);
        by_hand = hand;
        __atomic_store_n(&held, 1, __ATOMIC_RELEASE);
        rt_log("pause: on%s (%08x %08x %08x %08x)", hand ? "" : " with the free camera", mask[0], mask[1], mask[2], mask[3]);
        if (hand) menu_toast(UI_PAUSE_ON, 1500);   // the free camera shows its own note as it starts
        return;
    }
    skip_flight();
    __atomic_store_n(&want, 0, __ATOMIC_RELEASE);
    menu_toast(UI_PAUSE_NOT_NOW, 2000);
}

void true_pause_guest(Cpu *c) {
    int w = __atomic_load_n(&want, __ATOMIC_ACQUIRE);
    if (!w && !true_pause_active() && freecam_state() != FREECAM_MOVE) {
        __atomic_store_n(&flying, 0, __ATOMIC_RELEASE);
        return;
    }
    const Game *g = game();
    if (!g || !plat_mutex_trylock(&lock)) return;
    int cam = camera_asks();
    if (!held && (w || cam)) begin(c, g, w);
    else if (held) {
        Table t;
        const char *why = !w && !cam ? "asked" : frame_player_actor() != player ? "Link's actor changed"
                        : table_read(g, &t) ? other_pause(&t) : NULL;
        if (why) {
            __atomic_store_n(&want, 0, __ATOMIC_RELEASE);
            call(c, g->release, name_hash("DebugPause"));
            __atomic_store_n(&held, 0, __ATOMIC_RELEASE);
            rt_log("pause: off (%s)", why);
            // Leaving or locking the view says enough by itself
            if (by_hand || freecam_state() == FREECAM_MOVE) menu_toast(UI_PAUSE_OFF, 1200);
        }
    }
    plat_mutex_unlock(&lock);
}
