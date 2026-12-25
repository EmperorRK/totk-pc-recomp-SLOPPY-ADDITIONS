// runtime/dream_home.c as a library for tests/dream_home_diff.py: the functions the patch sites call, on a controller in
// host memory. What they ask of the game is answered from the controller itself, as the test's patches make the game's
// own code do: a link is valid when its id is odd, and a room is in an area when the area's byte at its index is odd.
#include <stdarg.h>
#include <stdio.h>

#define RT_PATCH_PAGE 0x700472b000ull
#include "dream_home.c"

#ifdef _WIN32
#define EXPORT __declspec(dllexport)
#else
#define EXPORT
#endif

const int rt_game_version = GAME_VERSION;
void rt_log(const char *fmt, ...) { (void)fmt; }
void rt_register_host(uint64_t addr, GuestFn fn) { (void)addr, (void)fn; }
int cfg_bool(const char *name) { (void)name; return 0; }
int rt_patch_set(const char *name) { (void)name; return -1; }
int rt_patch_enabled(int set) { (void)set; return 0; }
void rt_patch_switch(int set, int on) { (void)set, (void)on; }
int zs_rewrite(const char *what, const void *in, size_t n, const void *zsdic, size_t zsdic_n, void **out, size_t *out_n,
               int (*patch)(uint8_t **, size_t *, void *), void *ctx) {
    (void)what, (void)in, (void)n, (void)zsdic, (void)zsdic_n, (void)out, (void)out_n, (void)patch, (void)ctx;
    return 0;
}
static uint64_t removed[HOUSE_ROOMS];
static int nremoved;
uint64_t rt_call(Cpu *c, uint64_t fn, int n, ...) {
    uint64_t a[3] = {0};
    va_list v;
    va_start(v, n);
    for (int i = 0; i < n; i++) a[i] = va_arg(v, uint64_t);
    va_end(v);
    for (int i = 0; i < 19; i++) c->x[i] = 0xdead0000u + (uint64_t)i;   // a call may leave anything in these
    if (fn == game.link_valid) return LD32(a[0] + LINK_ID) & 1;
    if (fn == game.in_area) return LD8(a[1] + a[2]) & 1;
    if (fn == game.remove) return removed[nremoved++] = a[1], ST8(room(a[0], (unsigned)a[1]), 0), 0;
    abort();
}

#define X(at, fn) {#fn, host_##fn},
static const struct { const char *name; void (*fn)(Cpu *); } hosts[] = {HOSTS(X)};
#undef X

// Runs a site's function on x0..x30 and sp, 0 when there is none of that name
EXPORT int host_run(const char *name, uint64_t *regs) {
    static Cpu c;
    for (size_t i = 0; i < sizeof hosts / sizeof *hosts; i++) {
        if (strcmp(hosts[i].name, name)) continue;
        memcpy(c.x, regs, 32 * 8);
        hosts[i].fn(&c);
        memcpy(regs, c.x, 32 * 8);
        return 1;
    }
    return 0;
}

#define CHECK(x) do { if (!(x)) return snprintf(why, sizeof why, "line %d: %s", __LINE__, #x), why; } while (0)

// The larger house by itself: NULL when all is well. ctrl has CONTROLLER_SIZE bytes.
EXPORT const char *host_check(uint8_t *mem) {
    static char why[200];
    static Cpu c;
    uint64_t ctrl = (uint64_t)(uintptr_t)mem;
    memset(mem, 0, 0x12b8);
    memset(mem + 0x12b8, 0xa5, CONTROLLER_SIZE - 0x12b8);
    for (unsigned i = 0; i < HOUSE_BASE; i++) ST32(room(ctrl, i) + R_TYPE, 0x12);   // as the constructor leaves one
    c.x[19] = c.x[20] = ctrl;
    host_init(&c);
    unsigned n = 0;
    EACH_ROOM(i) {
        CHECK(saved_of(i) == n && slot_of(n) == i);
        CHECK(!memcmp((void *)(uintptr_t)room(ctrl, i), (void *)(uintptr_t)room(ctrl, 0), STRIDE));
        n++;
    }
    CHECK(n == HOUSE_ROOMS && slot_of(HOUSE_ROOMS) == ~0u && saved_of(HOUSE_BASE) == ~0u && saved_of(SLOT_END) == ~0u);
    // both lists: every node once, inside the object, none over another
    static const struct { uint64_t list; uint32_t cap, node; } lists[] = {{CONNECTIONS, HOUSE_LINKS, LINK_NODE},
                                                                          {PURCHASES, HOUSE_ROOMS, PURCHASE_NODE}};
    for (int k = 0; k < 2; k++) {
        uint64_t l = ctrl + lists[k].list, at = LD64(l + 16);
        CHECK(LD32(l) == 0 && LD32(l + 4) == lists[k].cap && at == LD64(l + 24));
        CHECK(LD64(l + 8) >= room(ctrl, SLOT_END) && LD64(l + 8) + 8 * lists[k].cap <= at);
        for (n = 0; at; n++, at = LD64(at)) CHECK(at == LD64(l + 24) + n * lists[k].node && at + lists[k].node <= ctrl + CONTROLLER_SIZE);
        CHECK(n == lists[k].cap);
    }
    // the loops: every room once, in order, and out
#define LOOP(body, index, last)                                                                                        \
    do {                                                                                                               \
        n = 0;                                                                                                         \
        for (int turns = 0;; turns++) {                                                                                \
            CHECK(turns < 200 && slot_of(n) == (index));                                                               \
            n++;                                                                                                       \
            body;                                                                                                      \
            if (last) break;                                                                                           \
        }                                                                                                              \
        CHECK(n == HOUSE_ROOMS);                                                                                       \
    } while (0)
#define PLAIN(r) memset(&c, 0, sizeof c); LOOP((c.x[r]++, host_next##r(&c)), c.x[r], c.x[r] == HOUSE_BASE)
    PLAIN(20); PLAIN(21); PLAIN(22); PLAIN(23); PLAIN(24);
#define TWICE(r) memset(&c, 0, sizeof c); LOOP((c.x[8] = c.x[r] + 1, host_next8_##r(&c)), c.x[r], c.x[8] == HOUSE_BASE)
    TWICE(20); TWICE(21); TWICE(22); TWICE(24);
#define OFFSET(o, i, fn)                                                                                               \
    memset(&c, 0, sizeof c);                                                                                           \
    LOOP((c.x[o] += STRIDE, c.x[i]++, fn(&c)), c.x[i] * STRIDE == c.x[o] ? c.x[i] : ~0u, c.x[o] == HOUSE_BASE * STRIDE)
    OFFSET(23, 21, host_off23_21); OFFSET(25, 20, host_off25_20); OFFSET(26, 20, host_off26_20);
#define BYTES(r) memset(&c, 0, sizeof c); LOOP((c.x[r] += STRIDE, host_off##r(&c)), c.x[r] / STRIDE, c.x[r] == HOUSE_BASE * STRIDE)
    BYTES(22); BYTES(26); BYTES(28);
    memset(&c, 0, sizeof c), c.x[22] = room(ctrl, 0);
    LOOP((c.x[22] += STRIDE, c.x[21]++, host_pointer22(&c)), c.x[22] == room(ctrl, (unsigned)c.x[21]) ? c.x[21] : ~0u,
         c.x[21] == HOUSE_BASE);
#define STEPS(r)                                                                                                       \
    memset(&c, 0, sizeof c), c.x[r] = room(ctrl, 0);                                                                   \
    LOOP((c.x[21]++, host_step##r(&c), c.x[r] += STRIDE), (c.x[r] - ctrl - ROOM) / STRIDE, c.x[21] == HOUSE_ROOMS)
    STEPS(23); STEPS(24); STEPS(25);
    // fill it, count it, find its last picture room, free one and use it again
    float at[12] = {1, 0, 0, 5, 0, 1, 0, 6, 0, 0, 1, 7};
    for (n = 0; n <= HOUSE_ROOMS; n++) {
        c.x[0] = ctrl, c.x[1] = TYPE_PICTURE, c.x[2] = (uint64_t)(uintptr_t)at;
        host_add(&c);
        CHECK((uint32_t)c.x[0] == (n < HOUSE_ROOMS ? n + 1 : ~0u));
    }
    CHECK(count(ctrl) == HOUSE_ROOMS && find_picture(ctrl, 127) == 144 && find_picture(ctrl, 14) == 14);
    ST8(room(ctrl, 77), 0);
    CHECK(count(ctrl) == HOUSE_ROOMS - 1 && find_picture(ctrl, 60) == ~0u);
    c.x[0] = ctrl, c.x[1] = TYPE_PICTURE, c.x[2] = (uint64_t)(uintptr_t)at;
    ST32(ctrl + SERIAL, 0x7ffffffe);
    host_add(&c);
    CHECK(c.x[0] == 0 && find_picture(ctrl, 60) == 77);
    // a connection's rooms at load: saved 60 is slot 77, saved 127 slot 144; none when that room is empty
    // (x19 as the game has it there: dream_home_diff.py checks the instruction)
    c.x[19] = ctrl + (rt_game_version == 143 ? 0 : CONNECTIONS), c.x[8] = 60, c.x[9] = 127, host_link8(&c), host_link9(&c);
    CHECK(c.x[8] == 77 && c.x[9] == 144);
    ST8(room(ctrl, 77), 0), c.x[8] = 60, c.x[9] = 14, host_link8(&c), host_link9(&c);
    CHECK((uint32_t)c.x[8] == ~0u && c.x[9] == 14);
    ST8(room(ctrl, 77), 1);
    ST32(room(ctrl, 144) + R_ORDINAL, 3);   // twice the same: all are counted anew
    c.x[19] = ctrl;
    host_renumber(&c);
    CHECK(find_picture(ctrl, 127) == 144 && find_picture(ctrl, 15) == 32);
    c.x[0] = ctrl, nremoved = 0;
    host_clear(&c);
    CHECK(c.x[0] == ctrl && nremoved == HOUSE_ROOMS - HOUSE_BASE && count(ctrl) == HOUSE_BASE);
    return NULL;
}
