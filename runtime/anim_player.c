// The animation player (Camera > Poses): Link does one of his own animations, or holds an expression, while the game's
// own animation goes on unseen and takes over again when it stops.
//
// Each step the game's animation controller of an actor makes a list of the clips to show, with a weight and a frame each,
// and hands it to the function that puts them on the skeleton. The set `anim_player` has one site at that hand-over (1.2.1
// main+0x643d34 in the controller's update, 1.4.3 main+0x441998 in the function that takes the list). For the player's
// controller the hook changes the list: the entries of the body give way to one entry of ours with the chosen clip and
// frame. The game evaluates it as its own, with the slot's bone mask, so it works for any model whose clips are loaded
// (ZGW's Zelda has her own archives). Nothing of the game's state is written: the state machine, the physics and the
// events run on, and leaving the list alone again is all it takes to stop.
//
//   controller  +0x18 number of slots, +0x20 the slots (0x48 apart, a pointer first), +0x28 the clip registry, +0xf8 the list
//   list        +0 number and +8 pointers of the skeleton's entries, +0x10 and +0x18 the same of the materials'
//   entry       struct Entry below
//   registry    [[registry+8]+0x40]: +0x90 number and +0x98 array (0x28 apart) of skeleton clips, +0xa0 and +0xa8 (0x18
//               apart) of material clips; a material entry whose kind is 1 counts from the start of the array
// Slot 0 is the whole body, 1 to 3 parts of it over that, 4 the face; the slots above are colours, glows and the
// eyes of a mod's model, and are left alone. While a part has a clip of its own (the upper body as soon as a weapon is
// drawn), slot 0 no longer moves its bones, so a chosen clip goes into every slot of the body the game uses: in slot 0
// alone it would move the legs under a frozen upper body.
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "actor_walk.h"
#include "anim_player.h"
#include "cfg.h"
#include "garments.h"
#include "host.h"
#include "layout.h"
#include "platform/platform.h"
#include "ui_text.h"
#include "ui/menu.h"

#if __has_include("patches.h")
#include "patches.h"
#endif

#ifdef RT_PATCH_PAGE

#define SLOT_FACE 4
#define LIST_CAP 0x300
#define CLIP_FPS 30.0f     // the clips' frames per second of game time
#define FADE_S 0.15f       // from the game's animation to ours and back

enum { F_DONE = 0x40, F_SKIP = 0x80, F_OVER = 0x100, F_ADDED = 0x400, F_SAME = 0x800 };   // F_OVER: laid over the slot's main clip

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

typedef struct Part {
    char name[ANIM_NAME];   // "" none
    int serial;             // counts anim_play calls
    int stopping;           // fading back to the game's
    float weight, frame, frames, seek;   // seek: the frame asked for, -1 none
    int fresh, paused, missing;
} Part;

static PlatMutex lock = PLAT_MUTEX_INIT;   // parts
static Part parts[ANIM_PARTS];
static Part standing;     // anim_pose: shown in place of the plain standing animation only
static int busy;          // atomic: a part plays or fades, or idle animations are off: the hook looks at the list
static int no_idle;       // atomic
static uint64_t player_ctl, player_at;   // atomic: the player's controller and when it was looked up (plat_now_ms)

#define RD(T, a) (*(volatile T *)(uintptr_t)(a))

static int set_index(void) {
    static int set = -2;
    if (set == -2) set = rt_patch_set("anim_player");
    return set;
}

int anim_available(void) { return set_index() >= 0; }

static int read_mem(uint64_t a, void *out, size_t n) { return a && plat_mem_read(a, out, n); }

static uint64_t read_ptr(uint64_t a) {
    uint64_t p = 0;
    return read_mem(a, &p, 8) ? p : 0;
}

static uint64_t find_player_controller(void) {
    uint64_t a = frame_player_actor();
    a = a ? read_ptr(a + 0x228) : 0;
    a = a ? read_ptr(a + 0x40) : 0;
    a = a ? read_ptr(a + 0x18) : 0;
    return a ? read_ptr(a + 0x18) : 0;
}

// ---- clips by name (the game's thread, inside the hook: the registry is in use, so its tables are there)

static uint64_t tables_of(uint64_t ctl) {
    uint64_t reg = RD(uint64_t, ctl + 0x28), in = reg ? RD(uint64_t, reg + 8) : 0;
    return in ? RD(uint64_t, in + 0x40) : 0;
}

static const char *clip_name(uint64_t t, unsigned i) {
    uint64_t res = RD(uint64_t, RD(uint64_t, RD(uint64_t, t + 0x98) + (uint64_t)i * 0x28));
    return (const char *)(uintptr_t)(RD(uint64_t, res + 8) + 2);
}

static float clip_frames(uint64_t t, unsigned i) {
    return (float)RD(int32_t, RD(uint64_t, RD(uint64_t, RD(uint64_t, t + 0x98) + (uint64_t)i * 0x28)) + 0x40);
}

static const char *material_name(uint64_t t, unsigned i) {
    return (const char *)(uintptr_t)RD(uint64_t, RD(uint64_t, RD(uint64_t, t + 0xa8) + (uint64_t)i * 0x18) + 0x10);
}

static float material_frames(uint64_t t, unsigned i) {
    return (float)RD(int32_t, RD(uint64_t, RD(uint64_t, RD(uint64_t, t + 0xa8) + (uint64_t)i * 0x18)) + 0x58);
}

// The clip's number, or -1. The last answers are kept and checked against the table, which changes with what is loaded.
static int find_clip(uint64_t t, int material, const char *name) {
    static __thread struct { char name[ANIM_NAME + 4]; int at, material; } memo[8];
    static __thread unsigned turn;
    unsigned n = RD(uint32_t, t + (material ? 0xa0 : 0x90));
    if (n > 0x7fff) return -1;
    for (int k = 0; k < 8; k++)
        if (memo[k].material == material && !strcmp(memo[k].name, name) && memo[k].at < (int)n &&
            !strcmp(material ? material_name(t, (unsigned)memo[k].at) : clip_name(t, (unsigned)memo[k].at), name))
            return memo[k].at;
    for (unsigned i = 0; i < n; i++)
        if (!strcmp(material ? material_name(t, i) : clip_name(t, i), name)) {
            unsigned k = turn++ % 8;
            snprintf(memo[k].name, sizeof memo[k].name, "%s", name);
            memo[k].at = (int)i, memo[k].material = material;
            return (int)i;
        }
    return -1;
}

// ---- the hook

// Moves the part's own clock and weight by dt; 0 once it has faded out
static int advance(Part *p, int part, float dt, int looping, float speed) {
    float step = dt / FADE_S;
    p->weight = p->stopping ? p->weight - step : p->weight + step;
    if (p->weight > 1) p->weight = 1;
    if (p->weight <= 0 && p->stopping) return 0;
    if (p->fresh) p->fresh = 0, p->frame = 0;
    else if (!p->paused || part == ANIM_FACE) p->frame += dt * CLIP_FPS * (part == ANIM_FACE ? 1 : speed);
    if (p->seek >= 0) p->frame = p->seek, p->seek = -1;
    if (p->frame < 0) p->frame = 0;
    if (p->frame > p->frames) {
        if (looping && p->frames > 0) p->frame = fmodf(p->frame, p->frames);
        else {
            p->frame = p->frames;
            if (part == ANIM_BODY && !p->paused) p->stopping = 1;   // played once: the game's own again
        }
    }
    return 1;
}

// Puts mine beside or in place of one slot's entries of a list
static void put(uint64_t list, int slot, const Entry *mine, float weight) {
    uint32_t n = RD(uint32_t, list), kept = 0;
    uint64_t *at = (uint64_t *)(uintptr_t)RD(uint64_t, list + 8);
    float sum = 0;
    int layered = 0;   // clips laid over each other from a bone on (a sword arm over the run): not to be mixed by weight
    for (uint32_t i = 0; i < n; i++) {
        const Entry *e = (const Entry *)(uintptr_t)at[i];
        if (e->slot != slot || e == mine) continue;   // mine: the game may keep a slot's entries for another step
        if (!(e->flags & F_ADDED)) sum += e->weight;
        if (e->bone >= 0) layered = 1;
    }
    if (layered && slot > 0 && slot < SLOT_FACE) {   // these change over halfway
        if (weight < 0.5f) return;
        weight = 1;
    }
    for (uint32_t i = 0; i < n; i++) {
        Entry *e = (Entry *)(uintptr_t)at[i];
        if (e->slot == slot) {
            if (weight >= 1 || e == mine) continue;
            e->weight *= (1 - weight) / (sum > 0 && !(e->flags & F_ADDED) ? sum : 1);
        }
        at[kept++] = at[i];
    }
    if (kept < LIST_CAP) at[kept++] = (uint64_t)(uintptr_t)mine;
    RD(uint32_t, list) = kept;
}

// The entry of the list that shows most of a slot, or NULL
static const Entry *main_entry(uint64_t list, int slot) {
    uint32_t n = RD(uint32_t, list);
    const uint64_t *at = (const uint64_t *)(uintptr_t)RD(uint64_t, list + 8);
    const Entry *best = NULL;
    for (uint32_t i = 0; i < n && i < LIST_CAP; i++) {
        const Entry *e = (const Entry *)(uintptr_t)at[i];
        if (e->slot != slot || e->flags & F_ADDED) continue;
        const int over = best ? (best->flags & F_OVER) - (e->flags & F_OVER) : 1;   // the main clip before one laid over it
        if (over > 0 || (!over && e->weight > best->weight)) best = e;
    }
    return best;
}

static void fill(Entry *e, int slot, int clip, float frame, float frames, float weight) {
    e->clip = (uint16_t)clip;
    e->weight = weight;
    e->frames = frames, e->frame = frame, e->ratio = frames > 0 ? frame / frames : 0;
    e->flags &= (uint16_t)~(F_DONE | F_SKIP | F_ADDED | F_SAME);
    e->slot = (int8_t)slot, e->bone = -1, e->blend = -1;
}

// The clip in each slot of the body the game shows something in. mine: an entry for each, which the game reads until its
// next step.
static void put_body(uint64_t list, Entry mine[SLOT_FACE], int clip, const Part *p) {
    for (int slot = 0; slot < SLOT_FACE; slot++) {
        const Entry *like = main_entry(list, slot);
        if (!like) continue;
        mine[slot] = *like;
        fill(&mine[slot], slot, clip, p->frame, p->frames, p->weight);
        put(list, slot, &mine[slot], p->weight);
    }
}

// The player stands still with nothing in his hands and nothing going on: Nml_Wait, its cold, hot and tired kinds, and the
// idle ones that break into them. Not the crouch (Squat), a landing (Nml_Wait_Land) or a turn to talk.
static int stands_still(const char *name) {
    static const char *const rest[] = {"Nml_Wait", "Nml_Cold_Wait", "Nml_Hot_Wait", "Nml_Tired_Wait", "Nml_Hot_Wait_Random",
                                       "Nml_Cold_Wait_Random", "Nml_Wait_LookD"};
    for (size_t i = 0; i < sizeof rest / sizeof *rest; i++)
        if (!strcmp(name, rest[i])) return 1;
    return !strncmp(name, "Random_Nml_Wait", 15) || !strncmp(name, "Random_Nml_Cold_Wait", 20) ||
           !strncmp(name, "Random_Nml_Hot_Wait", 19);
}

// A weapon, a bow or a shield is out: the upper body then has a clip of its own, named after it (A_Pose_Sword_Build_Wait,
// Lsword_Move_Run_Upper), while the whole body may still show Nml_Wait
static int hands_full(uint64_t t, uint64_t list) {
    static const char *const held[] = {"word", "Spear", "Bow", "Shield"};
    uint32_t n = RD(uint32_t, list), clips = RD(uint32_t, t + 0x90);
    const uint64_t *at = (const uint64_t *)(uintptr_t)RD(uint64_t, list + 8);
    for (uint32_t i = 0; i < n && i < LIST_CAP; i++) {
        const Entry *e = (const Entry *)(uintptr_t)at[i];
        if (e->slot < 1 || e->slot >= SLOT_FACE || e->clip >= clips) continue;
        for (size_t k = 0; k < sizeof held / sizeof *held; k++)
            if (strstr(clip_name(t, e->clip), held[k])) return 1;
    }
    return 0;
}

// The name of the resting animation a random idle one (Random_Nml_Wait_ShakeHand, Nml_Cold_Wait_Random) breaks into
static int resting_name(const char *name, char *out, size_t cap) {
    const char *r = strstr(name, "Random");
    if (!r || !strstr(name, "Wait") || !strncmp(name, "Horse", 5)) return 0;
    if (r != name && !strncmp(name, "Face_", 5)) {
        snprintf(out, cap, strstr(name, "Cold") ? "Face_Cold" : strstr(name, "Hot") ? "Face_Hot" : "Face_Default");
    } else if (r == name) {   // Random_<rest>_Wait_<what he does>[_FootL|_FootR]
        const char *rest = name + 7, *wait = strstr(rest, "_Wait"), *foot = strstr(rest, "_Foot");
        if (!wait) return 0;
        snprintf(out, cap, "%.*s%s", (int)(wait + 5 - rest), rest, foot ? foot : "");
    } else {
        snprintf(out, cap, "%.*s", (int)(r - name - (r[-1] == '_')), name);
    }
    return 1;
}

// A material's entry showing another clip. Past the flags it is laid out in its own way: that stays the game's.
static void show_material(Entry *e, uint64_t t, int clip, float frame) {
    float frames = material_frames(t, (unsigned)clip);
    e->clip = (uint16_t)clip;
    e->frame = frames > 0 ? fmodf(frame, frames) : 0;
    e->ratio = frames > 0 ? e->frame / frames : 0;
    e->flags &= (uint16_t)~(F_DONE | F_SAME);
}

static void rest(uint64_t t, uint64_t list, float dt) {
    static float frame;   // the game's thread: one controller, one step at a time
    static uint64_t kept_at;
    static int logged;
    frame += dt * CLIP_FPS;
    if (frame > 1e6f) frame = 0;
    uint32_t n = RD(uint32_t, list), clips = RD(uint32_t, t + 0x90);
    const uint64_t *at = (const uint64_t *)(uintptr_t)RD(uint64_t, list + 8);
    for (uint32_t i = 0; i < n && i < LIST_CAP; i++) {
        Entry *e = (Entry *)(uintptr_t)at[i];
        char name[ANIM_NAME];
        if (e->slot < 0 || e->slot > SLOT_FACE || e->clip >= clips || !resting_name(clip_name(t, e->clip), name, sizeof name))
            continue;
        int clip = find_clip(t, 0, name);
        if (clip < 0) continue;
        float frames = clip_frames(t, (unsigned)clip);
        if (e->slot == 0 && plat_now_ms() - kept_at > 2000 && logged < 20)
            logged++, rt_log("animation: %s in place of %s", name, clip_name(t, e->clip));
        if (e->slot == 0) kept_at = plat_now_ms();
        fill(e, e->slot, clip, frames > 0 ? fmodf(frame, frames) : 0, frames, e->weight);
    }
    // The face's textures (blinks, glances) of the same animation: material clips named after it
    n = RD(uint32_t, list + 0x10), clips = RD(uint32_t, t + 0xa0);
    at = (const uint64_t *)(uintptr_t)RD(uint64_t, list + 0x18);
    for (uint32_t i = 0; i < n && i < LIST_CAP; i++) {
        Entry *e = (Entry *)(uintptr_t)at[i];
        char name[ANIM_NAME], look[ANIM_NAME + 4];
        if (e->slot != SLOT_FACE || e->kind != 1 || e->clip >= clips ||
            !resting_name(material_name(t, e->clip), name, sizeof name)) continue;
        snprintf(look, sizeof look, "%s_fts", name);
        int clip = find_clip(t, 1, look);
        if (clip < 0) continue;
        show_material(e, t, clip, frame);
    }
}

// The input script's "ANIM log <seconds>": the clips of the player's list as the game made it and as the skeleton gets
// it, twice a second. That shows what covers what: the pictures do not.
static int64_t log_until;   // plat_now_ms; under lock

static void log_list(uint64_t t, uint64_t list, const char *whose) {
    char line[1600];
    size_t at = 0;
    uint32_t n = RD(uint32_t, list), clips = RD(uint32_t, t + 0x90);
    const uint64_t *e_at = (const uint64_t *)(uintptr_t)RD(uint64_t, list + 8);
    line[0] = 0;
    for (uint32_t i = 0; i < n && i < LIST_CAP && at + 360 < sizeof line; i++) {
        const Entry *e = (const Entry *)(uintptr_t)e_at[i];
        if (e->slot > SLOT_FACE || e->clip >= clips) continue;
        at += (size_t)snprintf(line + at, sizeof line - at, " | %d %s %.2f @%.1f/%.0f%s", e->slot, clip_name(t, e->clip),
                               (double)e->weight, (double)e->frame, (double)e->frames, e->flags & F_ADDED ? " added" : "");
    }
    rt_log("animation: list %s%s", whose, line);
}

static void host_list(uint64_t ctl) {
    if (!__atomic_load_n(&busy, __ATOMIC_ACQUIRE) || !ctl) return;
    // Every actor's controller comes by here, on several threads; the player's is looked up a few times a second
    uint64_t now = plat_now_ms(), at = __atomic_load_n(&player_at, __ATOMIC_ACQUIRE);
    if (now - at > 100 && __atomic_compare_exchange_n(&player_at, &at, now, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        __atomic_store_n(&player_ctl, find_player_controller(), __ATOMIC_RELEASE);
    if (ctl != __atomic_load_n(&player_ctl, __ATOMIC_ACQUIRE)) return;
    uint64_t t = tables_of(ctl), list = RD(uint64_t, ctl + 0xf8);
    if (!t || !list || RD(uint32_t, list) > LIST_CAP) return;

    static int64_t last_us;
    static Entry mine[SLOT_FACE], mine_standing[SLOT_FACE], mine_face, mine_material;   // the game reads them until its next step
    plat_mutex_lock(&lock);
    int64_t us = frame_step_world_us();
    float dt = us > last_us && us - last_us < 250000 ? (float)(us - last_us) / 1e6f : 0;
    last_us = us;
    static int64_t logged_at;
    const int logging = (int64_t)now < log_until, log_now = logging && (int64_t)now - logged_at >= 500;
    if (log_now) logged_at = (int64_t)now, log_list(t, list, "of the game");
    if (__atomic_load_n(&no_idle, __ATOMIC_ACQUIRE)) rest(t, list, dt);
    int looping = cfg_bool("TOTK_ANIM_LOOP"), any = 0;
    float speed = (float)cfg_double("TOTK_ANIM_SPEED") / 100;
    if (standing.name[0]) {
        Part *p = &standing;
        int clip = find_clip(t, 0, p->name);
        const Entry *like = main_entry(list, 0);
        any = 1;
        if (p->missing != (clip < 0)) {
            p->missing = clip < 0;
            if (clip < 0) rt_log("animation: the player has no %s now", p->name);
        }
        if (clip >= 0 && like && !parts[ANIM_BODY].name[0]) {
            int still = !p->paused && like->clip < RD(uint32_t, t + 0x90) && stands_still(clip_name(t, like->clip)) &&
                        !hands_full(t, list);
            if (still && p->weight <= 0) p->fresh = 1;   // from its first frame each time he comes to rest
            p->stopping = !still;
            p->frames = clip_frames(t, (unsigned)clip);
            if (advance(p, ANIM_FACE, dt, 1, 1)) {
                put_body(list, mine_standing, clip, p);
            } else {
                p->weight = 0;
                if (p->paused) p->name[0] = 0;   // faded out for good
            }
        } else {
            p->weight = 0;
            if (p->paused) p->name[0] = 0;
        }
    }
    for (int part = 0; part < ANIM_PARTS; part++) {
        Part *p = &parts[part];
        if (!p->name[0]) continue;
        int clip = find_clip(t, 0, p->name);
        const Entry *like = main_entry(list, part == ANIM_FACE ? SLOT_FACE : 0);
        if (!like) like = main_entry(list, 0);
        any = 1;
        p->missing = clip < 0;
        if (clip < 0 || !like) {
            if (p->stopping) p->name[0] = 0;
            continue;
        }
        p->frames = clip_frames(t, (unsigned)clip);
        if (!advance(p, part, dt, part == ANIM_FACE || looping, speed)) { p->name[0] = 0; continue; }
        if (part != ANIM_FACE) {
            put_body(list, mine, clip, p);
            continue;
        }
        mine_face = *like;
        fill(&mine_face, SLOT_FACE, clip, p->frame, p->frames, p->weight);
        put(list, SLOT_FACE, &mine_face, p->weight);
        // The face's textures (eyes, lids, mouth) are a material clip named after it, shown in the game's entry
        const Entry *look = main_entry(list + 0x10, SLOT_FACE);
        char name[ANIM_NAME + 4];
        snprintf(name, sizeof name, "%s_fts", p->name);
        int m = look && look->kind == 1 ? find_clip(t, 1, name) : -1;
        if (m < 0 || p->weight < 0.5f) continue;
        mine_material = *look;
        mine_material.weight = 1;
        show_material(&mine_material, t, m, p->frame);
        put(list + 0x10, SLOT_FACE, &mine_material, 1);
    }
    if (log_now && any) log_list(t, list, "shown");
    if (!any && !logging && !__atomic_load_n(&no_idle, __ATOMIC_ACQUIRE)) __atomic_store_n(&busy, 0, __ATOMIC_RELEASE);
    plat_mutex_unlock(&lock);
}

// The sites call these by the names of their guest addresses (recomp/patches.py @call): 1.2.1 with the controller in x19,
// 1.4.3 with it in x2. The instruction each site had follows the call. An actor on a path gets his walk first, so an
// animation chosen for Link by hand wins over it.
static void at_hand_over(uint64_t ctl) {
    actor_walk_list(ctl);
    host_list(ctl);
}
void f_700472bdc0(Cpu *c) { at_hand_over(c->x[19]); }
void f_7003adfdc0(Cpu *c) { at_hand_over(c->x[2]); }

// ---- the controls

static void wake(void) {
    __atomic_store_n(&busy, 1, __ATOMIC_RELEASE);
    int set = set_index();
    if (set >= 0 && !rt_patch_enabled(set)) rt_patch_switch(set, 1);
}

int anim_play(int part, const char *name) {
    if (set_index() < 0 || part < 0 || part >= ANIM_PARTS || !name || !*name || strlen(name) >= ANIM_NAME) return 0;
    plat_mutex_lock(&lock);
    Part *p = &parts[part];
    float weight = p->name[0] ? p->weight : 0;   // from one animation to the next without the game's between them
    *p = (Part){.serial = p->serial + 1, .weight = weight, .seek = -1, .fresh = 1};
    snprintf(p->name, sizeof p->name, "%s", name);
    plat_mutex_unlock(&lock);
    wake();
    rt_log("animation: %s %s", part == ANIM_FACE ? "the face shows" : "playing", name);
    return 1;
}

void anim_stop(int part) {
    if (part < 0 || part >= ANIM_PARTS) return;
    plat_mutex_lock(&lock);
    if (parts[part].name[0]) parts[part].stopping = 1, parts[part].paused = 0;
    plat_mutex_unlock(&lock);
}

void anim_pose(const char *name) {
    if (set_index() < 0 || strlen(name) >= ANIM_NAME) return;
    plat_mutex_lock(&lock);
    if (*name) {
        standing = (Part){.serial = standing.serial + 1, .weight = standing.weight, .seek = -1, .fresh = 1};
        snprintf(standing.name, sizeof standing.name, "%s", name);
    } else {
        standing.paused = 1;   // no more of it: host_list fades it out and forgets it
    }
    plat_mutex_unlock(&lock);
    if (*name) wake();
    rt_log("animation: standing still, the player %s%s", *name ? "holds " : "rests as in the game", name);
}

void anim_pause(int on) {
    plat_mutex_lock(&lock);
    parts[ANIM_BODY].paused = on != 0;
    plat_mutex_unlock(&lock);
}

void anim_set_frame(float frame) {
    plat_mutex_lock(&lock);
    parts[ANIM_BODY].seek = frame < 0 ? 0 : frame, parts[ANIM_BODY].paused = 1;
    plat_mutex_unlock(&lock);
}

void anim_status(int part, AnimStatus *out) {
    memset(out, 0, sizeof *out);
    if (part < 0 || part >= ANIM_PARTS) return;
    plat_mutex_lock(&lock);
    const Part *p = &parts[part];
    if (p->name[0] && !p->stopping) {
        snprintf(out->name, sizeof out->name, "%s", p->name);
        out->frame = p->seek >= 0 ? p->seek : p->frame, out->frames = p->frames;
        out->paused = p->paused, out->missing = p->missing;
    }
    plat_mutex_unlock(&lock);
}

void anim_live(void) {
    static unsigned seen;
    static int read;
    unsigned v = cfg_version();
    if (read && v == seen) return;
    read = 1, seen = v;
    int on = set_index() >= 0 && cfg_bool("TOTK_ANIM_NO_IDLE");
    if (on == __atomic_load_n(&no_idle, __ATOMIC_ACQUIRE)) return;
    __atomic_store_n(&no_idle, on, __ATOMIC_RELEASE);
    if (on) wake();
}

void anim_hotkey(void) {
    if (set_index() < 0) return;
    AnimStatus s;
    anim_status(ANIM_BODY, &s);
    const char *name = cfg_value("TOTK_ANIM_FAVORITE");
    if (s.name[0]) anim_stop(ANIM_BODY);
    else if (*name) anim_play(ANIM_BODY, name);
    else menu_toast(UI_ANIM_NO_FAVORITE, 2500);
}

void anim_command(const char *line) {
    char what[16] = "", name[ANIM_NAME] = "";
    sscanf(line, "%15s %95s", what, name);
    if (!strcmp(what, "play")) anim_play(ANIM_BODY, name);
    else if (!strcmp(what, "face")) anim_play(ANIM_FACE, name);
    else if (!strcmp(what, "stop")) anim_stop(ANIM_BODY), anim_stop(ANIM_FACE);
    else if (!strcmp(what, "pause")) anim_pause(1);
    else if (!strcmp(what, "resume")) anim_pause(0);
    else if (!strcmp(what, "frame")) anim_set_frame((float)atof(name));
    else if (!strcmp(what, "key")) anim_hotkey();
    else if (!strcmp(what, "pose")) anim_pose(name);
    else if (!strcmp(what, "log")) {
        plat_mutex_lock(&lock);
        log_until = (int64_t)plat_now_ms() + (int64_t)(atof(name) * 1000);
        plat_mutex_unlock(&lock);
        wake();
    } else rt_log("animation: the script's \"%s\" is none of play, face, stop, pause, resume, frame, key, pose, log", line);
    AnimStatus s;
    anim_status(ANIM_BODY, &s);
    rt_log("animation: script: %s; body %s frame %.1f of %.0f%s%s", line, s.name[0] ? s.name : "the game's", (double)s.frame,
           (double)s.frames, s.paused ? ", paused" : "", s.missing ? ", missing" : "");
}

// ---- the names, for the menu (its thread; read with checked reads, since the game may be loading)

typedef struct Names { char *text; const char **list[ANIM_PARTS]; int n[ANIM_PARTS]; } Names;

static int by_name(const void *a, const void *b) { return strcasecmp(*(const char *const *)a, *(const char *const *)b); }

static void names_free(Names *l) {
    free(l->text);
    for (int k = 0; k < ANIM_PARTS; k++) free(l->list[k]);
    memset(l, 0, sizeof *l);
}

static int names_read(uint64_t array, uint32_t count, Names *l) {
    l->text = malloc((size_t)count * ANIM_NAME);
    for (int k = 0; k < ANIM_PARTS; k++) l->list[k] = malloc((size_t)count * sizeof(char *));
    if (!l->text || !l->list[0] || !l->list[1]) return 0;
    for (uint32_t i = 0; i < count; i++) {
        uint64_t s = read_ptr(read_ptr(read_ptr(array + (uint64_t)i * 0x28)) + 8);
        char *name = l->text + (size_t)i * ANIM_NAME;
        memset(name, 0, ANIM_NAME);
        uint16_t len = 0;   // the string's length stands before its text
        if (!read_mem(s, &len, 2) || !len || len >= ANIM_NAME || !read_mem(s + 2, name, len)) continue;
        int part = strstr(name, "Face_") == name || strstr(name, "_Selfie_Face_") ? ANIM_FACE : ANIM_BODY;
        // A_ clips are small corrections the game adds on top of another animation, no poses of their own
        if (!strncmp(name, "A_", 2)) continue;
        l->list[part][l->n[part]++] = name;
    }
    for (int k = 0; k < ANIM_PARTS; k++) {
        qsort(l->list[k], (size_t)l->n[k], sizeof(char *), by_name);
        int kept = 0;   // a mod's archive may have a clip the game's has too
        for (int i = 0; i < l->n[k]; i++)
            if (!kept || strcmp(l->list[k][i], l->list[k][kept - 1])) l->list[k][kept++] = l->list[k][i];
        l->n[k] = kept;
    }
    return 1;
}

int anim_names(int part, const char *const **names, unsigned *generation) {
    static Names now, before;
    static uint64_t array, checked;
    static uint32_t count;
    static unsigned gen;
    uint64_t ms = plat_now_ms();
    if (set_index() >= 0 && ms - checked > 1000) {
        checked = ms;
        uint64_t ctl = find_player_controller(), reg = ctl ? read_ptr(ctl + 0x28) : 0, in = reg ? read_ptr(reg + 8) : 0;
        uint64_t t = in ? read_ptr(in + 0x40) : 0, a = t ? read_ptr(t + 0x98) : 0;
        uint32_t n = 0;
        if (a && read_mem(t + 0x90, &n, 4) && n && n < 0x7fff && (a != array || n != count)) {
            Names fresh = {0};
            if (names_read(a, n, &fresh)) {
                names_free(&before);
                before = now, now = fresh;
                array = a, count = n, gen++;
                rt_log("animation: %d animations and %d expressions of the player are loaded", now.n[ANIM_BODY], now.n[ANIM_FACE]);
            } else names_free(&fresh);
        }
    }
    *generation = gen;
    *names = now.list[part];
    return now.n[part];
}

#else
int anim_available(void) { return 0; }
int anim_names(int part, const char *const **names, unsigned *generation) { (void)part; *names = NULL, *generation = 0; return 0; }
int anim_play(int part, const char *name) { (void)part, (void)name; return 0; }
void anim_stop(int part) { (void)part; }
void anim_pose(const char *name) { (void)name; }
void anim_pause(int on) { (void)on; }
void anim_set_frame(float frame) { (void)frame; }
void anim_status(int part, AnimStatus *out) { (void)part; memset(out, 0, sizeof *out); }
void anim_hotkey(void) {}
void anim_command(const char *line) { (void)line; }
void anim_live(void) {}
#endif
