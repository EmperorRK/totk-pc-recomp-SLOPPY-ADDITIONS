// --probe-loader: loads the modules and compares what the loader made of them with what is known of the game's files.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "layout.h"
#include "loader.h"
#include "platform/platform.h"

enum { GAME_MODULES = 3, KINDS = 4 };
static const char *const kind_name[KINDS] = {"RELATIVE", "ABS64", "GLOB_DAT", "JUMP_SLOT"};

typedef struct {
    uint64_t kind[KINDS];             // relocations by type
    uint64_t of_imports, of_own;      // those with a symbol: one from elsewhere, or one of the module itself
    uint32_t imports, weak;           // symbols from elsewhere; the weak ones that nothing defines
    uint32_t from[GAME_MODULES];      // imports by the module that defines them
    uint32_t init_at, constructors;   // DT_INIT and the entries of the init_array
} Facts;

// Counted in the modules of the three versions. 1.1.0 and 1.2.1 have the same subsdk0 and sdk.
#define SUBSDK0_12 {{1623, 12820, 1030, 3924}, 6576, 11198, 667, 4, {9, 0, 654}, 0x30, 45}
#define SDK_12 {{10917, 13976, 1207, 8932}, 16, 24099, 13, 5, {8, 0, 0}, 0x30, 116}
static const Facts known_110[GAME_MODULES] = {
    {{508604, 1412, 32, 639}, 2083, 0, 673, 12, {0, 16, 645}, 0x30, 10668}, SUBSDK0_12, SDK_12};
static const Facts known_121[GAME_MODULES] = {
    {{508816, 1415, 32, 641}, 2088, 0, 675, 12, {0, 16, 647}, 0x30, 10673}, SUBSDK0_12, SDK_12};
static const Facts known_143[GAME_MODULES] = {
    {{499078, 1393, 28, 650}, 2071, 0, 680, 8, {0, 16, 656}, 0x10b4f10, 10717},
    {{3424, 10927, 905, 3817}, 6557, 9092, 663, 0, {9, 0, 654}, 0x20, 45},
    {{15013, 10135, 1079, 7832}, 10, 19036, 8, 0, {8, 0, 0}, 0x400, 83}};
static const char *const known_name[GAME_MODULES] = {"main", "subsdk0", "sdk"};

static int failures;
static void expect(int holds, const char *module, const char *what) {
    if (holds) return;
    failures++;
    printf("  FAIL: %s: %s\n", module, what);
}

// ---------------------------------------------------------------- the modules by themselves

static void count_relocations(Facts *f, const Module *m, const ElfRelocation *list, uint64_t count) {
    for (uint64_t i = 0; i < count; i++) {
        uint32_t type = list[i].type;
        f->kind[type == ELF_RELATIVE ? 0 : type == ELF_ABS64 ? 1 : type == ELF_GLOB_DAT ? 2 : 3]++;
        if (type == ELF_RELATIVE) continue;
        if (m->symbols[list[i].symbol].section) f->of_own++;
        else f->of_imports++;
    }
}

static Facts facts_of(const Module *m, const Module *all) {
    Facts f = {.init_at = m->init_at, .constructors = (uint32_t)(m->pub.init_array_size / 8)};
    count_relocations(&f, m, m->relocations.list, m->relocations.count);
    count_relocations(&f, m, m->jump_slots.list, m->jump_slots.count);
    f.kind[0] += m->relr_words;
    for (uint32_t i = 1; i < m->symbol_count; i++) {
        if (m->symbols[i].section || !*symbol_name(m, i)) continue;
        f.imports++;
        int k = 0;
        while (k < GAME_MODULES && !module_symbol(&all[k], symbol_name(m, i))) k++;
        if (k < GAME_MODULES) f.from[k]++;
        else if (m->symbols[i].info >> 4 == ELF_WEAK) f.weak++;
    }
    return f;
}

static void check_facts(const Module *m, const Module *all, const Facts *k) {
    const char *name = m->pub.name;
    Facts f = facts_of(m, all);
    printf("  %-8s base %#llx image %#llx, relocations", name, (unsigned long long)m->pub.base, (unsigned long long)m->pub.size);
    for (int i = 0; i < KINDS; i++) printf(" %s %llu", kind_name[i], (unsigned long long)f.kind[i]);
    printf(" (of imports %llu, of own symbols %llu)\n", (unsigned long long)f.of_imports, (unsigned long long)f.of_own);
    printf("  %-8s imports %u:", "", f.imports);
    for (int i = 0; i < GAME_MODULES; i++) if (f.from[i]) printf(" %s %u", all[i].pub.name, f.from[i]);
    printf(", weak without a definition %u; DT_INIT +%#x, %u constructors\n", f.weak, f.init_at, f.constructors);
    expect(!memcmp(f.kind, k->kind, sizeof f.kind) && f.of_imports == k->of_imports && f.of_own == k->of_own, name,
           "other relocations than known");
    expect(f.imports == k->imports && f.weak == k->weak && !memcmp(f.from, k->from, sizeof f.from), name,
           "other imports than known");
    expect(f.init_at == k->init_at && f.constructors == k->constructors, name, "other constructors than known");

    const RtLoaded *p = &m->pub;
    uint64_t array = p->init_array - p->base;
    expect(p->init && p->init - p->base < p->text_end, name, "DT_INIT is not in the code");
    expect(array >= m->segment[NSO_RODATA].at && array + p->init_array_size <= p->size, name, "the init_array is not in the data");
    expect(p->ctor_flag != 0, name, "the constructor flag was not found");
}

// Code and constants are as in the file, and nothing can write to them
static void check_constants(const Module *m, const char *folder) {
    Nso nso;
    size_t length;
    uint8_t *file = ldr_read_verified(folder, m->pub.name, &length);
    const char *wrong = nso_open(&nso, file, length);
    int same = !wrong;
    for (int i = NSO_TEXT; same && i <= NSO_RODATA; i++) {
        const NsoSegment *s = &nso.segment[i];
        uint8_t *copy = malloc(s->size + 1);
        if (!copy) rt_fatal("probe-loader: out of memory");
        same = !nso_unpack(s, copy) && !memcmp(copy, (const void *)(uintptr_t)(m->pub.base + s->at), s->size);
        free(copy);
    }
    free(file);
    uint64_t data = m->pub.base + m->pub.data_off, end = 0;
    int sealed = plat_mem_state(m->pub.base, data, &end) == PLAT_PROT_READ && end == data;
    printf("  %-8s code and constants %s the file, %s\n", m->pub.name, same ? "equal" : "DIFFER FROM", sealed ? "read-only" : "WRITABLE");
    expect(same, m->pub.name, "code or constants differ from the file");
    expect(sealed, m->pub.name, "code or constants can be written");
}

// ---------------------------------------------------------------- their links

#define PROBE_NAME "_ZN2nn2os13GetSystemTickEv"
enum { KEPT_VALUE = 0x1919 };
static const uint64_t probe_answer = 0x5eed0123456789ab;
static int32_t probe_calls;
static void probe_override(Cpu *c) {
    plat_inc32(&probe_calls);
    c->x[0] = probe_answer;
}

// The linked overrides (0) or observers (1) that a reference of a module was bound to. One that none was bound to is printed:
// its name has a typing mistake, or this version of the game has no such import.
static void check_table(int observers, const Module *all, int count) {
    const char *what = observers ? "observer" : "override";
    int linked = hostfn_table_size(observers), used = 0;
    for (int i = 0; i < linked; i++) {
        const char *name = hostfn_table_name(observers, i);
        int found = 0;
        for (const Module *m = all; m < all + count && !found; m++)
            for (uint32_t s = 1; s < m->symbol_count && !found; s++)
                found = (m->bound[2 * s].to == TO_OVERRIDE + observers || m->bound[2 * s + 1].to == TO_OVERRIDE + observers) &&
                        !strcmp(symbol_name(m, s), name);
        used += found;
        if (!found) printf("  %s %s: no module refers to it\n", what, name);
    }
    printf("%ss: %d linked, %d in use\n", what, linked, used);
}

static uint64_t slot_of(const Module *m, const char *name) {
    uint64_t slot = 0;
    for (uint64_t i = 0; i < m->jump_slots.count; i++) {
        const ElfRelocation *r = &m->jump_slots.list[i];
        if (strcmp(symbol_name(m, r->symbol), name)) continue;
        expect(!slot, m->pub.name, "two slots for one import");
        slot = m->pub.base + r->at;
    }
    return slot;
}

// A call of the import must reach our function by both ways there are: the pointer in the slot, and the stub that reads it
static void check_call(const Module *main) {
    char text[160];
    uint64_t slot = slot_of(main, PROBE_NAME), stub = ldr_plt_stub("main", PROBE_NAME);
    uint64_t target = slot ? *(const uint64_t *)(uintptr_t)slot : 0;
    const char *host = hostfn_name(target);
    printf("test import %s: slot %s", PROBE_NAME, ldr_describe(slot, text, sizeof text));
    printf(", stub %s\n", ldr_describe(stub, text, sizeof text));
    expect(host && !strcmp(host, PROBE_NAME), "main", "the slot does not hold the host function");
    expect(stub != 0, "main", "the import has no PLT stub");
    if (!host || !stub) return;

    enum { STACK = 0x10000 };
    hostfn_seal();
    Cpu *c = plat_aligned_alloc(sizeof *c, 64);
    uint8_t *stack = mem_kernel_alloc(STACK, 16);
    if (!c || !stack) rt_fatal("probe-loader: out of memory");
    memset(c, 0, sizeof *c);
    rt_fpcr_threshold(c);
    c->excl_addr = ~0ull;
    c->sp = (uint64_t)(uintptr_t)stack + STACK;
    c->x[19] = KEPT_VALUE;
    const uint64_t way[2] = {target, stub};
    for (int i = 0; i < 2; i++) {
        uint64_t answer = rt_call(c, way[i], 0);
        expect(answer == probe_answer && probe_calls == i + 1, i ? "the stub" : "the slot", "a call did not reach the host function");
        expect(c->x[30] == 0 && c->pc == 0 && c->x[19] == KEPT_VALUE, i ? "the stub" : "the slot", "the call changed x19, x30 or pc");
    }
    printf("test import: called %d times\n", probe_calls);
    mem_kernel_free(stack, STACK);
    plat_aligned_free(c);
}

int probe_loader(void) {
    const char *folder = rt_config()->exefs;
    const Facts *known = RT_V143 ? known_143 : RT_V110 ? known_110 : known_121;
    hostfn_add_override(PROBE_NAME, probe_override);
    ldr_load(folder);
    Module *all;
    int count = loader_modules(&all);
    printf("modules of %s:\n", folder);
    int ours = count - ldr_plugin_count() == GAME_MODULES;   // the plugins of mods come after them
    expect(ours, "loader", "not three modules of the game");
    for (int i = 0; i < GAME_MODULES && ours; i++) {
        expect(!strcmp(all[i].pub.name, known_name[i]), all[i].pub.name, "another module was expected here");
        check_facts(&all[i], all, &known[i]);
        check_constants(&all[i], folder);
        for (uint32_t s = 2; s < 2 * all[i].symbol_count; s++)
            if (all[i].bound[s].to == TO_STUB) expect(0, symbol_name(&all[i], s / 2), "nothing defines this import");
    }
    check_table(0, all, count);
    check_table(1, all, count);
    if (count) check_call(&all[0]);
    printf("probe-loader: %s (%d failures)\n", failures ? "FAILED" : "passed", failures);
    return failures != 0;
}
