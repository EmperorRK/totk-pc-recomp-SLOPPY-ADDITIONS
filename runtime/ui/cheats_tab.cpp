// The Cheats tab of the in-game menu: the port's own switches first (native_cheats.c, docs/cheats-native.md), each a
// code patch set it switches live, then the cheats of the mods' cheat files (cheats.c): a heading per mod in the Mods
// tab's order, a row per cheat in file order and a line per group label of the file; a cheat that cannot be switched
// here is greyed out with the reason. While code cheats wait for a rebuild, a row on top restarts the game into it.
// On top, Link and enemies (player_cheats.c), then the World group (world_env.c): time of day, weather and the Blood Moon's sky;
// the Movement and Stamina groups (movement_rows.cpp: Link's speeds and what his actions cost); then the Spawn group
// (spawner.c): the actor spawner; and the Randomizer group (randomizer.c).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>

#include "imgui.h"
#include "ui/option_rows.h"

extern "C" {
#include "animals_calm.h"
#include "cfg.h"
#include "cheats.h"
#include "spawner.h"
#include "native_cheats.h"
#include "player_cheats.h"
#include "ui_text.h"
#include "world_env.h"
}

// The texts of the native switches, in native_cheats.h's order: one line per switch, and the same order the patch sets
// are declared in (recomp/patches-v121.txt for 1.2.1, patches-v143.txt for 1.4.3). A switch added there without a text
// here shows the "not in this build" pair rather than an empty row.
static void native_texts(int i, UiTextId *label, UiTextId *desc) {
    switch (i) {
    case 0: *label = UI_MENU_NATIVE_ARROWS, *desc = UI_MENU_NATIVE_ARROWS_DESC; break;
    case 1: *label = UI_MENU_NATIVE_HEALTH, *desc = UI_MENU_NATIVE_HEALTH_DESC; break;
    case 2: *label = UI_MENU_NATIVE_DURABILITY, *desc = UI_MENU_NATIVE_DURABILITY_DESC; break;
    case 3: *label = UI_MENU_NATIVE_STAMINA, *desc = UI_MENU_NATIVE_STAMINA_DESC; break;
    case 4: *label = UI_MENU_NATIVE_ZONAI, *desc = UI_MENU_NATIVE_ZONAI_DESC; break;
    case 5: *label = UI_MENU_NATIVE_FOOD, *desc = UI_MENU_NATIVE_FOOD_DESC; break;
    case 6: *label = UI_MENU_NATIVE_SHOPPING, *desc = UI_MENU_NATIVE_SHOPPING_DESC; break;
    case 7: *label = UI_MENU_NATIVE_BATTERY, *desc = UI_MENU_NATIVE_BATTERY_DESC; break;
    case 8: *label = UI_MENU_NATIVE_TIMESTOP, *desc = UI_MENU_NATIVE_TIMESTOP_DESC; break;
    case 9: *label = UI_MENU_NATIVE_FALL, *desc = UI_MENU_NATIVE_FALL_DESC; break;
    case 10: *label = UI_MENU_NATIVE_STEALTH, *desc = UI_MENU_NATIVE_STEALTH_DESC; break;
    case 11: *label = UI_MENU_NATIVE_AMIIBO, *desc = UI_MENU_NATIVE_AMIIBO_DESC; break;
    case 12: *label = UI_MENU_NATIVE_HORSE_STAMINA, *desc = UI_MENU_NATIVE_HORSE_STAMINA_DESC; break;
    case 13: *label = UI_MENU_NATIVE_TEMPERATURE, *desc = UI_MENU_NATIVE_TEMPERATURE_DESC; break;
    case 14: *label = UI_MENU_NATIVE_GLOOM, *desc = UI_MENU_NATIVE_GLOOM_DESC; break;
    case 15: *label = UI_MENU_NATIVE_SAGE_CD, *desc = UI_MENU_NATIVE_SAGE_CD_DESC; break;
    case 16: *label = UI_MENU_NATIVE_WEAPON_CHARGE, *desc = UI_MENU_NATIVE_WEAPON_CHARGE_DESC; break;
    case 17: *label = UI_MENU_NATIVE_BOW_CHARGE, *desc = UI_MENU_NATIVE_BOW_CHARGE_DESC; break;
    case 18: *label = UI_MENU_NATIVE_QUICKFIRE, *desc = UI_MENU_NATIVE_QUICKFIRE_DESC; break;
    case 19: *label = UI_MENU_NATIVE_SWORD_BEAM, *desc = UI_MENU_NATIVE_SWORD_BEAM_DESC; break;
    case 20: *label = UI_MENU_NATIVE_NO_SLIP, *desc = UI_MENU_NATIVE_NO_SLIP_DESC; break;
    case 21: *label = UI_MENU_NATIVE_DIVE_BOOST, *desc = UI_MENU_NATIVE_DIVE_BOOST_DESC; break;
    case 22: *label = UI_MENU_NATIVE_JUMP_HIGHER, *desc = UI_MENU_NATIVE_JUMP_HIGHER_DESC; break;
    case 23: *label = UI_MENU_NATIVE_ALWAYS_RUN, *desc = UI_MENU_NATIVE_ALWAYS_RUN_DESC; break;
    case 24: *label = UI_MENU_NATIVE_ZONAI_DURATION, *desc = UI_MENU_NATIVE_ZONAI_DURATION_DESC; break;
    case 25: *label = UI_MENU_NATIVE_BUFF_TIMER, *desc = UI_MENU_NATIVE_BUFF_TIMER_DESC; break;
    case 26: *label = UI_MENU_NATIVE_FREE_UPGRADES, *desc = UI_MENU_NATIVE_FREE_UPGRADES_DESC; break;
    case 27: *label = UI_MENU_NATIVE_SHOW_SHRINES, *desc = UI_MENU_NATIVE_SHOW_SHRINES_DESC; break;
    case 28: *label = UI_MENU_NATIVE_SHOW_KOROKS, *desc = UI_MENU_NATIVE_SHOW_KOROKS_DESC; break;
    case 29: *label = UI_MENU_NATIVE_ZONAI_LIMIT, *desc = UI_MENU_NATIVE_ZONAI_LIMIT_DESC; break;
    case 30: *label = UI_MENU_NATIVE_BLOOD_MOON, *desc = UI_MENU_NATIVE_BLOOD_MOON_DESC; break;
    case 31: *label = UI_MENU_NATIVE_SHIELD_SURF, *desc = UI_MENU_NATIVE_SHIELD_SURF_DESC; break;
    case 32: *label = UI_MENU_NATIVE_MASK, *desc = UI_MENU_NATIVE_MASK_DESC; break;
    case 33: *label = UI_MENU_NATIVE_FAIRIES, *desc = UI_MENU_NATIVE_FAIRIES_DESC; break;
    case 34: *label = UI_MENU_NATIVE_NO_FAIRY, *desc = UI_MENU_NATIVE_NO_FAIRY_DESC; break;
    case 35: *label = UI_MENU_NATIVE_ARROW_MATERIALS, *desc = UI_MENU_NATIVE_ARROW_MATERIALS_DESC; break;
    default: *label = UI_MENU_NATIVE_UNAVAILABLE, *desc = UI_MENU_NATIVE_UNAVAILABLE_DESC; break;
    }
}

// The multi-value switches, in native_cheats.c's choice table order: a selector row (option_rows.h opt_choice_text)
static void native_choice_texts(int i, UiTextId *label, UiTextId *desc) {
    switch (i) {
    case 0: *label = UI_MENU_NATIVE_PICKUP, *desc = UI_MENU_NATIVE_PICKUP_DESC; break;
    case 1: *label = UI_MENU_NATIVE_AMIIBO_DROPS, *desc = UI_MENU_NATIVE_AMIIBO_DROPS_DESC; break;
    case 2: *label = UI_MENU_NATIVE_ATTACK_SPEED, *desc = UI_MENU_NATIVE_ATTACK_SPEED_DESC; break;
    case 3: *label = UI_MENU_NATIVE_DAY_LENGTH, *desc = UI_MENU_NATIVE_DAY_LENGTH_DESC; break;
    default: *label = UI_MENU_NATIVE_UNAVAILABLE, *desc = UI_MENU_NATIVE_UNAVAILABLE_DESC; break;
    }
}

void movement_rows(void);   // ui/movement_rows.cpp

// The World group: the settings world_env.c applies on the game thread. The hours are named as a clock shows them.
static void world_rows(void) {
    opt_group(UI_MENU_WORLD_GROUP);
    static char hours[24][8];
    static const char *values[26], *names[26];
    values[0] = "game", names[0] = menu_text(UI_MENU_WORLD_TIME_GAME);
    values[1] = "hold", names[1] = menu_text(UI_MENU_WORLD_TIME_HOLD);
    for (int h = 0; h < 24; h++) {
        static char nums[24][4];
        snprintf(nums[h], sizeof nums[h], "%d", h);
        snprintf(hours[h], sizeof hours[h], "%02d:00", h);
        values[2 + h] = nums[h], names[2 + h] = hours[h];
    }
    bool ok = world_env_supported();
    if (!ok) opt_disable_next(UI_MENU_NATIVE_UNAVAILABLE);
    opt_choice_list("TOTK_WORLD_TIME", UI_MENU_WORLD_TIME, values, names, 26, UI_MENU_WORLD_TIME_DESC);
    const char *hour = cfg_value("TOTK_WORLD_TIME");
    if (hour && *hour >= '0' && *hour <= '9') {
        if (!ok) opt_disable_next(UI_MENU_NATIVE_UNAVAILABLE);
        opt_slider("TOTK_WORLD_TIME_MIN", UI_MENU_WORLD_TIME_MIN, 0, 59, UI_MENU_WORLD_TIME_MIN_DESC, 1, "%.0f");
    }
    static const UiTextId weathers[] = {UI_MENU_WORLD_WEATHER_GAME, UI_MENU_WORLD_WEATHER_CLEAR,
                                        UI_MENU_WORLD_WEATHER_CLOUDY, UI_MENU_WORLD_WEATHER_RAIN,
                                        UI_MENU_WORLD_WEATHER_HEAVY_RAIN, UI_MENU_WORLD_WEATHER_SNOW,
                                        UI_MENU_WORLD_WEATHER_HEAVY_SNOW, UI_MENU_WORLD_WEATHER_THUNDERSTORM,
                                        UI_MENU_WORLD_WEATHER_THUNDER_RAIN, UI_MENU_WORLD_WEATHER_SUNSHOWER};
    if (!ok) opt_disable_next(UI_MENU_NATIVE_UNAVAILABLE);
    opt_choice("TOTK_WORLD_WEATHER", UI_MENU_WORLD_WEATHER, weathers, 10, UI_MENU_WORLD_WEATHER_DESC);
    static const UiTextId freq[] = {UI_MENU_WEATHER_FREQ_NORMAL, UI_MENU_WEATHER_FREQ_LESS, UI_MENU_WEATHER_FREQ_MORE,   // in cfg_table.c's order
                                    UI_MENU_WEATHER_FREQ_NEVER, UI_MENU_WEATHER_FREQ_ALWAYS};
    static const UiTextId strength[] = {UI_MENU_WEATHER_FREQ_NORMAL, UI_MENU_WEATHER_RAIN_LIGHT, UI_MENU_WEATHER_RAIN_HEAVY};
    if (!ok) opt_disable_next(UI_MENU_NATIVE_UNAVAILABLE);
    opt_choice("TOTK_WEATHER_RAIN_FREQ", UI_MENU_WEATHER_RAIN_FREQ, freq, 5, UI_MENU_WEATHER_RAIN_FREQ_DESC);
    if (!ok) opt_disable_next(UI_MENU_NATIVE_UNAVAILABLE);
    opt_choice("TOTK_WEATHER_THUNDER_FREQ", UI_MENU_WEATHER_THUNDER_FREQ, freq, 5, UI_MENU_WEATHER_THUNDER_FREQ_DESC);
    if (!ok) opt_disable_next(UI_MENU_NATIVE_UNAVAILABLE);
    opt_choice("TOTK_WEATHER_RAIN_INTENSITY", UI_MENU_WEATHER_RAIN_INTENSITY, strength, 3, UI_MENU_WEATHER_RAIN_INTENSITY_DESC);
    static const UiTextId climates[] = {   // in cfg_table.c's order
        UI_MENU_WORLD_CLIMATE_GAME, UI_MENU_WORLD_CLIMATE_HYRULE_FIELD, UI_MENU_WORLD_CLIMATE_NORTH_HYRULE, UI_MENU_WORLD_CLIMATE_HEBRA,
        UI_MENU_WORLD_CLIMATE_TABANTA, UI_MENU_WORLD_CLIMATE_SNOWFIELD, UI_MENU_WORLD_CLIMATE_GERUDO_DESERT,
        UI_MENU_WORLD_CLIMATE_GERUDO_HIGHLANDS, UI_MENU_WORLD_CLIMATE_GERUDO_SNOW, UI_MENU_WORLD_CLIMATE_ELDIN,
        UI_MENU_WORLD_CLIMATE_DEATH_MOUNTAIN, UI_MENU_WORLD_CLIMATE_AKKALA, UI_MENU_WORLD_CLIMATE_LANAYRU,
        UI_MENU_WORLD_CLIMATE_HATENO, UI_MENU_WORLD_CLIMATE_FARON, UI_MENU_WORLD_CLIMATE_SOUTH_NECLUDA,
        UI_MENU_WORLD_CLIMATE_DARK_WOODS, UI_MENU_WORLD_CLIMATE_LOST_WOODS, UI_MENU_WORLD_CLIMATE_KOROK_FOREST,
        UI_MENU_WORLD_CLIMATE_SKY_ISLANDS, UI_MENU_WORLD_CLIMATE_HEBRA_SKY, UI_MENU_WORLD_CLIMATE_GERUDO_SKY,
        UI_MENU_WORLD_CLIMATE_DEPTHS};
    if (!ok) opt_disable_next(UI_MENU_NATIVE_UNAVAILABLE);
    opt_choice("TOTK_WORLD_CLIMATE", UI_MENU_WORLD_CLIMATE, climates, (int)(sizeof climates / sizeof *climates),
               UI_MENU_WORLD_CLIMATE_DESC);
    if (!ok) opt_disable_next(UI_MENU_NATIVE_UNAVAILABLE);
    opt_slider("TOTK_WORLD_CLOUDS", UI_MENU_WORLD_CLOUDS, 0, 20, UI_MENU_WORLD_CLOUDS_DESC, 1, "%.0f");
    if (!ok) opt_disable_next(UI_MENU_NATIVE_UNAVAILABLE);
    opt_slider("TOTK_WORLD_BLOOD_SKY", UI_MENU_WORLD_BLOOD_SKY, 0, 100, UI_MENU_WORLD_BLOOD_SKY_DESC, 10, "%.0f %%");
}

// One of Link's values: the slider shows what he has (now, in the slider's unit) and a move asks for unit times as much.
// It is applied on Link's next step, which waits while the menu holds the game, so the row keeps the asked value until
// Link's own changes.
static void link_value_row(int slot, const char *id, UiTextId label, UiTextId desc, PlayerCheat what, bool known,
                           float now, float lo, float hi, float step, const char *fmt, float unit) {
    static struct { bool held; float from, value; } rows[4];
    auto &r = rows[slot];
    if (!r.held || now != r.from) r.held = false, r.value = now;
    if (!known) opt_disable_next(UI_MENU_LINK_NO_SAVE);
    if (opt_slider_text(id, menu_text(label), &r.value, now, lo, hi, menu_text(desc), step, fmt, "") && known) {
        r.held = true, r.from = now;
        player_cheats_request(what, r.value * unit);
    }
}

// The Link and enemies group (player_cheats.c)
static void link_rows(void) {
    opt_group(UI_MENU_LINK_GROUP);
    bool ok = player_cheats_supported();
    auto need = [&] { if (!ok) opt_disable_next(UI_MENU_NATIVE_UNAVAILABLE); };
    need();
    opt_slider("TOTK_CHEAT_DAMAGE", UI_MENU_LINK_DEALT, 0.1f, 100, UI_MENU_LINK_DEALT_DESC, 0.1f, "%.1fx");
    need();
    opt_slider("TOTK_DAMAGE_TAKEN", UI_MENU_LINK_TAKEN, 0, 10, UI_MENU_LINK_TAKEN_DESC, 0.1f, "%.1fx");
    need();
    opt_slider("TOTK_DODGE_WINDOW", UI_MENU_DODGE_WINDOW, 0, 500, UI_MENU_DODGE_WINDOW_DESC, 10, "%.0f %%");
    need();
    opt_toggle("TOTK_DODGE_SLOWDOWN", UI_MENU_DODGE_SLOWDOWN, UI_MENU_DODGE_SLOWDOWN_DESC);
    need();
    opt_slider("TOTK_PARRY_WINDOW", UI_MENU_PARRY_WINDOW, 100, 3000, UI_MENU_PARRY_WINDOW_DESC, 50, "%.0f %%");
    need();
    opt_slider("TOTK_HEALTH_REGEN", UI_MENU_LINK_REGEN, 0, 40, UI_MENU_LINK_REGEN_DESC, 0.25f, "%.2f");
    if (ok && cfg_double("TOTK_HEALTH_REGEN") > 0)
        opt_slider("TOTK_HEALTH_REGEN_DELAY", UI_MENU_LINK_REGEN_DELAY, 0, 60, UI_MENU_LINK_REGEN_DELAY_DESC, 1, "%.0f s");
    need();
    opt_slider("TOTK_DROP_COPIES", UI_MENU_LINK_DROP, 0, 20, UI_MENU_LINK_DROP_DESC, 1, "%.0f");
    if (!ok) return;
    PlayerStats s = {};
    bool known = player_cheats_stats(&s) != 0;
    float full = known ? (s.max_life - s.broken) / 4.f : 3, wheels = known && s.max_stamina > 0 ? s.max_stamina / 1000 : 1;
    link_value_row(0, "##link_hearts", UI_MENU_LINK_HEARTS, UI_MENU_LINK_HEARTS_DESC, PC_LIFE, known, s.life / 4.f,
                   0.25f, full, 0.25f, "%.2f", 4);
    link_value_row(1, "##link_max_hearts", UI_MENU_LINK_MAX_HEARTS, UI_MENU_LINK_MAX_HEARTS_DESC, PC_MAX_LIFE, known,
                   s.max_life / 4.f, 3, 40, 1, "%.0f", 4);
    link_value_row(2, "##link_stamina", UI_MENU_LINK_STAMINA, UI_MENU_LINK_STAMINA_DESC, PC_STAMINA,
                   known && s.max_stamina > 0, s.stamina / 1000, 0, wheels, 0.1f, "%.1f", 1000);
    link_value_row(3, "##link_max_stamina", UI_MENU_LINK_MAX_STAMINA, UI_MENU_LINK_MAX_STAMINA_DESC, PC_MAX_STAMINA,
                   known && s.max_stamina > 0, wheels, 1, 3, 0.2f, "%.1f", 1000);
    static const struct { const char *id; UiTextId label, desc; PlayerCheat what; } buttons[] = {
        {"##link_heal", UI_MENU_LINK_HEAL, UI_MENU_LINK_HEAL_DESC, PC_HEAL},
        {"##link_kill", UI_MENU_LINK_KILL, UI_MENU_LINK_KILL_DESC, PC_KILL},
        {"##link_enemies", UI_MENU_LINK_ENEMIES, UI_MENU_LINK_ENEMIES_DESC, PC_ENEMIES},
    };
    for (const auto &b : buttons) {
        if (!known) opt_disable_next(UI_MENU_LINK_NO_SAVE);
        if (opt_button(b.id, b.label, b.desc) && known) player_cheats_request(b.what, 0);
    }
}

// The Spawn group: a category and an actor from the spawner's list (spawn_list.c), how many, how big and where
// (settings), the gear, the drop and custom values (for this session: the spawn-again key repeats the last spawn with
// its own), then Spawn now, a row an actor name is typed into, Take away, and the saved setups (spawn_setups.c).
static const struct { const char *id; UiTextId name; } spawn_cats[] = {
    {"enemies", UI_MENU_SPAWN_CAT_ENEMIES}, {"weapons", UI_MENU_SPAWN_CAT_WEAPONS}, {"bows", UI_MENU_SPAWN_CAT_BOWS},
    {"shields", UI_MENU_SPAWN_CAT_SHIELDS}, {"food", UI_MENU_SPAWN_CAT_FOOD}, {"materials", UI_MENU_SPAWN_CAT_MATERIALS},
    {"zonai", UI_MENU_SPAWN_CAT_ZONAI}, {"animals", UI_MENU_SPAWN_CAT_ANIMALS}, {"armor", UI_MENU_SPAWN_CAT_ARMOR},
    {"objects", UI_MENU_SPAWN_CAT_OBJECTS}, {"mods", UI_MENU_SPAWN_CAT_MODS},
};

static int spawn_cat_index(const char *id) {
    for (int c = 0, n = spawner_category_count(); c < n; c++)
        if (!strcmp(spawner_category(c), id)) return c;
    return -1;
}

// One gear row: "None", then the names of category id. *sel: 0 none, else the item + 1.
static void spawn_gear_row(int slot, const char *row, UiTextId label, UiTextId desc, const char *id, int *sel) {
    int c = spawn_cat_index(id), n = spawner_item_count(c);
    static const char **lists[5];   // a list per row (slot), kept: the spawn list does not change while running
    static int list_n[5];
    if (!lists[slot] || list_n[slot] != n + 1) {
        free(lists[slot]);
        lists[slot] = (const char **)calloc((size_t)n + 1, sizeof(char *));
        if (!lists[slot]) return;
        list_n[slot] = n + 1;
        lists[slot][0] = menu_text(UI_MENU_SPAWN_NONE);
        for (int i = 0; i < n; i++) lists[slot][i + 1] = spawner_item_names(c)[i];
    }
    opt_pick_text(row, menu_text(label), lists[slot], n + 1, sel, menu_text(desc));
}

// What the group's rows have chosen: the actor by its place in the list, or typed / loaded one the list does not have
static struct { int cat, item, sel[5]; char other[SPAWN_ACTOR], props[SPAWN_PROPS]; } spawn_ui;
static const char *const spawn_gear_cat[5] = {"weapons", "shields", "bows", "materials", "materials"};

static SpawnSetup spawn_ui_setup(void) {
    SpawnSetup s;
    spawner_setup_from_settings(&s);
    char *to[5] = {s.weapon, s.shield, s.bow, s.fuse, s.drop};
    for (int i = 0; i < 5; i++)
        if (spawn_ui.sel[i] > 0)
            snprintf(to[i], SPAWN_ACTOR, "%s", spawner_item_actor(spawn_cat_index(spawn_gear_cat[i]), spawn_ui.sel[i] - 1));
    const char *actor = spawn_ui.other[0] ? spawn_ui.other : spawner_item_actor(spawn_ui.cat, spawn_ui.item);
    snprintf(s.actor, sizeof s.actor, "%s", actor);
    memcpy(s.props, spawn_ui.props, sizeof s.props);
    return s;
}

// The rows show a loaded setup. True when its gear is all in the list (a mod's is not while the mod is off).
static bool spawn_ui_show(const SpawnSetup *s) {
    spawner_setup_to_settings(s);
    opt_save_soon();
    snprintf(spawn_ui.other, sizeof spawn_ui.other, "%s", s->actor);
    for (int c = 0, nc = spawner_category_count(); c < nc && spawn_ui.other[0]; c++)
        for (int i = 0, n = spawner_item_count(c); i < n; i++)
            if (!strcmp(spawner_item_actor(c, i), s->actor)) {
                spawn_ui.cat = c, spawn_ui.item = i, spawn_ui.other[0] = 0;
                break;
            }
    bool all = true;
    const char *want[5] = {s->weapon, s->shield, s->bow, s->fuse, s->drop};
    for (int k = 0; k < 5; k++) {
        int c = spawn_cat_index(spawn_gear_cat[k]);
        spawn_ui.sel[k] = 0;
        for (int i = 0, n = spawner_item_count(c); i < n && *want[k]; i++)
            if (!strcmp(spawner_item_actor(c, i), want[k])) spawn_ui.sel[k] = i + 1;
        all &= !*want[k] || spawn_ui.sel[k];
    }
    memcpy(spawn_ui.props, s->props, sizeof spawn_ui.props);
    return all;
}

static void spawn_setup_rows(void) {
    enum { MAX = 64 };
    static char names[MAX][SPAWN_FILE_NAME], line[160];
    static int n = -1, sel;
    static UiTextId said = UI_TEXT_COUNT;
    static int said_line;
    static char said_name[SPAWN_FILE_NAME];
    auto reread = [&](const char *pick) {
        n = spawn_setup_list(names, MAX);
        for (int i = 0; i < n; i++)
            if (!strcasecmp(names[i], pick)) sel = i;
        if (sel >= n) sel = 0;
    };
    auto say = [&](UiTextId text, const char *name, int at) {
        said = text, said_line = at;
        snprintf(said_name, sizeof said_name, "%s", name);
    };
    if (n < 0) reread("");
    opt_group(UI_MENU_SPAWN_SETUPS);
    if (n > 0) {
        const char *shown[MAX];
        for (int i = 0; i < n; i++) shown[i] = names[i];
        if (opt_pick_text("##spawn_setup_load", menu_text(UI_MENU_SPAWN_SETUP_LOAD), shown, n, &sel,
                          menu_text(UI_MENU_SPAWN_SETUP_LOAD_DESC))) {
            SpawnSetup s;
            int bad = spawn_setup_load(names[sel], &s);
            if (bad) say(UI_MENU_SPAWN_SETUP_BAD, names[sel], bad);
            else say(spawn_ui_show(&s) ? UI_MENU_SPAWN_SETUP_LOADED : UI_MENU_SPAWN_SETUP_PARTLY, names[sel], 0);
        }
    }
    char next[SPAWN_FILE_NAME], typed[SPAWN_FILE_NAME];
    int free_no = 1;
    for (bool taken = true; taken; free_no += taken) {
        snprintf(next, sizeof next, "setup %02d", free_no);
        taken = false;
        for (int i = 0; i < n; i++) taken |= !strcasecmp(names[i], next);
    }
    const char *as = nullptr;
    if (opt_button("##spawn_setup_save", UI_MENU_SPAWN_SETUP_SAVE, UI_MENU_SPAWN_SETUP_SAVE_DESC, next)) as = next;
    if (opt_typed_row("##spawn_setup_name", UI_MENU_SPAWN_SETUP_NAME, UI_MENU_SPAWN_SETUP_NAME_DESC, "", OPT_ACCEPT_NAME "- ",
                      typed, sizeof typed)) as = typed;
    if (as) {
        SpawnSetup s = spawn_ui_setup();
        bool ok = spawn_setup_save(as, &s) != 0;
        say(ok ? UI_MENU_SPAWN_SETUP_SAVED : UI_MENU_SPAWN_SETUP_NOT_SAVED, as, 0);
        if (ok) reread(as);
    }
    if (n > 0 && opt_button("##spawn_setup_delete", UI_MENU_SPAWN_SETUP_DELETE, UI_MENU_SPAWN_SETUP_DELETE_DESC, names[sel])) {
        char gone[SPAWN_FILE_NAME];
        snprintf(gone, sizeof gone, "%s", names[sel]);
        if (spawn_setup_delete(gone)) say(UI_MENU_SPAWN_SETUP_DELETED, gone, 0);
        reread("");
    }
    if (said != UI_TEXT_COUNT) {
        snprintf(line, sizeof line, menu_text(said), said_name, said_line);
        opt_text_str(line, said == UI_MENU_SPAWN_SETUP_BAD || said == UI_MENU_SPAWN_SETUP_NOT_SAVED);
    }
}

static void spawn_rows(void) {
    opt_group(UI_MENU_SPAWN_GROUP);
    if (!spawner_supported()) {
        opt_text(UI_MENU_SPAWN_UNAVAILABLE);
        return;
    }
    static const char *cat_names[16];
    auto &u = spawn_ui;
    int nc = spawner_category_count();
    if (nc > 16) nc = 16;
    if (!nc) opt_text(UI_MENU_SPAWN_NO_LIST, true);
    else {
        for (int c = 0; c < nc; c++) {
            cat_names[c] = spawner_category(c);
            for (const auto &k : spawn_cats)
                if (!strcmp(k.id, spawner_category(c))) cat_names[c] = menu_text(k.name);
        }
        int was = u.cat;
        if (opt_pick_text("##spawn_cat", menu_text(UI_MENU_SPAWN_CATEGORY), cat_names, nc, &u.cat,
                          menu_text(UI_MENU_SPAWN_CATEGORY_DESC)) || u.cat != was) u.other[0] = 0;
        if (u.cat != was) u.item = 0;
        // under the name: the actor, and the mod that adds it (or a loaded setup's actor the list does not have)
        static char note[340];
        const char *mod = spawner_item_mod(u.cat, u.item);
        if (u.other[0]) snprintf(note, sizeof note, menu_text(UI_MENU_SPAWN_OTHER), u.other);
        else snprintf(note, sizeof note, *mod ? "%s (%s)" : "%s", spawner_item_actor(u.cat, u.item), mod);
        was = u.item;
        if (opt_pick_text("##spawn_actor", menu_text(UI_MENU_SPAWN_ACTOR), spawner_item_names(u.cat), spawner_item_count(u.cat),
                          &u.item, menu_text(UI_MENU_SPAWN_ACTOR_DESC), note) || u.item != was) u.other[0] = 0;
    }
    opt_number_entry("##spawn_count", "TOTK_SPAWN_COUNT", UI_MENU_SPAWN_COUNT, UI_MENU_SPAWN_COUNT_DESC, 1, SPAWN_COUNT_MAX,
                     cfg_int("TOTK_SPAWN_COUNT"));
    opt_slider("TOTK_SPAWN_SIZE", UI_MENU_SPAWN_SIZE, 10, 1000, UI_MENU_SPAWN_SIZE_DESC, 10, "%.0f %%");
    static const UiTextId places[] = {UI_MENU_SPAWN_PLACE_LINK, UI_MENU_SPAWN_PLACE_CAMERA, UI_MENU_SPAWN_PLACE_SPOT};
    opt_choice("TOTK_SPAWN_PLACE", UI_MENU_SPAWN_PLACE, places, 3, UI_MENU_SPAWN_PLACE_DESC);
    static char typed[136], spot[64];
    SpawnSetup now;
    spawner_setup_from_settings(&now);
    if (now.place == SPAWN_AT_SPOT) {
        snprintf(spot, sizeof spot, "%.0f %.0f %.0f", now.spot[0], now.spot[1], now.spot[2]);
        if (opt_typed_row("##spawn_spot", UI_MENU_SPAWN_SPOT, UI_MENU_SPAWN_SPOT_DESC, spot, "-. ", typed, sizeof typed) &&
            spawn_setup_field(&now, "spot", typed)) {
            cfg_set("TOTK_SPAWN_SPOT", typed);
            opt_save_soon();
        }
        if (opt_button("##spawn_spot_link", UI_MENU_SPAWN_SPOT_LINK, UI_MENU_SPAWN_SPOT_LINK_DESC) && spawner_link_spot(now.spot)) {
            snprintf(typed, sizeof typed, "%.1f %.1f %.1f", now.spot[0], now.spot[1], now.spot[2]);
            cfg_set("TOTK_SPAWN_SPOT", typed);
            opt_save_soon();
        }
    } else
        opt_number_entry("##spawn_distance", "TOTK_SPAWN_DISTANCE", UI_MENU_SPAWN_DISTANCE, UI_MENU_SPAWN_DISTANCE_DESC, 1,
                         30, cfg_int("TOTK_SPAWN_DISTANCE"), "%d m");
    opt_slider("TOTK_SPAWN_OFFSET_RIGHT", UI_MENU_SPAWN_OFF_RIGHT, -100, 100, UI_MENU_SPAWN_OFF_RIGHT_DESC, 1, "%.0f m");
    opt_slider("TOTK_SPAWN_OFFSET_UP", UI_MENU_SPAWN_OFF_UP, -100, 100, UI_MENU_SPAWN_OFF_UP_DESC, 1, "%.0f m");
    opt_slider("TOTK_SPAWN_OFFSET_FORWARD", UI_MENU_SPAWN_OFF_FORWARD, -100, 100, UI_MENU_SPAWN_OFF_FORWARD_DESC, 1, "%.0f m");
    opt_number_entry("##spawn_health", "TOTK_SPAWN_HEALTH", UI_MENU_SPAWN_HEALTH, UI_MENU_SPAWN_HEALTH_DESC, 0, SPAWN_HEALTH_MAX,
                     cfg_int("TOTK_SPAWN_HEALTH"));
    if (nc) {
        static const struct { const char *row; UiTextId label, desc; } gear[5] = {
            {"##spawn_weapon", UI_MENU_SPAWN_WEAPON, UI_MENU_SPAWN_WEAPON_DESC},
            {"##spawn_shield", UI_MENU_SPAWN_SHIELD, UI_MENU_SPAWN_SHIELD_DESC},
            {"##spawn_bow", UI_MENU_SPAWN_BOW, UI_MENU_SPAWN_BOW_DESC},
            {"##spawn_fuse", UI_MENU_SPAWN_FUSE, UI_MENU_SPAWN_FUSE_DESC},
            {"##spawn_drop", UI_MENU_SPAWN_DROP, UI_MENU_SPAWN_DROP_DESC}};
        for (int i = 0; i < 5; i++) spawn_gear_row(i, gear[i].row, gear[i].label, gear[i].desc, spawn_gear_cat[i], &u.sel[i]);
    }
    static bool bad_value;
    if (opt_typed_row("##spawn_value", UI_MENU_SPAWN_VALUE, UI_MENU_SPAWN_VALUE_DESC, "", OPT_ACCEPT_NAME "_=-.", typed,
                      sizeof typed)) bad_value = !spawn_props_put(u.props, typed);
    if (bad_value) opt_text(UI_MENU_SPAWN_VALUE_BAD, true);
    if (u.props[0]) {
        opt_text_str(u.props);
        if (opt_button("##spawn_values_clear", UI_MENU_SPAWN_VALUES_CLEAR, UI_MENU_SPAWN_VALUES_CLEAR_DESC)) u.props[0] = 0;
    }
    bool armor = nc && !u.other[0] && !strcmp(spawner_category(u.cat), "armor");   // goes into the inventory (spawner.c spawner_frame)
    if ((nc || u.other[0]) && opt_button("##spawn_go", armor ? UI_MENU_SPAWN_GIVE : UI_MENU_SPAWN_GO,
                                         armor ? UI_MENU_SPAWN_GIVE_DESC : UI_MENU_SPAWN_GO_DESC)) {
        SpawnSetup s = spawn_ui_setup();
        spawner_request(&s);
    }
    static char shown[72];
    if (opt_typed_row("##spawn_name", UI_MENU_SPAWN_NAME, UI_MENU_SPAWN_NAME_DESC, shown, OPT_ACCEPT_NAME "_", typed,
                      sizeof typed)) {
        snprintf(shown, sizeof shown, "%.71s", typed);
        SpawnSetup s = spawn_ui_setup();
        snprintf(s.actor, sizeof s.actor, "%.63s", typed);
        spawner_request(&s);
    }
    if (opt_button("##spawn_remove", UI_MENU_SPAWN_REMOVE, UI_MENU_SPAWN_REMOVE_DESC)) spawner_remove_all();
    static char line[320], actor[64];
    int n;
    unsigned result;
    int code = spawner_status(&n, &result, actor, sizeof actor);
    snprintf(line, sizeof line, menu_text(UI_MENU_SPAWN_ALIVE), spawner_alive());
    opt_text_str(line);
    static const UiTextId said[] = {UI_MENU_SPAWN_ALIVE, UI_MENU_SPAWN_ST_MADE, UI_MENU_SPAWN_ST_REFUSED,
                                    UI_MENU_SPAWN_ST_NO_SAVE, UI_MENU_SPAWN_ST_REMOVED, UI_MENU_SPAWN_ST_NO_MANAGER,
                                    UI_MENU_SPAWN_ST_GIVEN, UI_MENU_SPAWN_ST_HAVE, UI_MENU_SPAWN_ST_FULL};
    if (code > 0 && code < (int)(sizeof said / sizeof *said)) {
        // the shown name when the list knows the actor
        const char *name = actor;
        for (int c = 0, nc2 = spawner_category_count(); c < nc2 && name == actor; c++)
            for (int i = 0, ni = spawner_item_count(c); i < ni; i++)
                if (!strcmp(spawner_item_actor(c, i), actor)) { name = spawner_item_names(c)[i]; break; }
        if (code == SPAWN_REMOVED) snprintf(line, sizeof line, menu_text(said[code]), n);   // a number alone
        else if (code == SPAWN_NO_SAVE || code >= SPAWN_NO_MANAGER) snprintf(line, sizeof line, menu_text(said[code]), name);
        else snprintf(line, sizeof line, menu_text(said[code]), name, code == SPAWN_REFUSED ? (int)result : n);
        opt_text_str(line, code == SPAWN_REFUSED || code == SPAWN_NO_MANAGER || code == SPAWN_FULL);
    }
}

// The Randomizer group (randomizer.c): the switches and the seed, all read at the next start.
static void random_rows(void) {
    opt_group(UI_MENU_RANDOM_GROUP);
    opt_text(UI_MENU_RANDOM_NOTE, true);
    opt_toggle("TOTK_RANDOM_ENEMIES", UI_MENU_RANDOM_ENEMIES, UI_MENU_RANDOM_ENEMIES_DESC);
    opt_toggle("TOTK_RANDOM_BOSSES", UI_MENU_RANDOM_BOSSES, UI_MENU_RANDOM_BOSSES_DESC);
    opt_toggle("TOTK_RANDOM_ITEMS", UI_MENU_RANDOM_ITEMS, UI_MENU_RANDOM_ITEMS_DESC);
    opt_toggle("TOTK_RANDOM_WEAPONS", UI_MENU_RANDOM_WEAPONS, UI_MENU_RANDOM_WEAPONS_DESC);
    opt_toggle("TOTK_RANDOM_SIZES", UI_MENU_RANDOM_SIZES, UI_MENU_RANDOM_SIZES_DESC);
    opt_number_entry("##random_seed", "TOTK_RANDOM_SEED", UI_MENU_RANDOM_SEED, UI_MENU_RANDOM_SEED_DESC, 0, 999999,
                     cfg_int("TOTK_RANDOM_SEED"));
}

// The native switches (native_cheats.c), which need no cheat file.
static void native_rows(void) {
    static char desc[768];
    const int count = native_cheats_count();
    if (!count) return;
    opt_group_text(menu_text(UI_MENU_NATIVE_GROUP));
    for (int i = 0; i < count; i++) {
        UiTextId label, text;
        native_texts(i, &label, &text);
        // A game version's build without the set: greyed out, so a row that cannot work does not look like a switch
        // that does nothing.
        if (!native_cheats_live(i)) opt_disable_next(UI_MENU_NATIVE_UNAVAILABLE);
        snprintf(desc, sizeof desc, "%s", menu_text(text));
        if (opt_toggle_text(native_cheats_key(i), menu_text(label), desc, native_cheats_on(i) != 0)) {
            native_cheats_set(i, !native_cheats_on(i));
            opt_save_soon();
        }
    }
    // The one switch here that is no patch set: it changes filters the game has loaded (animals_calm.c)
    if (!animals_calm_supported()) opt_disable_next(UI_MENU_NATIVE_UNAVAILABLE);
    opt_toggle("TOTK_CHEAT_ANIMALS", UI_MENU_CHEAT_ANIMALS, UI_MENU_CHEAT_ANIMALS_DESC);
    // The multi-value switches: one selector row per effect; picking a variant switches its set and the others off
    for (int i = 0, nc = native_cheats_choice_count(); i < nc; i++) {
        UiTextId label, text;
        native_choice_texts(i, &label, &text);
        if (!native_cheats_choice_live(i)) opt_disable_next(UI_MENU_NATIVE_UNAVAILABLE);
        const char *values[8], *names[8];
        int n = native_cheats_choice_n(i);
        if (n > 8) n = 8;
        for (int j = 0; j < n; j++) {
            values[j] = native_cheats_choice_value(i, j);
            names[j] = native_cheats_choice_label(i, j);
        }
        snprintf(desc, sizeof desc, "%s", menu_text(text));
        opt_choice_text(native_cheats_choice_key(i), menu_text(label), values, names, n, desc, -1);
    }
}

// What the description of a cheat from a file says about its kind, and why a kind that cannot be switched is greyed out.
struct CheatKindText {
    UiTextId desc;
    int locked;   // the UiTextId under a greyed out row, -1: the row can be switched
};
static CheatKindText cheat_kind_text(int kind) {
    switch (kind) {
    case CHEAT_KEY: return {UI_MENU_CHEAT_KEY_DESC, -1};
    case CHEAT_DATA: return {UI_MENU_CHEAT_DATA_DESC, -1};
    case CHEAT_MASTER: return {UI_MENU_CHEAT_MASTER_DESC, UI_MENU_CHEAT_MASTER};
    case CHEAT_RESTORE: return {UI_MENU_CHEAT_RESTORE_DESC, UI_MENU_CHEAT_RESTORE};
    case CHEAT_REBUILD: return {UI_MENU_CHEAT_REBUILD_DESC, UI_MENU_CHEAT_REBUILD};
    case CHEAT_UNSUPPORTED: return {UI_MENU_CHEAT_UNSUPPORTED_DESC, UI_MENU_CHEAT_UNSUPPORTED};
    default: return {UI_MENU_CHEAT_CODE_DESC, -1};
    }
}

static void cheat_row(int i, const CheatInfo &cheat) {
    const CheatKindText text = cheat_kind_text(cheat.kind);
    std::string desc = menu_text(text.desc);
    if (cheat.kind == CHEAT_KEY) {   // the text has a place for the buttons to hold
        char buttons[192], filled[768];
        snprintf(filled, sizeof filled, menu_text(text.desc), cheats_buttons(cheat.buttons, buttons, sizeof buttons));
        desc = filled;
    } else if (cheat.kind == CHEAT_UNSUPPORTED) {
        desc.append(" ").append(cheat.note);
    }
    if (text.locked >= 0) opt_disable_next((UiTextId)text.locked);
    const bool on = cheats_on(i) != 0;
    if (!opt_toggle_text(cheat.key, cheat.name, desc.c_str(), on)) return;
    cheats_set(i, !on);
    opt_save_soon();
}

// The cheats of the cheat files: cheats.c has them mod by mod, in the order of their files. A mod's copy of a live native
// switch is left out, so that the two identical switches cannot be confused (the boot log names each one, and
// native_cheats.c turns it off), and a mod with nothing else to switch gets no title.
static void cheat_file_rows(int count) {
    auto listed = [](const CheatInfo *c) { return c->kind != CHEAT_HEADING && !native_cheats_hides(c->name); };
    for (int first = 0, end; first < count; first = end) {
        const char *const mod = cheats_info(first)->mod;
        int rows = 0;
        for (end = first; end < count && !strcmp(cheats_info(end)->mod, mod); end++) rows += listed(cheats_info(end));
        if (!rows) continue;
        char title[512];
        snprintf(title, sizeof title, menu_text(UI_MENU_CHEATS_MOD), mod, rows);
        opt_group_text(title);
        for (int i = first; i < end; i++) {
            const CheatInfo *c = cheats_info(i);
            if (listed(c)) cheat_row(i, *c);
            // A heading of the file, but not its title line, which only names the game and its title id
            else if (c->kind == CHEAT_HEADING && !strstr(c->name, "TID=")) opt_text_str(c->name);
        }
    }
}

// Returns true when "Rebuild the game now" was chosen: the menu then asks to restart (ui/menu.cpp restart_confirm).
extern "C" bool tab_cheats(float scale) {
    opt_begin("##cheats", scale);
    link_rows();
    world_rows();
    movement_rows();
    spawn_rows();
    if (spawner_supported()) spawn_setup_rows();
    random_rows();
    const int from_files = cheats_count();
    bool rebuild = false;
    if (from_files || native_cheats_count()) {
        rebuild = cheats_rebuild_pending() && opt_button("##restart", UI_MENU_CHEATS_REBUILD, UI_MENU_CHEATS_REBUILD_DESC);
        native_rows();
        cheat_file_rows(from_files);
    } else {
        char none[512];
        snprintf(none, sizeof none, menu_text(UI_MENU_CHEATS_NONE), *cheats_file() ? cheats_file() : "<build id>.txt");
        opt_text_str(none);
    }
    opt_end();
    return rebuild;
}
