// What loader.c keeps of a loaded module, for itself and for its probe (loader_probe.c). The rest of the runtime uses the ldr_
// functions of host.h.
#pragma once
#include "host.h"
#include "nso.h"

typedef struct {
    uint32_t name;
    uint8_t info, other;     // info: the binding in the upper half, the type in the lower one
    uint16_t section;        // 0: defined elsewhere
    uint64_t value, size;
} ElfSymbol;
enum { ELF_WEAK = 2, ELF_FUNCTION = 2 };

typedef struct {
    uint64_t at;
    uint32_t type, symbol;
    int64_t addend;
} ElfRelocation;
enum { ELF_ABS64 = 257, ELF_GLOB_DAT = 1025, ELF_JUMP_SLOT = 1026, ELF_RELATIVE = 1027 };

// What a symbol a module refers to became
typedef enum { NOT_BOUND, TO_GUEST, TO_OVERRIDE, TO_OBSERVER, TO_NOTHING, TO_STUB } BoundTo;
typedef struct {
    uint64_t address;
    BoundTo to;
} Binding;

typedef struct {
    RtLoaded pub;
    char label[96];                       // its name in logs and crash reports
    NsoSegment segment[NSO_SEGMENTS];     // places and sizes only
    uint32_t init_at;

    const ElfSymbol *symbols;
    uint32_t symbol_count;
    const char *strings;
    const uint32_t *sysv_hash, *gnu_hash; // the module's own tables of names; one of them is enough
    struct { const ElfRelocation *list; uint64_t count; } relocations, jump_slots;
    const uint64_t *relr;                 // packed relative relocations
    uint64_t relr_count, relr_words;      // entries, and the words they relocate

    Binding *bound;                       // two for each symbol: of a call through the PLT (1), and of any other reference (0)
    struct { uint64_t at; uint32_t symbol; } *functions;   // by address
    uint32_t function_count;
    uint64_t plt, plt_end;                // where its PLT stubs are, once one was asked for
} Module;

int loader_modules(Module **modules);
static inline const char *symbol_name(const Module *m, uint32_t i) { return m->strings + m->symbols[i].name; }
uint64_t module_symbol(const Module *m, const char *name);   // a definition in this module, 0 if it has none
