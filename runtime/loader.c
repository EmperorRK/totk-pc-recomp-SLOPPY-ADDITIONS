// Loads the game's modules and the code modules of mods, and links them with each other and with our host functions.
//
// The generated C has addresses of the guest in it, taken from the files as they are. So every module goes to the base
// recomp/layout.py gave it, its file must be the one the build used, and relocations may change its data only.
// Guest code never runs from guest memory: that is there to be read, by the game and by us.
//
// The dynamic linker's work is done here at once: each reference goes to a host function of that name if there is one, else to
// the definition in the module itself, else to the first module in load order that has one (resolve).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "layout.h"
#include "loader.h"
#include "platform/platform.h"

uint64_t hostfn_register_observer(const char *name, GuestFn fn, uint64_t original);   // hostfn.c, for this file only

GuestFn ldr_plugin_import;
static Module modules[RT_MAX_MODULES];
static int module_count;

int loader_modules(Module **list) {
    *list = modules;
    return module_count;
}
int ldr_count(void) { return module_count; }
const RtLoaded *ldr_module(int i) { return i >= 0 && i < module_count ? &modules[i].pub : NULL; }

static void *allocated(size_t count, size_t size) {
    void *p = calloc(count ? count : 1, size);
    if (!p) rt_fatal("loader: out of memory");
    return p;
}

// ---------------------------------------------------------------- files and their hashes

typedef struct {
    uint8_t *bytes;   // NULL: it cannot be read
    size_t length;
    char sha256[65];
} File;

static File read_hashed(const char *path) {
    File f = {0};
    uint64_t length = 0;
    f.bytes = plat_file_read(path, &length);
    if (!f.bytes) return f;
    f.length = (size_t)length;
    uint8_t digest[32];
    rt_sha256(f.bytes, f.length, digest);
    for (int i = 0; i < 32; i++) snprintf(f.sha256 + 2 * i, 3, "%02x", digest[i]);
    return f;
}

// The hash the build expects of a file of the ExeFS, NULL for one it does not know
static const char *expected_hash(const char *name) {
    for (int i = 0; i < rt_exefs_sha256_count; i++)
        if (!strcmp(rt_exefs_sha256[i].file, name)) return rt_exefs_sha256[i].sha256;
    return NULL;
}

static File read_exefs(const char *folder, const char *name, char path[1024]) {
    snprintf(path, 1024, "%s/%s", folder, name);
    return read_hashed(path);
}

static void must_be_readable(const File *f, const char *path) {
    if (!f->bytes) rt_fatal("loader: cannot read %s (extract the game first: tools/extract.py)", path);
}

uint8_t *ldr_read_checked(const char *folder, const char *name, size_t *length, int *matches) {
    char path[1024];
    File f = read_exefs(folder, name, path);
    must_be_readable(&f, path);
    const char *expected = expected_hash(name);
    *matches = expected && !strcmp(f.sha256, expected);
    *length = f.length;
    return f.bytes;
}

uint8_t *ldr_read_verified(const char *folder, const char *name, size_t *length) {
    char path[1024];
    const char *expected = expected_hash(name);
    if (!expected) rt_fatal("loader: no expected SHA-256 for %s in modules.c", name);
    File f = read_exefs(folder, name, path);
    must_be_readable(&f, path);
    if (strcmp(f.sha256, expected)) rt_fatal("loader: %s has SHA-256 %s, expected %s", path, f.sha256, expected);
    *length = f.length;
    return f.bytes;
}

// ---------------------------------------------------------------- images

static void open_nso(Nso *nso, const char *name, const uint8_t *file, size_t length) {
    const char *wrong = nso_open(nso, file, length);
    if (wrong) rt_fatal("loader: %s: %s", name, wrong);
}

static void place_image(const Nso *nso, const char *name, uint64_t base) {
    if (!plat_mem_commit(base, nso->image_size))
        rt_fatal("loader: cannot commit %s at %#llx", name, (unsigned long long)base);
    for (int i = 0; i < NSO_SEGMENTS; i++) {
        const char *wrong = nso_unpack(&nso->segment[i], (uint8_t *)(uintptr_t)(base + nso->segment[i].at));
        if (wrong) rt_fatal("loader: %s, segment %d: %s", name, i, wrong);
    }
}

// These two are for plugin_env.c, which puts rtld where a plugin's search through memory expects it. Nothing links or runs it.
uint64_t ldr_nso_size(const char *folder, const char *name, int early) {
    Nso nso;
    char path[1024];
    File f = {0};
    if (early) {   // before the log and the loading window: whatever is wrong is left to the call that follows
        const char *expected = expected_hash(name);
        if (expected) f = read_exefs(folder, name, path);
        if (!f.bytes) return 0;
        if (strcmp(f.sha256, expected)) {
            free(f.bytes);
            return 0;
        }
    } else {
        f.bytes = ldr_read_verified(folder, name, &f.length);
    }
    open_nso(&nso, name, f.bytes, f.length);
    free(f.bytes);
    return nso.image_size;
}

void ldr_map_image(const char *folder, const char *name, uint64_t base, uint64_t *text_end, uint64_t *data_off) {
    Nso nso;
    size_t length;
    uint8_t *file = ldr_read_verified(folder, name, &length);
    open_nso(&nso, name, file, length);
    place_image(&nso, name, base);
    free(file);
    *text_end = nso.segment[NSO_TEXT].at + nso.segment[NSO_TEXT].size;
    *data_off = nso.segment[NSO_DATA].at;
}

// ---------------------------------------------------------------- the dynamic section

enum { DT_PLTRELSZ = 2, DT_HASH = 4, DT_STRTAB = 5, DT_SYMTAB = 6, DT_RELA = 7, DT_RELASZ = 8, DT_INIT = 12, DT_JMPREL = 23,
       DT_INIT_ARRAY = 25, DT_INIT_ARRAYSZ = 27, DT_RELRSZ = 35, DT_RELR = 36, DT_KEPT = 37, DT_GNU_HASH = 0x6ffffef5 };

// A hash table in the GNU form: four words, the bloom filter, the first symbol of every bucket, and for each symbol from
// first_symbol on its hash, whose lowest bit marks the last one of a bucket
typedef struct {
    uint32_t bucket_count, first_symbol;
    const uint32_t *buckets, *hashes;
} GnuTable;
static GnuTable gnu_table(const uint32_t *t) {
    const uint32_t *buckets = t + 4 + 2 * t[2];
    return (GnuTable){t[0], t[1], buckets, buckets + t[0]};
}

// The number of symbols is nowhere but in the hash tables: as the length of the chains, or as the end of the last bucket
static uint32_t count_symbols(const Module *m) {
    if (m->sysv_hash) return m->sysv_hash[1];
    GnuTable t = gnu_table(m->gnu_hash);
    uint32_t last = 0;
    for (uint32_t i = 0; i < t.bucket_count; i++)
        if (t.buckets[i] > last) last = t.buckets[i];
    if (last < t.first_symbol) return t.first_symbol;
    while (!(t.hashes[last - t.first_symbol] & 1)) last++;
    return last + 1;
}

static void read_dynamic_section(Module *m) {
    // The second word of a module leads to its MOD0 header, and the second one of that to the section
    const uint8_t *base = (const uint8_t *)(uintptr_t)m->pub.base, *header = base + *(const uint32_t *)(base + 4);
    if (memcmp(header, "MOD0", 4)) rt_fatal("loader: %s has no MOD0 header", m->pub.name);
    uint64_t value[DT_KEPT] = {0}, gnu_hash = 0;
    for (const uint64_t *entry = (const uint64_t *)(header + *(const int32_t *)(header + 4)); entry[0]; entry += 2) {
        if (entry[0] < DT_KEPT) value[entry[0]] = entry[1];
        if (entry[0] == DT_GNU_HASH) gnu_hash = entry[1];
    }
#define TABLE(at) ((at) ? (const void *)(base + (at)) : NULL)
    m->symbols = TABLE(value[DT_SYMTAB]);
    m->strings = TABLE(value[DT_STRTAB]);
    m->sysv_hash = TABLE(value[DT_HASH]);
    m->gnu_hash = TABLE(gnu_hash);
    m->relocations.list = TABLE(value[DT_RELA]);
    m->relocations.count = value[DT_RELASZ] / sizeof(ElfRelocation);
    m->jump_slots.list = TABLE(value[DT_JMPREL]);
    m->jump_slots.count = value[DT_PLTRELSZ] / sizeof(ElfRelocation);
    m->relr = TABLE(value[DT_RELR]);
    m->relr_count = value[DT_RELRSZ] / 8;
#undef TABLE
    if (!m->symbols || !m->strings || (!m->sysv_hash && !m->gnu_hash))
        rt_fatal("loader: %s has no symbols, no names or no table of them", m->pub.name);
    m->symbol_count = count_symbols(m);
    m->init_at = (uint32_t)value[DT_INIT];
    m->pub.init = m->init_at ? m->pub.base + m->init_at : 0;
    m->pub.init_array = value[DT_INIT_ARRAY] ? m->pub.base + value[DT_INIT_ARRAY] : 0;
    m->pub.init_array_size = value[DT_INIT_ARRAYSZ];
}

// ---------------------------------------------------------------- symbols

static int is_definition_of(const Module *m, uint32_t i, const char *name) {
    return m->symbols[i].section && !strcmp(symbol_name(m, i), name);
}

uint64_t module_symbol(const Module *m, const char *name) {
    if (m->gnu_hash) {
        GnuTable t = gnu_table(m->gnu_hash);
        uint32_t hash = 5381;
        for (const char *c = name; *c; c++) hash = hash * 33 + (uint8_t)*c;
        uint32_t i = t.bucket_count ? t.buckets[hash % t.bucket_count] : 0;
        if (i < t.first_symbol) return 0;
        for (;; i++) {
            uint32_t other = t.hashes[i - t.first_symbol];
            if ((other | 1) == (hash | 1) && is_definition_of(m, i, name)) return m->pub.base + m->symbols[i].value;
            if (other & 1) return 0;
        }
    }
    const uint32_t *buckets = m->sysv_hash + 2, *next = buckets + m->sysv_hash[0];
    uint32_t hash = 0;
    for (const char *c = name; *c; c++) {
        hash = (hash << 4) + (uint8_t)*c;
        hash = (hash ^ (hash >> 28) << 4) & 0x0fffffff;
    }
    for (uint32_t i = buckets[hash % m->sysv_hash[0]]; i; i = next[i])
        if (is_definition_of(m, i, name)) return m->pub.base + m->symbols[i].value;
    return 0;
}

uint64_t ldr_symbol(const char *name) {
    uint64_t address = 0;
    for (int i = 0; i < module_count && !address; i++) address = module_symbol(&modules[i], name);
    return address;
}

static int by_address(const void *a, const void *b) {
    const uint64_t *x = a, *y = b;   // the address, and the symbol behind it
    uint32_t i = (uint32_t)x[1], j = (uint32_t)y[1];
    return x[0] != y[0] ? (x[0] < y[0] ? -1 : 1) : (i > j) - (i < j);
}

static void list_functions(Module *m) {
    m->functions = allocated(m->symbol_count, sizeof *m->functions);
    for (uint32_t i = 1; i < m->symbol_count; i++) {
        const ElfSymbol *s = &m->symbols[i];
        if (!s->section || (s->info & 15) != ELF_FUNCTION || !*symbol_name(m, i)) continue;
        m->functions[m->function_count].at = s->value;
        m->functions[m->function_count++].symbol = i;
    }
    qsort(m->functions, m->function_count, sizeof *m->functions, by_address);
}

// ---------------------------------------------------------------- loading

// A plugin's file is <mods>/<mod>/exefs/<file> (recomp/layout.py). Its number changes with the set of mods and tells a player
// nothing, so the mod's folder is named as well: "plugin4 (Zonai Fieldworks)".
static void make_label(Module *m, const RtLayoutEntry *entry) {
    snprintf(m->label, sizeof m->label, "%s", entry->name);
    if (!entry->file) return;
    const char *folder = entry->file, *folder_end = NULL, *exefs = NULL;   // of the last three separators
    for (const char *c = entry->file; *c; c++) {
        if (*c != '/' && *c != '\\') continue;
        if (exefs && folder_end) folder = folder_end + 1;
        folder_end = exefs;
        exefs = c;
    }
    if (folder_end > folder) snprintf(m->label, sizeof m->label, "%s (%.*s)", entry->name, (int)(folder_end - folder), folder);
}

static void load_module(Module *m, const RtLayoutEntry *entry, const uint8_t *file, size_t length) {
    Nso nso;
    open_nso(&nso, entry->name, file, length);
    if (nso.image_size != entry->size)
        rt_fatal("loader: %s takes %#llx bytes, layout.h says %#llx: the generated C belongs to other game files", entry->name,
                 (unsigned long long)nso.image_size, (unsigned long long)entry->size);
    place_image(&nso, entry->name, entry->base);
    for (int i = 0; i < NSO_SEGMENTS; i++) m->segment[i] = (NsoSegment){.at = nso.segment[i].at, .size = nso.segment[i].size};
    make_label(m, entry);
    m->pub = (RtLoaded){.name = entry->name, .plugin = entry->file != NULL, .base = entry->base, .size = entry->size,
                        .text_end = nso.segment[NSO_TEXT].at + nso.segment[NSO_TEXT].size, .data_off = nso.segment[NSO_DATA].at};
    if (m->pub.data_off % 0x1000) rt_fatal("loader: the data of %s does not begin with a page", entry->name);
    read_dynamic_section(m);
    list_functions(m);
    m->bound = allocated(2ull * m->symbol_count, sizeof *m->bound);
}

// Plugins whose file is gone, their mod having been removed: the game should be built again without them (mods_rebuild.c
// mods_rebuild_start). Their paths go into the key by which that is asked for once only.
static int gone_count;
static uint32_t gone_key = 0x811c9dc5;   // FNV-1a
#define FNV_STEP(hash, byte) (((hash) ^ (byte)) * 0x01000193u)

int ldr_plugins_gone(uint32_t *key) {
    if (gone_count) *key = FNV_STEP(*key, gone_key);
    return gone_count;
}

// The file of a plugin, or without bytes if it is no longer the one the build translated. The game then runs without it, and
// plugin_init.c plugins_start keeps its patches off. A run for the plugin's own start-up code cannot do without.
static File read_plugin(const RtLayoutEntry *entry) {
    File f = read_hashed(entry->file);
    int same = f.bytes && !strcmp(f.sha256, entry->sha256);
    if (same) return f;
    const char *wrong = f.bytes ? "changed since the build translated it" : "cannot be read";
    if (rt_config()->plugin_init) rt_fatal("loader: %s: %s %s; build again after changing mods", entry->name, entry->file, wrong);
    rt_log("loader: %s: %s %s; the plugin is left out", entry->name, entry->file, wrong);
    if (!f.bytes && !plat_file_exists(entry->file)) {
        gone_count++;
        for (const char *c = entry->file; *c; c++) gone_key = FNV_STEP(gone_key, (uint8_t)*c);
    }
    free(f.bytes);
    return (File){0};
}

// ---------------------------------------------------------------- binding symbols

// In place of a function nothing defines. The game's modules have none of these; a mod's plugin may.
static void unresolved(Cpu *c) {
    char from[96];
    rt_fatal("call to unresolved import %s from %s", hostfn_name(c->pc), ldr_describe(c->x[30] - 4, from, sizeof from));
}

// What a module's reference to a symbol goes to, a call through the PLT (jump) or any other
static Binding resolve(Module *m, uint32_t symbol, int jump) {
    Binding *known = &m->bound[2 * symbol + jump];
    if (known->to != NOT_BOUND) return *known;
    const char *name = symbol_name(m, symbol);
    int defined_here = m->symbols[symbol].section != 0;
    uint64_t guest = defined_here ? m->pub.base + m->symbols[symbol].value : ldr_symbol(name);
    GuestFn override = hostfn_override(name), observer = jump ? hostfn_observer(name) : NULL;
    // A plugin's calls to other modules are counted by name (plugin_env.c), whatever they reach. Calls to a function of its
    // own are no such calls, although a plugin that exports it makes them through the PLT too.
    int counted = jump && m->pub.plugin && ldr_plugin_import && (override || !defined_here);
    Binding b;
    if (counted) {
        uint64_t to = override ? hostfn_register(name, override) : guest ? guest : hostfn_register(name, unresolved);
        b = (Binding){hostfn_register_observer(name, ldr_plugin_import, to), TO_OBSERVER};
    } else if (observer) {
        b = (Binding){hostfn_register_observer(name, observer, guest), TO_OBSERVER};
    } else if (override) {
        b = (Binding){hostfn_register(name, override), TO_OVERRIDE};
    } else if (guest) {
        b = (Binding){guest, TO_GUEST};
    } else if (m->symbols[symbol].info >> 4 == ELF_WEAK) {
        b = (Binding){0, TO_NOTHING};
    } else {
        rt_log("%s: strong import %s is unresolved", m->pub.name, name);
        b = (Binding){hostfn_register(name, unresolved), TO_STUB};
    }
    return *known = b;
}

// ---------------------------------------------------------------- relocations

static uint64_t *relocated_word(const Module *m, uint64_t at) {
    if (at < m->pub.data_off || at > m->pub.size - 8)
        rt_fatal("loader: a relocation of %s is at +%#llx, outside its data", m->pub.name, (unsigned long long)at);
    return (uint64_t *)(uintptr_t)(m->pub.base + at);
}

static void relocate(Module *m, const ElfRelocation *list, uint64_t count) {
    for (const ElfRelocation *r = list; r < list + count; r++) {
        uint64_t *word = relocated_word(m, r->at);
        if (r->type == ELF_RELATIVE) {
            *word = m->pub.base + (uint64_t)r->addend;
            continue;
        }
        int jump = r->type == ELF_JUMP_SLOT;
        if (!jump && r->type != ELF_ABS64 && r->type != ELF_GLOB_DAT)
            rt_fatal("loader: a relocation of %s has the unknown type %u", m->pub.name, r->type);
        if (r->symbol == 0 || r->symbol >= m->symbol_count)
            rt_fatal("loader: a relocation of %s names symbol %u of %u", m->pub.name, r->symbol, m->symbol_count);
        Binding b = resolve(m, r->symbol, jump);
        *word = b.to == TO_NOTHING ? 0 : b.address + (jump ? 0 : (uint64_t)r->addend);
    }
}

// Packed relative relocations: an even entry is the place of a word, an odd one has a bit for each of the 63 words that
// follow what came before. The words hold their addends.
static void relocate_packed(Module *m) {
    uint64_t next = 0;
    for (uint64_t i = 0; i < m->relr_count; i++) {
        uint64_t entry = m->relr[i], words = entry & 1 ? entry >> 1 : 1;
        if (!(entry & 1)) next = entry;
        for (uint64_t at = next; words; words >>= 1, at += 8) {
            if (!(words & 1)) continue;
            *relocated_word(m, at) += m->pub.base;
            m->relr_words++;
        }
        next += entry & 1 ? 63 * 8 : 8;
    }
}

// The SDK starts the program by calling nnMain, and compares its address too. An observer or a wrong binding there would be
// hard to find later, so every pointer to it must be the function itself.
static void check_main_pointers(void) {
    uint64_t real = ldr_symbol("nnMain");
    int seen = 0;
    for (Module *m = modules; m < modules + module_count; m++) {
        for (uint64_t i = 0; i < m->relocations.count; i++) {
            const ElfRelocation *r = &m->relocations.list[i];
            if (r->type == ELF_RELATIVE || r->type == ELF_JUMP_SLOT || strcmp(symbol_name(m, r->symbol), "nnMain")) continue;
            seen++;
            if (*relocated_word(m, r->at) != real)
                rt_fatal("loader: %s +%#llx does not point to nnMain", m->pub.name, (unsigned long long)r->at);
        }
    }
    if (!real || !seen) rt_fatal("loader: nnMain is %s", real ? "never referred to" : "not defined");
}

// ---------------------------------------------------------------- instructions with addresses

#define FIELD(word, low, bits) ((word) >> (low) & ((1u << (bits)) - 1))

static uint32_t code_at(uint64_t a) { return *(const uint32_t *)(uintptr_t)a; }

// The page that the ADRP instruction at a gives
static uint64_t adrp_page(uint64_t a) {
    uint32_t word = code_at(a);
    int64_t pages = (int32_t)((FIELD(word, 5, 19) << 2 | FIELD(word, 29, 2)) << 11) >> 11;
    return (a & ~0xfffull) + (uint64_t)pages * 0x1000;
}

// DT_INIT returns at once when its constructors have run. The flag it looks at is read by an ADRP at +16 and an LDR of 32 bits
// after it, at +20 or +24. 0 if the code is another.
static uint64_t constructor_flag(const Module *m) {
    uint64_t adrp = m->pub.init + 16;
    if (!m->pub.init || (code_at(adrp) & 0x9f000000) != 0x90000000) return 0;
    for (uint64_t load = adrp + 4; load <= adrp + 8; load += 4) {
        uint32_t word = code_at(load);
        if ((word & 0xffc00000) != 0xb9400000 || FIELD(word, 5, 5) != FIELD(code_at(adrp), 0, 5)) continue;
        uint64_t flag = adrp_page(adrp) + 4 * FIELD(word, 10, 12), at = flag - m->pub.base;
        return at >= m->pub.data_off && at < m->pub.size ? flag : 0;
    }
    return 0;
}

// A PLT stub: adrp x16, page; ldr x17, [x16, #slot]; add x16, x16, #slot; br x17
static int is_plt_stub(uint64_t a) {
    return (code_at(a) & 0x9f00001f) == 0x90000010 && (code_at(a + 4) & 0xffc003ff) == 0xf9400211 && code_at(a + 12) == 0xd61f0220;
}
static uint64_t plt_stub_slot(uint64_t a) { return adrp_page(a) + 8 * FIELD(code_at(a + 4), 10, 12); }

// The stubs stand together. Finding them takes a look at all of the code, so it is done once, for a module somebody asks about.
static void find_plt(Module *m) {
    static PlatMutex lock = PLAT_MUTEX_INIT;
    plat_mutex_lock(&lock);
    if (!m->plt_end) {
        uint64_t text = m->pub.base + m->segment[NSO_TEXT].at, last = text + m->segment[NSO_TEXT].size - 16, first = text;
        while (first <= last && !is_plt_stub(first)) first += 4;
        while (last > first && !is_plt_stub(last)) last -= 4;
        m->plt = first;
        m->plt_end = last + 4;
    }
    plat_mutex_unlock(&lock);
}

uint64_t ldr_plt_stub(const char *module, const char *name) {
    for (Module *m = modules; m < modules + module_count; m++) {
        if (strcmp(m->pub.name, module)) continue;
        find_plt(m);
        for (uint64_t i = 0; i < m->jump_slots.count; i++) {
            const ElfRelocation *r = &m->jump_slots.list[i];
            if (r->type != ELF_JUMP_SLOT || strcmp(symbol_name(m, r->symbol), name)) continue;
            for (uint64_t a = m->plt; a < m->plt_end; a += 4)
                if (is_plt_stub(a) && plt_stub_slot(a) == m->pub.base + r->at) return a;
        }
    }
    return 0;
}

// ---------------------------------------------------------------- all of it

static uint32_t count_imports(const Module *m) {
    uint32_t n = 0;
    for (uint32_t i = 1; i < m->symbol_count; i++) n += !m->symbols[i].section && *symbol_name(m, i);
    return n;
}

void ldr_load(const char *exefs_folder) {
    if (module_count) rt_fatal("ldr_load called twice");
    if (!mem_layout()->pool) rt_fatal("ldr_load before mem_init");
    if (rt_layout_count > RT_MAX_MODULES) rt_fatal("loader: %d modules in the layout", rt_layout_count);
    int loaded = 0;
    for (const RtLayoutEntry *entry = rt_layout; entry < rt_layout + rt_layout_count; entry++) {
        File f = {0};
        if (entry->file) f = read_plugin(entry);
        else f.bytes = ldr_read_verified(exefs_folder, entry->name, &f.length);
        if (!f.bytes) continue;
        load_module(&modules[loaded++], entry, f.bytes, f.length);
        free(f.bytes);
    }
    module_count = loaded;   // now that all definitions are there
    for (Module *m = modules; m < modules + loaded; m++) {
        relocate(m, m->relocations.list, m->relocations.count);
        relocate(m, m->jump_slots.list, m->jump_slots.count);
        relocate_packed(m);
        m->pub.ctor_flag = constructor_flag(m);
    }
    check_main_pointers();
    for (Module *m = modules; m < modules + loaded; m++) {
        if (!plat_mem_protect(m->pub.base, m->pub.data_off, PLAT_PROT_READ))
            rt_fatal("loader: cannot make the code of %s read-only", m->pub.name);
        rt_log("loaded %-8s at %#llx size %#llx: %llu relocations, %u imports", m->label, (unsigned long long)m->pub.base,
               (unsigned long long)m->pub.size,
               (unsigned long long)(m->relocations.count + m->jump_slots.count + m->relr_words), count_imports(m));
    }
}

// ---------------------------------------------------------------- what is at an address

static const Module *module_at(uint64_t a) {
    for (int i = 0; i < module_count; i++)
        if (a - modules[i].pub.base < modules[i].pub.size) return &modules[i];
    return NULL;
}

int ldr_plugin_count(void) {
    int n = 0;
    for (int i = 0; i < module_count; i++) n += modules[i].pub.plugin;
    return n;
}

const char *ldr_label(uint64_t a, int *plugin) {
    const Module *m = module_at(a);
    if (plugin) *plugin = m && m->pub.plugin;
    return m ? m->label : NULL;
}

const char *ldr_describe(uint64_t a, char *buf, int n) {
    const Module *m = module_at(a);
    if (!m) {
        const char *host = hostfn_name(a);
        if (host) snprintf(buf, (size_t)n, "host %s", host);
        else snprintf(buf, (size_t)n, "%#llx", (unsigned long long)a);
        return buf;
    }
    uint64_t at = a - m->pub.base;
    uint32_t before = 0;   // functions that begin at or before it
    for (uint32_t step = 1u << 31; step; step >>= 1)
        if (step <= m->function_count - before && m->functions[before + step - 1].at <= at) before += step;
    int length = snprintf(buf, (size_t)n, "%s+%#llx", m->label, (unsigned long long)at);
    if (!before || length >= n) return buf;
    uint32_t symbol = m->functions[before - 1].symbol;
    uint64_t in = at - m->functions[before - 1].at, size = m->symbols[symbol].size;
    if (in < (size ? size : 0x100000))
        snprintf(buf + length, (size_t)(n - length), " (%s+%#llx)", symbol_name(m, symbol), (unsigned long long)in);
    return buf;
}
