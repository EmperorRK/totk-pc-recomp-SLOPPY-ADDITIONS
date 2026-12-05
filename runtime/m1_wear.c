// M1 durability probe (PLAN-ADDITIONS.md, Phase 3 M1): the wear site main+0x1B73A14 (the game's `msub w8, w10, w9, w8`)
// becomes a call here while the hidden `m1_wear` patch set is on. The probe runs the original msub and logs the
// registers, to find the item pointer and the count/max fields for the quick-select durability numbers. Off by default
// (TOTK_M1_WEAR=1 in a test run); it is research, not a user switch, and goes away with the probe.
#include <stdint.h>

#include "host.h"

#if __has_include("patches.h")
#include "patches.h"
#endif

#ifdef RT_PATCH_PAGE

#define HOST_M1_WEAR (RT_PATCH_PAGE + 0xf40)
#define HOST_M1_READ_A (RT_PATCH_PAGE + 0xf30)
#define HOST_M1_READ_B (RT_PATCH_PAGE + 0xf20)

// ---- the last distinct items the read probes saw, for the quick-select overlay
#define M1_ITEM_MAX 4
static struct { uint64_t item; uint32_t count, max; } m1_item[M1_ITEM_MAX];
static int m1_nitem;
// 1 when the item is new or its count or max changed since it was last noted
static int m1_item_note(uint64_t item, uint32_t count, uint32_t max) {
    if (!item) return 0;
    int slot = -1;
    for (int i = 0; i < m1_nitem; i++)
        if (m1_item[i].item == item) { slot = i; break; }
    if (slot >= 0 && m1_item[slot].count == count && m1_item[slot].max == max) return 0;
    if (slot < 0) slot = m1_nitem < M1_ITEM_MAX ? m1_nitem++ : 0;
    m1_item[slot].item = item, m1_item[slot].count = count, m1_item[slot].max = max;
    return 1;
}
int m1_durability_items(uint64_t *items, uint32_t *counts, uint32_t *maxes, int max) {
    int n = 0;
    for (int i = 0; i < m1_nitem && n < max; i++)
        items[n] = m1_item[i].item, counts[n] = m1_item[i].count, maxes[n] = m1_item[i].max, n++;
    return n;
}
int m1_durability_count(int index, uint32_t *count) {
    if (index < 0 || index >= m1_nitem) return 0;
    *count = m1_item[index].count;
    return 1;
}

// ---- the equipped item of each strip kind (w27 of site A: 0 weapon, 3 bow, 4 shield), read live while the strip scrolls
static struct { uint64_t item; uint32_t count, max; } m1_equipped[8];
static int m1_kind_last = -1;
int m1_durability_kind(void) { return m1_kind_last; }
int m1_durability_equipped(int kind, uint32_t *count) {
    if (kind < 0 || kind >= 8 || !m1_equipped[kind].item) return 0;
    *count = m1_equipped[kind].count;
    return 1;
}

// The inventory/quick-select read of the durability: `ldr w1, [x8, #8]` at main+0x835F58 and main+0x836440. The item
// is x8; the count is +8 and the max +0x18 (the same fields the native durability cheat uses). Logging the pointer when
// the quick-select opens is what finds the four slots without needing a wear.
static void m1_read_probe(Cpu *c, int site) {
    uint64_t item = c->x[8];
    uint32_t count = 0, max = 0;
    if (item && !(item & 3) && mem_guest_readable(item, 0x20)) {
        count = *(volatile uint32_t *)(uintptr_t)(item + 8);
        max = *(volatile uint32_t *)(uintptr_t)(item + 0x18);
    }
    c->x[1] = count;   // the original ldr w1, [x8, #8]
    int changed = m1_item_note(item, count, max);
    int kind = (site == 'A') ? (int)(c->x[27] & 7) : -1;   // only site A carries the strip kind; B's w27 is unrelated
    if (kind < 8) {
        m1_equipped[kind].item = item, m1_equipped[kind].count = count, m1_equipped[kind].max = max;
        m1_kind_last = kind;
    }
    static int n, logged;
    int k = __atomic_add_fetch(&n, 1, __ATOMIC_RELAXED);
    // Logged when the item or its count changes (the reads repeat every frame), a few thousand lines at most.
    // Site A's loop keeps the slot kind in w27 (0, 3, 4) and the actor in x20, the component in x23.
    if ((changed && logged < 3000) || !(k & (k - 1)))
        logged++, rt_log("m1 read #%d %c: item=%#llx count=%u max=%u; x19=%#llx x20=%#llx x21=%#llx x23=%#llx "
                         "x25=%#llx x26=%#llx x27=%#llx x28=%#llx", k, site, (unsigned long long)item, count, max,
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

#endif
