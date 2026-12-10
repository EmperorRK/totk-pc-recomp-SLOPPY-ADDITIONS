// Durability numbers (M1, PLAN-ADDITIONS.md Phase 3) and the wear probe behind them.
//
// The game copies the equipped weapon's, bow's and shield's remaining uses from their actors into GameData with
// `ldr w1, [x8, #8]` at 1.2.1 main+0x835F58 (site A); main+0x836440 (site B) is the same load elsewhere. Both patch
// sets below turn those loads into calls here (page+0xf30 / page+0xf20), which run the load. Site A also keeps, per
// strip kind (its w27: 0 weapon, 3 bow, 4 shield), the equipped count and what the hovered-item lookup below needs; site
// B's hook only runs the load (it carries no kind), and stays in the table so the two sets keep one shape:
//   - `durability_numbers` (TOTK_DURABILITY_NUMBERS, the QOL row): the two read hooks only;
//   - `m1_wear` (TOTK_M1_WEAR=1, hidden research switch): the same hooks plus the wear site main+0x1B73A14 (the game's
//     `msub w8, w10, w9, w8`), whose calls are logged to find the shield-surf drain (M10).
// The native durability cheat patches the same three sites earlier in the table and wins while it is on.
// TOTK_M1_DURABILITY_LOG=1 logs the reads (on change) and the strip geometry (menu_cursor.c).
#include <stdint.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "layout.h"
#include "platform/platform.h"

#if __has_include("patches.h")
#include "patches.h"
#endif

#ifdef RT_PATCH_PAGE

#define HOST_M1_WEAR (RT_PATCH_PAGE + 0xf40)
#define HOST_M1_READ_A (RT_PATCH_PAGE + 0xf30)
#define HOST_M1_READ_B (RT_PATCH_PAGE + 0xf20)

// TOTK_M1_DURABILITY_LOG, read once: the lookup runs at every pad read while the strip is open
static int m1_log(void) {
    static int v = -1;
    if (v < 0) {
        const char *d = cfg_get("TOTK_M1_DURABILITY_LOG");
        v = d && !strcmp(d, "1");
    }
    return v;
}

// ---- the equipped item of each strip kind (w27 of site A: 0 weapon, 3 bow, 4 shield): its actor and count as site A
// last saw them, written on the game thread and read by the pad-reading threads, so each field is one atomic word
static struct { uint64_t item; uint32_t count; } m1_equipped[8];

// ---- the remaining uses of the item the strip's cursor is on (ui/menu.cpp m1_durability_draw)
//
// GameData keeps each kind's pouch as one struct array (hash 0x4290322e) under the kind's pouch struct, whose int field
// 0x90b81999 is the equipped item's index into it; every element carries the item's remaining uses in field 0x0355c603.
// Site A is where the game copies the equipped actor's count into that field: it looks the equipped index up with
// 0x9300a8 (x0 GameData + 0x128, x1 the int out, x2 the pouch struct handle in x24, w3 the field hash) into [x29 - 4],
// takes the element with 0x942fe8 (x0 GameData, x1 the element handle out, x2 the pouch handle, w3 the array hash, w4
// the index; false past either end) and writes it with 0x80eb0c. The game's pouch
// sort (1.2.1 main+0x1A744CC) rewrites the array in the order the inventory and the strip show it, so the item `offset`
// slots right of the equipped one on the strip is element equipped + offset. Site A runs only when the game syncs the
// equipped items (on load and when one changes), so it keeps GameData and the pouch handle per kind, and the lookup runs
// at each game pad read (ov_input.c npad_states, m1_durability_guest) instead: the render thread asks for an offset with
// m1_durability_hover, and the next pad read reads the equipped index again with 0x9300a8, then that element with the
// game's own getter 0x882864 (x0 GameData, x1 the int out, x2 the element handle, w3 the field hash), and leaves the
// answer. The index is read live because site A does not run while a kind has nothing equipped: after the equipped
// weapon breaks or is thrown, the index site A last saw is stale. Several threads read the pad; one of them at a time
// does the lookup (m1_lock), and only while the question is unanswered. GameData and the pouch handle sit in the game's
// GameData singleton (site A's x24 comes from main+0x4630020), so they outlive the frame site A ran in.
//
// 1.4.3 has the same code with other addresses and registers (site A main+0x2829F4, site B main+0x282E58): GameData in
// x25, the pouch handle in x20, the strip kind in w28, the equipped index at [x29 - 4] as on 1.2.1; the element getter
// is main+0x282ED8, the struct int getter main+0x283020 (GameData + 0x128 at [sp + 8]) and the int getter
// main+0x19F9D4. The getters were matched by their callers: each version calls them with the same field hashes the
// same number of times (0x0355c603 and 0x90b81999 from the int getter, 0x4290322e from the element getter).
static const struct M1Game {
    uint64_t element, get_int, struct_int;
    int gmd_reg, pouch_reg, kind_reg;
} m1_v121 = {0x942fe8, 0x882864, 0x9300a8, 28, 24, 27},
  m1_v143 = {0x282ed8, 0x19f9d4, 0x283020, 25, 20, 28};
static const struct M1Game *m1_game(void) {
    return rt_game_version == 121 ? &m1_v121 : rt_game_version == 143 ? &m1_v143 : 0;
}
#define M1_GD_STRUCT_OFF 0x128    // the struct int getter takes GameData + 0x128 (site A's function keeps it on the stack)
#define M1_GD_SPAN 0xc30          // the GameData bytes the getters read (0x942fe8 reads up to +0xc2c)
#define M1_POUCH_ITEMS 0x4290322eu
#define M1_POUCH_EQUIPPED 0x90b81999u
#define M1_ITEM_LIFE 0x0355c603u
static volatile int32_t m1_ask = -1;                      // (kind << 16) | (offset & 0xffff), -1: none
static volatile uint64_t m1_answer;                       // M1_ANSWERED | (ask << 32) | uses, valid while ask matches
#define M1_ANSWERED (1ull << 63)                          // set in every answer, so kind 0 offset 0 with 0 uses is one
#define M1_NO_USES 0xffffffffu                            // an answer's uses: the slot has none (past an end, no field)
// from site A, each field an atomic word; equip is the equipped index site A last saw, -1 before it ran
static struct { uint64_t gmd, pouch; int32_t equip; } m1_pouch[8] = {[0 ... 7] = {0, 0, -1}};
static PlatMutex m1_lock = PLAT_MUTEX_INIT;               // the pad-reading thread doing the lookup

int m1_durability_hover(int kind, int offset, uint32_t *count) {
    if (kind < 0) {   // the strip closed or slides: stop asking, and drop the answer so a reopening never shows it
        __atomic_store_n(&m1_ask, -1, __ATOMIC_RELAXED);
        __atomic_store_n(&m1_answer, 0, __ATOMIC_RELEASE);
        return 0;
    }
    if (kind >= 8 || offset < -32768 || offset > 32767) return 0;
    int32_t ask = kind << 16 | (offset & 0xffff);
    __atomic_store_n(&m1_ask, ask, __ATOMIC_RELAXED);
    uint64_t a = __atomic_load_n(&m1_answer, __ATOMIC_ACQUIRE);
    if (!(a & M1_ANSWERED) || (int32_t)(a >> 32 & 0x7fffffff) != ask || (uint32_t)a == M1_NO_USES) return 0;
    *count = (uint32_t)a;
    return 1;
}

// The pouch at handle `pouch`: its equipped index now (-1 when nothing is equipped or it cannot be read) in *equip, and
// the remaining uses of element equipped + offset; -1 when nothing is equipped or the index is before the start, -2 past
// the array's end, -3 when the element has no uses field. The calls run on a scratch frame below the guest's sp (the
// 16-byte element handle at +0x100, the ints at +0x140 and +0x144) and every register is put back, so the pad read
// carries on as if nothing ran.
static int64_t m1_pouch_life(Cpu *c, const struct M1Game *g, uint64_t gmd, uint64_t pouch, int32_t offset,
                             int32_t *equip) {
    Cpu keep = *c;
    uint64_t sp = (c->sp - 0x400) & ~15ull, handle = sp + 0x100, out = sp + 0x140, eq = sp + 0x144;
    c->sp = sp;
    memset((void *)(uintptr_t)handle, 0, 0x10);
    *(volatile int32_t *)(uintptr_t)out = 0;
    *(volatile int32_t *)(uintptr_t)eq = -1;
    int64_t life = -1;
    *equip = -1;
    if (rt_call(c, MOD_MAIN_BASE + g->struct_int, 4, gmd + M1_GD_STRUCT_OFF, eq, pouch, (uint64_t)M1_POUCH_EQUIPPED) & 1)
        *equip = *(volatile int32_t *)(uintptr_t)eq;
    int32_t index = *equip < 0 ? -1 : *equip + offset;
    if (index < 0)
        life = -1;   // nothing equipped, or before the array's start
    else if (!(rt_call(c, MOD_MAIN_BASE + g->element, 5, gmd, handle, pouch, (uint64_t)M1_POUCH_ITEMS, (uint64_t)(uint32_t)index) & 1))
        life = -2;   // past the array's end
    else if (!(rt_call(c, MOD_MAIN_BASE + g->get_int, 4, gmd, out, handle, (uint64_t)M1_ITEM_LIFE) & 1))
        life = -3;   // the element has no uses field
    else
        life = *(volatile int32_t *)(uintptr_t)out;
    *c = keep;
    return life;
}

// Once per game pad read, with the reading thread's Cpu: the lookup the render thread asked for, if any.
void m1_durability_guest(Cpu *c) {
    int32_t ask = __atomic_load_n(&m1_ask, __ATOMIC_RELAXED);
    const struct M1Game *g = m1_game();
    if (ask < 0 || !g) return;
    uint64_t done = __atomic_load_n(&m1_answer, __ATOMIC_ACQUIRE);
    if ((done & M1_ANSWERED) && (int32_t)(done >> 32 & 0x7fffffff) == ask) return;   // answered; a new ask or an equip change clears it
    if (!plat_mutex_trylock(&m1_lock)) return;          // another pad read is looking it up
    int kind = ask >> 16;
    int32_t offset = (int16_t)(ask & 0xffff), seen = __atomic_load_n(&m1_pouch[kind].equip, __ATOMIC_ACQUIRE);
    uint64_t gmd = __atomic_load_n(&m1_pouch[kind].gmd, __ATOMIC_RELAXED);
    uint64_t pouch = __atomic_load_n(&m1_pouch[kind].pouch, __ATOMIC_RELAXED);
    if (!gmd || seen < 0 || !mem_guest_readable(gmd, M1_GD_SPAN) || !mem_guest_readable(pouch, 16)) {
        plat_mutex_unlock(&m1_lock);
        return;
    }
    int32_t equip;
    int64_t life = m1_pouch_life(c, g, gmd, pouch, offset, &equip);
    // The equipped item itself: the actor's count from site A is newer than its GameData copy while it is still the
    // item site A saw (same index); otherwise, as after it broke, GameData's answer stands.
    if (offset == 0 && equip >= 0 && equip == seen && __atomic_load_n(&m1_equipped[kind].item, __ATOMIC_ACQUIRE))
        life = __atomic_load_n(&m1_equipped[kind].count, __ATOMIC_RELAXED);
    static int32_t last_ask = -1;
    static int64_t last_life = -99;
    if ((ask != last_ask || life != last_life) && m1_log())
        last_ask = ask, last_life = life,
        rt_log("m1 hover: kind=%d equipped index %d (site A saw %d), offset %d -> uses %lld", kind, equip, seen, offset,
               (long long)life);
    // Only for the question still asked and the item it was counted from: the render thread may have moved on, or site
    // A changed the equipped item (and cleared the answer), during the lookup. A slot without uses is answered too, so
    // the pad reads stop asking the game while the cursor rests on it.
    if (__atomic_load_n(&m1_ask, __ATOMIC_RELAXED) == ask &&
        __atomic_load_n(&m1_pouch[kind].equip, __ATOMIC_ACQUIRE) == seen)
        __atomic_store_n(&m1_answer,
                         M1_ANSWERED | (uint64_t)(uint32_t)ask << 32 | (life >= 0 ? (uint32_t)life : M1_NO_USES),
                         __ATOMIC_RELEASE);
    plat_mutex_unlock(&m1_lock);
}

// The item is x8; the count is +8 and the max +0x18 (the same fields the native durability cheat uses).
static void m1_read_probe(Cpu *c, int site) {
    uint64_t item = c->x[8];
    uint32_t count = 0, max = 0;
    if (item && !(item & 3) && mem_guest_readable(item, 0x20)) {
        count = *(volatile uint32_t *)(uintptr_t)(item + 8);
        max = *(volatile uint32_t *)(uintptr_t)(item + 0x18);   // logged only
    }
    const struct M1Game *g = m1_game();
    int kind = (site == 'A' && g) ? (int)(c->x[g->kind_reg] & 7) : -1;   // only site A carries the strip kind
    int changed = 0;
    if (kind >= 0) {
        changed = m1_equipped[kind].item != item || m1_equipped[kind].count != count;
        __atomic_store_n(&m1_equipped[kind].count, count, __ATOMIC_RELAXED);
        __atomic_store_n(&m1_equipped[kind].item, item, __ATOMIC_RELEASE);
        uint64_t fp = c->x[29] - 4;
        int32_t equip = mem_guest_readable(fp, 4) ? *(volatile int32_t *)(uintptr_t)fp : -1;
        int32_t was = __atomic_load_n(&m1_pouch[kind].equip, __ATOMIC_RELAXED);
        __atomic_store_n(&m1_pouch[kind].gmd, c->x[g->gmd_reg], __ATOMIC_RELAXED);
        __atomic_store_n(&m1_pouch[kind].pouch, c->x[g->pouch_reg], __ATOMIC_RELAXED);
        __atomic_store_n(&m1_pouch[kind].equip, equip, __ATOMIC_RELEASE);
        if (equip != was) {   // the offsets now count from another item: an answer for the old one is wrong
            __atomic_store_n(&m1_answer, 0, __ATOMIC_RELEASE);
            if (m1_log()) rt_log("m1 equip: kind=%d index %d -> %d, uses %u", kind, was, equip, count);
        }
    }
    c->x[1] = count;   // the original ldr w1, [x8, #8]
    if (!m1_log()) return;
    static int logged;
    // Logged when site A's item or count changes (the reads repeat every frame), a few thousand lines at most.
    // Site A's loop keeps the slot kind in w27 (0, 3, 4) and the actor in x20, the component in x23.
    if (changed && logged < 3000)
        logged++, rt_log("m1 read %c: item=%#llx count=%u max=%u; x19=%#llx x20=%#llx x21=%#llx x23=%#llx "
                         "x25=%#llx x26=%#llx x27=%#llx x28=%#llx", site, (unsigned long long)item, count, max,
                         (unsigned long long)c->x[19], (unsigned long long)c->x[20], (unsigned long long)c->x[21],
                         (unsigned long long)c->x[23], (unsigned long long)c->x[25], (unsigned long long)c->x[26],
                         (unsigned long long)c->x[27], (unsigned long long)c->x[28]);
}
static void m1_read_probe_a(Cpu *c) { m1_read_probe(c, 'A'); }
static void m1_read_probe_b(Cpu *c) { m1_read_probe(c, 'B'); }

static void m1_wear_probe(Cpu *c) {
    uint32_t w8 = (uint32_t)c->x[8], w9 = (uint32_t)c->x[9], w10 = (uint32_t)c->x[10];
    uint64_t pre8 = c->x[8];
    uint32_t res = w8 - w10 * w9;   // the original msub w8, w10, w9, w8
    c->x[8] = res;                  // a 32-bit write zeroes the upper half, as the game's msub does
    static int n;
    int k = __atomic_add_fetch(&n, 1, __ATOMIC_RELAXED);
    if (k <= 200 || !(k & (k - 1)))
        rt_log("m1 wear #%d: w8=%u w9=%u w10=%u -> %u; x8=%#llx x19=%#llx x20=%#llx x21=%#llx x22=%#llx x23=%#llx "
               "x24=%#llx x25=%#llx x26=%#llx",
               k, w8, w9, w10, res, (unsigned long long)pre8, (unsigned long long)c->x[19],
               (unsigned long long)c->x[20], (unsigned long long)c->x[21], (unsigned long long)c->x[22],
               (unsigned long long)c->x[23], (unsigned long long)c->x[24], (unsigned long long)c->x[25],
               (unsigned long long)c->x[26]);
}

__attribute__((constructor)) static void m1_wear_register(void) {
    rt_register_host(HOST_M1_WEAR, m1_wear_probe);
    rt_register_host(HOST_M1_READ_A, m1_read_probe_a);
    rt_register_host(HOST_M1_READ_B, m1_read_probe_b);
}

#else

// A build without a patch page has no read hooks: no numbers
int m1_durability_hover(int kind, int offset, uint32_t *count) { (void)kind, (void)offset, (void)count; return 0; }
void m1_durability_guest(Cpu *c) { (void)c; }

#endif
