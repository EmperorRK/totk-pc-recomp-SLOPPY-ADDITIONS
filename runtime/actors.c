// The actors the game has loaded (actors.h).
//
// The game keeps one fixed array of 0x60-byte records, one for each live actor, which its own links between actors point
// into: the actor's address at +0x40 and its number at +0x48 (-1 in a free record). The array outlives the actors, so a
// record's place and the number are a handle that can be kept: the game's own resolver (1.2.1 main+0x74ad6c) compares the
// two the same way and refuses an actor in state 7 to 11, which is on its way out. An actor's address is never kept here.
//
// Read on the game thread that reads the pad (ov_input.c npad_states), like the actor spawner's work. Other game threads
// make and free actors meanwhile, so every pointer is checked before it is followed; a value read in the middle of a
// change is corrected by the next read. Addresses as main+ offsets, found by disassembly and checked in both versions.
#include "actors.h"

#include <math.h>
#include <string.h>

#include "cfg.h"
#include "cpu.h"
#include "garments.h"
#include "host.h"
#include "layout.h"
#include "platform/platform.h"

typedef struct {
    uint64_t count, records;   // the array's length (u32) and its address
    uint64_t game_data;        // holds the address of the pointer to the manager of the saved values
    uint64_t stamina;          // the stamina object in Link's own component
} Game;
static const Game g121 = {0x4722298, 0x47222A0, 0x462E3D8, 0x1388}, g143 = {0x3AD6DB0, 0x3AD6DB8, 0x395DFF0, 0x1390};
static const Game *game(void) { return rt_game_version == 121 ? &g121 : rt_game_version == 143 ? &g143 : 0; }

enum {
    RECORD = 0x60, RECORD_ACTOR = 0x40, RECORD_ID = 0x48,
    ACTOR_ID = 0x10, ACTOR_STATE = 0x24, ACTOR_NAME = 0x218, ACTOR_PARTS = 0x228, ACTOR_POS = 0x2b4,
    PART_LIFE = 0x2f8, PART_PLAYER = 0x3a8, PART_EQUIPMENT = 0x230, PART_OWNER = 0x18,
    // The life component's pointers to its value, to the maximum and to the extra life that damage takes first (a fused
    // weapon's added uses); the last two may be 0. Each points to an object of VALUE_SIZE bytes with its number, an s32,
    // at VALUE. LIFE_BROKEN, of Link's: what gloom took off the maximum. The maximum's object usually lies right behind the value's, but nothing promises that.
    LIFE_NOW = 0x1830, LIFE_MAX = 0x1838, LIFE_EXTRA = 0x1840, LIFE_BROKEN = 0x1848, VALUE = 8, VALUE_SIZE = 0x10,
    EQUIPMENT_LINKS = 0x20, LINK_SIZE = 0x18, LINK_RECORD = 8, LINK_ID = 0x10,
    STAMINA_NOW = 0x74, STAMINA_EXTRA = 0x78, STAMINA_MAX_HASH = 0x68,
    MAX_RECORDS = 65536,                   // more than that is not a sane count
    MAX_ACTORS = 8192,
};
#define NEAR_M 150.f
#define WANT_NS 1000000000ull
#define LIST_NS 100000000ull

int actors_supported(void) { return game() != 0; }

static int can_read(uint64_t a, uint64_t n) { return a >= 0x10000 && !(a & 3) && mem_guest_readable(a, n); }
static uint64_t read_ptr(uint64_t a) { return can_read(a, 8) ? LD64(a) : 0; }

static uint64_t records(uint32_t *count) {
    const Game *g = game();
    *count = 0;
    if (!g) return 0;
    uint64_t at = read_ptr(MOD_MAIN_BASE + g->records);
    uint32_t n = LD32(MOD_MAIN_BASE + g->count);
    if (!at || !n || n > MAX_RECORDS || !can_read(at, (uint64_t)n * RECORD)) return 0;
    *count = n;
    return at;
}

// The actor of a record, 0 when it is free or on its way out
static uint64_t record_actor(uint64_t rec, uint32_t id) {
    uint64_t actor = LD64(rec + RECORD_ACTOR);
    if (id == ACTOR_NO_ID || LD32(rec + RECORD_ID) != id || !can_read(actor, 0x300) || LD32(actor + ACTOR_ID) != id) return 0;
    uint32_t state = LD32(actor + ACTOR_STATE) & 0xff;
    return state >= 7 && state <= 11 ? 0 : actor;
}

uint64_t actor_resolve(ActorRef r) {
    uint32_t n;
    uint64_t at = records(&n);
    return at && r.slot < n ? record_actor(at + (uint64_t)r.slot * RECORD, r.id) : 0;
}

uint64_t actor_part(uint64_t actor, int offset) {
    uint64_t parts = actor ? read_ptr(actor + ACTOR_PARTS) : 0, p = parts ? read_ptr(parts + (uint64_t)offset) : 0;
    return p && read_ptr(p + PART_OWNER) == actor ? p : 0;
}

void actors_each_part(int offset, void (*each)(uint64_t part)) {
    uint32_t n;
    uint64_t at = records(&n);
    for (uint32_t i = 0; at && i < n; i++) {
        uint32_t id = LD32(at + (uint64_t)i * RECORD + RECORD_ID);
        uint64_t part = id == ACTOR_NO_ID ? 0 : actor_part(record_actor(at + (uint64_t)i * RECORD, id), offset);
        if (part) each(part);
    }
}

int actor_link_ref(uint64_t link, ActorRef *out) {
    uint32_t n;
    uint64_t at = records(&n), rec = read_ptr(link + LINK_RECORD);
    *out = (ActorRef){0, ACTOR_NO_ID};
    if (!at || rec < at || rec >= at + (uint64_t)n * RECORD || (rec - at) % RECORD || !can_read(link + LINK_ID, 4)) return 0;
    *out = (ActorRef){(uint32_t)((rec - at) / RECORD), LD32(link + LINK_ID)};
    return out->id != ACTOR_NO_ID;
}

static int kind_of(const char *s) {
    static const struct { const char *start; int kind; } kinds[] = {
        {"Enemy_", ACTOR_ENEMY}, {"Npc_", ACTOR_NPC}, {"Animal_", ACTOR_ANIMAL}, {"Weapon_", ACTOR_GEAR},
        {"Armor_", ACTOR_GEAR}, {"Item_", ACTOR_ITEM}, {"SpObj_", ACTOR_ZONAI}, {"Obj_", ACTOR_OBJECT},
        {"TBox_", ACTOR_OBJECT}, {"FldObj_", ACTOR_OBJECT}, {"DgnObj_", ACTOR_OBJECT}, {"MiniGame", ACTOR_OBJECT},
    };
    for (size_t i = 0; i < sizeof kinds / sizeof *kinds; i++)
        if (!strncmp(s, kinds[i].start, strlen(kinds[i].start))) return kinds[i].kind;
    return ACTOR_OTHER;
}

static int read_name(uint64_t actor, char out[64]) {
    uint64_t p = LD64(actor + ACTOR_NAME);
    out[0] = 0;
    if (p < 0x10000 || !mem_guest_readable(p, 1)) return 0;
    int n = 0;
    for (; n < 63; n++) {
        if (!((p + (uint64_t)n) & 0xfff) && !mem_guest_readable(p + (uint64_t)n, 1)) break;
        char ch = (char)LD8(p + (uint64_t)n);
        if (!ch) break;
        if (ch < 0x20 || ch > 0x7e) return out[0] = 0;
        out[n] = ch;
    }
    out[n] = 0;
    return n;
}

// The number in the value object that the pointer at `at` names; 0 without one
static int read_value(uint64_t at, int32_t *out) {
    uint64_t v = read_ptr(at);
    if (!v || !can_read(v, VALUE_SIZE)) return 0;
    *out = (int32_t)LD32(v + VALUE);
    return 1;
}

// extra: what a hit takes first, on top of the life and with no maximum of its own; a fused weapon's added uses
// Without a maximum of its own, the value counts as the maximum.
static void read_life(uint64_t actor, int *now, int *max, int *extra) {
    *now = *max = *extra = 0;
    uint64_t life = actor_part(actor, PART_LIFE);
    int32_t a, b, x;
    if (!life || !read_value(life + LIFE_NOW, &a)) return;
    if (!read_value(life + LIFE_MAX, &b)) b = a;
    if (b <= 0 || a > b) return;
    *now = a < 0 ? 0 : a, *max = b;
    if (*now && read_value(life + LIFE_EXTRA, &x) && x > 0 && x <= 100000) *extra = x;
}

// The values that change: place, state and life
static void read_live(uint64_t actor, const float link[3], ActorInfo *e) {
    memcpy(e->pos, (const void *)(uintptr_t)(actor + ACTOR_POS), sizeof e->pos);
    e->state = (uint8_t)LD32(actor + ACTOR_STATE);
    e->asleep = e->state == 5 || e->state == 6;
    float d = 0;
    for (int a = 0; a < 3; a++) {
        if (!isfinite(e->pos[a])) e->pos[a] = 0;
        d += (e->pos[a] - link[a]) * (e->pos[a] - link[a]);
    }
    e->dist = sqrtf(d);
    int extra;
    read_life(actor, &e->hp, &e->hp_max, &extra);
    e->hp += extra, e->hp_max += extra;
}

// ---- what is asked for, and the answers

static uint64_t asked[3];                 // when each ACTORS_ bit was last asked for; atomic
static PlatMutex read_lock = PLAT_MUTEX_INIT;   // one reader at a time: more than one game thread reads the pad
static PlatMutex out_lock = PLAT_MUTEX_INIT;    // the answers
static ActorInfo scan[MAX_ACTORS], list[MAX_ACTORS];   // scan under read_lock, list under out_lock
static ActorInfo near_out[ACTORS_NEAR];
static int list_n = -1, near_n, link_ok;
static uint64_t list_ns;                  // when the list was read; atomic
static double near_s;
static ActorLink link_out;

void actors_want(int what) {
    uint64_t now = plat_now_ns();
    for (int i = 0; i < 3; i++)
        if (what >> i & 1) __atomic_store_n(&asked[i], now, __ATOMIC_RELAXED);
}

int actors_list(ActorInfo *out, int max) {
    plat_mutex_lock(&out_lock);
    int n = list_n < max ? list_n : max;
    if (n > 0) memcpy(out, list, (size_t)n * sizeof *out);
    plat_mutex_unlock(&out_lock);
    return n;
}

uint64_t actors_list_ns(void) { return __atomic_load_n(&list_ns, __ATOMIC_ACQUIRE); }

int actors_enemies(ActorInfo out[ACTORS_NEAR], double *seconds) {
    plat_mutex_lock(&out_lock);
    int n = near_n;
    memcpy(out, near_out, (size_t)n * sizeof *out);
    if (seconds) *seconds = near_s;
    plat_mutex_unlock(&out_lock);
    return n;
}

int actors_link(ActorLink *out) {
    plat_mutex_lock(&out_lock);
    int ok = link_ok;
    *out = link_out;
    plat_mutex_unlock(&out_lock);
    return ok;
}

int actors_find(ActorRef r, ActorInfo *out) {
    uint64_t actor = actor_resolve(r);
    float link[3] = {0};
    if (!actor) return 0;
    memset(out, 0, sizeof *out);
    out->ref = r;
    if (!read_name(actor, out->name)) return 0;
    out->kind = (uint8_t)kind_of(out->name);
    frame_step_player_pos(link);
    read_live(actor, link, out);
    return 1;
}

// ---- Link's life, stamina and gear

// A saved float value by its name's hash, 0 when it is not there: the table of hashes at +0x1a0 (pairs of hash and
// index, tried in turn from hash % size, 0 an empty place) leads to the entries at +0x198, 0x28 bytes each.
static float saved_float(const Game *g, uint32_t hash) {
    uint64_t m = read_ptr(read_ptr(MOD_MAIN_BASE + g->game_data));
    if (!m || !hash || !can_read(m + 0x190, 0x20)) return 0;
    uint32_t count = LD32(m + 0x190), size = LD32(m + 0x1ac);
    uint64_t entries = LD64(m + 0x198), table = LD64(m + 0x1a0);
    if (!size || size > 1u << 20 || count > 1u << 20 || !can_read(table, 8ull * size)) return 0;
    for (uint32_t i = 0, at = hash % size; i < size; i++, at = at + 1 == size ? 0 : at + 1) {
        uint32_t h = LD32(table + 8ull * at), index = LD32(table + 8ull * at + 4);
        if (!h) return 0;
        if (h != hash) continue;
        float v = 0;
        if (index < count && can_read(entries + 0x28ull * index + 0x1c, 4))
            memcpy(&v, (const void *)(uintptr_t)(entries + 0x28ull * index + 0x1c), 4);
        return isfinite(v) ? v : 0;
    }
    return 0;
}

static int read_link(const Game *g, ActorLink *out) {
    memset(out, 0, sizeof *out);
    uint64_t player = frame_player_actor();
    if (!player || frame_step_world_us() < 0) return 0;
    uint64_t own = actor_part(player, PART_PLAYER);
    if (own && can_read(own + g->stamina, 0x80)) {
        float v[2];
        memcpy(v, (const void *)(uintptr_t)(own + g->stamina + STAMINA_NOW), sizeof v);
        float max = saved_float(g, LD32(own + g->stamina + STAMINA_MAX_HASH));
        if (isfinite(v[0]) && isfinite(v[1]) && v[0] >= 0 && v[0] < 20000 && v[1] >= 0 && v[1] < 20000 && max > 0 && max < 20000)
            out->stamina = v[0], out->stamina_extra = v[1], out->stamina_max = max;
    }
    int32_t broken;
    read_life(player, &out->life, &out->life_max, &out->life_extra);
    if (read_value(actor_part(player, PART_LIFE) + LIFE_BROKEN, &broken) && broken > 0 && broken < out->life_max) out->broken = broken;
    static const int place[3] = {0, 3, 4};   // the weapon, the bow, the shield
    uint64_t gear = actor_part(player, PART_EQUIPMENT);
    for (int i = 0; gear && i < 3; i++) {
        ActorRef r;
        uint64_t a = actor_link_ref(gear + EQUIPMENT_LINKS + (uint64_t)(LINK_SIZE * place[i]), &r) ? actor_resolve(r) : 0;
        if (a && read_name(a, out->gear[i].name)) read_life(a, &out->gear[i].uses, &out->gear[i].uses_max, &out->gear[i].extra);
    }
    return 1;
}

// ---- the reads

static int scan_all(const float link[3]) {
    // Names are read once for each actor: a record keeps its number while it holds the same actor.
    static struct { uint32_t id; uint8_t kind; char name[64]; } known[MAX_RECORDS / 4];
    uint32_t n;
    int out = 0;
    uint64_t at = records(&n);
    for (uint32_t i = 0; at && i < n && out < MAX_ACTORS; i++) {
        uint64_t rec = at + (uint64_t)i * RECORD;
        uint32_t id = LD32(rec + RECORD_ID);
        uint64_t actor = id == ACTOR_NO_ID ? 0 : record_actor(rec, id);
        if (!actor) continue;
        ActorInfo *e = &scan[out];
        e->ref = (ActorRef){i, id};
        int cached = i < sizeof known / sizeof *known;
        if (cached && known[i].id == id && known[i].name[0]) {
            memcpy(e->name, known[i].name, sizeof e->name), e->kind = known[i].kind;
        } else {
            if (!read_name(actor, e->name)) continue;
            e->kind = (uint8_t)kind_of(e->name);
            if (cached) known[i].id = id, known[i].kind = e->kind, memcpy(known[i].name, e->name, sizeof e->name);
        }
        read_live(actor, link, e);
        out++;
    }
    return out;
}

// TOTK_ACTORS_LOG=1 (environment only): what each read found, every five seconds, and each use Link's gear loses
static int log_on(void) {
    static int on = -1;
    if (on < 0) { const char *v = cfg_get("TOTK_ACTORS_LOG"); on = v && !strcmp(v, "1"); }
    return on;
}

static void log_scan(int n, uint64_t ns) {
    static uint64_t next;
    uint64_t now = plat_now_ns();
    if (!log_on() || now < next) return;
    next = now + 5000000000ull;
    int kinds[ACTOR_KINDS] = {0}, states[16] = {0}, why[6] = {0}, life = 0;
    for (int i = 0; i < n; i++) {
        kinds[scan[i].kind]++, states[scan[i].state & 15]++, life += scan[i].hp_max > 0;
        uint64_t a = actor_resolve(scan[i].ref);
        for (int b = 0; a && b < 6; b++) why[b] += LD32(a + 0x28) >> (11 + b) & 1;
    }
    uint32_t cap;
    records(&cap);
    rt_log("actors: sleep reasons in use %d %d %d %d %d %d", why[0], why[1], why[2], why[3], why[4], why[5]);
    rt_log("actors: %d of %u records in %.2f ms; enemies %d npcs %d animals %d gear %d items %d zonai %d objects %d other "
           "%d; states 2:%d 3:%d 4:%d 5:%d 6:%d; %d with life", n, cap, (double)ns / 1e6, kinds[0], kinds[1], kinds[2],
           kinds[3], kinds[4], kinds[5], kinds[6], kinds[7], states[2], states[3], states[4], states[5], states[6], life);
}

void actors_guest(Cpu *c) {
    (void)c;
    const Game *g = game();
    if (!g) return;
    uint64_t now = plat_now_ns();
    int want = 0;
    for (int i = 0; i < 3; i++) {
        uint64_t at = __atomic_load_n(&asked[i], __ATOMIC_RELAXED);
        if (at && (now < at || now - at < WANT_NS)) want |= 1 << i;
    }
    if (!want || !plat_mutex_trylock(&read_lock)) return;
    static uint64_t scanned;
    static ActorInfo near_scan[ACTORS_NEAR];
    static int near_count;
    float link[3] = {0};
    int in_world = frame_step_player_pos(link);
    if (want & (ACTORS_LIST | ACTORS_ENEMIES) && now - scanned >= LIST_NS) {
        scanned = now;
        int n = in_world ? scan_all(link) : 0;
        log_scan(n, plat_now_ns() - now);
        near_count = 0;   // the enemies in reach, looked at each frame until the next scan; the nearest when too many
        for (int i = 0; i < n; i++) {
            const ActorInfo *e = &scan[i];
            if (e->kind != ACTOR_ENEMY || !e->hp_max || e->dist > NEAR_M) continue;
            int to = near_count;
            if (to == ACTORS_NEAR) {
                to = 0;
                for (int k = 1; k < ACTORS_NEAR; k++)
                    if (near_scan[k].dist > near_scan[to].dist) to = k;
                if (near_scan[to].dist <= e->dist) continue;
            } else near_count++;
            near_scan[to] = *e;
        }
        if (want & ACTORS_LIST) {
            plat_mutex_lock(&out_lock);
            memcpy(list, scan, (size_t)n * sizeof *list);
            list_n = n;
            __atomic_store_n(&list_ns, now, __ATOMIC_RELEASE);
            plat_mutex_unlock(&out_lock);
        }
    }
    if (want & ACTORS_ENEMIES) {
        int kept = 0;
        for (int i = 0; in_world && i < near_count; i++) {
            uint64_t actor = actor_resolve(near_scan[i].ref);
            if (!actor) continue;
            near_scan[kept] = near_scan[i];
            read_live(actor, link, &near_scan[kept++]);
        }
        near_count = kept;
        plat_mutex_lock(&out_lock);
        memcpy(near_out, near_scan, (size_t)kept * sizeof *near_out);
        near_n = kept, near_s = (double)frame_step_world_us() / 1e6;
        plat_mutex_unlock(&out_lock);
    }
    if (want & ACTORS_LINK) {
        ActorLink l;
        int ok = read_link(g, &l);
        plat_mutex_lock(&out_lock);
        for (int i = 0; i < 3 && log_on(); i++)
            if (l.gear[i].uses != link_out.gear[i].uses || l.gear[i].extra != link_out.gear[i].extra)
                rt_log("actors: Link's %s: %d of %d uses, %d more from the fuse; stamina %.0f of %.0f", l.gear[i].name,
                       l.gear[i].uses, l.gear[i].uses_max, l.gear[i].extra, l.stamina, l.stamina_max);
        link_out = l, link_ok = ok;
        plat_mutex_unlock(&out_lock);
    }
    plat_mutex_unlock(&read_lock);
}
