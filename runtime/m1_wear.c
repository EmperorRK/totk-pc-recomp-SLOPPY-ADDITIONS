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
static void m1_item_note(uint64_t item, uint32_t count, uint32_t max) {
    if (!item) return;
    int slot = -1;
    for (int i = 0; i < m1_nitem; i++)
        if (m1_item[i].item == item) { slot = i; break; }
    if (slot < 0) slot = m1_nitem < M1_ITEM_MAX ? m1_nitem++ : 0;
    m1_item[slot].item = item, m1_item[slot].count = count, m1_item[slot].max = max;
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

// The inventory/quick-select read of the durability: `ldr w1, [x8, #8]` at main+0x835F58 and main+0x836440. The item
// is x8; the count is +8 and the max +0x18 (the same fields the native durability cheat uses). Logging the pointer when
// the quick-select opens is what finds the four slots without needing a wear.
static void m1_read_probe(Cpu *c) {
    uint64_t item = c->x[8];
    uint32_t count = 0, max = 0;
    if (item && !(item & 3) && mem_guest_readable(item, 0x20)) {
        count = *(volatile uint32_t *)(uintptr_t)(item + 8);
        max = *(volatile uint32_t *)(uintptr_t)(item + 0x18);
    }
    c->x[1] = count;   // the original ldr w1, [x8, #8]
    m1_item_note(item, count, max);
    static int n;
    int k = __atomic_add_fetch(&n, 1, __ATOMIC_RELAXED);
    if (k <= 400 || !(k & (k - 1)))
        rt_log("m1 read #%d: item=%#llx count=%u max=%u; x19=%#llx x20=%#llx x26=%#llx", k,
               (unsigned long long)item, count, max, (unsigned long long)c->x[19], (unsigned long long)c->x[20],
               (unsigned long long)c->x[26]);
}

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
    rt_register_host(HOST_M1_READ_A, m1_read_probe);
    rt_register_host(HOST_M1_READ_B, m1_read_probe);
}

#endif
