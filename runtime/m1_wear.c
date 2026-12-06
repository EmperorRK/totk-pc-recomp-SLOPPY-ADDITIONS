// Durability numbers (M1, PLAN-ADDITIONS.md Phase 3) and the wear probe behind them.
//
// The quick-select reads an item's remaining uses with `ldr w1, [x8, #8]` at main+0x835F58 (site A) and main+0x836440
// (site B), 1.2.1. Both patch sets below turn those loads into calls here (page+0xf30 / page+0xf20), which run the load
// and remember the item per strip kind (site A's w27: 0 weapon, 3 bow, 4 shield) for the overlay
// (ui/menu.cpp m1_durability_draw):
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

#if __has_include("patches.h")
#include "patches.h"
#endif

#ifdef RT_PATCH_PAGE

#define HOST_M1_WEAR (RT_PATCH_PAGE + 0xf40)
#define HOST_M1_READ_A (RT_PATCH_PAGE + 0xf30)
#define HOST_M1_READ_B (RT_PATCH_PAGE + 0xf20)

// TOTK_M1_DURABILITY_LOG, read once: the read hooks run every frame the strip or the inventory is open
static int m1_log(void) {
    static int v = -1;
    if (v < 0) {
        const char *d = cfg_get("TOTK_M1_DURABILITY_LOG");
        v = d && !strcmp(d, "1");
    }
    return v;
}

// ---- the equipped item of each strip kind (w27 of site A: 0 weapon, 3 bow, 4 shield), read live while the strip scrolls
static struct { uint64_t item; uint32_t count, max; } m1_equipped[8];
int m1_durability_equipped(int kind, uint32_t *count) {
    if (kind < 0 || kind >= 8 || !m1_equipped[kind].item) return 0;
    *count = m1_equipped[kind].count;
    return 1;
}

// ---- the remaining uses of the item the strip's cursor is on (ui/menu.cpp m1_durability_draw)
//
// GameData keeps each kind's pouch as one struct array (hash 0x4290322e) under the kind's pouch struct, whose int field
// 0x90b81999 is the equipped item's index into it; every element carries the item's remaining uses in field 0x0355c603.
// Site A is where the game copies the equipped actor's count into that field: it looks the equipped index up with
// 0x9300a8 into [x29 - 4], takes the element with 0x942fe8 (x0 GameData, x1 the element handle out, x2 the pouch struct
// handle in x24, w3 the array hash, w4 the index; false past either end) and writes it with 0x80eb0c. The game's pouch
// sort (1.2.1 main+0x1A744CC) rewrites the array in the order the inventory and the strip show it, so the item `offset`
// slots right of the equipped one on the strip is element equipped + offset. Site A runs only when the game syncs the
// equipped items (on load and when one changes), so it keeps GameData, the pouch handle and the equipped index per kind,
// and the lookup runs at each game pad read (ov_input.c npad_states, m1_durability_guest) instead: the render thread
// asks for an offset with m1_durability_hover, and the next pad read reads that element with the game's own getter
// 0x882864 (x0 GameData, x1 the int out, x2 the element handle, w3 the field hash) and leaves the answer.
#define M1_GD_ELEMENT 0x942fe8
#define M1_GD_GET_INT 0x882864
#define M1_POUCH_ITEMS 0x4290322eu
#define M1_ITEM_LIFE 0x0355c603u
static volatile int32_t m1_ask = -1;                      // (kind << 16) | (offset & 0xffff), -1: none
static volatile uint64_t m1_answer;                       // (ask << 32) | uses, valid while ask matches; 0: none
static struct { uint64_t gmd, pouch; int32_t equip; } m1_pouch[8];   // from site A; guest threads only

int m1_durability_hover(int kind, int offset, uint32_t *count) {
    if (kind < 0) {   // the strip closed: stop asking
        __atomic_store_n(&m1_ask, -1, __ATOMIC_RELAXED);
        return 0;
    }
    if (kind >= 8 || offset < -32768 || offset > 32767) return 0;
    int32_t ask = kind << 16 | (offset & 0xffff);
    __atomic_store_n(&m1_ask, ask, __ATOMIC_RELAXED);
    uint64_t a = __atomic_load_n(&m1_answer, __ATOMIC_ACQUIRE);
    if (!a || (int32_t)(a >> 32) != ask) return 0;
    *count = (uint32_t)a;
    return 1;
}

// Element `index` of the pouch at handle `pouch`: its remaining uses; -1 or -2 when the index is past either end, -3
// when the element has no uses field. The calls
// run on a scratch frame below the guest's sp and every register is put back, so site A carries on as if nothing ran.
static int64_t m1_pouch_life(Cpu *c, uint64_t gmd, uint64_t pouch, int32_t index) {
    if (index < 0) return -1;
    Cpu keep = *c;
    uint64_t sp = (c->sp - 0x400) & ~15ull, handle = sp + 0x100, out = sp + 0x120;
    c->sp = sp;
    memset((void *)(uintptr_t)handle, 0, 0x30);
    int64_t life = -1;
    if (!(rt_call(c, MOD_MAIN_BASE + M1_GD_ELEMENT, 5, gmd, handle, pouch, (uint64_t)M1_POUCH_ITEMS, (uint64_t)(uint32_t)index) & 1))
        life = -2;   // past the array's end
    else if (!(rt_call(c, MOD_MAIN_BASE + M1_GD_GET_INT, 4, gmd, out, handle, (uint64_t)M1_ITEM_LIFE) & 1))
        life = -3;   // the element has no uses field
    else
        life = *(volatile int32_t *)(uintptr_t)out;
    *c = keep;
    return life;
}

// Once per game pad read, with the reading thread's Cpu: the lookup the render thread asked for, if any.
void m1_durability_guest(Cpu *c) {
    int32_t ask = __atomic_load_n(&m1_ask, __ATOMIC_RELAXED);
    if (ask < 0 || rt_game_version != 121) return;
    int kind = ask >> 16;
    int32_t offset = (int16_t)(ask & 0xffff), equip = m1_pouch[kind].equip;
    uint64_t gmd = m1_pouch[kind].gmd, pouch = m1_pouch[kind].pouch;
    if (!gmd || equip < 0 || !mem_guest_readable(pouch, 16)) return;
    int64_t life = m1_pouch_life(c, gmd, pouch, equip + offset);
    static int32_t last_ask = -1;
    static int64_t last_life = -99;
    if ((ask != last_ask || life != last_life) && m1_log())
        last_ask = ask, last_life = life,
        rt_log("m1 hover: kind=%d equipped index %d, offset %d -> index %d uses %lld", kind, equip, offset,
               equip + offset, (long long)life);
    __atomic_store_n(&m1_answer, life >= 0 ? (uint64_t)(uint32_t)ask << 32 | (uint32_t)life : 0, __ATOMIC_RELEASE);
}

// The item is x8; the count is +8 and the max +0x18 (the same fields the native durability cheat uses).
static void m1_read_probe(Cpu *c, int site) {
    uint64_t item = c->x[8];
    uint32_t count = 0, max = 0;
    if (item && !(item & 3) && mem_guest_readable(item, 0x20)) {
        count = *(volatile uint32_t *)(uintptr_t)(item + 8);
        max = *(volatile uint32_t *)(uintptr_t)(item + 0x18);
    }
    int kind = (site == 'A') ? (int)(c->x[27] & 7) : -1;   // only site A carries the strip kind; B's w27 is unrelated
    int changed = 0;
    if (kind >= 0) {
        changed = m1_equipped[kind].item != item || m1_equipped[kind].count != count;
        m1_equipped[kind].item = item, m1_equipped[kind].count = count, m1_equipped[kind].max = max;
        uint64_t fp = c->x[29] - 4;
        int32_t equip = mem_guest_readable(fp, 4) ? *(volatile int32_t *)(uintptr_t)fp : -1;
        if (equip != m1_pouch[kind].equip && m1_log())
            rt_log("m1 equip: kind=%d index %d -> %d, uses %u", kind, m1_pouch[kind].equip, equip, count);
        m1_pouch[kind].gmd = c->x[28], m1_pouch[kind].pouch = c->x[24], m1_pouch[kind].equip = equip;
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
int m1_durability_equipped(int kind, uint32_t *count) { (void)kind, (void)count; return 0; }
int m1_durability_hover(int kind, int offset, uint32_t *count) { (void)kind, (void)offset, (void)count; return 0; }
void m1_durability_guest(Cpu *c) { (void)c; }

#endif
