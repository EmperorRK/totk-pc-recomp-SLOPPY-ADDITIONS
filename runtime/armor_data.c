// What the armor sets show about a piece (armor_sets.h ArmorPiece): its name in the game's language, defense, rank,
// series and effects, read from the game's files as the game reads them (a mod's copy first: romfs_read_plain), so a
// mod that changes armour shows its own values. Nothing here touches the game's memory.
//
// The files (1.2.1 and 1.4.3 alike):
// - Pack/Actor/<actor>.pack.zs member Component/ArmorParam/<actor>.game__component__ArmorParam.bgyml: BaseDefense,
//   Rank (absent: 1), SeriesName and ArmorEffect (a list of {ArmorEffectType}). An upgraded piece is an actor of its
//   own whose table names the one it upgrades as $parent (Work/Component/ArmorParam/<parent>.game__component__
//   ArmorParam.gyml) and holds only what differs; Default is the root every chain ends at.
// - GameParameter/SeriesArmorEffectParamList/Default.game__equipment__SeriesArmorEffectParamList.bgyml: each series'
//   set bonus (SeriesArmorEffectList: {SeriesName, ArmorEffect}). The game grants it when all three pieces are of one
//   series and each has ActivateSetBonus (a bool the data sets from two stars on, rank 3; inherited through $parent).
// - Mals/<locale>.Product.<n>.sarc.zs member ActorMsg/PouchContent.msbt: <actor>_Name, the name the inventory shows.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "armor_sets.h"
#include "tex.h"
#include "bc3_decode.h"
#include "fs.h"
#include "gamefile.h"
#include "host.h"
#include "mods.h"
#include "platform/platform.h"
#include "ui_text.h"

int sarc_member(const uint8_t *p, size_t n, const char *name, size_t *at, size_t *size);   // restbl.c

// One 256-square pouch icon. Follow the first BRTI and mip pointers in the
// served BNTX, then reduce each 4x4 block to four alpha-weighted atlas pixels.
static int decode_icon(const uint8_t *file, size_t n, uint8_t *out, int pitch) {
    if (n < 0x30 || memcmp(file, "BNTX", 4)) return 0;
    uint32_t table = u32le(file + 0x28);
    if (table > n - 8) return 0;
    uint32_t header = u32le(file + table);
    if (n < 0x78 || header > n - 0x78) return 0;
    const uint8_t *h = file + header;
    if (memcmp(h, "BRTI", 4) || u32le(h + 0x24) != 256 || u32le(h + 0x28) != 256) return 0;
    uint32_t mips = u32le(h + 0x70), format = u32le(h + 0x1c) >> 8, th = u32le(h + 0x34) & 7;
    if (mips > n - 8 || th > 3 || (format != 0x2d && format != 0x1c)) return 0;
    uint32_t data = u32le(file + mips);
    if (data > n || n - data < 65536) return 0;
    for (int y = 0; y < 64; y++) {
        for (int x = 0; x < 64; x++) {
            const uint8_t *block = file + data + nvn_bl_offset(x * 16, y, 0, 1024, 64, th, 0);
            uint8_t rgba[16][4], ep[2][3];
            int pos[16];
            if (format == 0x1c) bc3_decode(block, rgba, ep, pos);
            else if (!astc_decode_block(block, 4, 4, h[0x1c] == 6, &rgba[0][0])) memset(rgba, 0, sizeof rgba);
            for (int q = 0; q < 4; q++) {
                unsigned sum[4] = {0};
                for (int j = 0; j < 4; j++) {
                    int i = (q / 2 * 2 + j / 2) * 4 + q % 2 * 2 + j % 2;
                    for (int c = 0; c < 3; c++) sum[c] += rgba[i][c] * rgba[i][3];
                    sum[3] += rgba[i][3];
                }
                uint8_t *pixel = out + (y * 2 + q / 2) * pitch + (x * 2 + q % 2) * 4;
                for (int c = 0; c < 3; c++) pixel[c] = sum[3] ? sum[c] / sum[3] : 0;
                pixel[3] = (sum[3] + 2) / 4;
            }
        }
    }
    return 1;
}

int armor_icon(const char *actor, uint8_t *out, int pitch) {
    char path[128];
    snprintf(path, sizeof path, "UI/Tex/Icon/%s.bntx.zs", actor);
    size_t n = 0;
    uint8_t *file = romfs_read_plain(path, &n);
    int ok = file && decode_icon(file, n, out, pitch);
    free(file);
    return ok;
}

// One icon of the common layouts' BNTX, h its BRTI header: BC4 with the coverage alone, or ASTC 4x4.
static int decode_sign(const uint8_t *file, size_t n, const uint8_t *h, uint8_t *out) {
    const uint32_t format = u32le(h + 0x1c) >> 8, side = u32le(h + 0x24), mips = u32le(h + 0x70), th = u32le(h + 0x34) & 7;
    const uint32_t bytes = format == 0x1d ? 8 : format == 0x2d ? 16 : 0, blocks = side / 4;
    if (!bytes || !side || side % 4 || side > ARMOR_SIGN - 4 || u32le(h + 0x28) != side || th > 4 || mips > n - 8) return 0;
    const uint32_t data = u32le(file + mips), edge = (ARMOR_SIGN - side) / 2;
    for (uint32_t y = 0; y < blocks; y++)
        for (uint32_t x = 0; x < blocks; x++) {
            const uint64_t at = data + nvn_bl_offset(x * bytes, y, 0, blocks * bytes, blocks, th, 0);
            if (at > n - bytes) return 0;
            uint8_t px[16][4], ep[2][3], bc[16] = {0};
            int pos[16];
            if (bytes == 8) {
                memcpy(bc, file + at, 8);
                bc3_decode(bc, px, ep, pos);
                for (int i = 0; i < 16; i++) px[i][0] = px[i][1] = px[i][2] = 255;
            } else if (!astc_decode_block(file + at, 4, 4, false, &px[0][0])) memset(px, 0, sizeof px);
            for (uint32_t r = 0; r < 4; r++)
                memcpy(out + ((edge + y * 4 + r) * ARMOR_SIGN + edge + x * 4) * 4, px[r * 4], 16);
        }
    return (int)side;
}

// UI/LayoutArchive/Common.Product.<n>.Nin_NX_NVN.blarc.zs member timg/__Combined.bntx holds the common layouts' textures.
int armor_effect_signs(const char *const *names, int count, uint8_t *out) {
    memset(out, 0, (size_t)count * ARMOR_SIGN * ARMOR_SIGN * 4);
    size_t len = 0, at = 0, n = 0;
    const char *rel = romfs_find("UI/LayoutArchive/Common.Product.", ".Nin_NX_NVN.blarc.zs");
    uint8_t *sarc = rel ? romfs_read_plain(rel, &len) : NULL;
    int side = 0, found = 0;
    if (sarc && sarc_member(sarc, len, "timg/__Combined.bntx", &at, &n) && n > 0x100 && !memcmp(sarc + at, "BNTX", 4)) {
        const uint8_t *file = sarc + at;
        const uint32_t textures = u32le(file + 0x24), table = u32le(file + 0x28);
        for (uint32_t i = 0; i < textures && table + 8ull * i <= n - 8; i++) {
            const uint32_t header = u32le(file + table + 8 * i);
            if (header > n - 0x78 || memcmp(file + header, "BRTI", 4)) break;
            const uint32_t text = u32le(file + header + 0x60);
            if (text > n - 2) continue;
            const size_t length = file[text] | (size_t)file[text + 1] << 8;
            if (length > n - 2 - text) continue;
            for (int k = 0; k < count; k++) {
                char want[64];
                const size_t w = (size_t)snprintf(want, sizeof want, "BonusIcon72_%s_00^", names[k]);
                if (length <= w || memcmp(file + text + 2, want, w)) continue;
                int s = decode_sign(file, n, file + header, out + (size_t)k * ARMOR_SIGN * ARMOR_SIGN * 4);
                if (s) side = s, found++;
            }
        }
    }
    free(sarc);
    rt_log("armor effects: %d icons of %d pixels from %s", found, side, rel ? rel : "nothing");
    return side;
}

// Read the per-copy Content struct. The backing Name and ColorVariation arrays span
// both pouch copies, so using either array length would read into the other copy.
int armor_pouch_capacity(void) {
    const char *path = rt_game_version == 143 ? "GameData/GameDataList.Product.140.byml.zs"
                                              : "GameData/GameDataList.Product.110.byml.zs";
    size_t n = 0;
    uint8_t *file = romfs_read_plain(path, &n);
    Byml b;
    uint8_t type;
    uint32_t data, structs, item, hash, size;
    int capacity = 150;
    if (file && byml_open(&b, file, n) && byml_get(&b, b.root, "Data", &type, &data) && type == BY_DICT &&
        byml_get(&b, data, "Struct", &type, &structs) && type == BY_ARRAY) {
        for (uint32_t i = 0; byml_at(&b, structs, i, &type, &item); i++) {
            if (type != BY_DICT || !byml_get(&b, item, "Hash", &type, &hash) || type != BY_UINT ||
                hash != 0x1cb951d4u) continue;
            if (byml_get(&b, item, "Size", &type, &size) && type == BY_UINT && size)
                capacity = size > ARMOR_POUCH_SIZE ? ARMOR_POUCH_SIZE : (int)size;
            break;
        }
    }
    free(file);
    rt_log("armor pouch: reading up to %d slots per copy", capacity);
    return capacity;
}

// The ArmorEffectType words of the list key names in the dictionary at off, added to fx after the *n there.
static void byml_effects(const Byml *b, uint32_t off, char fx[ARMOR_FX][48], int *n) {
    uint8_t t;
    uint32_t list, item;
    if (!byml_get(b, off, "ArmorEffect", &t, &list) || t != BY_ARRAY) return;
    for (uint32_t i = 0; *n < ARMOR_FX && byml_at(b, list, i, &t, &item); i++) {
        const char *w = t == BY_DICT ? byml_str(b, item, "ArmorEffectType") : NULL;
        if (w) snprintf(fx[(*n)++], 48, "%s", w);
    }
}

// ---- MSBT: the labels and texts of one message file (UTF-16 little endian)

typedef struct { char actor[ARMOR_ACTOR]; char name[ARMOR_TEXT]; } Label;

typedef struct { Label **labels; int *count; } LabelsOut;

// Every <actor>_Name label of an armour piece (Armor_...): added to the list.
static void armor_name(const char *label, size_t len, const uint8_t *txt, size_t txt_n, uint32_t index, void *ctx) {
    LabelsOut *out = ctx;
    if (len < 11 || len - 5 >= ARMOR_ACTOR || strncmp(label, "Armor_", 6) || memcmp(label + len - 5, "_Name", 5)) return;
    Label *grown = realloc(*out->labels, (size_t)(*out->count + 1) * sizeof *grown);
    if (!grown) return;
    *out->labels = grown;
    Label *e = &grown[(*out->count)++];
    memcpy(e->actor, label, len - 5);
    e->actor[len - 5] = 0;
    msbt_text(txt, txt_n, index, e->name, sizeof e->name);
}

// ---- the cache

typedef struct { char actor[ARMOR_ACTOR]; ArmorPiece piece; int found; } Known;

static PlatMutex lock = PLAT_MUTEX_INIT;
static Label *names;
static int nnames, names_read;
static Known *known;
static int nknown;
static uint8_t *series_file;   // the set bonus table, kept whole
static size_t series_n;
static int series_read;

// The message file of the game's language: Mals/<locale>.Product.<n>.sarc.zs, whatever the build's number.
static void names_load(void) {
    names_read = 1;
    char prefix[32];
    snprintf(prefix, sizeof prefix, "Mals/%s.Product.", mods_mals_locale());
    const char *rel = romfs_find(prefix, ".sarc.zs");
    size_t n = 0, at, size;
    uint8_t *sarc = rel ? romfs_read_plain(rel, &n) : NULL;
    if (sarc && sarc_member(sarc, n, "ActorMsg/PouchContent.msbt", &at, &size))
        msbt_each(sarc + at, size, armor_name, &(LabelsOut){&names, &nnames});
    rt_log("armor sets: %d armour names from %s", nnames, rel ? rel : prefix);
    free(sarc);
}

static const char *name_of(const char *actor) {
    for (int i = 0; i < nnames; i++)
        if (!strcmp(names[i].actor, actor)) return names[i].name;
    return NULL;
}

// Whether an actor pack has a member of a component, by the part of its path that names it. A SARC's names stand
// between its header and the start of its data.
static int pack_has(const uint8_t *pack, size_t n, const char *part) {
    size_t len = strlen(part), end = n >= 16 ? u32le(pack + 12) : 0;
    if (end > n) end = n;
    for (size_t i = 0; i + len <= end; i++)
        if (pack[i] == (uint8_t)part[0] && !memcmp(pack + i, part, len)) return 1;
    return 0;
}

// The table of actor (an armour piece or one it upgrades), following $parent until every field is set or Default is
// reached. 0 when the first table is missing.
static int piece_read(const char *actor, ArmorPiece *pc) {
    char cur[ARMOR_ACTOR];
    snprintf(cur, sizeof cur, "%s", actor);
    int have_def = 0, have_rank = 0, have_series = 0, have_fx = 0, have_bonus = 0, found = 0;
    for (int depth = 0; depth < 8 && cur[0] && strcmp(cur, "Default"); depth++) {
        char rel[160], member[200];
        snprintf(rel, sizeof rel, "Pack/Actor/%s.pack.zs", cur);
        snprintf(member, sizeof member, "Component/ArmorParam/%s.game__component__ArmorParam.bgyml", cur);
        size_t n = 0, at, size;
        uint8_t *pack = romfs_read_plain(rel, &n);
        Byml b;
        if (!pack || !sarc_member(pack, n, member, &at, &size) || !byml_open(&b, pack + at, size)) {
            free(pack);
            break;
        }
        found = 1;
        if (!depth) pc->dyeable = pack_has(pack, n, "Component/ColorVariationParam/");
        uint8_t t;
        uint32_t v;
        if (!have_def && byml_get(&b, b.root, "BaseDefense", &t, &v) && (t == BY_INT || t == BY_UINT))
            pc->defense = (int)v, have_def = 1;
        if (!have_rank && byml_get(&b, b.root, "Rank", &t, &v) && (t == BY_INT || t == BY_UINT))
            pc->rank = (int)v, have_rank = 1;
        if (!have_bonus && byml_get(&b, b.root, "ActivateSetBonus", &t, &v) && t == BY_BOOL)
            pc->bonus = v != 0, have_bonus = 1;
        const char *s = byml_str(&b, b.root, "SeriesName");
        if (!have_series && s) snprintf(pc->series, sizeof pc->series, "%s", s), have_series = 1;
        if (!have_fx) {
            byml_effects(&b, b.root, pc->fx, &pc->nfx);
            have_fx = pc->nfx > 0;
        }
        // the next table: Work/Component/ArmorParam/<name>.game__component__ArmorParam.gyml
        const char *parent = byml_str(&b, b.root, "$parent");
        const char *slash = parent ? strrchr(parent, '/') : NULL;
        const char *dot = slash ? strchr(slash, '.') : NULL;
        cur[0] = 0;
        if (dot && dot - slash - 1 < ARMOR_ACTOR) {
            memcpy(cur, slash + 1, (size_t)(dot - slash - 1));
            cur[dot - slash - 1] = 0;
        }
        free(pack);
        if (have_def && have_rank && have_series && have_fx && have_bonus) break;
    }
    if (!have_rank) pc->rank = 1;
    if (!have_def) pc->defense = found ? 0 : -1;
    return found;
}

// RSDB stores three path strings per actor and one bit per tag, packed across
// row boundaries. Keep only the slots needed for equipment. Called under lock.
static int armor_slot_tag(const char *actor) {
    typedef struct { char actor[ARMOR_ACTOR]; int slot; } Entry;
    static Entry *entries;
    static int count, loaded;
    if (!loaded) {
        loaded = 1;
        size_t n = 0;
        uint8_t *file = romfs_read_plain(rt_game_version == 143 ? "RSDB/Tag.Product.143.rstbl.byml.zs"
                                                               : "RSDB/Tag.Product.121.rstbl.byml.zs", &n);
        Byml b;
        uint8_t type;
        uint32_t paths, tags, bits, v;
        if (file && byml_open(&b, file, n) &&
            byml_get(&b,b.root,"PathList",&type,&paths) && type == BY_ARRAY && paths <= n-4 &&
            byml_get(&b,b.root,"TagList",&type,&tags) && type == BY_ARRAY && tags <= n-4 &&
            byml_get(&b,b.root,"BitTable",&type,&bits) && type == 0xa1 && bits <= n-4) {
            uint32_t rows = byml_u24(&b,file+paths+1)/3, cols = byml_u24(&b,file+tags+1);
            uint32_t bytes = byml_u32(&b,file+bits);
            const char *names[] = {"PouchSort_Armor_Head", "PouchSort_Armor_Upper", "PouchSort_Armor_Lower"};
            int index[ARMOR_PARTS] = {-1,-1,-1};
            for (uint32_t j = 0; byml_at(&b,tags,j,&type,&v); j++) {
                const char *tag = type == BY_STR ? byml_table(&b,b.strings,v) : NULL;
                for (int p = 0; tag && p < ARMOR_PARTS; p++)
                    if (!strcmp(tag,names[p])) index[p] = (int)j;
            }
            if (bytes <= n-bits-4 && (uint64_t)rows*cols <= (uint64_t)bytes*8 && rows <= n/12)
                entries = calloc(rows,sizeof *entries);
            for (uint32_t i = 0; entries && i < rows; i++) {
                int slot = 0;
                for (int p = 0; p < ARMOR_PARTS; p++) {
                    if (index[p] < 0) continue;
                    size_t bit = (size_t)i*cols + index[p];
                    if (file[bits+4+bit/8] & (1u << (bit%8))) slot = slot ? -1 : p+1;
                }
                if (slot <= 0 || !byml_at(&b,paths,i*3+1,&type,&v) || type != BY_STR) continue;
                const char *name = byml_table(&b,b.strings,v);
                if (!name || strlen(name) >= ARMOR_ACTOR) continue;
                strcpy(entries[count].actor,name);
                entries[count++].slot = slot;
            }
        }
        free(file);
        rt_log("armor browser: %d tagged pieces", count);
    }
    for (int i = 0; i < count; i++)
        if (!strcmp(entries[i].actor,actor)) return entries[i].slot;
    return 0;
}

int armor_piece(const char *actor, ArmorPiece *out) {
    memset(out, 0, sizeof *out);
    if (!actor || !*actor) return 0;
    if (!romfs_file_count()) {   // asked before the file system is up: nothing is kept, the next ask reads
        snprintf(out->name, sizeof out->name, "%s", actor);
        out->defense = -1, out->rank = 1;
        return 0;
    }
    plat_mutex_lock(&lock);
    if (!names_read) names_load();
    for (int i = 0; i < nknown; i++)
        if (!strcmp(known[i].actor, actor)) {
            *out = known[i].piece;
            int found = known[i].found;
            plat_mutex_unlock(&lock);
            return found;
        }
    ArmorPiece pc = {0};
    int found = piece_read(actor, &pc);
    pc.slot_tag = armor_slot_tag(actor);
    const char *name = name_of(actor);
    snprintf(pc.name, sizeof pc.name, "%s", name && *name ? name : actor);
    Known *grown = realloc(known, (size_t)(nknown + 1) * sizeof *known);
    if (grown) {
        known = grown;
        snprintf(known[nknown].actor, ARMOR_ACTOR, "%s", actor);
        known[nknown].piece = pc, known[nknown].found = found;
        nknown++;
    }
    plat_mutex_unlock(&lock);
    *out = pc;
    return found;
}

int armor_series_bonus(const char *series, char fx[ARMOR_FX][48]) {
    int n = 0;
    if (!series || !*series) return 0;
    plat_mutex_lock(&lock);
    if (!series_read) {
        series_read = 1;
        series_file = romfs_read_plain(
            "GameParameter/SeriesArmorEffectParamList/Default.game__equipment__SeriesArmorEffectParamList.bgyml",
            &series_n);
    }
    Byml b;
    uint8_t t;
    uint32_t list, item;
    if (series_file && byml_open(&b, series_file, series_n) && byml_get(&b, b.root, "SeriesArmorEffectList", &t, &list) &&
        t == BY_ARRAY)
        for (uint32_t i = 0; byml_at(&b, list, i, &t, &item); i++) {
            const char *s = t == BY_DICT ? byml_str(&b, item, "SeriesName") : NULL;
            if (s && !strcmp(s, series)) {
                byml_effects(&b, item, fx, &n);
                break;
            }
        }
    plat_mutex_unlock(&lock);
    return n;
}

void armor_data_forget(void) {
    plat_mutex_lock(&lock);
    free(names), free(known);
    names = NULL, known = NULL;
    nnames = nknown = names_read = 0;
    plat_mutex_unlock(&lock);
}

// ---- effects as words a player reads

static const struct { const char *word; UiTextId text; } fx_texts[] = {
    {"ResistCold", UI_MENU_ARMOR_FX_COLD}, {"ResistHot", UI_MENU_ARMOR_FX_HEAT},
    {"ResistBurn", UI_MENU_ARMOR_FX_FLAME}, {"NoBurning", UI_MENU_ARMOR_FX_FLAME},
    {"ResistElectric", UI_MENU_ARMOR_FX_SHOCK}, {"ResitLightning", UI_MENU_ARMOR_FX_SHOCK},
    {"ResistFreeze", UI_MENU_ARMOR_FX_FREEZE}, {"QuietnessUp", UI_MENU_ARMOR_FX_STEALTH},
    {"AttackUp", UI_MENU_ARMOR_FX_ATTACK}, {"AttackUpHot", UI_MENU_ARMOR_FX_ATTACK_HOT},
    {"ChargePowerUpHot", UI_MENU_ARMOR_FX_ATTACK_HOT}, {"AttackUpCold", UI_MENU_ARMOR_FX_ATTACK_COLD},
    {"ChargePowerUpCold", UI_MENU_ARMOR_FX_ATTACK_COLD}, {"AttackUpThunderstorm", UI_MENU_ARMOR_FX_ATTACK_STORM},
    {"ChargePowerUpThunderstorm", UI_MENU_ARMOR_FX_ATTACK_STORM}, {"AttackUpBone", UI_MENU_ARMOR_FX_ATTACK_BONE},
    {"SwimSpeedUp", UI_MENU_ARMOR_FX_SWIM}, {"DecreaseSwimStamina", UI_MENU_ARMOR_FX_SWIM_DASH},
    {"ClimbSpeedUp", UI_MENU_ARMOR_FX_CLIMB}, {"ClimbSpeedUpOnlyHorizontaly", UI_MENU_ARMOR_FX_CLIMB},
    {"DecreaseWallJumpStamina", UI_MENU_ARMOR_FX_CLIMB_JUMP}, {"MiasmaGuard", UI_MENU_ARMOR_FX_GLOOM},
    {"MiasmaDefenseUp", UI_MENU_ARMOR_FX_GLOOM}, {"NightMoveSpeedUp", UI_MENU_ARMOR_FX_NIGHT_SPEED},
    {"NightGlow", UI_MENU_ARMOR_FX_GLOW}, {"LightEmission", UI_MENU_ARMOR_FX_GLOW},
    {"LightFootprint", UI_MENU_ARMOR_FX_GLOW}, {"StalDisguise", UI_MENU_ARMOR_FX_DISGUISE},
    {"YigaDisguise", UI_MENU_ARMOR_FX_DISGUISE}, {"NotSlippy", UI_MENU_ARMOR_FX_SLIP},
    {"NoSlip", UI_MENU_ARMOR_FX_SLIP}, {"Moisturizing", UI_MENU_ARMOR_FX_SLIP},
    {"SandMoveUp", UI_MENU_ARMOR_FX_SAND}, {"SnowMoveUp", UI_MENU_ARMOR_FX_SNOW},
    {"NoFallDamage", UI_MENU_ARMOR_FX_FALL}, {"EnableUseSwordBeam", UI_MENU_ARMOR_FX_BEAM},
    {"SwordBeamUp", UI_MENU_ARMOR_FX_BEAM}, {"DecreaseChargeAttackStamina", UI_MENU_ARMOR_FX_CHARGE},
    {"DecreaseZonauEnergy", UI_MENU_ARMOR_FX_BATTERY}, {"ZonauEnergyHealUp", UI_MENU_ARMOR_FX_BATTERY},
    {"DivingMobilityUp", UI_MENU_ARMOR_FX_DIVE}, {"RupeeGuard", UI_MENU_ARMOR_FX_RUPEE},
};

const char *armor_fx_text(const char *word, char *buf, size_t cap) {
    for (size_t i = 0; i < sizeof fx_texts / sizeof *fx_texts; i++)
        if (!strcmp(fx_texts[i].word, word)) return menu_text(fx_texts[i].text);
    if (!strncmp(word, "Mask", 4)) return menu_text(UI_MENU_ARMOR_FX_DISGUISE);         // MaskBokoblin, MaskAll, ...
    if (!strncmp(word, "SoulPowerUp", 11)) return menu_text(UI_MENU_ARMOR_FX_SAGE);     // SoulPowerUpFire, ...
    // an effect without a text of ours (SpinAttack, WakeWind): its word with spaces, ClimbWaterfall -> Climb waterfall
    size_t k = 0;
    for (const char *s = word; *s && k + 2 < cap; s++) {
        if (s != word && *s >= 'A' && *s <= 'Z') buf[k++] = ' ', buf[k++] = (char)(*s - 'A' + 'a');
        else buf[k++] = *s;
    }
    buf[k < cap ? k : cap - 1] = 0;
    return buf;
}
