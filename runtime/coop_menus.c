// A menu does not stop a world that others are playing in.
//
// Three things in the game stand still behind a menu, and each has its own answer here:
//  1. The world. What a menu stops is a table in Pack/Bootup (the pause config): one cell for each pair of a part of the
//     game and a phase of the pause. In a session the game is served a copy in which the menus' cells for the world are off.
//  2. The picture. The scripts that open a menu switch the scene off and show a still of it. They are served with the scene
//     left on, and the background's still is taken again each frame, so it is a live, blurred view.
//  3. Link. The plain game stops him too, so he never notices that his controller went away. With the world going on he
//     does: he would let go of what he holds. Four hooks give him the same view of a menu as in the plain game.
//
// Every file is served whole or not at all: when a table or a script is not as expected (another version, a mod), the
// game's own stays and the log says so. TOTK_COOP_MENU_PAUSE=1 keeps the game's pause, TOTK_COOP_STRIP_LIVE=0 its stills,
// TOTK_COOP_MENU_HOLD=0 leaves Link alone.
#include "coop_menus.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zstd.h>

#include "cfg.h"
#include "coop_actors.h"
#include "input.h"
#include "coop_core.h"
#include "rom_files.h"

#define MAIN 0x7000000000ull

static int world_goes_on, strips_live, menus_live;   // what was served
static void pauses_logged(void);

static int turned_off(const char *name, char off) {
    const char *v = cfg_get(name);
    return v && *v == off;
}

static int in_session(void) {
    const char *v = cfg_get("TOTK_COOP");
    return v && (!strncmp(v, "host:", 5) || !strncmp(v, "join:", 5)) && !turned_off("TOTK_COOP_MENU_PAUSE", '1');
}

// ---- reading and changing a file in memory: anything outside it reads as 0 and marks the file as bad

typedef struct {
    uint8_t *at;
    size_t size;
    int bad;
} Bytes;

static uint32_t word(Bytes *b, uint64_t off) {
    uint32_t v = 0;
    if (off > b->size || b->size - off < sizeof v) b->bad = 1;
    else memcpy(&v, b->at + off, sizeof v);
    return v;
}

static void put_word(Bytes *b, uint64_t off, uint32_t v) {
    if (off > b->size || b->size - off < sizeof v) b->bad = 1;
    else memcpy(b->at + off, &v, sizeof v);
}

static int text_is(Bytes *b, uint64_t off, const char *text) {
    size_t n = strlen(text) + 1;
    if (off <= b->size && b->size - off >= n) return !memcmp(b->at + off, text, n);
    return 0;
}

// ---- 1. the world: the pause table

// The phases of a menu's pause: opening, open, closing, and open where no event may run.
enum { OPENING = 1, OPEN = 2, CLOSING = 4, OPEN_QUIET = 8 };
static const struct { int bit; const char *name; } PHASES[] = {
    {OPENING, "PreGamePause"}, {OPEN, "GamePause"}, {CLOSING, "PostGamePause"}, {OPEN_QUIET, "GamePauseWithoutEvent"}};

// What goes on, and through which phases. The first group is on again in the table by itself once a menu closes. Actors
// only move while scripts may start, and enemies only attack while the balance (who may attack next) runs, both to the end
// of the closing phase; without the effects the Depths lose their fog and the sky goes.
static const struct { const char *part; int phases; } GOES_ON[] = {
    {"Custom_WorldMgr", OPENING | OPEN},                       // the clock, the weather
    {"Custom_TimerMgr", OPENING | OPEN},
    {"Custom_PhysicsUpdateWorld", OPENING | OPEN},
    {"Custom_ActorCalcDrawExceptPouchActor", OPENING | OPEN},  // every actor but the ones shown in the inventory
    {"Custom_ActorRenderingProxy", OPENING | OPEN},
    {"Custom_ASGlobalFrame", OPENING | OPEN},                  // animations
    {"Custom_AutoPlacementMgr", OPENING | OPEN},               // what appears around the players
    {"Custom_PerceptionCalc", OPENING | OPEN},                 // what enemies see and hear
    {"Custom_AttentionSystem", OPENING | OPEN},
    {"Custom_Chemical", OPENING | OPEN},                       // fire, water, shock
    {"Reaction", OPENING | OPEN},                              // being hit
    {"Custom_AllowStartScript", OPENING | OPEN | CLOSING | OPEN_QUIET},
    {"Custom_GameBalance", OPENING | OPEN | CLOSING | OPEN_QUIET},
    {"Custom_GameEffect", OPEN | OPEN_QUIET},                  // its other two phases are off in the game's table
};

// A BYML dictionary's value for a key: where its word is, 0 when there is none or it is not of that type. Dictionaries are
// sorted by key, but the keys here are few and read once.
enum { BY_DICT = 0xc1, BY_KEYS = 0xc2, BY_BOOL = 0xd0 };
static uint64_t by_value(Bytes *b, uint64_t dict, const char *key, uint32_t type) {
    uint64_t keys = word(b, 4);
    uint32_t head = word(b, dict), nkeys = word(b, keys) >> 8;
    if ((head & 0xff) != BY_DICT) return 0;
    for (uint64_t e = dict + 4, end = e + 8ull * (head >> 8); e < end && !b->bad; e += 8) {
        uint32_t w = word(b, e), k = w & 0xffffff;
        if (k < nkeys && text_is(b, keys + word(b, keys + 4 + 4ull * k), key)) return w >> 24 == type ? e + 4 : 0;
    }
    return 0;
}

// Switches the cells off. How many were on, -1 when the table is not as expected (it is not served then). A cell that a
// mod has switched off already is fine.
static int cells_off(Bytes *b) {
    if (b->size < 16 || memcmp(b->at, "YB", 2) || (word(b, word(b, 4)) & 0xff) != BY_KEYS) return -1;
    uint64_t list = by_value(b, word(b, 12), "CellList", BY_DICT);
    int changed = 0;
    for (size_t i = 0; list && i < sizeof GOES_ON / sizeof *GOES_ON; i++)
        for (size_t k = 0; k < sizeof PHASES / sizeof *PHASES; k++) {
            if (!(GOES_ON[i].phases & PHASES[k].bit)) continue;
            char name[96];
            snprintf(name, sizeof name, "%s___%s", GOES_ON[i].part, PHASES[k].name);
            uint64_t cell = by_value(b, word(b, list), name, BY_DICT);
            uint64_t pause = cell ? by_value(b, word(b, cell), "IsPause", BY_BOOL) : 0;
            if (!pause || b->bad) {
                rt_log("co-op menus: the pause table has no %s", name);
                return -1;
            }
            changed += word(b, pause) != 0;
            put_word(b, pause, 0);
        }
    return list && !b->bad ? changed : -1;
}

// A zstd frame unpacked, with the dictionary it names (NULL when it needs none). NULL when that cannot be done.
static uint8_t *unpack(const void *in, size_t n, const ZSTD_DDict *dict, size_t *size) {
    enum { MOST = 64 << 20 };
    unsigned long long full = ZSTD_getFrameContentSize(in, n);
    if (ZSTD_getDictID_fromFrame(in, n) != (dict ? ZSTD_getDictID_fromDDict(dict) : 0) || !full || full > MOST) return NULL;
    uint8_t *out = malloc((size_t)full);
    ZSTD_DCtx *z = ZSTD_createDCtx();
    size_t got = 0;
    if (out && z) got = dict ? ZSTD_decompress_usingDDict(z, out, full, in, n, dict) : ZSTD_decompressDCtx(z, out, full, in, n);
    ZSTD_freeDCtx(z);
    if (got == full) return *size = got, out;
    free(out);
    return NULL;
}

// The Bootup pack with the table changed, packed again the way it came. The table keeps its size, so nothing in the pack
// moves. A mod's pack may be packed without the game's dictionary.
static void *bootup_changed(const void *in, size_t n, const void *dicts, size_t dicts_n, size_t *out_n) {
    static const char TABLE[] = "System/CombinationDataTableData/"
                                "Default_engine__system__PauseConfig.pp__CombinationDataTableData.bgyml";
    ZSTD_DDict *dd = NULL;
    ZSTD_CDict *cd = NULL;
    size_t dn = 0, pn = 0, at, size;
    uint8_t *d = NULL, *pack = NULL, *out = NULL;
    int with_dict = ZSTD_getDictID_fromFrame(in, n) != 0;
    if (with_dict && (d = unpack(dicts, dicts_n, NULL, &dn)) && sarc_member(d, dn, "pack.zsdic", &at, &size))
        dd = ZSTD_createDDict(d + at, size), cd = ZSTD_createCDict(d + at, size, 3);
    if ((!with_dict || (dd && cd)) && (pack = unpack(in, n, dd, &pn)) && sarc_member(pack, pn, TABLE, &at, &size)) {
        Bytes table = {pack + at, size, 0};
        size_t room = ZSTD_compressBound(pn), got = 0;
        ZSTD_CCtx *z = NULL;
        if (cells_off(&table) >= 0 && (out = malloc(room)) && (z = ZSTD_createCCtx()))
            got = with_dict ? ZSTD_compress_usingCDict(z, out, room, pack, pn, cd) : ZSTD_compressCCtx(z, out, room, pack, pn, 3);
        ZSTD_freeCCtx(z);
        if (!got || ZSTD_isError(got)) free(out), out = NULL;
        else *out_n = got;
    }
    ZSTD_freeDDict(dd);
    ZSTD_freeCDict(cd);
    free(pack);
    free(d);
    return out;
}

static int serve_bootup(void) {
    static const char FILE_[] = "Pack/Bootup.Nin_NX_NVN.pack.zs", ELSE[] = "menus stop the world as in the plain game";
    void *out = NULL;
    size_t n, dn, out_n = 0;
    void *in = rom_served(FILE_, &n, ELSE);
    void *dicts = in ? rom_served("Pack/ZsDic.pack.zs", &dn, ELSE) : NULL;
    if (dicts && !(out = bootup_changed(in, n, dicts, dn, &out_n))) rt_log("co-op menus: %s is not as expected; %s", FILE_, ELSE);
    free(dicts);
    free(in);
    return out && rom_make(FILE_, out, out_n, "coop", "co-op menus", ELSE);
}

// ---- 2. the picture: the scripts that open a menu

// A script (AINB) lists its nodes after its commands; a node names its kind and points to its inputs. For each type of value
// there is a table of inputs and one of outputs, and a node has a first entry and a count in each. The node that hides the scene sets the visibility of a layer, both given as fixed inputs.
enum {
    SC_COMMANDS = 0x0c, SC_NODES = 0x10, SC_TEXTS = 0x24, SC_INPUTS = 0x34, SC_HEAD = 0x74,
    COMMAND_SIZE = 0x18, NODE_SIZE = 0x3c, NODE_KIND = 0x08, NODE_BODY = 0x14, BODY_INPUTS = 0x30,
    INPUT_SIZE = 0x10, INPUT_VALUE = 0x0c, OF_INT = 0, OF_BOOL = 1,
};
#define SCENE_LAYER 0x1b6ce343u   // the game's hash of "Main"

// Where a node's fixed input of that name is, 0 when it has none.
static uint64_t node_input(Bytes *b, uint64_t node, int type, const char *name) {
    uint64_t span = (uint64_t)word(b, node + NODE_BODY) + BODY_INPUTS + 16ull * type;
    uint64_t in = word(b, word(b, SC_INPUTS) + 8ull * type) + (uint64_t)INPUT_SIZE * word(b, span);
    for (uint32_t left = word(b, span + 4); left && !b->bad; left--, in += INPUT_SIZE)
        if (text_is(b, word(b, SC_TEXTS) + (uint64_t)word(b, in), name)) return in + INPUT_VALUE;
    return 0;
}

// Leaves the scene on in a script. How many nodes did hide it.
static int scene_left_on(Bytes *b) {
    if (b->size < SC_HEAD || memcmp(b->at, "AIB ", 4)) return 0;
    uint64_t node = SC_HEAD + (uint64_t)COMMAND_SIZE * word(b, SC_COMMANDS);
    int found = 0;
    for (uint32_t left = word(b, SC_NODES); left && !b->bad; left--, node += NODE_SIZE) {
        if (!text_is(b, word(b, SC_TEXTS) + (uint64_t)word(b, node + NODE_KIND), "SeqOneShotSetLayerVisible")) continue;
        uint64_t layer = node_input(b, node, OF_INT, "LayerTag"), visible = node_input(b, node, OF_BOOL, "IsVisible");
        if (!layer || !visible || word(b, layer) != SCENE_LAYER || word(b, visible)) continue;
        put_word(b, visible, 1);
        found++;
    }
    return b->bad ? 0 : found;
}

// The scripts that open one kind of menu; the picture is live only when all of them were served.
static int serve_scripts(const char *const *names, const char *what) {
    char otherwise[96], file[96];
    snprintf(otherwise, sizeof otherwise, "the picture behind %s stands still as in the plain game", what);
    for (; *names; names++) {
        snprintf(file, sizeof file, "Sequence/%s.module.ainb", *names);
        Bytes b = {0};
        if (!(b.at = rom_served(file, &b.size, otherwise))) return 0;
        if (scene_left_on(&b) != 1) {   // each has exactly one
            rt_log("co-op menus: %s is not as expected; %s", file, otherwise);
            free(b.at);
            return 0;
        }
        if (!rom_make(file, b.at, b.size, "coop", "co-op live picture", otherwise)) return 0;
    }
    return 1;
}

// rom_patches.c rom_patches_load, after the other generated files: the files of a co-op session.
void coop_romfs_overlay(void) {
    // the quick lists at the screen's edge, one opened from another; the full-screen menus, and the two that their System
    // page opens (the game has two versions of the options)
    static const char *const strips[] = {"ShortCutPauseOn", "ShortcutToShortcut", NULL};
    static const char *const menus[] = {"PlusMinusPauseCapture", "Option", "Option.140", "LoadList", NULL};
    if (!in_session()) return;
    world_goes_on = serve_bootup();
    if (!turned_off("TOTK_COOP_STRIP_LIVE", '0'))
        strips_live = serve_scripts(strips, "a quick list"), menus_live = serve_scripts(menus, "a full-screen menu");
    rt_log("co-op menus: behind a menu the world %s; the picture %s behind a quick list, %s behind a full-screen menu",
           world_goes_on ? "goes on" : "stops", strips_live ? "goes on" : "stops", menus_live ? "goes on" : "stops");
}

// A menu's background is a screen of its own with a picture of the scene in it. Its byte +0x175 holds what was asked of the
// screen; bit 1 is "take the picture again", done and cleared by the screen's next update. The message log is left alone:
// it does not open or close while that bit is set. Only while a menu is open: telling whether a screen is still the one
// found asks the system about its memory, which took 0.7 ms of every frame.
void coop_menus_frame(void) {
    static struct { const char *screen; const int *live; uint64_t found; } backs[] = {
        {"ShortCutBG_00", &strips_live, 0}, {"PauseMenuBG_00", &menus_live, 0}};
    pauses_logged();
    if (!(strips_live || menus_live) || !coop_menu_open()) return;
    for (size_t i = 0; i < sizeof backs / sizeof *backs; i++) {
        uint64_t s = *backs[i].live ? menu_ui_screen_kept(backs[i].screen, &backs[i].found) : 0;
        if (s) __atomic_fetch_or((uint8_t *)(uintptr_t)(s + 0x175), 2, __ATOMIC_RELAXED);
    }
}

// ---- 3. Link

// The pause manager ([main+0x3add388]) while the game runs: what may ask for a pause (a hash of its name, the parts it
// stops as bits, how often it is asked for now) and the parts stopped now, the same bits. Which bit a part has is found by
// the hash of its name in a table (the hash modulo its size, then the next free place).
#define PAUSE_MANAGER (MAIN + 0x3add388)
#define PLAYER_CONTROLLER 0x53920242u   // the game's hash of "Custom_Controller_Player"
typedef struct {
    uint32_t naskers, pad0;
    uint64_t askers, part_hashes, part_bits;
    uint32_t pad1, nparts;
    uint64_t pad2;
    uint32_t stopped[4];
} PauseManager;
typedef struct { uint64_t pad; uint32_t hash, parts[4], asked; } PauseAsker;
_Static_assert(sizeof(PauseAsker) == 32 && offsetof(PauseManager, nparts) == 0x24 && offsetof(PauseManager, stopped) == 0x30, "");

static int part_bit(const PauseManager *m, uint32_t part) {
    uint32_t hashes[512];
    uint8_t bits[512];
    if (!m->nparts || m->nparts > 512 || !coop_get(m->part_hashes, hashes, 4ull * m->nparts) ||
        !coop_get(m->part_bits, bits, m->nparts))
        return -1;
    for (uint32_t i = 0; i < m->nparts; i++)
        if (hashes[i] == part) return bits[i] < 128 ? bits[i] : -1;
    return -1;
}

// Is Link's controller away, and only for a menu? An event, a cutscene or a game over that takes it away as well is left to
// the game. Asked a few times a frame: with no menu open it costs two reads.
int coop_menu_open(void) {
    static const uint32_t OF_MENUS[] = {0xb584333e, 0xba597383, 0x90ddf88b, 0x9310c8ed};   // the hashes of PHASES' names
    static int bit = -1;
    PauseManager m;
    PauseAsker askers[64];
    if (!coop_get(coop_get64(PAUSE_MANAGER), &m, sizeof m)) return 0;
    if (bit < 0 && (bit = part_bit(&m, PLAYER_CONTROLLER)) < 0) return 0;
    uint32_t w = (uint32_t)bit / 32, mask = 1u << bit % 32;
    if (!(m.stopped[w] & mask) || !m.naskers || m.naskers > 64 || !coop_get(m.askers, askers, m.naskers * sizeof *askers)) return 0;
    int menus = 0;
    for (uint32_t i = 0; i < m.naskers; i++) {
        if (!askers[i].asked || !(askers[i].parts[w] & mask)) continue;
        int k = 0;
        while (k < 4 && OF_MENUS[k] != askers[i].hash) k++;
        if (k == 4) return 0;
        menus = 1;
    }
    return menus;
}

// The part that decides which enemy may attack next stops with everything but this session's menus.
// TOTK_COOP_HELD=<s>~<s>: a test: counts as held from then on for so long, in seconds of this run.
static int held_for_test(void) {
    static double from = -1, lasts;
    if (from < 0) {
        const char *w = cfg_get("TOTK_COOP_HELD");
        if (!w || sscanf(w, "%lf~%lf", &from, &lasts) != 2) from = lasts = 0;
        else from += coop_now();
    }
    return lasts > 0 && coop_now() >= from && coop_now() < from + lasts;
}
int coop_world_held(void) {
    if (held_for_test()) return 1;
    static int bit = -1;
    PauseManager m;
    if (!coop_get(coop_get64(PAUSE_MANAGER), &m, sizeof m)) return 0;
    if (bit < 0 && (bit = part_bit(&m, 0x95685368u)) < 0) return 0;   // the hash of "Custom_GameBalance"
    return m.stopped[bit / 32] >> bit % 32 & 1;
}

// TOTK_COOP_PAUSE_LOG=1: what asks for a pause and what stops asking, by the hash of its name.
static void pauses_logged(void) {
    static int on = -1;
    static PauseAsker was[64];
    static uint32_t n;
    PauseManager m;
    PauseAsker now[64] = {0};
    if (on < 0) { const char *v = cfg_get("TOTK_COOP_PAUSE_LOG"); on = v && *v == '1'; }
    if (!on || !coop_get(coop_get64(PAUSE_MANAGER), &m, sizeof m) || !m.naskers || m.naskers > 64 || !coop_get(m.askers, now, m.naskers * sizeof *now)) return;
    for (uint32_t i = 0; i < m.naskers; i++)
        if ((now[i].asked != 0) != (i < n && was[i].asked != 0)) rt_log("coop: pause %08x %s at %.2f", now[i].hash, now[i].asked ? "begins" : "ends", coop_now());
    static int held;
    int holds = coop_world_held();
    if (holds != held) held = holds, rt_log("coop: this world %s at %.2f", holds ? "stands still" : "goes on", coop_now());
    memcpy(was, now, sizeof was), n = m.naskers;
}

static int link_waits(void) {
    static int on = -1;
    if (on < 0) on = !turned_off("TOTK_COOP_MENU_HOLD", '0');
    return on && world_goes_on && coop_menu_open();
}

// With his controller away Link reads an empty one. He keeps the buttons he held, so a drawn bow stays drawn and R still
// held to throw is not a throw; not the D-pad, which opened the list. Presses and the sticks stay empty: nothing new reaches
// him. When the menu closes he reads the real buttons again, and what was let go meanwhile takes effect then.
void coop_menus_held(Cpu *c) {
    enum { DPAD = 0x100000 | 0x240000 | 0x400000 | 0x800000 };
    uint64_t *held = (uint64_t *)(uintptr_t)c->x[8];
    *held = link_waits() ? *held & ~(uint64_t)DPAD : c->x[21];
}

static void go_to(Cpu *c, uint64_t function) {
    c->pc = function;
    rt_dispatch(CPUB(c));
}

// R held in the material list means "throw it" to Link, who would take up each material the cursor passes while it is still
// being made, fail, and then throw his weapon instead. In the plain game he first asks once the list has closed.
void coop_menus_throw(Cpu *c) {
    if (link_waits()) c->x[0] = 0;
    else go_to(c, MAIN + 0x1d025e0);
}

// He also has a material that he does not use put away again each frame: the one just picked, while the list is still open.
void coop_menus_box(Cpu *c) {
    c->x[10] = (uint32_t)c->x[10] | (link_waits() ? 0 : 4);
}

// And the list's "this was picked" is a signal used up by whoever reads it first; it waits for his first frame after the menu.
void coop_menus_picked(Cpu *c) {
    if (!link_waits()) go_to(c, MAIN + 0x45b178);
}
