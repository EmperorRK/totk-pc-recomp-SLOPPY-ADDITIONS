// Checks runtime/full_pouch_flow.c on the game's pick-up event (DmF_SY_Get.bfevfl, unpacked) given on the command line:
// walks the new file from the card for a full pouch for every kind of thing, looks for every position it meets in the
// file's own table, and gives the function cut and damaged files (full_pouch_flow_check.py --sanitize sees a wrong read).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "event_flow.h"
#include "full_pouch_flow.h"

static int failed;
#define CHECK(c, ...) do { if (!(c)) failed++, printf("FAILED " __VA_ARGS__), printf("\n"); } while (0)

static uint8_t *copy(const uint8_t *b, size_t n) {
    uint8_t *p = malloc(n ? n : 1);
    return memcpy(p, b, n);
}

static uint64_t ptr(const EventFlow *f, uint64_t at) {   // a position the game follows: it has to be in the table
    uint64_t v = 0;
    uint32_t relt, count, e[2];
    if (!flow_rd64(f, at, &v)) {
        CHECK(0, "a position at %#llx, outside the file", (unsigned long long)at);
        return 0;
    }
    if (!v) return 0;
    flow_rd(f, 0x18, &relt, 4), flow_rd(f, relt + 0x24, &count, 4);
    for (uint32_t i = 0; i < count; i++) {
        flow_rd(f, relt + 0x28 + 8 * (uint64_t)i, e, 8);
        if (at >= e[0] && !((at - e[0]) % 8) && (at - e[0]) / 8 < 32 && e[1] >> (at - e[0]) / 8 & 1) return v;
    }
    CHECK(0, "the position at %#llx is not in the table", (unsigned long long)at);
    return v;
}

static const char *str(const EventFlow *f, uint64_t at) {
    static char s[4][96];
    static int k;
    uint16_t n = 0;
    k = (k + 1) % 4, s[k][0] = 0;
    if (flow_rd16(f, at, &n) && n < 95 && flow_rd(f, at + 2, s[k], n)) s[k][n] = 0;
    return s[k];
}

static uint16_t u16(const EventFlow *f, uint64_t at) {
    uint16_t v = 0;
    flow_rd16(f, at, &v);
    return v;
}

static void value_names(const EventFlow *f, uint64_t set) {   // every position below a set of values
    if (!set) return;
    uint64_t names = ptr(f, set + 8);
    int n = u16(f, set + 2);
    uint8_t magic[4] = {0};
    flow_rd(f, names, magic, 4);
    CHECK(!memcmp(magic, "DIC ", 4), "a set of values without names");
    for (int i = 0; i <= n; i++) ptr(f, names + 8 + 16 * (uint64_t)i + 8);
    for (int i = 0; i < n; i++) ptr(f, set + 0x10 + 8 * (uint64_t)i);
}

// What the events do from `at` on, as text, until the end; kind: the thing's, room: what "does it fit" answers
static void walk(const EventFlow *f, int at, int kind, int room, char *out, size_t size) {
    uint64_t fc = ptr(f, ptr(f, 0x28)), actors = ptr(f, fc + 0x28), events = ptr(f, fc + 0x30);
    int count = u16(f, fc + 0x16);
    out[0] = 0;
    for (int steps = 0; at != 0xffff; steps++) {
        if (steps == 40 || at >= count) { CHECK(0, "the events do not end"); return; }
        uint64_t e = events + 0x28 * (uint64_t)at;
        uint8_t type = 9;
        const char *what;
        flow_rd(f, e + 8, &type, 1);
        ptr(f, e);
        value_names(f, ptr(f, e + 0x10));
        if (type == 4) ptr(f, e + 0x18), what = str(f, ptr(f, e + 0x20));
        else {
            uint64_t a = actors + 0x38 * (uint64_t)u16(f, e + 0xc);
            CHECK(u16(f, e + 0xe) < u16(f, a + (type == 1 ? 0x32 : 0x30)), "event %d: no such action", at);
            what = str(f, ptr(f, ptr(f, a + (type == 1 ? 0x20 : 0x18)) + 8 * (uint64_t)u16(f, e + 0xe)));
        }
        size_t n = strlen(out);
        snprintf(out + n, size - n, "%s%s", n ? " " : "", what);
        if (type != 1) { at = u16(f, e + 0xa); continue; }
        int want = strstr(what, "Category") ? kind : strstr(what, "CanAdd") ? !room : 0, to = 0xffff;
        for (int i = 0; i < u16(f, e + 0xa); i++) {
            uint64_t c = ptr(f, e + 0x18) + 8 * (uint64_t)i;
            uint32_t v;
            if (flow_rd(f, c, &v, 4) && (int)v == want) to = u16(f, c + 4);
        }
        at = to;
    }
}

#define CARD "OpenGetWindow "
#define END " PostGetWindow EquipWeapon EventQueryCheckOwnActorName"
#define SWAP "EventQueryCheckOwnPouchContentCategory EventOpenTreasureFullSimpleInfo EventChangeTemporarilyToPlayerCamera " \
    "EventOpenTreasureFullShortcutUIByOwnActorName EventCloseTreasureFullShortcutUI EventChangeTemporarilyToPlayerCamera EventQueryCanAddToPorchSelf "

static void file(const char *path) {
    FILE *in = fopen(path, "rb");
    if (!in) { CHECK(0, "%s: cannot be opened", path); return; }
    fseek(in, 0, SEEK_END);
    size_t n = (size_t)ftell(in), m = n;
    rewind(in);
    uint8_t *old = malloc(n), *p;
    CHECK(fread(old, 1, n, in) == n, "%s: cannot be read", path);
    fclose(in);
    const char *why = "";
    char now[2048], was[2048];
    p = copy(old, n);
    int r = full_pouch_flow(&p, &m, &why);
    CHECK(r == 1, "%s: %s", path, why);
    if (r == 1) {
        EventFlow f = {p, m}, g = {old, n};
        uint32_t size = 0;
        flow_rd(&f, 0x1c, &size, 4);
        CHECK(size == m, "the file's own size");
        for (int kind = 0; kind <= 10; kind++) {
            int gear = kind == 0 || kind == 1 || kind == 3;
            walk(&f, 12, kind, 1, now, sizeof now);
            if (gear) CHECK(!strcmp(now, CARD SWAP "EventTriggerAttentionOffClientAll EventTriggerAddOwnToPouch WaitCloseGetWindow" END), "kind %d, swapped: %s", kind, now);
            walk(&f, 12, kind, 0, now, sizeof now);
            if (gear) CHECK(!strcmp(now, CARD SWAP "EventCloseGetUI EventTriggerReserveNotPushToPouchProcess" END), "kind %d, nothing let go: %s", kind, now);
            else CHECK(!strcmp(now, CARD "EventQueryCheckOwnPouchContentCategory EventTriggerReserveNotPushToPouchProcess WaitCloseGetWindow" END), "kind %d: %s", kind, now);
        }
        for (int at = 0; at < 20; at++)   // everything else as before
            if (at != 12 && at != 11 && at != 3 && at != 6 && at != 7 && at != 9) {
                walk(&f, at, 0, 1, now, sizeof now), walk(&g, at, 0, 1, was, sizeof was);
                CHECK(!strcmp(now, was), "event %d: %s, was %s", at, now, was);
            }
        walk(&f, 3, 0, 1, now, sizeof now), walk(&g, 3, 0, 1, was, sizeof was);
        CHECK(!strcmp(now, was), "a thing that fits: %s, was %s", now, was);
        uint8_t *again = copy(p, m);
        size_t k = m;
        CHECK(!full_pouch_flow(&again, &k, &why) && k == m && !memcmp(again, p, m), "a second pass changes the file");
        free(again);
        printf("%s: %zu -> %zu bytes\n", path, n, m);
    }
    free(p);
    int refused = 0, damaged = 0;
    for (size_t cut = 0; cut < n; cut += 7, damaged++) {
        size_t k = cut;
        p = copy(old, cut);
        refused += !full_pouch_flow(&p, &k, &why);
        free(p);
    }
    CHECK(refused == damaged, "%d of %d cut files refused", refused, damaged);
    srand(1);
    for (int i = 0; i < 20000; i++) {   // refused or taken, it stays inside the file
        size_t k = n;
        p = copy(old, n);
        for (int c = 0; c < 3; c++) p[(size_t)rand() % n] = (uint8_t)rand();
        full_pouch_flow(&p, &k, &why);
        free(p);
    }
    free(old);
}

int main(int argc, char **argv) {
    for (int i = 1; i < argc; i++) file(argv[i]);
    printf(failed ? "%d FAILED\n" : "passed\n", failed);
    return failed != 0;
}
