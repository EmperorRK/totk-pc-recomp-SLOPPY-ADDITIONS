// runtime/ov_ability.c: which targets are dropped. The game's memory is an array of which the test says what is readable.
#include "services_check.h"
#define RT_PATCH_PAGE 0x5000000ull
static GuestFn entry;
static uint64_t entry_at;
#define rt_register_host fake_register
void fake_register(uint64_t at, GuestFn fn) { entry_at = at; entry = fn; }
#include MODULE

enum { FULL = 0x3000 };
static _Alignas(16) uint8_t memory[FULL];
static uint8_t closed[FULL];                     // bytes that cannot be read
#define AT(p) ((uint64_t)(uintptr_t)(p))
int mem_guest_readable(uint64_t a, uint64_t n) {
    if (a - AT(memory) >= FULL || n > FULL - (a - AT(memory))) return 0;
    for (uint64_t i = 0; i < n; i++) if (closed[a - AT(memory) + i]) return 0;
    return 1;
}
static RtLoaded modules[2];
int ldr_count(void) { return 2; }
const RtLoaded *ldr_module(int i) { return &modules[i]; }

enum { REFERENCE = 0x100, TARGET = 0x200, LINKED = 0x600, PART = 0x800, COUNTED_ = 0xa00 };
#define P64(at, v) (*(uint64_t *)(memory + (at)) = (v))
#define P32(at, v) (*(uint32_t *)(memory + (at)) = (v))
static void good(void) {
    memset(memory, 0, sizeof memory);
    memset(closed, 0, sizeof closed);
    memset(modules, 0, sizeof modules);
    P64(REFERENCE, AT(memory + TARGET));
    P32(TARGET + 0x10, 1234);
    P64(TARGET + 0x1a8, AT(memory + LINKED));
    P64(TARGET + 0x228, AT(memory + PART));
    P64(LINKED + 0x40, AT(memory + TARGET));
    P32(LINKED + 0x48, 1234);
    P64(PART + 0xb0, AT(memory + COUNTED_));
    log_text[0] = 0;
    unlinked = 0;
}
static uint64_t answer(uint64_t reference) {
    static Cpu c, before;
    for (int i = 0; i < 31; i++) c.x[i] = 0xabc000 + (uint64_t)i;
    c.x[8] = reference;
    before = c;
    entry(&c);
    before.x[9] = c.x[9];
    CHECK(!memcmp(&c, &before, sizeof c), "only x9 changes");
    return c.x[9];
}
static int stays(void) { return answer(AT(memory + REFERENCE)) == AT(memory + TARGET); }
static int dropped_for(const char *why) { log_text[0] = 0; dropped = 0; const uint64_t a = answer(AT(memory + REFERENCE)); return !a && log_has(why); }
static void module_over(int from, int code, int all) { modules[1] = (RtLoaded){.base = AT(memory + from), .size = (uint64_t)all, .data_off = (uint64_t)code}; }

int main(void) {
    SAME(entry_at, 0x5000f60);
    good();
    CHECK(stays() && log_has("are checked"), "a good one");
    CHECK(stays() && !log_text[0], "told once");
    for (int i = 0; i < 4; i++) {
        const uint64_t odd = (uint64_t[]){0, 1, 0xffffffffffffffffull, 0x7001}[i];
        P64(REFERENCE, odd);
        CHECK(answer(AT(memory + REFERENCE)) == odd && !log_text[0], "%#llx comes back", (unsigned long long)odd);
    }
    CHECK(!answer(0) && log_has("the reference"), "no reference");
    CHECK(!answer(AT(memory + REFERENCE + 2)) && log_has("the reference"), "between two words");
    CHECK(!answer(AT(memory + FULL)) && log_has("the reference"), "outside");
    good();
    closed[REFERENCE + 7] = 1;
    CHECK(dropped_for("the reference"), "half of a reference");
    good();
    P64(REFERENCE, AT(memory + TARGET + 2));
    CHECK(dropped_for("the target"), "between two words");
    P64(REFERENCE, 0xffff0000fffffff0ull);
    CHECK(dropped_for("the target"), "nonsense");
    good();
    closed[TARGET + 0x22f] = 1;
    CHECK(dropped_for("the target"), "its last byte");
    closed[TARGET + 0x22f] = 0, closed[TARGET + 0x230] = 1;
    CHECK(stays(), "behind its last byte");

    for (int state = 0; state < 20; state++)     // in five states the game leaves the link record alone
        for (int fault = 0; fault < 4; fault++) {
            good();
            P32(TARGET + 0x24, (uint32_t)(state == 19 ? -1 : state));
            if (fault == 0) P64(TARGET + 0x1a8, 0xffffffffffffffffull);
            if (fault == 1) closed[LINKED + 0x57] = 1;
            if (fault == 2) closed[LINKED + 0x40] = 1;
            if (fault == 3) module_over(LINKED, 0x54, 0x1000);
            if (state >= 7 && state <= 11) CHECK(stays(), "state %d, fault %d", state, fault);
            else CHECK(dropped_for("its link record"), "state %d, fault %d", state, fault);
        }
    good();
    closed[LINKED + 0x3f] = closed[LINKED + 0x58] = 1;
    CHECK(stays(), "around the link record");
    module_over(LINKED, 0x50, 0x1000);
    CHECK(stays(), "in a module's data");
    module_over(LINKED, 0x1000, 0x50);
    CHECK(stays(), "behind a module");
    good();
    P64(TARGET + 0x1a8, 0);
    CHECK(stays() && log_has("without a link record of its own; "), "no link record: the game takes it");

    good();
    P64(TARGET + 0x228, 0);
    CHECK(stays(), "no component");
    P64(TARGET + 0x228, 0x10);
    CHECK(dropped_for("its component"), "a small number");
    good();
    closed[PART + 0xb7] = 1;
    CHECK(dropped_for("its component"), "half of it");
    good();
    P64(PART + 0xb0, 0);
    CHECK(stays(), "nothing counted");
    P64(PART + 0xb0, 0x10);
    CHECK(dropped_for("its count"), "a small number");
    good();
    module_over(COUNTED_, 0x91, 0x1000);
    CHECK(dropped_for("its count"), "in a module's constants");
    module_over(COUNTED_, 0x90, 0x1000);
    CHECK(stays(), "in a module's data");

    good();
    P32(LINKED + 0x48, 9);
    CHECK(stays() && log_has("without a link"), "another id");
    good();
    P64(LINKED + 0x40, 9);
    CHECK(stays() && log_has("without a link"), "of another");
    int lines = 0;
    P64(REFERENCE, 0x10);
    dropped = 0;
    for (int i = 0; i < 1000; i++) {
        answer(AT(memory + REFERENCE));
        lines += log_has("target dropped");
    }
    CHECK(lines == 25, "%d lines for 1000", lines);
    DONE("ability_target");
}
