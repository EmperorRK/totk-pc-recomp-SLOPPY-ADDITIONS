// The game's own shaders by what they are. A draw only carries shader code; its name is in the game's archives, so those
// are read in the background when the Shader manager page first opens (or TOTK_SHADER_CENSUS asks), every program's code
// is hashed the way the shader cache hashes a bound one (gfx_shader.c build_code_hash), and a draw is looked up by that.
// Nothing here depends on a game version or on shader numbers: 1.2.1, 1.4.3 and a mod's changed archive are all read as
// they are served. Three formats:
//   .bfsha   nn::g3d shading models: programs told apart by option values ("grass_render_type")
//   .sharcb  agl's shader archives (magic BAHS): programs by name ("bloom_final"), inside the *_resource and ApplicationPackage SARC files
//   .esetb   particle effects (magic VFXB): programs by the emitters that use them ("Miasma_Mist_Ground")
// The switches live in memory alone, so every group is on again at the next start.
#include "shader_groups.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "fs.h"
#include "gfx.h"
#include "host.h"
#include "platform/platform.h"
#include "sha256.h"

#define CONTROL_SIZE 0x880          // of an NVN program's control section, as gfx_shader.c hashes it
#define CONTROL_MAGIC 0x98761234u
#define SLOTS (1u << 18)            // of the id table; about 50 000 are used
#define WATCH_NS 2000000000ull      // the page counts as open this long after its last frame

int shader_groups_on;

typedef struct { uint64_t id; uint32_t name; } Slot;   // name: index into names + 1; 0 an empty slot
typedef struct {
    char *text;
    uint8_t group, effect;          // effect: a particle effect's, which SG_PARTICLES switches as well
    uint8_t cut;                    // left out by TOTK_SHADER_GROUPS_OFF, which takes the starts of names too
    uint32_t draws;                 // since the last census
} Name;

static struct {
    int state;
    Slot *slots;                    // complete before state is SG_READY, read without a lock after
    Name *names;
    int n_names, cap_names;
    int found[SG_COUNT], found_effects;
    int off[SG_COUNT], any_off, any_cut;
    int drawn[SG_COUNT];
    uint64_t watched, counted;
    uint8_t *ids_seen;              // a bit per slot: drew since the last count
    uint32_t unnamed, unknown;      // draws whose shader has no id, or one no archive holds
    int census;
} G;

// ---- which names make a group: the first rule whose text the name starts with

static const struct { const char *start; ShaderGroup group; } rules[] = {
    {"grass/grass_render_flower", SG_FLOWERS},
    {"grass/", SG_GRASS},
    {"tree/", SG_TREES},
    {"terrain_water/", SG_WATER},
    {"agl_technique/occluded_effect_lensflare", SG_LENS_FLARE},
    {"agl_technique_pfx/flare_filter", SG_LENS_FLARE},
    {"agl_technique_pfx/bloom_", SG_BLOOM},
    {"AglShader/miasma_renderer_", SG_GLOOM},
    {"agl_technique/volume_mask_", SG_FOG_VOLUME},
    {"AglLightShader/lightprepass_", SG_LAMPS},
    {"AglShader/star_render", SG_STARS},
    {"agl_technique/cloud", SG_CLOUDS},
    {"agl_technique/rain_ripple", SG_RAIN},
    // the deferred light of characters and what they wear, by o_material_behave; vk_cel.c swaps it, nothing is left out
    {"system:system_shading/0/", SG_CEL},   {"system:system_shading/1/", SG_CEL},
    {"system:system_shading/10/", SG_CEL},  {"system:system_shading/100/", SG_CEL},
    {"system:system_shading/101/", SG_CEL}, {"system:system_shading/103/", SG_CEL},
};

// Particle effects by the name of their emitter set or emitter, first match. "Rain" is not to meet "Rainbow". Smoke has
// no group of its own: most of it, a campfire's too, is drawn by shaders that other effects share.
static const struct { const char *part, *but; ShaderGroup group; } effect_rules[] = {
    {"Miasma", NULL, SG_GLOOM},       {"Rain", "Rainbow", SG_RAIN}, {"Snow", NULL, SG_SNOW},
    {"Splash", NULL, SG_SPLASH},      {"Water", NULL, SG_SPLASH},   {"Smoke", NULL, SG_NONE},
    {"Dust", NULL, SG_NONE},          {"Steam", NULL, SG_NONE},     {"Fire", "Firefly", SG_FIRE},
    {"Flame", NULL, SG_FIRE},         {"Burn", NULL, SG_FIRE},      {"Mist", NULL, SG_MIST},
    {"Fog", NULL, SG_MIST},           {"Cloud", NULL, SG_MIST},       {"Haze", NULL, SG_MIST},
};

static ShaderGroup group_of(const char *text) {
    if (strncmp(text, "effect/", 7)) {
        // whatever it is of, a draw into the cube map that shiny surfaces and water reflect
        if (strstr(text, "/gsys_assign_cubemap")) return SG_REFLECTION;
        for (size_t i = 0; i < sizeof rules / sizeof *rules; i++)
            if (!strncmp(text, rules[i].start, strlen(rules[i].start))) return rules[i].group;
        return SG_NONE;
    }
    if (strstr(text, "_Far/") && (strstr(text, "Fire") || strstr(text, "LightPillar") || strstr(text, "Torch"))) return SG_FAR_LIGHTS;
    for (size_t i = 0; i < sizeof effect_rules / sizeof *effect_rules; i++) {
        const char *at = strstr(text, effect_rules[i].part), *but = effect_rules[i].but;
        if (at && (!but || strncmp(at, but, strlen(but)))) return effect_rules[i].group;
    }
    return SG_NONE;
}

static int name_of(const char *text) {
    // names come in runs, one archive after another: the last few are where a repeat is
    for (int i = G.n_names - 1, n = 0; i >= 0 && n < 512; i--, n++)
        if (!strcmp(G.names[i].text, text)) return i;
    if (G.n_names == G.cap_names) {
        int cap = G.cap_names ? G.cap_names * 2 : 1024;
        Name *more = realloc(G.names, (size_t)cap * sizeof *more);
        if (!more) return -1;
        G.names = more, G.cap_names = cap;
    }
    Name *n = &G.names[G.n_names];
    *n = (Name){.text = strdup(text), .group = (uint8_t)group_of(text), .effect = !strncmp(text, "effect/", 7)};
    if (!n->text) return -1;
    return G.n_names++;
}

static Slot *slot_of(uint64_t id) {
    uint32_t h = (uint32_t)(id ^ id >> 32) % SLOTS;
    while (G.slots[h].name && G.slots[h].id != id) h = (h + 1) % SLOTS;
    return &G.slots[h];
}

// ---- reading the archives (a mod may serve any bytes: every offset is checked)

typedef struct { const uint8_t *p; size_t n; } Bytes;
static int has(Bytes b, uint64_t off, uint64_t n) { return off <= b.n && n <= b.n - off; }
static uint16_t u16(Bytes b, uint64_t o) { uint16_t v = 0; if (has(b, o, 2)) memcpy(&v, b.p + o, 2); return v; }
static uint32_t u32(Bytes b, uint64_t o) { uint32_t v = 0; if (has(b, o, 4)) memcpy(&v, b.p + o, 4); return v; }
static uint64_t u64(Bytes b, uint64_t o) { uint64_t v = 0; if (has(b, o, 8)) memcpy(&v, b.p + o, 8); return v; }

static int added;
static uint8_t *scratch;
static size_t scratch_n;

// One program stage: its control section at ctl and its code at code. The id is the first eight bytes of gfx_shader.c
// build_code_hash over the same input.
static void add_stage(Bytes b, uint64_t ctl, uint64_t code, int name) {
    if (name < 0 || !has(b, ctl, CONTROL_SIZE) || u32(b, ctl) != CONTROL_MAGIC) return;
    uint32_t c1 = u32(b, ctl + 0x700), len = u32(b, ctl + 0x704), stage = u32(b, ctl + 0x714);
    if (!len || c1 > len || !has(b, code, len) || (stage != 0 && stage != 1 && stage != 5)) return;
    if (stage == 1) stage = GFX_STAGE_FS;   // the archives number the stages vertex, fragment, ..., compute
    uint32_t c1_len = len - c1;
    uint64_t len64 = len;
    size_t total = 4 + CONTROL_SIZE + 8 + (size_t)len + 4 + c1_len;
    if (total > scratch_n) {
        uint8_t *more = realloc(scratch, total * 2);
        if (!more) return;
        scratch = more, scratch_n = total * 2;
    }
    uint8_t *p = scratch, hash[32];
    memcpy(p, &stage, 4), p += 4;
    memcpy(p, b.p + ctl, CONTROL_SIZE), p += CONTROL_SIZE;
    memcpy(p, &len64, 8), p += 8;
    memcpy(p, b.p + code, len), p += len;
    memcpy(p, &c1_len, 4), p += 4;
    memcpy(p, b.p + code + c1, c1_len);
    rt_sha256(scratch, total, hash);
    uint64_t id = 0;
    for (int i = 0; i < 8; i++) id = id << 8 | hash[i];
    if (added > (int)(SLOTS / 2)) return;
    Slot *s = slot_of(id);
    if (!s->name) {
        s->id = id, s->name = (uint32_t)name + 1;
        G.found[G.names[name].group]++, G.found_effects += G.names[name].effect, added++;
        return;
    }
    const Name *was = &G.names[s->name - 1], *now = &G.names[name];
    if (was->group == now->group && was->effect == now->effect) return;
    // the same code under names of two groups tells them apart no longer: it belongs to neither
    int both = was->effect && now->effect ? 1 : 0;   // read_all made these two names first
    G.found[was->group]--, G.found_effects -= was->effect;
    G.found[SG_NONE]++, G.found_effects += both;
    s->name = (uint32_t)both + 1;
}

// nn::g3d strings are a u16 length and the bytes; a dictionary's entry i has its name's place at +0x20 + 16 i.
static void g3d_text(Bytes b, uint64_t at, char *out, size_t cap) {
    size_t n = u16(b, at);
    out[0] = 0;
    if (!at || !has(b, at + 2, n) || n >= cap) return;
    memcpy(out, b.p + at + 2, n);
    out[n] = 0;
}
static uint64_t dict_name(Bytes b, uint64_t dict, uint32_t i) { return u64(b, dict + 0x20 + 16ull * i); }

// The options that go into a program's name, in this order.
static const char *const told_by[] = {"grass_render_type", "o_terrain_water_is_quicksand", "tera_render_type",
                                      "o_terrain_shader_lod", "o_terrain_enable_deformable", "o_tree_render_type",
                                      "o_material_behave", "o_miasma_area", "o_deferred_enable_ssr",
                                      "o_deferred_enable_highlight", "o_deferred_fog_calc_type", "gsys_assign_type"};
enum { TOLD = sizeof told_by / sizeof *told_by };

static void read_bfsha(Bytes b, const char *archive) {
    if (!has(b, 0, 0x180) || memcmp(b.p, "FSHA", 4)) return;
    uint32_t models = u32(b, u64(b, 0x50) + 4);
    for (uint32_t m = 0; m < models && m < 16; m++) {
        uint64_t at = 0x80 + 0x100ull * m;
        uint64_t arrays[2] = {u64(b, at + 0x8), u64(b, at + 0x18)}, dicts[2] = {u64(b, at + 0x10), u64(b, at + 0x20)};
        uint64_t programs = u64(b, at + 0x88), key_table = u64(b, at + 0x90), bnsh = u64(b, at + 0xA8);
        uint32_t count = u16(b, at + 0xE8), words = has(b, at + 0xEA, 2) ? b.p[at + 0xEA] + b.p[at + 0xEB] : 0;
        uint64_t opt[TOLD] = {0};
        for (int s = 0; s < 2; s++)
            for (uint32_t i = 0, n = dicts[s] ? u32(b, dicts[s] + 4) : 0; i < n && i < 1024; i++) {
                char name[96];
                g3d_text(b, dict_name(b, dicts[s], i), name, sizeof name);
                for (int t = 0; t < TOLD; t++)
                    if (!strcmp(name, told_by[t])) opt[t] = arrays[s] + 0x28ull * i;
            }
        char model[64];
        g3d_text(b, u64(b, at), model, sizeof model);
        uint64_t last_bnsh = bnsh;
        for (uint32_t i = 0; i < count; i++) {
            char name[256];
            int len = snprintf(name, sizeof name, "%s", archive);
            if (strcmp(model, archive)) len += snprintf(name + len, sizeof name - (size_t)len, ":%s", model);
            for (int t = 0; t < TOLD; t++) {
                if (!opt[t]) continue;
                uint64_t o = opt[t], choices = u64(b, o + 8);
                uint32_t word = u32(b, key_table + 4ull * (words * i + (has(b, o + 0x24, 2) ? b.p[o + 0x24] : 0)));
                uint32_t v = (word & u32(b, o + 0x20)) >> (has(b, o + 0x25, 1) ? b.p[o + 0x25] & 31 : 0);
                char text[64] = "";
                if (v < u32(b, choices + 4)) g3d_text(b, dict_name(b, choices, v), text, sizeof text);
                if (len < (int)sizeof name - 1) len += snprintf(name + len, sizeof name - (size_t)len, "/%s", text);
            }
            if (len >= (int)sizeof name) name[sizeof name - 1] = 0;
            int id = name_of(name);
            // the BNSH variation, whose offsets count from the start of its BNSH
            uint64_t variation = u64(b, programs + 0x40ull * i + 0x20), base = last_bnsh;
            uint64_t program = base + u64(b, variation + 0x10);
            for (int k = 0; variation && k < 3; k++) {
                uint64_t stage = u64(b, program + (k == 0 ? 8 : k == 1 ? 40 : 48));
                if (!stage || !has(b, base + stage, 0x20) || u32(b, base + stage + 0x1C) < CONTROL_SIZE) continue;
                add_stage(b, base + u64(b, base + stage + 8), base + u64(b, base + stage + 16), id);
            }
        }
    }
}

static void read_sharcb(Bytes b, const char *archive) {
    if (!has(b, 0, 32) || memcmp(b.p, "BAHS", 4)) return;
    uint64_t start = u32(b, 20), pool = u32(b, 28), table = 0;
    // the table of binaries follows a gap that is zero: its first word is its own size, its second the entry count
    for (uint64_t o = start; o < start + 0x1000 && !table; o += 4)
        if (u32(b, o)) table = o;
    uint32_t size = u32(b, table), count = u32(b, table + 4);
    uint64_t entries = table + 8, programs = table + size;
    if (!table || !has(b, table, size) || !count || count > 65536) return;
    uint64_t *at = malloc(count * sizeof *at);
    if (!at) return;
    uint32_t n = 0;
    for (uint64_t o = entries; n < count && has(b, o, 0x20) && u32(b, o); o += u32(b, o)) at[n++] = o;
    uint32_t n_programs = u32(b, programs + 4);
    uint64_t o = programs + 8;
    for (uint32_t i = 0; i < n_programs && has(b, o, 16) && u32(b, o); i++) {
        uint64_t next = o + u32(b, o);
        uint32_t text = u32(b, o + 4), first = u32(b, o + 12);
        uint32_t end = i + 1 < n_programs && has(b, next, 16) ? u32(b, next + 12) : n;
        char name[160];
        if (text && text < 100 && has(b, o + 16, text)) {
            snprintf(name, sizeof name, "%s/%.*s", archive, (int)text, (const char *)b.p + o + 16);
            int id = name_of(name);
            for (uint32_t k = first; k < end && k < n; k++) {
                uint64_t rec = at[k] + 0x10;
                add_stage(b, rec + (uint64_t)(int64_t)(int32_t)u32(b, rec + 12), pool + u64(b, rec), id);
            }
        }
        o = next;
    }
    free(at);
}

// A section of a VFXB file is magic, size, child, next, attribute and data offsets from its start, -1 for none.
// ESTA holds the emitter sets (ESET), a set its emitters (EMTR), which may hold emitters of their own. The programs are
// the variations of the BNSH in the GRSN section (drawn) and the GRSC section (computed); an emitter names its own by
// index.
typedef struct { Bytes b; uint64_t draw, compute; const char *set; int left; } Effect;

static uint64_t bnsh_after(Bytes b, uint64_t at, uint64_t end) {
    for (at = (at + 0xFFF) & ~0xFFFull; at < end && has(b, at, 0x100); at += 0x1000)
        if (!memcmp(b.p + at, "BNSH\0\0\0", 8)) return at;
    return 0;
}

static void add_variation(Bytes b, uint64_t bnsh, uint32_t i, int name) {
    if (!bnsh || i >= u32(b, bnsh + 0x7C)) return;
    uint64_t program = bnsh + u64(b, bnsh + 0xC0 + 0x40ull * i + 0x10);
    static const uint8_t stages[] = {8, 40, 48};
    for (int k = 0; k < 3; k++) {
        uint64_t stage = u64(b, program + stages[k]);
        if (stage && u32(b, bnsh + stage + 0x1C) >= CONTROL_SIZE)
            add_stage(b, bnsh + u64(b, bnsh + stage + 8), bnsh + u64(b, bnsh + stage + 16), name);
    }
}

static void read_emitters(Effect *e, uint64_t at, int depth) {
    while (e->left-- > 0 && has(e->b, at, 0x20) && !memcmp(e->b.p + at, "EMTR", 4)) {
        uint64_t data = at + u32(e->b, at + 20);
        uint32_t child = u32(e->b, at + 8), next = u32(e->b, at + 12);
        if (has(e->b, data, 0xE6C)) {
            char name[224];
            snprintf(name, sizeof name, "effect/%s/%.95s", e->set, (const char *)e->b.p + data + 0x10);
            int id = name_of(name);
            for (int k = 0; k < 3; k++) add_variation(e->b, e->draw, u32(e->b, data + 0xE5C + 4ull * k), id);
            add_variation(e->b, e->compute, u32(e->b, data + 0xE68), id);
        }
        if (child && child != ~0u && depth < 4) read_emitters(e, at + child, depth + 1);
        if (!next || next == ~0u) return;
        at += next;
    }
}

static void read_esetb(Bytes b) {
    uint64_t v = 0;
    while (has(b, v, 0x40) && memcmp(b.p + v, "VFXB    ", 8)) v += 0x1000;
    if (!has(b, v, 0x40)) return;
    Effect e = {.b = b, .left = 1 << 16};
    uint64_t sets = 0;
    for (uint64_t at = v + 0x40, n = 0; n < 64 && has(b, at, 0x20); n++) {
        if (!memcmp(b.p + at, "ESTA", 4)) sets = at;
        uint32_t next = u32(b, at + 12);
        if (!next || next == ~0u) break;
        at += next;
    }
    // the two shader sections hang under others: they are found by their magics
    for (uint64_t at = v + 0x40; has(b, at, 0x20) && (!e.draw || !e.compute); at += 0x10) {
        if (!e.draw && !memcmp(b.p + at, "GRSN", 4)) e.draw = bnsh_after(b, at, at + 0x2000);
        if (!e.compute && !memcmp(b.p + at, "GRSC", 4)) e.compute = bnsh_after(b, at, at + 0x2000);
    }
    if (!sets) return;
    for (uint64_t at = sets + u32(b, sets + 8); has(b, at, 0x90) && !memcmp(b.p + at, "ESET", 4);) {
        char set[96];
        snprintf(set, sizeof set, "%.95s", (const char *)b.p + at + 0x30);
        e.set = set;
        read_emitters(&e, at + u32(b, at + 8), 0);
        uint32_t next = u32(b, at + 12);
        if (!next || next == ~0u) break;
        at += next;
    }
}

static void read_sarc(const char *start) {
    const char *rel = romfs_find(start, ".sarc.zs");
    size_t n = 0;
    uint8_t *file = rel ? romfs_read_plain(rel, &n) : NULL;
    Bytes b = {file, n};
    uint16_t head = u16(b, 4), count = u16(b, head + 6ull);
    uint32_t data = u32(b, 12);
    uint64_t names = head + 12ull + 16ull * count + 8;
    if (!file || n < 0x20 || memcmp(file, "SARC", 4)) {
        rt_log("shader groups: %s* cannot be read", start);
        free(file);
        return;
    }
    for (uint32_t i = 0; i < count; i++) {
        uint64_t e = head + 12ull + 16ull * i, name = names + 4ull * (u32(b, e + 4) & 0xFFFFFF);
        uint64_t lo = data + (uint64_t)u32(b, e + 8), hi = data + (uint64_t)u32(b, e + 12);
        if (hi < lo || !has(b, lo, hi - lo) || !has(b, name, 1)) continue;
        char text[96];
        snprintf(text, sizeof text, "%.*s", (int)strnlen((const char *)file + name, n - name), (const char *)file + name);
        char *dot = strstr(text, ".sharcb");
        if (!dot) continue;
        *dot = 0;
        char *base = strrchr(text, '/');
        read_sharcb((Bytes){file + lo, hi - lo}, base ? base + 1 : text);
    }
    free(file);
}

static void read_all(void *arg) {
    (void)arg;
    uint64_t t = plat_now_ns();
    plat_thread_priority(-1);
    G.slots = calloc(SLOTS, sizeof *G.slots);
    G.ids_seen = calloc(SLOTS, 1);
    if (G.slots && G.ids_seen && name_of("several") == 0 && name_of("effect/several") == 1) {
        read_sarc("Lib/agl/agl_resource.");
        read_sarc("Lib/gsys/gsys_resource.");
        read_sarc("Lib/Terrain/tera_resource.");
        read_sarc("Shader/ApplicationPackage.");   // the game's own passes: gloom on the ground, lamps, stars
        static const char *const models[] = {"grass", "tree", "terrain_water", "terrain", "system", "cave", "cave_dispmesh",
                                             "cave_quadmesh", "cave_variations", "merge_tar", "material"};
        for (size_t i = 0; i < sizeof models / sizeof *models; i++) {
            char start[64];
            snprintf(start, sizeof start, "Shader/%s.", models[i]);
            const char *rel = romfs_find(start, ".bfsha.zs");
            size_t n = 0;
            uint8_t *file = rel ? romfs_read_plain(rel, &n) : NULL;
            if (file) read_bfsha((Bytes){file, n}, models[i]);
            else rt_log("shader groups: %s* cannot be read", start);
            free(file);
        }
        for (uint64_t i = 0, count = romfs_file_count(); i < count; i++) {
            const char *rel = romfs_entry(i, NULL, NULL);
            if (!rel || strncmp(rel, "Effect/", 7) || !strstr(rel, ".esetb.byml")) continue;
            size_t n = 0;
            uint8_t *file = romfs_read_plain(rel, &n);
            if (file) read_esetb((Bytes){file, n});
            free(file);
        }
    }
    free(scratch), scratch = NULL, scratch_n = 0;
    rt_log("shader groups: %d shaders under %d names read in %.1f s", added, G.n_names, (double)(plat_now_ns() - t) / 1e9);
    __atomic_store_n(&G.state, added ? SG_READY : SG_FAILED, __ATOMIC_RELEASE);
}

// ---- the switches and the counts

static void refresh_on(void) {
    int on = __atomic_load_n(&G.state, __ATOMIC_ACQUIRE) == SG_READY &&
             (G.any_off || G.any_cut || G.census || plat_now_ns() - G.watched < WATCH_NS);
    __atomic_store_n(&shader_groups_on, on, __ATOMIC_RELAXED);
}

static void start_reading(void) {
    if (!plat_cas32(&G.state, SG_READING, SG_IDLE) && !plat_thread_spawn(read_all, NULL, "shader names", 0))
        __atomic_store_n(&G.state, SG_FAILED, __ATOMIC_RELEASE);
}

void shader_groups_watch(void) {
    G.watched = plat_now_ns();
    start_reading();
    refresh_on();
}

int shader_groups_state(void) { return __atomic_load_n(&G.state, __ATOMIC_ACQUIRE); }
int shader_group_found(ShaderGroup g) {
    return shader_groups_state() != SG_READY ? 0 : g == SG_PARTICLES ? G.found_effects : G.found[g];
}
int shader_group_drawn(ShaderGroup g) { return G.drawn[g]; }
int shader_group_off(ShaderGroup g) { return __atomic_load_n(&G.off[g], __ATOMIC_RELAXED); }

static const char *const group_words[SG_COUNT] = {
    "none",
#define SG(id) #id,
#include "shader_groups.inc"
#undef SG
};

const char *shader_group_word(ShaderGroup g) { return group_words[g]; }

void shader_group_set(ShaderGroup g, int off) {
    if (g <= SG_NONE || g >= SG_COUNT || G.off[g] == !!off) return;
    __atomic_store_n(&G.off[g], !!off, __ATOMIC_RELAXED);
    int any = 0;
    for (int i = 1; i < SG_COUNT; i++) any |= G.off[i];
    G.any_off = any;
    start_reading();
    refresh_on();
    rt_log("shader groups: %s %s", group_words[g], off ? "off" : "on");
}

void shader_groups_reset(void) {
    for (int g = 1; g < SG_COUNT; g++) shader_group_set((ShaderGroup)g, 0);
}

static int off_by(uint64_t id) {
    if (!id) return __atomic_add_fetch(&G.unnamed, 1, __ATOMIC_RELAXED), 0;
    const Slot *s = slot_of(id);
    if (!s->name) return __atomic_add_fetch(&G.unknown, 1, __ATOMIC_RELAXED), 0;
    Name *n = &G.names[s->name - 1];
    __atomic_store_n(&G.ids_seen[s - G.slots], 1, __ATOMIC_RELAXED);
    if (G.census) __atomic_add_fetch(&n->draws, 1, __ATOMIC_RELAXED);
    if (__atomic_load_n(&n->cut, __ATOMIC_RELAXED)) return 1;
    if (n->group == SG_CEL) return 0;   // vk_cel.c swaps these shaders: their draws stay
    return (n->group && __atomic_load_n(&G.off[n->group], __ATOMIC_RELAXED)) ||
           (n->effect && __atomic_load_n(&G.off[SG_PARTICLES], __ATOMIC_RELAXED));
}

int shader_groups_skip(uint64_t vs, uint64_t fs) {
    // code two groups share is in neither, so either stage alone says what a draw is
    const int by_vs = vs && off_by(vs), by_fs = fs && off_by(fs);
    return by_vs || by_fs;
}

// Once per present: the counts of the last second, and with TOTK_SHADER_CENSUS=<seconds> what drew, to the log.
void shader_groups_tick(void) {
    static unsigned seen = ~0u;
    static char last[256], cut[256];
    if (seen != cfg_set_version()) {   // the two test keys, also changed in play (TOTK_MENU_TEST_SET)
        seen = cfg_set_version();
        const char *census = cfg_get("TOTK_SHADER_CENSUS"), *off = cfg_get("TOTK_SHADER_GROUPS_OFF");
        G.census = census ? atoi(census) : 0;
        if (G.census) start_reading();
        if (!off) off = "";
        if (strncmp(off, last, sizeof last - 1)) {
            snprintf(last, sizeof last, "%s", off);
            for (int g = 1; g < SG_COUNT; g++) {
                const size_t n = strlen(group_words[g]);
                int named = 0;
                for (const char *at = last; at; at = strpbrk(at, ",+") ? strpbrk(at, ",+") + 1 : NULL)
                    named |= !strncmp(at, group_words[g], n) && (!at[n] || strchr(",+", at[n]));
                shader_group_set((ShaderGroup)g, named);
            }
        }
    }
    if (shader_groups_state() == SG_READY && strcmp(cut, last)) {
        snprintf(cut, sizeof cut, "%s", last);
        G.any_cut = 0;
        for (int i = 0; i < G.n_names; i++) {
            int hit = 0;
            for (const char *at = cut; at; at = strpbrk(at, ",+") ? strpbrk(at, ",+") + 1 : NULL) {
                const size_t n = strcspn(at, ",+");
                hit |= n > 3 && memchr(at, '/', n) && !strncmp(G.names[i].text, at, n);
            }
            __atomic_store_n(&G.names[i].cut, hit, __ATOMIC_RELAXED);
            G.any_cut |= hit;
        }
    }
    uint64_t t = plat_now_ns();
    if (t - G.counted < 1000000000ull || (!shader_groups_on && !G.census && !G.any_off && !G.any_cut)) return;
    static uint64_t census_at;
    G.counted = t;
    refresh_on();
    if (shader_groups_state() != SG_READY) return;
    int drawn[SG_COUNT] = {0};
    for (uint32_t i = 0; i < SLOTS; i++)
        if (__atomic_exchange_n(&G.ids_seen[i], 0, __ATOMIC_RELAXED)) {
            const Name *n = &G.names[G.slots[i].name - 1];
            drawn[n->group]++, drawn[SG_PARTICLES] += n->effect;
        }
    memcpy(G.drawn, drawn, sizeof drawn);
    if (!G.census || t - census_at < (uint64_t)G.census * 1000000000ull) return;
    census_at = t;
    rt_log("shader census: %u draws without an id, %u of shaders no archive holds", __atomic_exchange_n(&G.unnamed, 0, __ATOMIC_RELAXED),
           __atomic_exchange_n(&G.unknown, 0, __ATOMIC_RELAXED));
    for (int i = 0; i < G.n_names; i++) {
        uint32_t d = __atomic_exchange_n(&G.names[i].draws, 0, __ATOMIC_RELAXED);
        if (d) rt_log("shader census: %7u %s [%s]", d, G.names[i].text, group_words[G.names[i].group]);
    }
}
