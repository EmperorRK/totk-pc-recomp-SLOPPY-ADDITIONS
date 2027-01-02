// The game's files the port changes at the start, by the settings: each is read as it would be served (a mod's copy first),
// changed by the module of that setting, and served from the profile. A step whose setting is off costs nothing.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "coop_core.h"
#include "dialogue_hint.h"
#include "dream_home.h"
#include "fs.h"
#include "full_pouch.h"
#include "host.h"
#include "hud_elements.h"
#include "mods.h"
#include "player_fade.h"
#include "pouch_slots.h"
#include "quick_travel.h"
#include "randomizer.h"
#include "rom_files.h"
#include "rom_start.h"
#include "sarc.h"
#include "scenery.h"
#include "ui_light_rig.h"
#include "zgw_armor.h"
#include "zgw_masks.h"
#include "zgw_wheel.h"

#define DICTIONARIES "Pack/ZsDic.pack.zs"

// ---- one packed file. build gets the file and the dictionaries' pack and gives the changed file, malloc'd, or 0 when there
// is nothing to change; called with NULL first, it says whether its setting is on. names: the file in each game version, a
// NULL at the end.
typedef int Build(const void *in, size_t n, const void *dictionaries, size_t dictionaries_n, void **out, size_t *out_n);

static const char *in_this_game(const char *const *names) {
    while (*names && rom_find(&rom, *names) == ROM_NONE) names++;
    return *names;
}

static Overlay *change(const char *const *names, Build *build, const char *sub, const char *what, const char *keeps) {
    const char *name = in_this_game(names);
    void *out = NULL;
    size_t n, dn, out_n = 0;
    if (!name || !build(NULL, 0, NULL, 0, &out, &out_n)) return NULL;
    void *in = rom_served(name, &n, keeps), *dic = in ? rom_served(DICTIONARIES, &dn, keeps) : NULL;
    int ok = dic && build(in, n, dic, dn, &out, &out_n);
    free(in), free(dic);
    return ok ? rom_make(name, out, out_n, sub, what, keeps) : NULL;
}
#define NAMES(...) (const char *const[]){__VA_ARGS__, NULL}

static void grown(Overlay *o) {   // larger than the game's: rom_sizes.c gives it room
    if (o) o->sized = 1;
}

// ---- scenery (scenery.c): fog, bloom, light, clouds and the sky's climates
static void scenery(void) {
    static const char keeps[] = "the game keeps its own scenery", sky_keeps[] = "the sky areas keep their climates";
    change(NAMES("Pack/EnvPalette.pack.zs"), scenery_env_build, "scenery", "scenery: open-world palettes", keeps);
    change(NAMES("Pack/CavePalette.pack.zs"), scenery_cave_build, "scenery", "scenery: cave palettes", keeps);
    // The sky's climates are made from the two area maps, and the table with them in the Bootup pack grows.
    size_t sky_n = 0, ground_n = 0;
    void *sky = scenery_sky_biomes_on() ? rom_served("Ecosystem/FieldMapArea/Sky.beco.zs", &sky_n, sky_keeps) : NULL;
    void *ground = sky ? rom_served("Ecosystem/FieldMapArea/Ground.beco.zs", &ground_n, sky_keeps) : NULL;
    scenery_area_maps(sky, sky_n, ground, ground_n);
    Overlay *boot = change(NAMES("Pack/Bootup.Nin_NX_NVN.pack.zs"), scenery_bootup_build, "scenery",
                           "scenery: clouds, sky fog, indoor, sky biomes", keeps);
    scenery_area_maps(NULL, 0, NULL, 0);
    if (sky && ground) grown(boot);
    free(sky), free(ground);
    change(NAMES("Pack/Actor/Player.pack.zs"), scenery_player_build, "scenery", "scenery: gear lights", keeps);
}

// ---- placement files: what stands where in the world (Banc/**.bcett.byml.zs). Many, so they are changed on several
// threads and served one after the other.
#define PLACEMENT ".bcett.byml.zs"
static void *pack_placement(const uint8_t *raw, size_t n, size_t *zn) { return rom_pack(raw, n, "bcett.byml.zsdic", zn); }

// Serves z as name from <profile>/<kind>/<name's folder>. Frees z.
static int serve_placement(const char *kind, const char *name, void *z, size_t zn, const char *keeps) {
    char sub[1200];
    rom_need(snprintf(sub, sizeof sub, "%s/%.*s", kind, (int)(strrchr(name, '/') - name), name) < (int)sizeof sub,
             "path of a placement file");
    Overlay *o = rom_make(name, z, zn, sub, NULL, keeps);
    grown(o);
    return o != NULL;
}

// The actor randomizer (randomizer.c): first what all files place, then each file with other actors in it.
typedef struct { const char *name; uint8_t *raw; void *z; size_t n, zn; RandCounts c; } RandFile;
typedef struct { RandFile *f; RandPools *pools; unsigned on; uint32_t seed; } Random;

static void random_read(size_t k, void *ctx) {
    const Random *r = ctx;
    RandFile *f = &r->f[k];
    size_t zn;
    void *z = rom_served(f->name, &zn, "it is not randomized");
    f->raw = z ? rom_unpack(z, zn, &f->n) : NULL;
    free(z);
    if (f->raw && !rand_collect(r->pools, f->raw, f->n)) free(f->raw), f->raw = NULL;
}

static void random_write(size_t k, void *ctx) {
    const Random *r = ctx;
    RandFile *f = &r->f[k];
    uint8_t *out = NULL;
    size_t n = 0;
    if (f->raw && rand_rewrite(r->pools, r->on, r->seed, f->raw, f->n, &out, &n, &f->c)) f->z = pack_placement(out, n, &f->zn);
    free(out), free(f->raw);
}

static void randomizer(void) {
    static const char keeps[] = "the game keeps its own actors";
    Random r = {0};
    if (!(r.on = randomizer_switches(&r.seed))) return;
    uint64_t t0 = plat_now_ns();
    size_t n = 0, served = 0;
    r.f = calloc((size_t)rom.n, sizeof *r.f);
    rom_need(r.f != NULL, "randomizer files");
    for (uint64_t i = 0; i < rom.n; i++) {
        const char *name = rom_file(&rom, i).name;
        if ((!strncmp(name, "Banc/MainField/", 15) || !strncmp(name, "Banc/MinusField/", 16)) &&
            !strstr(name, "/Merged/") && rom_ends(name, PLACEMENT)) r.f[n++].name = name;
    }
    r.pools = rand_pools_new();
    if (r.pools && n && rom_dictionaries()) {
        RandCounts c = {0};
        rom_each(n, random_read, &r, "randomizer");
        rand_pools_ready(r.pools);
        rom_each(n, random_write, &r, "randomizer");
        for (size_t k = 0; k < n; k++) {
            const RandFile *f = &r.f[k];
            if (!f->z || !serve_placement("randomizer", f->name, f->z, f->zn, keeps)) continue;
            served++;
            c.enemies += f->c.enemies, c.bosses += f->c.bosses, c.items += f->c.items, c.weapons += f->c.weapons;
            c.sizes += f->c.sizes;
        }
        rt_log("randomizer: seed %u: %u enemies, %u bosses, %u items, %u weapons and %u sizes changed in %zu of %zu placement "
               "files (%.1f s)", r.seed, c.enemies, c.bosses, c.items, c.weapons, c.sizes, served, n,
               (double)(plat_now_ns() - t0) / 1e9);
    } else {
        rt_log("randomizer: the placement files cannot be read; %s", keeps);
    }
    rand_pools_free(r.pools);
    free(r.f);
}

// ZGW's chest mimics (randomizer.c zgw_mimics_change), in the files the mods and the randomizer serve.
typedef struct { const Overlay *o; void *z; size_t zn; int changed; } MimicFile;
typedef struct { MimicFile *f; int mode; } Mimics;

static void mimics_file(size_t k, void *ctx) {
    const Mimics *m = ctx;
    MimicFile *f = &m->f[k];
    uint64_t zn = 0;
    size_t n;
    void *z = plat_file_read(f->o->path, &zn);
    uint8_t *raw = z ? rom_unpack(z, (size_t)zn, &n) : NULL;
    free(z);
    f->changed = raw ? zgw_mimics_change(m->mode, raw, n) : 0;
    if (f->changed) f->z = pack_placement(raw, n, &f->zn);
    free(raw);
}

static void mimics(void) {
    static const char keeps[] = "ZGW's chest mimics stay as they are";
    Mimics m = {.mode = zgw_mimics_mode()};
    if (!m.mode) return;
    uint64_t t0 = plat_now_ns();
    size_t n = 0, served = 0;
    unsigned changed = 0;
    m.f = calloc(overlays.n + 1, sizeof *m.f);
    rom_need(m.f != NULL, "chest mimic files");
    for (size_t k = 0; k < overlays.n; k++)
        if (!strncmp(overlays.at[k].name, "Banc/", 5) && rom_ends(overlays.at[k].name, PLACEMENT)) m.f[n++].o = &overlays.at[k];
    int ok = !n || rom_dictionaries();
    if (ok) rom_each(n, mimics_file, &m, "chest mimics");
    for (size_t k = 0; k < n; k++)   // each is in the list already, so its entries stay where they are
        if (m.f[k].z && serve_placement("mimics", m.f[k].o->name, m.f[k].z, m.f[k].zn, keeps))
            served++, changed += (unsigned)m.f[k].changed;
    if (ok)
        rt_log("chest mimics: %u %s in %zu of %zu placement files (%.1f s)", changed,
               m.mode == MIMICS_MORE ? "crates and barrels became mimics" : "mimics taken out", served, n,
               (double)(plat_now_ns() - t0) / 1e9);
    else rt_log("chest mimics: the placement files cannot be read; %s", keeps);
    free(m.f);
}

// ---- the heap sizes (HeapDef): more for a larger game resolution and the extra texture heap (resolution.c), for the heaps
// content mods fill (mod_heaps.c) and for the actors of draw_distance. A mod's table is the base, so its sizes stay, but not
// that of an HD texture pack: resolution.c counts the pack's larger TextureHeap in what it adds (mod_tex_heap_kib). The
// base is then the table of the highest mod that changes other heaps: with the pack above The Second Quest (the usual
// order for HDPacks.com's "4kTextures") the game's own RSDB and UI heaps were too small for that mod's files, and loading a
// save crashed. Without such a mod it is the game's.
#define HEAPDEF "System/HeapSize/Product.Nin_NX_NVN.HeapDef.byml.zs"

static void *heapdef_of_content_mod(size_t *n, const char **who) {
    for (int k = 0; k < mods_count(); k++) {
        const ModInfo *m = mods_at(k);
        char path[2300];
        uint64_t size = 0;
        if (!m->enabled || !*m->romfs || snprintf(path, sizeof path, "%s/" HEAPDEF, m->romfs) >= (int)sizeof path) continue;
        void *table = plat_file_read(path, &size);
        if (table && res_heapdef_plain(table, (size_t)size)) {
            *n = (size_t)size, *who = m->name;
            return table;
        }
        free(table);
    }
    return NULL;
}

static int heap_sizes(void) {   // 1 when the actors' heaps have grown
    static const char keeps[] = "the game keeps its own resolution";
    if (!res_heap_extra_kib() && !res_tex_heap_extra_bytes() && !res_grass_heap_extra_kib() &&
        !draw_distance_actor_heap_extra_kib() && !mod_heaps_extra_kib()) return 0;
    uint64_t file = rom_find(&rom, HEAPDEF);
    const Overlay *o = overlay_find(&overlays, file, HEAPDEF);
    size_t n = 0, out_n = 0;
    void *in = rom_served(HEAPDEF, &n, keeps), *out = NULL;
    if (in && o && o->mod >= 0 && res_heapdef_tex_grown(in, n)) {
        const char *who = "the game";
        free(in);
        if (!(in = heapdef_of_content_mod(&n, &who))) in = rom_original(file, &n);
        if (in) rt_log("RomFS: %s: the HeapDef of %s with the texture heap growth in place of the mod's table", rom_owner(o), who);
    }
    int actors = 0, ok = in && res_heapdef_build(in, n, &out, &out_n, &actors);
    free(in);
    if (!ok || !rom_make(HEAPDEF, out, out_n, "resolution", "grown heaps", keeps)) return 0;
    res_heapdef_served();
    return actors;
}

// ---- draw distance (draw_distance.c): the actors' radii in ActorInfo, which need the larger heap, and the distances of
// the detail levels
static void draw_distance(int actors_have_room) {
    static const char keeps[] = "the game keeps its own draw distances";
    if (!draw_distance_actor_heap_extra_kib()) return;
    const char *actors = romfs_find("RSDB/ActorInfo.Product.", ".rstbl.byml.zs");
    if (!actors_have_room) rt_log("draw_distance: actor radii unchanged because the actor heap could not be grown");
    else if (!actors) rt_log("draw_distance: no ActorInfo table in RomFS");
    const char *const name[] = {actors_have_room ? actors : NULL, "Pack/ResidentCommon.pack.zs"};
    size_t dn;
    void *dic = rom_served(DICTIONARIES, &dn, keeps);
    for (int i = 0; dic && i < 2; i++) {
        size_t n, out_n = 0;
        void *in = name[i] ? rom_served(name[i], &n, keeps) : NULL, *out = NULL;
        if (in && draw_distance_pack_build(name[i], i == 0, in, n, dic, dn, &out, &out_n))
            rom_make(name[i], out, out_n, "draw_distance", i ? "LOD scale" : "actor distances", keeps);
        free(in);
    }
    free(dic);
}

// ---- the UI layout archive: the quest icon of the speech bubbles (dialogue_hint.h; the icon's texture stays, for the
// quest log) and each HUD element that is switched off (hud_elements.h). Changed in place, so the sizes stay. An element
// whose layout is not known stays on screen.
static uint8_t *member(uint8_t *raw, const Sarc *a, const char *name, size_t *size) {
    SarcFile f;
    if (sarc_find(a, name, &f) != 1) return NULL;
    *size = f.size;
    return raw + (f.data - raw);
}

// The inventory's native camera orbits a stationary model. Its UI rig's main light
// is world-relative, so the unlit side stays unlit as the camera turns. Nintendo's
// auto-capture rig already uses the view-relative light mode. Only change dir_main
// in envobj/ui.baglenv, preserving the served mod archive and all other parameters.
static void inventory_light(void) {
    static const char name[] = "Env/GameScene.Nin_NX_NVN.genvb.zs";
    static const char keeps[] = "the inventory keeps the original light";
    if (rt_game_version != 121 && rt_game_version != 143) return;
    size_t zn = 0, n = 0, size = 0;
    void *z = rom_served(name, &zn, keeps);
    if (!z) return;
    uint8_t *raw = rom_unpack(z, zn, &n);
    free(z);
    Sarc a;
    uint8_t *at = raw && sarc_open(&a, raw, n) ? member(raw, &a, "envobj/ui.baglenv", &size) : NULL;
    int result = at ? ui_light_make_view_relative(at, size) : -1;
    if (result == 1) {
        // Asset size is unchanged; keep the ordinary general dictionary used by genvb.
        void *out = rom_pack(raw, n, "zs.zsdic", &zn);
        if (out) rom_make(name, out, zn, "inventory", "UI main light follows view", keeps);
        else rt_log("RomFS: cannot compress the UI environment; %s", keeps);
    } else if (result < 0) {
        rt_log("RomFS: unrecognised UI main light; %s", keeps);
    }
    free(raw);
}

static void hidden_elements(void) {
    static const char keeps[] = "the speech bubbles and the HUD keep every element";
    int hint = cfg_bool("TOTK_HIDE_DIALOGUE_HINT"), any = hint;
    for (int e = 0; e < HUD_EL_COUNT; e++) any |= cfg_bool(hud_elements[e].key);
    const char *name = any ? romfs_find("UI/LayoutArchive/Common.Product.", ".Nin_NX_NVN.blarc.zs") : NULL;
    size_t zn, n, size;
    void *z = name ? rom_served(name, &zn, keeps) : NULL;
    if (!z) return;
    uint8_t *raw = rom_unpack(z, zn, &n), *at;
    Sarc a;
    free(z);
    if (!raw || !sarc_open(&a, raw, n)) {
        rt_log("RomFS: cannot unpack %s, %s", name, keeps);
        free(raw);
        return;
    }
    char done[512] = "";
    size_t len = 0;
    if (hint) {
        if ((at = member(raw, &a, "blyt/PaBalloonMessage_00.bflyt", &size)) && hide_balloon_hint(at, size))
            len = (size_t)snprintf(done, sizeof done, ", speech bubble quest icon");
        else rt_log("RomFS: unrecognised balloon layout in %s, the speech bubbles keep their quest icon", name);
    }
    for (int e = 0; e < HUD_EL_COUNT; e++) {
        const HudElement *el = &hud_elements[e];
        const char *called = el->key + sizeof "TOTK_HUD_HIDE_" - 1;
        if (!cfg_bool(el->key)) continue;
        int map = e == HUD_EL_MINIMAP;
        if ((at = member(raw, &a, map ? HUD_MINIMAP_MEMBER : el->member, &size)) &&
            (map ? hud_hide_minimap(at, size) : hud_hide_panes(at, size, el))) {
            if (len < sizeof done) len += (size_t)snprintf(done + len, sizeof done - len, ", HUD %s", called);
        } else {
            rt_log("RomFS: unrecognised HUD layout for %s in %s, it stays on screen", called, name);
        }
    }
    char what[600];
    snprintf(what, sizeof what, "hidden: %s", *done ? done + 2 : "");
    void *out = *done ? rom_pack(raw, n, NULL, &zn) : NULL;
    if (out) rom_make(name, out, zn, "layout", what, keeps);
    else if (*done) rt_log("RomFS: cannot compress %s, %s", name, keeps);
    free(raw);
}

// ---- the ability wheel's picture of ZGW (zgw_wheel.c): an icon made from the logo of its title screen, beside its own
// icons. Only for a mod with ZGW's pose pictures; without the logo the wheel shows the first of those.
static uint8_t *read_plain(const char *path, size_t *n) { return romfs_read_plain_file(path, n); }

static void zgw_logo(void) {
    static const char keeps[] = "the ability wheel shows a pose picture for ZGW", icons[] = "UI/Tex/Icon/";
    const char *frame = romfs_mod_file("UI/Tex/Icon/ZGW_PoseWheel_Body_001.bntx.zs"), *title = NULL;
    char name[256];
    if (rt_patch_set("zgw_wheel") < 0 || !frame) return;
    for (size_t k = 0; k < overlays.n; k++)
        if (overlays.at[k].mod >= 0 && !strncmp(overlays.at[k].name, "UI/LayoutArchive/Title.Product.", 31)) title = overlays.at[k].path;
    if (!title) return;
    uint64_t t0 = plat_now_ns();
    size_t tn = 0, fn = 0, n = 0, zn = 0, size;
    uint8_t *archive = read_plain(title, &tn), *picture = read_plain(frame, &fn), *icon = NULL, *at;
    Sarc a;
    if (archive && picture && sarc_open(&a, archive, tn) && (at = member(archive, &a, "timg/__Combined.bntx", &size)))
        icon = zgw_logo_icon(at, size, picture, fn, &n);
    void *z = icon ? rom_pack(icon, n, NULL, &zn) : NULL;
    free(archive), free(picture), free(icon);
    snprintf(name, sizeof name, "%s" ZGW_LOGO_NAME ".bntx.zs", icons);
    Overlay *o = z ? rom_make(name, z, zn, "layout", NULL, keeps) : NULL;
    if (!z) rt_log("RomFS: no logo made from %s; %s", title, keeps);
    if (!o) return;
    grown(o);   // a new file: it needs an entry
    zgw_wheel_logo_ready();
    rt_log("RomFS overlay: ZGW's logo for the ability wheel, %zu bytes from %s (%.0f ms)", n, title,
           (double)(plat_now_ns() - t0) / 1e6);
}

// ---- ZGW's Zora Royal Sash climbs waterfalls (zgw_armor.c): adds ClimbWaterfall to the shared ArmorParam bundled in
// the base piece and each Great Fairy rank, when the built-in ZGW patch is switched on.
static void zgw_zora_waterfall(void) {
    static const char *const packs[] = {
        "Pack/Actor/Armor_ZoraSwimsuit_Upper.pack.zs",  "Pack/Actor/Armor_ZoraSwimsuit1_Upper.pack.zs",
        "Pack/Actor/Armor_ZoraSwimsuit2_Upper.pack.zs", "Pack/Actor/Armor_ZoraSwimsuit3_Upper.pack.zs",
        "Pack/Actor/Armor_ZoraSwimsuit4_Upper.pack.zs",
    };
    static const char keeps[] = "the Zora Royal Sash keeps ZGW's effects";
    if (!mods_code_patch_on(MOD_PATCH_ZORA_WATERFALL)) return;
    size_t dn = 0;
    void *dic = rom_served(DICTIONARIES, &dn, keeps);
    if (!dic) return;
    int changed = 0;
    for (size_t i = 0; i < sizeof packs / sizeof *packs; i++) {
        size_t n = 0, out_n = 0;
        void *in = rom_served(packs[i], &n, NULL), *out = NULL;
        if (!in) continue;
        if (zgw_zora_waterfall_pack(in, n, dic, dn, &out, &out_n)) {
            Overlay *o = rom_make(packs[i], out, out_n, "zgw", "Zora Royal Sash climbs waterfalls", keeps);
            grown(o);
            if (o) changed++;
        }
        free(in);
    }
    free(dic);
    if (changed) rt_log("zgw: Zora Royal Sash climbs waterfalls: patched %d actor packs", changed);
}

// ---- ZGW's headgear without its masks (zgw_masks.c), each with its own switch
static void masks(void) {
    for (int k = 0; k < ZGW_MASKS; k++) {
        const ZgwMask *mask = &zgw_masks[k];
        if (!mods_code_patch_on(MOD_PATCH_MASKS + k)) continue;
        for (int i = 0; i < 2 && mask->models[i]; i++) {
            char name[128], what[96], keeps[96];
            snprintf(name, sizeof name, "Model/%s.bfres.mc", mask->models[i]);
            snprintf(what, sizeof what, "%s without its mask", mask->name);
            snprintf(keeps, sizeof keeps, "%s keeps its mask", mask->name);
            size_t n = 0, out_n = 0;
            void *in = rom_served(name, &n, keeps), *out = NULL;
            if (in && zgw_mask_model(in, n, mask, &out, &out_n)) grown(rom_make(name, out, out_n, "masks", what, keeps));
            else if (in) rt_log("RomFS: %s has no mask the port knows; %s", name, keeps);
            free(in);
        }
    }
}

// ---- in order. Where two change one file, the later works on the earlier one's: the player's pack is first the
// character's, then gets the gear lights, then the fading.
#define PLAYER "Pack/Actor/Player.pack.zs"

void rom_made_grown(void) {
    // the player as a story character (char_model.c): two members are larger than the game's
    if (char_model_start())
        grown(change(NAMES(PLAYER), char_model_pack, "characters", "the chosen character",
                     "the character has Link's proportions"));
    zgw_logo();
    zgw_zora_waterfall();
    masks();
    scenery();
    // the larger Dream Home (dream_home.c): the list that lays out the save; without it the house stays the game's
    Overlay *list = change(NAMES("GameData/GameDataList.Product.140.byml.zs", "GameData/GameDataList.Product.110.byml.zs"),
                           dream_home_schema_build, "house", "Dream Home save layout",
                           "the Dream Home keeps the game's 15 rooms");
    grown(list);
    dream_home_schema_served(list != NULL);
    // the same list with longer pouches (pouch_slots.c)
    list = change(NAMES("GameData/GameDataList.Product.140.byml.zs", "GameData/GameDataList.Product.110.byml.zs"),
                  pouch_slots_schema_build, "pouch", "weapon, bow and shield save layout", "the pouches keep the game's places");
    grown(list);
    pouch_slots_served(list != NULL);
    // the event for picking things up, with the swap screen of the treasure chests (full_pouch.c)
    Overlay *event = change(NAMES("Event/EventFlow/DmF_SY_Get.bfevfl.zs"), full_pouch_build, "pouch", "swapping at a full pouch",
                            "a full pouch refuses things on the ground");
    grown(event);
    full_pouch_served(event != NULL);
    randomizer();
    mimics();
}

void rom_made_rest(void) {
    static const char travel[] = "fast travel keeps the game's length";
    int actors_have_room = heap_sizes();
    if (change(NAMES("Pack/Actor/PlayerCamera.pack.zs"), cam_pack_build, "camera", "camera speed",
               "the camera keeps its own speed")) cam_pack_served();
    coop_romfs_overlay();
    change(NAMES("SLink2/slink2.Product.110.bslnk.zs", "SLink2/slink2.Product.140.bslnk.zs",
                 "SLink2/slink2.Product.100.bslnk.zs"), sound_mutes_build, "sound", "sound mutes", "the game keeps every sound");
    change(NAMES("ELink2/elink2.Product.110.belnk.zs", "ELink2/elink2.Product.140.belnk.zs",
                 "ELink2/elink2.Product.100.belnk.zs"), item_sparkle_build, "effect", "item sparkle hidden",
           "the items keep their sparkle");
    hidden_elements();
    inventory_light();
    change(NAMES("Pack/Actor/Npc_AncientAssistant003.pack.zs"), house_shop_build, "house", "Dream Home room stock",
           "the shop keeps its stock");
    change(NAMES("Event/EventFlow/Npc_AncientAssistant003.110.bfevfl.zs", "Event/EventFlow/Npc_AncientAssistant003.bfevfl.zs"),
           dream_home_flow_build, "house", "Dream Home shop's room limit", "the shop gives out 15 rooms at most");
    change(NAMES(PLAYER), player_fade_build, "camera", "player stays visible near the camera",
           "the player fades near the camera as in the game");
    change(NAMES("Event/EventFlow/DmF_SY_WarpIn.110.bfevfl.zs", "Event/EventFlow/DmF_SY_WarpIn.bfevfl.zs"),
           quick_travel_build, "travel", "quick fast travel: leaving", travel);
    change(NAMES("Event/EventFlow/DmF_SY_WarpOut.bfevfl.zs"), quick_travel_build, "travel", "quick fast travel: arriving",
           travel);
    draw_distance(actors_have_room);
}
