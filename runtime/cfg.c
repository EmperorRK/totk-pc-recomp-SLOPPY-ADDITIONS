// The settings while the game runs: what the environment and totk.ini say, what a look preset or the effects bypass lays
// over it, and what holds when nobody says anything.
//
// Every setting is one Setting, found through its name's hash. All of cfg_table.c gets one at the first use; a name that is
// in no table gets one when totk.ini or cfg_set brings it. None ever goes away, and a value that is replaced is kept, so
// readers need no lock: they take a pointer that stays good. Writers take write_lock.
#include "cfg.h"

#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg_ini.h"
#include "cfg_own.h"
#include "host.h"
#include "platform/platform.h"

#define COUNT(a) (sizeof(a) / sizeof *(a))
#define READ(p) __atomic_load_n(p, __ATOMIC_ACQUIRE)
#define PUBLISH(p, v) __atomic_store_n(p, v, __ATOMIC_RELEASE)

enum { SAVED, WRITE, TAKE_OUT };   // what the next save does with a setting's line in totk.ini
enum { FADE_STEPS = 32, FADE_ROOM = 16 };

typedef struct Setting {
    const char *var;        // TOTK_NAME
    const char *key;        // NAME: the same text without the prefix
    const CfgMeta *row;     // NULL: not in the menu
    const char *section;
    struct Setting *group;  // the setting that decides for this one (GROUPS), itself for that one; NULL: none
    const char *bypassed;   // its value while the effects bypass is on; NULL: the bypass leaves it alone
    int inventory;          // off while INVENTORY_PLUS is
    const char *value;      // the player's, from totk.ini or cfg_set
    int next_save, touched;
    const char *over;       // a look preset's
    char (*fade)[FADE_ROOM];
    unsigned fade_at;
    struct Setting *same_hash, *next;   // next: in the order in which they got a value or were reset
} Setting;

static Setting *by_hash[2048];
static Setting *first_touched, **last_touched = &first_touched;
static Setting *inventory_plus;
static PlatMutex write_lock = PLAT_MUTEX_INIT;
static unsigned version, set_version;
static int bypass_on, overlaid, save_failed;

// ---- groups of settings

// Switches of the renderer that only help together have one setting. The code asks for each part by a name of its own and
// gets the setting's value. The parts' names mean nothing in totk.ini or the environment.
static const struct { const char *part, *decides; } GROUPS[] = {
    {"DRAWREST", "DRAW_MEMO"},
    {"DESCWRITE", "REC_COPY"}, {"MAINCOPY", "REC_COPY"}, {"ENDHAND", "REC_COPY"},
};

// The menu's Inventory+ page: while its switch is off each of these reads as "0", which is off for all of them, and
// totk.ini keeps what the player chose for when it is on again. cfg_get, which the menu's rows show, still gives that.
static const char *const INVENTORY[] = {
    "INV_CAM", "DURABILITY_NUMBERS", "FAST_QUICK_MENU", "ARMOR_BROWSER", "ARMOR_PREVIEW", "ARMOR_SETS", "FULL_SET_BONUS",
    "MUTE_POUCH_FULL_CUE",
};

// The effects bypass (fx_bypass.c): every effect the port adds to the picture, with the value that leaves the game's own
// look. A new effect takes a row here. What is read only at start, the shadow maps' size and reach, the resolution, the
// upscaler and HDR are no effects laid over the picture and are not here.
static const struct { const char *key, *value; } BYPASS[] = {
    {"COLOR_BYPASS", "1"},    {"SMAA", "off"},         {"MSAA", "off"},          {"FXAA", "1"},
    {"CEL_SHADING", "1"},     {"EYE_LIGHT", "0"},      {"GTAO_QUALITY", "off"},  {"SSR_QUALITY", "off"},
    {"SSGI_QUALITY", "off"},  {"HWRT", "off"},         {"RTGI", "0"},            {"CONTACT_SHADOWS", "0"},
    {"PCSS", "0"},            {"SUN_SHAFTS", "0"},     {"LIGHT_BEAMS", "0"},     {"WORLD_LIGHTS", "0"},
    {"FOG", "100"},           {"MOTION_BLUR", "0"},    {"HIDE_LENS_FLARE", "0"}, {"DOF_ENABLE", "off"},
    {"SCENE_SHARPEN", "0"},   {"GAME_AO", "100"},
    {"WATERCOLOR", "0"},
    {"DEPTH_COLOR", "0"}, {"DEPTH_FOG", "0"}, {"DEPTH_VIEW", "off"},
    {"AUTO_EXPOSURE", "0"},
    {"LENS_FLARE", "100"},    {"VFOG", "0"},           {"CLOUD_SHADOWS", "0"},
    {"SKY_BRIGHTNESS", "100"}, {"SKY_SATURATION", "100"}, {"SKY_TINT", "0"},
    {"ENV_BRIGHTNESS", "100"}, {"ENV_SATURATION", "100"}, {"ENV_TINT", "0"},
    {"PARTICLES_FIREFLIES", "0"}, {"PARTICLES_BUTTERFLIES", "0"}, {"PARTICLES_LEAVES", "0"}, {"PARTICLES_ASH", "0"},
    {"PARTICLES_SNOW", "0"},  {"EMITTERS", "0"},       {"RAIN_LENS", "0"},       {"RAIN_DRIPS", "0"},
    {"WET_SURFACES", "0"},    {"WATER_WAVES", "0"},    {"WATER_CLARITY", "0"},   {"WATER_TINT", "0"},
    {"WATER_CAUSTICS", "0"},  {"WATER_RAIN", "0"},     {"WATER_FOAM", "0"},    {"WATER_GLOW", "0"},
};

// ---- finding a setting

static Setting **chain(const char *key, size_t n) {
    uint32_t h = 0;
    for (size_t i = 0; i < n; i++) h = (h ^ (unsigned char)cfg_upper(key[i])) * 0x9E3779B1u, h ^= h >> 15;
    return &by_hash[h % COUNT(by_hash)];
}

static Setting *look_up(const char *key, size_t n) {
    for (Setting *s = READ(chain(key, n)); s; s = s->same_hash)
        if (cfg_same(key, n, s->key)) return s;
    return NULL;
}

// A new setting, complete before a reader can meet it. Under write_lock.
static Setting *add(Setting *s, const char *key, size_t n) {
    char *var = malloc(CFG_PREFIX_LEN + n + 1);
    if (!s) s = calloc(1, sizeof *s);
    if (!var || !s) rt_fatal("cfg: out of memory");
    memcpy(var, CFG_PREFIX, CFG_PREFIX_LEN);
    for (size_t i = 0; i < n; i++) var[CFG_PREFIX_LEN + i] = cfg_upper(key[i]);
    var[CFG_PREFIX_LEN + n] = 0;
    s->var = var, s->key = var + CFG_PREFIX_LEN;
    Setting **at = chain(key, n);
    s->same_hash = *at;
    PUBLISH(at, s);
    return s;
}

static Setting *in_table(const char *key) {
    Setting *s = look_up(key, strlen(key));
    if (!s) rt_fatal("cfg: %s is in a group and not in the settings table", key);
    return s;
}

static Setting *table;   // cfg_rows, then cfg_names

static void build(void) {
    Setting *all = calloc((size_t)(cfg_row_count + cfg_name_count), sizeof *all);
    if (!all) rt_fatal("cfg: out of memory");
    for (int i = 0; i < cfg_row_count; i++) {
        all[i].row = &cfg_rows[i], all[i].section = cfg_rows[i].section;
        add(&all[i], cfg_rows[i].key, strlen(cfg_rows[i].key));
    }
    for (int i = 0; i < cfg_name_count; i++) {
        Setting *s = &all[cfg_row_count + i];
        s->section = cfg_names[i].section;
        add(s, cfg_names[i].key, strlen(cfg_names[i].key));
    }
    for (size_t i = 0; i < COUNT(GROUPS); i++) {
        Setting *lead = in_table(GROUPS[i].decides), *part = look_up(GROUPS[i].part, strlen(GROUPS[i].part));
        if (!part) part = add(NULL, GROUPS[i].part, strlen(GROUPS[i].part));
        lead->group = part->group = lead;
    }
    for (size_t i = 0; i < COUNT(INVENTORY); i++) in_table(INVENTORY[i])->inventory = 1;
    for (size_t i = 0; i < COUNT(BYPASS); i++) in_table(BYPASS[i].key)->bypassed = BYPASS[i].value;
    inventory_plus = in_table("INVENTORY_PLUS");
    PUBLISH(&table, all);
}

static void ready(void) {
    static PlatMutex once = PLAT_MUTEX_INIT;
    if (READ(&table)) return;
    plat_mutex_lock(&once);
    if (!table) build();
    plat_mutex_unlock(&once);
}

static Setting *setting(const char *key, size_t n) {
    ready();
    return look_up(key, n);
}

static int has_prefix(const char *name) { return !strncmp(name, CFG_PREFIX, CFG_PREFIX_LEN); }

// By a name with or without TOTK_, in any case; NULL when nobody ever spoke of it.
static Setting *named(const char *name) {
    size_t n = strlen(name);
    if (n >= CFG_PREFIX_LEN && cfg_same(name, CFG_PREFIX_LEN, CFG_PREFIX)) name += CFG_PREFIX_LEN, n -= CFG_PREFIX_LEN;
    return setting(name, n);
}

const CfgMeta *cfg_meta(const char *key) {
    const Setting *s = named(key);
    return s ? s->row : NULL;
}
const CfgMeta *cfg_meta_at(int i) { return i >= 0 && i < cfg_row_count ? &cfg_rows[i] : NULL; }
int cfg_inventory_member(const char *name) {
    const Setting *s = named(name);
    return s && s->inventory && cfg_same(name, CFG_PREFIX_LEN, CFG_PREFIX);
}

// ---- reading: the player's own, then what this machine or the table has instead

static const char *raw(const char *name, const Setting *s) {
    if (s && s->group) name = s->group->var, s = s->group;
    const char *e = getenv(name);
    return e || !s ? e : READ(&s->value);
}

const char *cfg_raw(const char *name) {
    return raw(name, has_prefix(name) ? setting(name + CFG_PREFIX_LEN, strlen(name + CFG_PREFIX_LEN)) : NULL);
}

// TOTK_COOP while nobody gives it: what the Online tab's settings come to.
static const char *coop_from_tab(void) {
    static _Thread_local char out[192];
    const char *mode = cfg_online() ? cfg_raw("TOTK_COOP_MODE") : NULL, *port = cfg_raw("TOTK_COOP_PORT");
    const char *host = cfg_raw("TOTK_COOP_HOST");
    int n = port && *port ? atoi(port) : 0;
    if (n < 1 || n > 65535) n = 5578;
    if (mode && cfg_same(mode, strlen(mode), "HOST")) snprintf(out, sizeof out, "host:%d", n);
    else if (mode && cfg_same(mode, strlen(mode), "JOIN"))
        snprintf(out, sizeof out, "join:%.128s:%d", host && *host ? host : "127.0.0.1", n);
    else return NULL;
    return out;
}

const char *cfg_get(const char *name) {
    if (!has_prefix(name)) return getenv(name);
    const char *key = name + CFG_PREFIX_LEN;
    const Setting *s = setting(key, strlen(key));
    const char *v = raw(name, s);
    if (cfg_same(key, strlen(key), "COOP")) {
        if (!RT_ONLINE) return NULL;
        const char *tab = v && *v ? NULL : coop_from_tab();
        if (tab) return tab;
    }
    if (s && s->group && !(v && *v)) return s->group->row ? s->group->row->def : v;
    return v ? v : cfg_device_default(key);
}

const char *cfg_stored(const char *name) {
    const Setting *s = named(name);
    if (cfg_inventory_member(name)) {
        const char *on = cfg_get(inventory_plus->var);
        if (on && !strcmp(on, "0")) return "0";
    }
    const char *v = cfg_get(name);
    if (v && *v) return v;
    if (!s || !s->row) rt_fatal("cfg: %s has no row in the settings table", name);
    return s->row->def;
}

static const char *over(const Setting *s) { return s && READ(&overlaid) ? READ(&s->over) : NULL; }

const char *cfg_own_value(const char *name) {
    const char *o = over(named(name));
    return o ? o : cfg_stored(name);
}

const char *cfg_value(const char *name) {
    const Setting *s = cfg_effects_bypass() ? named(name) : NULL;
    return s && s->bypassed ? s->bypassed : cfg_own_value(name);
}

int cfg_overlaid(const char *name) { return over(named(name)) != NULL; }
int cfg_from_env(const char *name) { return getenv(name) != NULL; }
int cfg_stored_is_set(const char *name) { return cfg_raw(name) != NULL; }
// A preset that covers a setting sets it when it moves it away from its default, as a line in totk.ini would.
int cfg_is_set(const char *name) {
    const char *o = over(named(name));
    return o ? strcmp(o, cfg_meta(name)->def) != 0 : cfg_stored_is_set(name);
}

// ---- values as numbers. Text that is none gives the default.

static double as_double(const char *name, const char *text) {
    const CfgMeta *m;
    char *end;
    double d = strtod(text, &end);
    if (end != text && !*end && isfinite(d)) return d;
    return (m = cfg_meta(name)) ? strtod(m->def, NULL) : 0;
}

static int as_int(const char *name, const char *text) {
    char *end;
    long long n = strtoll(text, &end, 10);   // past its range it stops at the ends, which int has not either
    if (end != text && !*end && n >= INT_MIN && n <= INT_MAX) return (int)n;
    if (*end == '.' && cfg_overlaid(name)) return (int)lround(as_double(name, text));   // a whole number while it fades
    const CfgMeta *m = cfg_meta(name);
    return m ? (int)strtod(m->def, NULL) : 0;
}

int cfg_int(const char *name) { return as_int(name, cfg_value(name)); }
int cfg_own_int(const char *name) { return as_int(name, cfg_own_value(name)); }
int cfg_stored_int(const char *name) { return as_int(name, cfg_stored(name)); }
double cfg_double(const char *name) { return as_double(name, cfg_value(name)); }
double cfg_own_double(const char *name) { return as_double(name, cfg_own_value(name)); }
double cfg_stored_double(const char *name) { return as_double(name, cfg_stored(name)); }
static int as_bool(const char *text) { return strcmp(text, "0") != 0; }
int cfg_bool(const char *name) { return as_bool(cfg_value(name)); }
int cfg_own_bool(const char *name) { return as_bool(cfg_own_value(name)); }
int cfg_stored_bool(const char *name) { return as_bool(cfg_stored(name)); }

int cfg_online(void) { return RT_ONLINE && RT_V143 && cfg_bool("TOTK_ONLINE_TAB"); }

const char *cfg_scene_upscaler(void) {
    static const char *const engines[] = {"dlss", "fsr3", "fsr4", "taa"};
    if (!cfg_is_set("TOTK_SCENE_UPSCALER")) return cfg_bool("TOTK_DLAA") ? "dlss" : "off";   // totk.ini from before it
    const char *v = cfg_value("TOTK_SCENE_UPSCALER");
    for (size_t i = 0; i < COUNT(engines); i++)
        if (!strcmp(v, engines[i])) return engines[i];
    return "off";
}

// ---- changing

unsigned cfg_version(void) { return READ(&version); }
unsigned cfg_set_version(void) { return READ(&set_version); }
// After the change itself, so whoever sees the new number finds the new values.
static void tell_readers(int player) {
    if (player) __atomic_add_fetch(&set_version, 1, __ATOMIC_RELEASE);
    __atomic_add_fetch(&version, 1, __ATOMIC_RELEASE);
}

static const char *copy(const char *s, size_t n) {
    char *c = malloc(n + 1);
    if (!c) rt_fatal("cfg: out of memory");
    memcpy(c, s, n);
    c[n] = 0;
    return c;
}

static Setting *touch(const char *key, size_t n) {   // under write_lock
    Setting *s = setting(key, n);
    if (!s) s = add(NULL, key, n);
    if (!s->touched) {
        s->touched = 1;
        PUBLISH(last_touched, s);
        last_touched = &s->next;
    }
    return s;
}

static void change(Setting *s, const char *value, size_t n) {
    PUBLISH(&s->value, copy(value, n));
    s->next_save = WRITE;
}

void cfg_set(const char *name, const char *value) {
    if (!value || !has_prefix(name)) return;
    name += CFG_PREFIX_LEN;
    plat_mutex_lock(&write_lock);
    Setting *s = touch(name, strlen(name));
    if (!s->value || strcmp(s->value, value)) change(s, value, strlen(value));
    tell_readers(1);
    plat_mutex_unlock(&write_lock);
}

int cfg_reset(const char *const *keys, int n) {
    int done = 0;
    plat_mutex_lock(&write_lock);
    for (int i = 0; i < n; i++) {
        const char *key = keys[i];
        if (cfg_same(key, strnlen(key, CFG_PREFIX_LEN), CFG_PREFIX)) key += CFG_PREFIX_LEN;
        Setting *s = setting(key, strlen(key));
        if (!s) s = add(NULL, key, strlen(key));
        if (getenv(s->var)) continue;   // it would win all the same, so the line stays
        touch(key, strlen(key));
        done += s->value != NULL;
        PUBLISH(&s->value, NULL);
        s->next_save = TAKE_OUT;   // also without a value: the file can have "key ="
    }
    if (done) tell_readers(1);
    plat_mutex_unlock(&write_lock);
    return done;
}

int cfg_effects_bypass(void) { return READ(&bypass_on); }
void cfg_effects_bypass_set(int on) {
    PUBLISH(&bypass_on, on != 0);
    tell_readers(0);
}

// A look preset's text values repeat, so each is kept once, for good.
static const char *kept(const char *v) {
    static struct Kept { struct Kept *next; const char *text; } *all;
    for (struct Kept *k = all; k; k = k->next)
        if (!strcmp(k->text, v)) return k->text;
    struct Kept *k = malloc(sizeof *k);
    if (!k) rt_fatal("cfg: out of memory");
    *k = (struct Kept){all, copy(v, strlen(v))};
    all = k;
    return k->text;
}

int cfg_overlay_set(const CfgMeta *m, const char *value, int passing) {
    if (!(m->live & CFG_LOOK)) return 0;
    ready();
    Setting *s = &table[m - cfg_rows];
    if (value && getenv(s->var)) value = NULL;
    plat_mutex_lock(&write_lock);
    const char *before = s->over;
    int differs = value && before ? strcmp(value, before) != 0 : value != before;
    if (differs) {
        if (value && passing && strlen(value) < FADE_ROOM) {
            // The numbers of a fade take turns in a few places: a reader parses one at once, long before its turn is over.
            if (!s->fade && !(s->fade = calloc(FADE_STEPS, sizeof *s->fade))) rt_fatal("cfg: out of memory");
            value = strcpy(s->fade[s->fade_at++ % FADE_STEPS], value);
        } else if (value) value = kept(value);
        PUBLISH(&s->over, value);
        __atomic_add_fetch(&overlaid, (value != NULL) - (before != NULL), __ATOMIC_RELEASE);
    }
    plat_mutex_unlock(&write_lock);
    return differs;
}
void cfg_overlay_commit(void) { tell_readers(0); }

static int by_key(const void *a, const void *b) { return strcmp((*(Setting *const *)a)->key, (*(Setting *const *)b)->key); }

void cfg_each_active(void (*cb)(const char *key, const char *value, int from_env, void *ctx), void *ctx) {
    ready();
    for (const Setting *s = READ(&first_touched); s; s = READ(&s->next)) {
        const char *v = READ(&s->value);
        if (v) cb(s->key, v, 0, ctx);
    }
    int n = cfg_row_count + cfg_name_count;
    Setting **all = malloc((size_t)n * sizeof *all);
    if (!all) return;
    for (int i = 0; i < n; i++) all[i] = &table[i];
    qsort(all, (size_t)n, sizeof *all, by_key);
    for (int i = 0; i < n; i++) {
        const char *v = getenv(all[i]->var);
        if (v) cb(all[i]->key, v, 1, ctx);
    }
    free(all);
}

// ---- totk.ini

static void forget(void) {
    for (Setting *s = first_touched, *next; s; s = next) {
        next = s->next;
        s->value = NULL, s->next_save = SAVED, s->touched = 0, s->next = NULL;
    }
    first_touched = NULL, last_touched = &first_touched;
}

static const char *loaded(const char *key) { return setting(key, strlen(key))->value; }

// Names and values of older versions. They count as what they stood for, and the next save writes that. A line of the new
// setting wins.
static void moved(void) {
    // Until 0.1.9 the Xbox prompts were a pad layout. (The environment may still say so: input_map.c.)
    const char *was = loaded("PAD_LAYOUT"), *prompts = loaded("PROMPTS");
    if (was && cfg_same(was, strlen(was), "XBOX_PROMPTS")) {
        change(touch("PAD_LAYOUT", 10), "nintendo", 8);
        if (!prompts) change(touch("PROMPTS", 7), "xbox", 4);
        rt_log("cfg: totk.ini pad_layout = xbox_prompts is read as pad_layout = nintendo and prompts = %s",
               prompts ? prompts : "xbox");
    }
    // Until 1.8.0 three speeds were cheats: on or off for climbing (2.5 times) and swimming (3 times), and for the glider
    // the length of a step, which is 0.35 in the game. movement.c has a factor for each now.
    static const struct { const char *cheat, *speed, *on; } speeds[] = {
        {"CHEAT_CLIMB_SPEED", "SPEED_CLIMB", "2.5"}, {"CHEAT_SWIM_SPEED", "SPEED_SWIM", "3"}, {"CHEAT_GLIDER", "SPEED_GLIDER", NULL}};
    for (size_t i = 0; i < COUNT(speeds); i++) {
        if (!(was = loaded(speeds[i].cheat))) continue;
        double step = strtod(was, NULL);
        char factor[16];
        snprintf(factor, sizeof factor, "%.1f", fmin(step / 0.35, 10));
        const char *now = speeds[i].on ? speeds[i].on : factor;
        if (step > 0 && !loaded(speeds[i].speed)) {
            change(touch(speeds[i].speed, strlen(speeds[i].speed)), now, strlen(now));
            rt_log("cfg: totk.ini %s = %s is read as %s = %s", speeds[i].cheat, was, speeds[i].speed, now);
        }
        Setting *old = setting(speeds[i].cheat, strlen(speeds[i].cheat));
        old->value = NULL, old->next_save = TAKE_OUT;
    }
}

int cfg_load(const char *path) {
    uint64_t size = 0;
    ready();
    forget();
    char *file = (char *)plat_file_read(path, &size);
    if (!file) return 0;
    IniReader r = ini_reader(file, size);
    IniSpan key, value;
    for (IniLine l; ini_next(&r, &l);) {
        int is = ini_read(&l, &key, &value);
        if (is == INI_BROKEN) rt_log("cfg: totk.ini line %d: no '=' in '%.*s'", l.number, (int)l.text.n, l.text.at);
        if (is != INI_SETTING || !key.n) continue;
        const Setting *s = look_up(key.at, key.n);
        int cheat = key.n >= 6 && cfg_same(key.at, 6, "CHEAT_");   // a cheat file's own (cheats.c, tools/cheats.py)
        if (!cheat && !(s && s >= table && s < table + cfg_row_count + cfg_name_count))
            rt_log("cfg: totk.ini line %d: unknown key '%.*s'", l.number, (int)key.n, key.at);
        if (value.n) touch(key.at, key.n)->value = copy(value.at, value.n);   // "key =" leaves the default
    }
    free(file);
    moved();
    return 1;
}

static int save(const char *path) {   // under write_lock
    int n = 0, i = 0, ok = 0;
    for (const Setting *s = first_touched; s; s = s->next) n += s->next_save != SAVED;
    if (!n) return 1;
    uint64_t size = 0;
    char *file = (char *)plat_file_read(path, &size);
    if (!file && plat_file_exists(path) && plat_file_size(path) != 0) {
        rt_log("cfg: cannot read %s, nothing written", path);   // a new file would lose every line of this one
        return 0;
    }
    IniChange *c = malloc((size_t)n * sizeof *c);
    if (!c) rt_fatal("cfg: out of memory writing totk.ini");
    for (const Setting *s = first_touched; s; s = s->next)
        if (s->next_save != SAVED)
            c[i++] = (IniChange){s->key, s->next_save == WRITE ? s->value : NULL,
                                 s->section ? s->section : !strncmp(s->key, "CHEAT_", 6) ? "cheats" : NULL};
    size_t new_size = 0;
    char *edited = ini_edit(file ? file : "", file ? size : 0, c, n, &new_size);
    if (!edited) rt_fatal("cfg: out of memory writing totk.ini");
    ok = plat_file_write_atomic(path, edited, new_size);
    if (!ok) rt_log("cfg: cannot write %s", path);
    for (Setting *s = first_touched; ok && s; s = s->next) s->next_save = SAVED;
    free(edited), free(c), free(file);
    return ok;
}

int cfg_save_to(const char *path) {
    plat_mutex_lock(&write_lock);
    int ok = save(path);
    PUBLISH(&save_failed, !ok);
    plat_mutex_unlock(&write_lock);
    return ok;
}

int cfg_last_save_ok(void) { return !READ(&save_failed); }

// totk.ini next to the program; NULL when that has no path to be had.
static const char *ini_path(void) {
    static char path[PLAT_PATH_MAX];
    static const char name[] = "totk.ini";
    char exe[PLAT_PATH_MAX];
    if (*path) return path;
    if (!plat_exe_path(exe, sizeof exe)) return NULL;
    char *cut = plat_last_sep(exe);
    if (!cut || (size_t)(cut + 1 - exe) + sizeof name > sizeof path) return NULL;
    strcpy(cut + 1, name);
    return strcpy(path, exe);
}

int cfg_save(void) {
    const char *path = ini_path();
    if (path) return cfg_save_to(path);
    PUBLISH(&save_failed, 1);
    return 0;
}

void cfg_init(void) {
    const char *path = ini_path();
    if (path && !cfg_load(path)) rt_log("cfg: no settings file at %s", path);
    else if (path) {
        int n = 0;
        for (const Setting *s = first_touched; s; s = s->next) n++;
        rt_log("cfg: read %s: %d keys", path, n);
        for (const Setting *s = first_touched; s; s = s->next)
            if (getenv(s->var)) rt_log("cfg: %s is set in the environment and overrides totk.ini", s->var);
    }
    cfg_device_init();
}
