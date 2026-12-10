// Four sound mutes (Sound tab): the item pickup chime, the cue when Link starts talking to someone, the cue of the
// other A-button actions (open a door, examine, sit, take, ...), and the cue when an item cannot be picked up because
// the pouch is full. Each one is its own switch, off by default and live.
//
// The game decides these cues in its sound-link table (SLink2/slink2.Product.*.bslnk.zs, an XLNK file), not in code:
//   - UI_GlobalSound: PickUp_Default, PickUp_KeySmall and PickUp_Weapon play SYS_ItemGet_Common (the pickup chime;
//     rupees, ore and Zonai charges keep their own sounds);
//   - UI_DoCommand_00: anim_Decide_play is a switch on the A-button command (the DoCommand_00 message number); its
//     case 2 (Talk) plays Sys_Do_Start, and the other cases (Open, Examine, Take, Sit, ...) play Sys_Do_Start or
//     SYS_ItemGet_Common. The Autobuild cases play their own sounds and are left alone;
//   - UI_Pouch_00: the action window's text-in plays Sys_Do_Invalid, the refusal when the pouch is full.
// The NPC reply click (Sys_Talk_Next), a door's own sound and Link putting an item away are other entries and stay.
//
// When the game decompresses that table (ov_zstd.c decode), sound_mutes_on_load finds these calls in the decoded
// bytes, in guest memory, and remembers one 32-bit field per call:
//   - a call inside a switch: its condition (an offset into the condition table) can point at a condition that never
//     holds, an integer "equals" whose value no command or flag takes, so the switch skips it;
//   - a call on its own: its Volume parameter (a direct-value index) can point at a direct value of 0.0. All of these
//     calls have a Volume and a parameter set of their own (checked here: a shared set is left alone).
// sound_mutes_apply writes the original or the muted value of each field as the settings say. The game reads these
// fields each time it plays the cue, so a switch takes effect on the next cue. Before each write the field must still
// hold one of the two values; if not, the game changed the table and the mutes stop (logged).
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

#include <stdatomic.h>
#include <string.h>

#ifndef SOUND_MUTES_NO_RUNTIME
#include "cfg.h"
#include "host.h"
#else
void rt_log(const char *fmt, ...);
int cfg_bool(const char *name);
unsigned cfg_version(void);
#endif

#define NONE32 0xFFFFFFFFu
#define MAX_SITES 64

typedef struct {
    uint32_t *field;          // in the decoded table (guest memory)
    uint32_t orig, muted;
    uint8_t mute;             // SOUND_MUTE_*
} Site;

static Site sites[MAX_SITES];
static int nsites;
static _Atomic int loaded;    // 1 once a table was scanned; -1 when the game changed a field
static _Atomic unsigned applied_version = ~0u;
static unsigned char applied_on[SOUND_MUTE_COUNT];

static const char *const setting[SOUND_MUTE_COUNT] = {
    [SOUND_MUTE_PICKUP] = "TOTK_MUTE_PICKUP_CHIME",
    [SOUND_MUTE_TALK] = "TOTK_MUTE_TALK_CUE",
    [SOUND_MUTE_ACTION] = "TOTK_MUTE_ACTION_CUE",
    [SOUND_MUTE_POUCH_FULL] = "TOTK_MUTE_POUCH_FULL_CUE",
};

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
static uint32_t crc32_str(const char *s) {
    uint32_t c = 0xFFFFFFFFu;
    for (; *s; s++) {
        c ^= (uint8_t)*s;
        for (int k = 0; k < 8; k++) c = c >> 1 ^ (0xEDB88320u & -(c & 1));
    }
    return ~c;
}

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
    if (!in(b, L->directs, (uint64_t)L->ndirect * 4) || !in(b, L->pool, 1)) return 0;
    L->volume_bit = L->asset_name_bit = -1;
    for (uint32_t i = 0; i < L->nasset_params; i++) {
        uint64_t e = L->asset_param_names + i * 24ull;
        if (!in(b, e, 8)) return 0;
        const char *s = name_at(b, L->pool, rd64(b, e));
        if (s && !strcmp(s, "Volume")) L->volume_bit = (int)i;
        if (s && !strcmp(s, "RuntimeAssetName")) L->asset_name_bit = (int)i;
    }
    return L->volume_bit >= 0 && L->asset_name_bit >= 0;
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

static void add_site(uint8_t *base, uint64_t field_at, uint32_t muted, int mute) {
    if (nsites >= MAX_SITES) return;
    Site *s = &sites[nsites++];
    s->field = (uint32_t *)(base + field_at);
    memcpy(&s->orig, base + field_at, 4);
    s->muted = muted;
    s->mute = (uint8_t)mute;
}

int sound_mutes_scan(uint8_t *data, size_t size, int counts[SOUND_MUTE_COUNT]) {
    Buf b = {data, size};
    Layout L;
    for (int i = 0; i < SOUND_MUTE_COUNT; i++) counts[i] = 0;
    if (!read_layout(&b, &L)) return 0;
    int64_t pickup = user_at(&b, &L, "UI_GlobalSound"), docmd = user_at(&b, &L, "UI_DoCommand_00"),
            pouch = user_at(&b, &L, "UI_Pouch_00");
    if (docmd < 0 && pickup < 0) return 0;   // another XLNK file (the effect links)
    uint32_t never = never_condition(&b, &L), zero = zero_direct(&b, &L);
    static Call calls[4096];
    int first = nsites;

    if (pickup >= 0 && zero != NONE32) {
        int n = user_calls(&b, &L, (uint64_t)pickup, calls, 4096);
        for (int i = 0; i < n; i++) {
            const char *a = call_asset(&b, &L, &calls[i]);
            if (!calls[i].key || strncmp(calls[i].key, "PickUp_", 7) || !a || strcmp(a, "SYS_ItemGet_Common")) continue;
            uint64_t w = param_word(&b, &L, calls[i].set, L.volume_bit);
            if (w && set_is_own(&b, &L, calls[i].set)) add_site(data, w, zero, SOUND_MUTE_PICKUP);
        }
    }
    if (docmd >= 0 && never != NONE32) {
        int n = user_calls(&b, &L, (uint64_t)docmd, calls, 4096);
        for (int i = 0; i < n; i++) {
            const char *k = calls[i].key, *a = call_asset(&b, &L, &calls[i]);
            if (!k || strncmp(k, "anim_Decide_play_", 17) || !a) continue;
            if (strcmp(a, "Sys_Do_Start") && strcmp(a, "SYS_ItemGet_Common")) continue;   // the Autobuild cases
            int mute = !strcmp(k, "anim_Decide_play_02") ? SOUND_MUTE_TALK : SOUND_MUTE_ACTION;
            add_site(data, calls[i].at + 0x28, never, mute);
        }
    }
    if (pouch >= 0 && zero != NONE32) {
        int n = user_calls(&b, &L, (uint64_t)pouch, calls, 4096);
        for (int i = 0; i < n; i++) {
            const char *a = call_asset(&b, &L, &calls[i]);
            if (!a || strcmp(a, "Sys_Do_Invalid") || calls[i].cond != NONE32) continue;
            uint64_t w = param_word(&b, &L, calls[i].set, L.volume_bit);
            if (w && set_is_own(&b, &L, calls[i].set)) add_site(data, w, zero, SOUND_MUTE_POUCH_FULL);
        }
    }
    for (int i = first; i < nsites; i++) counts[sites[i].mute]++;
    return nsites > first;
}

void sound_mutes_apply(void) {
    if (atomic_load_explicit(&loaded, memory_order_acquire) != 1) return;
    unsigned ver = cfg_version();
    if (atomic_exchange_explicit(&applied_version, ver, memory_order_acq_rel) == ver) return;
    unsigned char on[SOUND_MUTE_COUNT];
    for (int m = 0; m < SOUND_MUTE_COUNT; m++) on[m] = (unsigned char)(cfg_bool(setting[m]) != 0);
    for (int i = 0; i < nsites; i++) {
        Site *s = &sites[i];
        uint32_t cur = __atomic_load_n(s->field, __ATOMIC_RELAXED);
        if (cur != s->orig && cur != s->muted) {
            atomic_store_explicit(&loaded, -1, memory_order_release);
            rt_log("sound mutes: the game changed the sound-link table (field %d holds %#x, expected %#x or %#x); "
                   "the mutes stay as they are", i, cur, s->orig, s->muted);
            return;
        }
        __atomic_store_n(s->field, on[s->mute] ? s->muted : s->orig, __ATOMIC_RELAXED);
    }
    if (memcmp(on, applied_on, sizeof on)) {
        memcpy(applied_on, on, sizeof on);
        rt_log("sound mutes: pickup chime %s, talk cue %s, action cue %s, pouch-full cue %s", on[0] ? "muted" : "on",
               on[1] ? "muted" : "on", on[2] ? "muted" : "on", on[3] ? "muted" : "on");
    }
}

void sound_mutes_on_load(uint64_t dst, uint64_t size) {
    if (atomic_load_explicit(&loaded, memory_order_acquire)) return;   // one table per run
    int counts[SOUND_MUTE_COUNT];
    if (!sound_mutes_scan((uint8_t *)(uintptr_t)dst, (size_t)size, counts)) return;
    rt_log("sound mutes: sound-link table at %#llx (%llu bytes): %d pickup, %d talk, %d action, %d pouch-full calls",
           (unsigned long long)dst, (unsigned long long)size, counts[0], counts[1], counts[2], counts[3]);
    for (int m = 0; m < SOUND_MUTE_COUNT; m++)
        if (!counts[m]) rt_log("sound mutes: %s finds nothing to mute in this game version's table", setting[m]);
    applied_version = ~0u;
    atomic_store_explicit(&loaded, 1, memory_order_release);
    sound_mutes_apply();
}
