// Seven sound mutes (Sound tab): the item pickup chime, the cue when Link starts talking to someone, the cue of the
// other A-button actions (open a door, examine, sit, take, ...), the cue when an item cannot be picked up because the
// pouch is full, the dialogue clicks (the next line, choosing a reply), the sounds of hearts filling up and the sounds
// of hearts breaking. Each one is its own switch, off by default; a change takes effect at the next start. The same
// file holds the item sparkle switch (TOTK_HIDE_ITEM_SPARKLE, item_sparkle_patch below), an edit of the effect-link
// table (ELink2/elink2.Product.*.belnk.zs) served the same way.
//
// The game decides these cues in its sound-link table (SLink2/slink2.Product.*.bslnk.zs, an XLNK file), not in code:
//   - UI_GlobalSound: PickUp_Default, PickUp_KeySmall and PickUp_Weapon play SYS_ItemGet_Common (the pickup chime;
//     rupees, ore and Zonai charges keep their own sounds);
//   - UI_DoCommand_00: anim_Decide_play is a switch on the A-button command (the DoCommand_00 message number); its
//     case 2 (Talk) plays Sys_Do_Start, and the other cases (Open, Examine, Take, Sit, ...) play Sys_Do_Start or
//     SYS_ItemGet_Common. The Autobuild cases play their own sounds and are left alone;
//   - UI_Pouch_00: the action window's text-in plays Sys_Do_Invalid, the refusal when the pouch is full; UI_SimpleInfo_00
//     plays it with the small message for a full weapon, bow or shield pouch;
//   - UI_MessageDialog_00 (the dialogue mute): A to go on plays Sys_Talk_Next, and choosing a reply is a switch on an
//     enum whose Normal and Cancel cases play Sys_Do_Start and Sys_Talk_End;
//   - UI_GlobalSound's mc_Heart* and mc_ExtraHeartUp and UI_PlayerStatus_00 (the heart refill mute): SE_S_HP_GAUGE_UP
//     as the hearts fill, Sys_ExtraHeartUp_01 for the yellow ones, Sys_HeartRecovery_00 and
//     Sys_HeartContainer_Recovery_Full for broken hearts coming back;
//   - UI_PlayerStatus_00 (the heart loss mute): UI_PlayerStatus_HeartDecrease_00 and UI_PlayerStatus_HardHeartBreak_00,
//     hearts broken by gloom. An ordinary hit has no sound of its own on the heart gauge. The low-health alarm
//     (Sys_HeartAlert_*) and a changed number of heart containers (Sys_HeartMax_*) are left alone.
// A door's own sound and Link putting an item away are other entries and stay.
//
// The game unpacks that table with zstd's streaming decoder, which the port does not intercept, so the mutes are
// written into the file: at start rom_made.c) passes the game's file to sound_mutes_build, which unpacks
// it with the pack dictionary, patches one 32-bit field per muted call and packs it again, and rom_made.c serves the
// result in its place. The field:
//   - a call inside a switch: its condition (an offset into the condition table) points at a condition that never
//     holds, an integer "equals" whose value no command or flag takes, so the switch skips it;
//   - a call on its own: its Volume parameter (a direct-value index) points at a direct value of 0.0. All of these
//     calls have a parameter set of their own (checked here: a shared set is left alone);
//   - a heart call without a Volume: its RuntimeAssetName names DummyBlank, the silent sound the game itself gives
//     thousands of calls.
//
// File layout (the 64-bit XLNK layout, version 0x21 and later), as tools/slink_probe.py reads it for checking:
//   0x30 number of direct values, 0x20 local-property names (the direct values follow them and the enum names),
//   0x48 number of users, 0x50 condition table, 0x58 name table, 0x60 user name CRC32s, then the user offsets, then
//   the parameter defines (their pool names the asset parameters) and the asset parameter sets.
//   A user: +4 local-property count (u16), +8 asset-call count, then from +0x38 the local names, the user params,
//   two bytes per call, aligned to 4, and the calls, 0x30 bytes each: +0 key name, +0xA flags (bit 0: a container),
//   +0x20 parameter set or container offset, +0x28 condition offset (0xFFFFFFFF: none).
//   A condition: u32 kind (0 = switch case), +4 property type (1 = int), +5 comparison (0 = equals), +7 global,
//   +0xC the value.
//   A parameter set: a u64 mask of the asset parameters it has, then one u32 per set bit: (ref kind << 24) | index,
//   kind 0 = an index into the direct values.
#include "sound_mutes.h"

#include <stdlib.h>
#include <string.h>

#ifndef SOUND_MUTES_NO_RUNTIME
#include <zstd.h>

#include "cfg.h"
#include "host.h"
#endif

#define NONE32 0xFFFFFFFFu

typedef struct {
    const uint8_t *d;
    size_t n;
} Buf;

static int in(const Buf *b, uint64_t at, uint64_t len) { return at <= b->n && len <= b->n - at; }
static uint16_t rd16(const Buf *b, uint64_t at) { uint16_t v; memcpy(&v, b->d + at, 2); return v; }
static uint32_t rd32(const Buf *b, uint64_t at) { uint32_t v; memcpy(&v, b->d + at, 4); return v; }
static uint64_t rd64(const Buf *b, uint64_t at) { uint64_t v; memcpy(&v, b->d + at, 8); return v; }
static uint64_t align8(uint64_t x) { return (x + 7) & ~7ull; }

// Standard CRC-32 (the table's user names are hashed with it).
static uint32_t crc32_bytes(const uint8_t *s, size_t n) {
    uint32_t c = 0xFFFFFFFFu;
    for (; n; n--, s++) {
        c ^= (uint8_t)*s;
        for (int k = 0; k < 8; k++) c = c >> 1 ^ (0xEDB88320u & -(c & 1));
    }
    return ~c;
}

static uint32_t crc32_str(const char *s) { return crc32_bytes((const uint8_t *)s, strlen(s)); }

// A string of the name table, or NULL when it runs off the end.
static const char *name_at(const Buf *b, uint64_t names, uint64_t pos) {
    if (!in(b, names + pos, 1)) return NULL;
    const char *s = (const char *)b->d + names + pos;
    return memchr(s, 0, b->n - (names + pos)) ? s : NULL;
}

typedef struct {
    uint64_t names, conds, user_hashes, user_offsets, params, directs;
    uint32_t nusers, ndirect, nuser_params, nasset_params;
    int volume_bit, asset_name_bit;
    uint64_t asset_param_names;   // the defines' entries for the asset parameters (24 bytes each)
    uint64_t pool;
    uint64_t enums;               // the enum value names: one name-table offset (u64) per value
    uint32_t nenum;
} Layout;

static int read_layout(const Buf *b, Layout *L) {
    if (!in(b, 0, 0x60) || memcmp(b->d, "XLNK", 4) || rd32(b, 8) < 0x21) return 0;
    uint64_t local_names = rd64(b, 0x20);
    uint32_t nlocal = rd32(b, 0x28), nenum = rd32(b, 0x2C);
    L->ndirect = rd32(b, 0x30);
    L->nusers = rd32(b, 0x48);
    L->conds = rd64(b, 0x50);
    L->names = rd64(b, 0x58);
    L->user_hashes = 0x60;
    L->user_offsets = align8(L->user_hashes + (uint64_t)L->nusers * 4);
    uint64_t pdt = align8(L->user_offsets + (uint64_t)L->nusers * 8);
    if (L->nusers > 100000 || !in(b, pdt, 0x14) || !in(b, L->names, 1) || !in(b, L->conds, 0x10)) return 0;
    L->nuser_params = rd32(b, pdt + 4);
    L->nasset_params = rd32(b, pdt + 8);
    uint32_t ntrig = rd32(b, pdt + 0x10);
    uint64_t defs = align8(pdt + 0x14);
    if (L->nuser_params > 256 || L->nasset_params > 64 || ntrig > 256) return 0;
    L->pool = defs + (uint64_t)(L->nuser_params + L->nasset_params + ntrig) * 24;
    L->asset_param_names = defs + (uint64_t)L->nuser_params * 24;
    L->params = align8(pdt + rd32(b, pdt));
    L->directs = local_names + (uint64_t)(nlocal + nenum) * 8;
    L->enums = local_names + (uint64_t)nlocal * 8;
    L->nenum = nenum;
    if (!in(b, L->directs, (uint64_t)L->ndirect * 4) || !in(b, L->pool, 1)) return 0;
    L->volume_bit = L->asset_name_bit = -1;
    for (uint32_t i = 0; i < L->nasset_params; i++) {
        uint64_t e = L->asset_param_names + i * 24ull;
        if (!in(b, e, 8)) return 0;
        const char *s = name_at(b, L->pool, rd64(b, e));
        if (s && !strcmp(s, "Volume")) L->volume_bit = (int)i;
        if (s && !strcmp(s, "RuntimeAssetName")) L->asset_name_bit = (int)i;
    }
    return L->asset_name_bit >= 0;   // the effect-link table has no Volume; the sound mutes check it themselves
}

static int64_t user_at(const Buf *b, const Layout *L, const char *name) {
    uint32_t h = crc32_str(name);
    for (uint32_t i = 0; i < L->nusers; i++)
        if (rd32(b, L->user_hashes + i * 4ull) == h) {
            uint64_t at = rd64(b, L->user_offsets + i * 8ull);
            return in(b, at, 0x38) ? (int64_t)at : -1;
        }
    return -1;
}

typedef struct {
    uint64_t at;                  // the call's file offset
    const char *key;
    uint16_t flags;
    uint32_t set, cond;
} Call;

// The calls of the user at `at`, in order; returns how many fit (at most cap) or -1 when the user is malformed.
static int user_calls(const Buf *b, const Layout *L, uint64_t at, Call *out, int cap) {
    uint32_t nlocal = rd16(b, at + 4), ncall = rd32(b, at + 8);
    if (ncall > 4096) return -1;
    uint64_t p = at + 0x38 + nlocal * 8ull + L->nuser_params * 4ull + ncall * 2ull;
    p = (p + 3) & ~3ull;
    if (!in(b, p, ncall * 0x30ull)) return -1;
    int n = 0;
    for (uint32_t i = 0; i < ncall && n < cap; i++, n++) {
        uint64_t c = p + i * 0x30ull;
        out[n].at = c;
        out[n].key = name_at(b, L->names, rd64(b, c));
        out[n].flags = rd16(b, c + 0xA);
        out[n].set = rd32(b, c + 0x20);
        out[n].cond = rd32(b, c + 0x28);
    }
    return n;
}

// The parameter value word of `bit` in the set at `set`, as a file offset, or 0 when the set lacks it.
static uint64_t param_word(const Buf *b, const Layout *L, uint32_t set, int bit) {
    uint64_t pp = L->params + set;
    if (!in(b, pp, 8)) return 0;
    uint64_t mask = rd64(b, pp);
    if (!(mask >> bit & 1)) return 0;
    uint64_t k = (uint64_t)__builtin_popcountll(mask & ((1ull << bit) - 1));
    return in(b, pp + 8 + k * 4, 4) ? pp + 8 + k * 4 : 0;
}

static const char *call_asset(const Buf *b, const Layout *L, const Call *c) {
    if (c->flags & 1) return NULL;
    uint64_t w = param_word(b, L, c->set, L->asset_name_bit);
    if (!w) return NULL;
    uint32_t raw = rd32(b, w);
    return raw >> 24 == 1 ? name_at(b, L->names, raw & 0xFFFFFF) : NULL;
}

// A switch-case condition that never holds: an integer "equals" with a value far outside any command number or flag
// (the table has such cases on hashed values). Taken from any user's calls; 0xFFFFFFFF when there is none.
static uint32_t never_condition(const Buf *b, const Layout *L) {
    static Call calls[4096];
    for (uint32_t u = 0; u < L->nusers; u++) {
        uint64_t at = rd64(b, L->user_offsets + u * 8ull);
        if (!in(b, at, 0x38)) continue;
        int n = user_calls(b, L, at, calls, 4096);
        for (int i = 0; i < n; i++) {
            uint64_t c = L->conds + calls[i].cond;
            if (calls[i].cond == NONE32 || !in(b, c, 0x10)) continue;
            if ((rd32(b, c) & 0xFF) == 0 && b->d[c + 4] == 1 && b->d[c + 5] == 0 && !b->d[c + 7]) {
                int32_t v = (int32_t)rd32(b, c + 0xC);
                if (v < -100000 || v > 100000) return calls[i].cond;
            }
        }
    }
    return NONE32;
}

// An enum "equals" condition with the value `name` (a ground material no UI switch takes): an enum case pointed at it
// never plays. The value at +8 is an index into the file's enum names (the count at 0x2C), which the game reads as one, so
// only a condition whose index names `name` is taken; some enum conditions hold a hash there instead.
static uint32_t never_enum_condition(const Buf *b, const Layout *L, const char *name) {
    static Call calls[4096];
    for (uint32_t u = 0; u < L->nusers; u++) {
        uint64_t at = rd64(b, L->user_offsets + u * 8ull);
        if (!in(b, at, 0x38)) continue;
        int n = user_calls(b, L, at, calls, 4096);
        for (int i = 0; i < n; i++) {
            uint64_t c = L->conds + calls[i].cond;
            if (calls[i].cond == NONE32 || !in(b, c, 0x18)) continue;
            if ((rd32(b, c) & 0xFF) || b->d[c + 4] || b->d[c + 5] || b->d[c + 7]) continue;
            const char *s = name_at(b, L->names, rd64(b, c + 0x10));
            uint32_t v = rd32(b, c + 8);
            const char *e = v < L->nenum ? name_at(b, L->names, rd64(b, L->enums + v * 8ull)) : NULL;
            if (s && e && !strcmp(s, name) && !strcmp(e, name)) return calls[i].cond;
        }
    }
    return NONE32;
}

static uint32_t zero_direct(const Buf *b, const Layout *L) {
    for (uint32_t i = 0; i < L->ndirect; i++)
        if (rd32(b, L->directs + i * 4ull) == 0) return i;
    return NONE32;
}

// Whether no other call of the file uses the parameter set at `set` (a shared set would mute the other call too).
static int set_is_own(const Buf *b, const Layout *L, uint32_t set) {
    static Call calls[4096];
    int uses = 0;
    for (uint32_t u = 0; u < L->nusers; u++) {
        uint64_t at = rd64(b, L->user_offsets + u * 8ull);
        if (!in(b, at, 0x38)) continue;
        int n = user_calls(b, L, at, calls, 4096);
        for (int i = 0; i < n; i++)
            if (!(calls[i].flags & 1) && calls[i].set == set && ++uses > 1) return 0;
    }
    return uses == 1;
}

// One muted call: its field at data+field_at takes `muted` when that mute is on; counted either way.
static void add_site(uint8_t *data, uint64_t field_at, uint32_t muted, int mute, const unsigned char *on, int *counts) {
    counts[mute]++;
    if (on[mute]) memcpy(data + field_at, &muted, 4);
}

// The calls of `user` (key `key`, or any key with no condition when key is NULL) that play `asset`: their Volume set
// to the direct value 0.0 when the mute is on. Only a parameter set of their own is changed.
static void silence(const Buf *b, const Layout *L, uint8_t *data, int64_t user, const char *key, const char *asset,
                    uint32_t zero, int mute, const unsigned char *on, int *counts) {
    static Call calls[4096];
    if (user < 0 || zero == NONE32) return;
    int n = user_calls(b, L, (uint64_t)user, calls, 4096);
    for (int i = 0; i < n; i++) {
        const char *a = call_asset(b, L, &calls[i]);
        if (!a || strcmp(a, asset)) continue;
        if (key ? !calls[i].key || strcmp(calls[i].key, key) : calls[i].cond != NONE32) continue;
        uint64_t w = param_word(b, L, calls[i].set, L->volume_bit);
        if (w && set_is_own(b, L, calls[i].set)) add_site(data, w, zero, mute, on, counts);
    }
}

// The RuntimeAssetName word of the game's own silent sound, taken from any call that plays it; NONE32 without one.
static uint32_t blank_asset(const Buf *b, const Layout *L) {
    static Call calls[4096];
    for (uint32_t u = 0; u < L->nusers; u++) {
        uint64_t at = rd64(b, L->user_offsets + u * 8ull);
        if (!in(b, at, 0x38)) continue;
        int n = user_calls(b, L, at, calls, 4096);
        for (int i = 0; i < n; i++) {
            const char *a = call_asset(b, L, &calls[i]);
            if (a && !strcmp(a, "DummyBlank")) return rd32(b, param_word(b, L, calls[i].set, L->asset_name_bit));
        }
    }
    return NONE32;
}

// Every call of `user` that plays `asset`, whatever its key: the Volume to 0.0, or the silent sound when it has none.
static void silence_asset(const Buf *b, const Layout *L, uint8_t *data, int64_t user, const char *asset, uint32_t zero,
                          uint32_t blank, int mute, const unsigned char *on, int *counts) {
    static Call calls[4096];
    if (user < 0) return;
    int n = user_calls(b, L, (uint64_t)user, calls, 4096);
    for (int i = 0; i < n; i++) {
        const char *a = call_asset(b, L, &calls[i]);
        if (!a || strcmp(a, asset) || !set_is_own(b, L, calls[i].set)) continue;
        uint64_t w = param_word(b, L, calls[i].set, L->volume_bit);
        if (w && zero != NONE32) add_site(data, w, zero, mute, on, counts);
        else if (!w && blank != NONE32)
            add_site(data, param_word(b, L, calls[i].set, L->asset_name_bit), blank, mute, on, counts);
    }
}

int sound_mutes_patch(uint8_t *data, size_t size, const unsigned char on[SOUND_MUTE_COUNT],
                      int counts[SOUND_MUTE_COUNT]) {
    Buf b = {data, size};
    Layout L;
    for (int i = 0; i < SOUND_MUTE_COUNT; i++) counts[i] = 0;
    if (!read_layout(&b, &L) || L.volume_bit < 0) return 0;
    int64_t pickup = user_at(&b, &L, "UI_GlobalSound"), docmd = user_at(&b, &L, "UI_DoCommand_00"),
            pouch = user_at(&b, &L, "UI_Pouch_00");
    if (docmd < 0 && pickup < 0) return 0;   // another XLNK file (the effect links)
    uint32_t never = never_condition(&b, &L), zero = zero_direct(&b, &L);
    static Call calls[4096];

    if (pickup >= 0 && zero != NONE32) {
        int n = user_calls(&b, &L, (uint64_t)pickup, calls, 4096);
        for (int i = 0; i < n; i++) {
            const char *a = call_asset(&b, &L, &calls[i]);
            if (!calls[i].key || strncmp(calls[i].key, "PickUp_", 7) || !a || strcmp(a, "SYS_ItemGet_Common")) continue;
            uint64_t w = param_word(&b, &L, calls[i].set, L.volume_bit);
            if (w && set_is_own(&b, &L, calls[i].set)) add_site(data, w, zero, SOUND_MUTE_PICKUP, on, counts);
        }
    }
    if (docmd >= 0 && never != NONE32) {
        int n = user_calls(&b, &L, (uint64_t)docmd, calls, 4096);
        for (int i = 0; i < n; i++) {
            const char *k = calls[i].key, *a = call_asset(&b, &L, &calls[i]);
            if (!k || strncmp(k, "anim_Decide_play_", 17) || !a) continue;
            if (strcmp(a, "Sys_Do_Start") && strcmp(a, "SYS_ItemGet_Common")) continue;   // the Autobuild cases
            int mute = !strcmp(k, "anim_Decide_play_02") ? SOUND_MUTE_TALK : SOUND_MUTE_ACTION;
            add_site(data, calls[i].at + 0x28, never, mute, on, counts);
        }
    }
    if (pouch >= 0) silence(&b, &L, data, pouch, NULL, "Sys_Do_Invalid", zero, SOUND_MUTE_POUCH_FULL, on, counts);
    // The small "cannot carry more" message (a full weapon, bow or shield pouch).
    silence(&b, &L, data, user_at(&b, &L, "UI_SimpleInfo_00"), "open", "Sys_Do_Invalid", zero, SOUND_MUTE_POUCH_FULL,
            on, counts);
    // The dialogue box: A to go on to the next text, and choosing a reply (an ordinary one or the cancel one).
    int64_t dialog = user_at(&b, &L, "UI_MessageDialog_00");
    silence(&b, &L, data, dialog, "anim_Pa_ABtn_00-DecideOut_play", "Sys_Talk_Next", zero, SOUND_MUTE_DIALOGUE, on,
            counts);
    // Choosing a reply is a switch on an enum (Normal, Cancel) whose cases have no Volume: they take a never-matching
    // enum condition instead.
    uint32_t never_enum = dialog >= 0 ? never_enum_condition(&b, &L, "Bog") : NONE32;
    if (never_enum != NONE32) {
        int n = user_calls(&b, &L, (uint64_t)dialog, calls, 4096);
        for (int i = 0; i < n; i++) {
            const char *k = calls[i].key, *a = call_asset(&b, &L, &calls[i]);
            if (!k || !a || calls[i].cond == NONE32) continue;
            if ((!strcmp(k, "button_decide_Normal") && !strcmp(a, "Sys_Do_Start")) ||
                (!strcmp(k, "button_decide_Cancel") && !strcmp(a, "Sys_Talk_End")))
                add_site(data, calls[i].at + 0x28, never_enum, SOUND_MUTE_DIALOGUE, on, counts);
        }
    }
    // The hearts: filling up (red, yellow, and broken ones coming back) and breaking.
    static const struct {
        const char *user, *asset;
        int mute;
    } hearts[] = {
        {"UI_GlobalSound", "SE_S_HP_GAUGE_UP", SOUND_MUTE_HEART_REFILL},
        {"UI_GlobalSound", "Sys_ExtraHeartUp_01", SOUND_MUTE_HEART_REFILL},
        {"UI_GlobalSound", "Sys_HeartRecovery_00", SOUND_MUTE_HEART_REFILL},
        {"UI_GlobalSound", "Sys_HeartContainer_Recovery_Full", SOUND_MUTE_HEART_REFILL},
        {"UI_PlayerStatus_00", "Sys_HeartRecovery_00", SOUND_MUTE_HEART_REFILL},
        {"UI_PlayerStatus_00", "UI_PlayerStatus_HeartDecrease_00", SOUND_MUTE_HEART_LOSS},
        {"UI_PlayerStatus_00", "UI_PlayerStatus_HardHeartBreak_00", SOUND_MUTE_HEART_LOSS},
    };
    uint32_t blank = blank_asset(&b, &L);
    for (size_t i = 0; i < sizeof hearts / sizeof *hearts; i++)
        silence_asset(&b, &L, data, user_at(&b, &L, hearts[i].user), hearts[i].asset, zero, blank, hearts[i].mute, on,
                      counts);
    int found = 0;
    for (int m = 0; m < SOUND_MUTE_COUNT; m++) found += counts[m];
    return found;
}

// The item sparkle (the glint on items lying on the ground) is the effect-link user ReactionHit's keys ItemKirakira,
// ItemKirakira_1E, ItemKirakira_NoPenetrate and ItemKirakira_Plus; the game looks them up by name. Each key's name
// offset moves 4 bytes on, to the same string without "Item" (Kirakira, Kirakira_1E, ...), so the game's lookups find
// nothing and it draws no sparkle. A user's keys are found by binary search over its sorted index (two bytes per call
// after the user params), so the renamed keys must keep that order: checked over the whole index, else undone.
static const char *const sparkle_keys[] = {"ItemKirakira", "ItemKirakira_1E", "ItemKirakira_NoPenetrate",
                                           "ItemKirakira_Plus"};

int item_sparkle_patch(uint8_t *data, size_t size) {
    Buf b = {data, size};
    Layout L;
    static Call calls[4096];
    if (!read_layout(&b, &L)) return 0;
    int64_t user = user_at(&b, &L, "ReactionHit");
    int n = user >= 0 ? user_calls(&b, &L, (uint64_t)user, calls, 4096) : -1;
    if (n <= 0) return 0;
    uint64_t saved[4], where[4];
    int moved = 0;
    for (int i = 0; i < n; i++)
        for (int k = 0; k < 4; k++)
            if (calls[i].key && !strcmp(calls[i].key, sparkle_keys[k]) && moved < 4) {
                uint64_t pos = rd64(&b, calls[i].at);
                where[moved] = calls[i].at;
                saved[moved++] = pos;
                pos += 4;
                memcpy(data + calls[i].at, &pos, 8);
            }
    // The sorted index: the renamed keys must still be in rising byte order with all the others (equal neighbours are
    // allowed: ReactionHit has two ReactionFire calls).
    uint64_t idx = (uint64_t)user + 0x38 + rd16(&b, (uint64_t)user + 4) * 8ull + L.nuser_params * 4ull;
    const char *prev = NULL;
    int sorted = moved > 0 && in(&b, idx, (uint64_t)n * 2);
    for (int j = 0; sorted && j < n; j++) {
        uint16_t c = rd16(&b, idx + j * 2ull);
        const char *k = c < n ? name_at(&b, L.names, rd64(&b, calls[c].at)) : NULL;
        if (!k || (prev && strcmp(prev, k) > 0)) sorted = 0;
        prev = k;
    }
    if (!sorted) {
        for (int m = 0; m < moved; m++) memcpy(data + where[m], &saved[m], 8);
        return 0;
    }
    return moved;
}

#ifndef SOUND_MUTES_NO_RUNTIME
#define MAX_RAW (64u << 20)

static const char *const setting[SOUND_MUTE_COUNT] = {
    [SOUND_MUTE_PICKUP] = "TOTK_MUTE_PICKUP_CHIME",
    [SOUND_MUTE_TALK] = "TOTK_MUTE_TALK_CUE",
    [SOUND_MUTE_ACTION] = "TOTK_MUTE_ACTION_CUE",
    [SOUND_MUTE_POUCH_FULL] = "TOTK_MUTE_POUCH_FULL_CUE",
    [SOUND_MUTE_DIALOGUE] = "TOTK_MUTE_DIALOGUE_CUE",
    [SOUND_MUTE_HEART_REFILL] = "TOTK_MUTE_HEART_REFILL",
    [SOUND_MUTE_HEART_LOSS] = "TOTK_MUTE_HEART_LOSS",
};

// Unpacks the served file in[0..n) with the named dictionary of Pack/ZsDic.pack.zs, runs patch on it and packs it
// again with the same dictionary into *out (malloc'd). 1 when *out holds it; `what` names the change in the log.
static int repack(const char *dict, const char *what, const void *in, size_t n, const void *zsdic, size_t zsdic_n, void **out,
                  size_t *out_n, int (*patch)(uint8_t *raw, size_t size, void *ctx), void *ctx) {
    int ok = 0;
    uint8_t *dics = NULL, *raw = NULL;
    ZSTD_DDict *dd = NULL;
    ZSTD_CDict *cd = NULL;
    void *z = NULL;
    // The dictionaries: Pack/ZsDic.pack.zs is a SARC compressed without one; the link tables use zs.zsdic.
    unsigned long long dn = ZSTD_getFrameContentSize(zsdic, zsdic_n);
    size_t dic_at, dic_n;
    if (dn == ZSTD_CONTENTSIZE_UNKNOWN || dn == ZSTD_CONTENTSIZE_ERROR || dn > MAX_RAW || !(dics = malloc((size_t)dn)) ||
        ZSTD_decompress(dics, (size_t)dn, zsdic, zsdic_n) != dn ||
        !sarc_member(dics, (size_t)dn, dict, &dic_at, &dic_n)) {
        rt_log("%s: no %s in Pack/ZsDic.pack.zs", what, dict);
        goto done;
    }
    unsigned long long rn = ZSTD_getFrameContentSize(in, n);
    unsigned id = ZSTD_getDictID_fromFrame(in, n);
    dd = ZSTD_createDDict(dics + dic_at, dic_n);
    if (!dd || id != ZSTD_getDictID_fromDDict(dd) || rn == ZSTD_CONTENTSIZE_UNKNOWN ||
        rn == ZSTD_CONTENTSIZE_ERROR || rn > MAX_RAW || !(raw = malloc((size_t)rn))) {
        rt_log("%s: expected a %s frame with a size", what, dict);
        goto done;
    }
    ZSTD_DCtx *dctx = ZSTD_createDCtx();
    size_t got = dctx ? ZSTD_decompress_usingDDict(dctx, raw, (size_t)rn, in, n, dd) : 0;
    ZSTD_freeDCtx(dctx);
    if (ZSTD_isError(got) || got != rn || !patch(raw, (size_t)rn, ctx)) goto done;   // patch logged why
    cd = ZSTD_createCDict(dics + dic_at, dic_n, 1);
    size_t cap = ZSTD_compressBound((size_t)rn), zn = 0;
    ZSTD_CCtx *cctx = cd ? ZSTD_createCCtx() : NULL;
    if (cctx && (z = malloc(cap))) zn = ZSTD_compress_usingCDict(cctx, z, cap, raw, (size_t)rn, cd);
    ZSTD_freeCCtx(cctx);
    if (!z || !zn || ZSTD_isError(zn)) goto done;
    *out = z;
    *out_n = zn;
    z = NULL;
    ok = 1;
done:
    free(z);
    free(raw);
    free(dics);
    ZSTD_freeDDict(dd);
    ZSTD_freeCDict(cd);
    return ok;
}

typedef struct {
    unsigned char on[SOUND_MUTE_COUNT];
} MuteCtx;

static int mute_patch(uint8_t *raw, size_t size, void *ctx) {
    MuteCtx *m = ctx;
    int counts[SOUND_MUTE_COUNT];
    if (!sound_mutes_patch(raw, size, m->on, counts)) {
        rt_log("sound mutes: no muted cue found in the sound-link table; every sound stays");
        return 0;
    }
    for (int i = 0; i < SOUND_MUTE_COUNT; i++)
        if (m->on[i] && !counts[i]) rt_log("sound mutes: %s finds nothing to mute in this game version's table", setting[i]);
    const unsigned char *on = m->on;
    rt_log("sound mutes: pickup chime %s (%d calls), talk cue %s (%d), action cue %s (%d), pouch-full cue %s (%d), "
           "dialogue cues %s (%d), heart refill %s (%d), heart loss %s (%d)",
           on[0] ? "muted" : "on", counts[0], on[1] ? "muted" : "on", counts[1], on[2] ? "muted" : "on", counts[2],
           on[3] ? "muted" : "on", counts[3], on[4] ? "muted" : "on", counts[4], on[5] ? "muted" : "on", counts[5],
           on[6] ? "muted" : "on", counts[6]);
    return 1;
}

int sound_mutes_build(const void *in, size_t n, const void *zsdic, size_t zsdic_n, void **out, size_t *out_n) {
    MuteCtx m;
    int any = 0;
    for (int i = 0; i < SOUND_MUTE_COUNT; i++) any |= m.on[i] = (unsigned char)(cfg_bool(setting[i]) != 0);
    *out = NULL;
    if (!any || !in) return any;   // in == NULL: only asks whether a mute is on
    return repack("zs.zsdic", "sound mutes", in, n, zsdic, zsdic_n, out, out_n, mute_patch, &m);
}

// The larger Dream Home (dream_home.c): 99 in stock (StockNum in GoodsList) of the 13 rooms that hold nothing of their
// own. The racks, the stable and the picture room keep the game's 3 and 10: what the player puts there is saved apart,
// with places for no more. Both game versions have the same ShopParam; a mod's shop is left as it is.
static int house_stock(uint8_t *raw, size_t size, void *ctx) {
    (void)ctx;
    const char *member = "Component/ShopParam/Npc_AncientAssistant003.game__component__ShopParam.bgyml";
    size_t at, n;
    if (!sarc_member(raw, size, member, &at, &n) || n != 1956 || crc32_bytes(raw + at, n) != 0xe18df08d) {
        rt_log("Dream Home: unrecognized shop data, keeping existing stock");
        return 0;
    }
    static const uint16_t stock[] = {0x5ac, 0x5c8, 0x5e4, 0x608, 0x69c, 0x6b8, 0x6dc,
                                     0x714, 0x730, 0x74c, 0x768, 0x784, 0x7a0};
    for (size_t i = 0; i < sizeof stock / sizeof *stock; i++) raw[at + stock[i]] = 99;
    return 1;
}

int house_shop_build(const void *in, size_t n, const void *zsdic, size_t zsdic_n, void **out, size_t *out_n) {
    *out = NULL;
    if (!rt_patch_enabled(rt_patch_set("dream_home"))) return 0;
    if (!in) return 1;
    return repack("pack.zsdic", "Dream Home", in, n, zsdic, zsdic_n, out, out_n, house_stock, NULL);
}

static int sparkle_patch(uint8_t *raw, size_t size, void *ctx) {
    (void)ctx;
    int moved = item_sparkle_patch(raw, size);
    rt_log(moved ? "item sparkle: hidden (%d effect keys of ReactionHit renamed)"
                 : "item sparkle: the effect-link table has no ItemKirakira keys to rename; the sparkle stays", moved);
    return moved > 0;
}

int item_sparkle_build(const void *in, size_t n, const void *zsdic, size_t zsdic_n, void **out, size_t *out_n) {
    *out = NULL;
    if (!cfg_bool("TOTK_HIDE_ITEM_SPARKLE")) return 0;
    if (!in) return 1;
    return repack("zs.zsdic", "item sparkle", in, n, zsdic, zsdic_n, out, out_n, sparkle_patch, NULL);
}
#endif
