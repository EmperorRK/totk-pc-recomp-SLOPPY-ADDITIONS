// Music, effects or voices: which volume setting a sound follows.
//
// The sound renderer gets samples without names. Names exist where the game loads its sounds, so what they say is kept
// here in two forms the renderer can ask for:
//   - by the ADPCM coefficients. Every sound file has its own 16 numbers, and the game copies them next to the voice
//     that plays it, wherever the samples lie;
//   - by the address of the samples, for sounds without coefficients (decoded Opus, PCM).
// Both are kept whatever the volumes are, because the music that plays when the player moves a slider was loaded long
// before.
#include "audio_cat.h"

#include <stdatomic.h>
#include <string.h>
#include <strings.h>

#include "cfg.h"
#include "host.h"
#include "platform/platform.h"

static int known(int cat) { return cat >= AUDIO_CAT_MUSIC && cat <= AUDIO_CAT_VOICE; }

int audio_cat_active(void) {
    static _Atomic uint64_t answer;              // the settings' version + 1, and the answer in the lowest bit
    const uint64_t version = (uint64_t)cfg_version() + 1;
    uint64_t a = atomic_load_explicit(&answer, memory_order_relaxed);
    if (a >> 1 != version) {
        a = version << 1 | (cfg_double("TOTK_VOLUME_MUSIC") < 100 || cfg_double("TOTK_VOLUME_SFX") < 100 || cfg_double("TOTK_VOLUME_VOICE") < 100);
        atomic_store_explicit(&answer, a, memory_order_relaxed);
    }
    return (int)(a & 1);
}

// ---- names
// The first rule that fits decides. A bank of mixed sounds, such as Pack_DungeonBoss_Rito_1_VoiceAndBGM, is not music:
// "bgm" has to stand alone, and the bank's entries have names of their own.
static int is_letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

static int cat_of_name(const char *name) {
    enum { BEGINS, WORD, ANYWHERE };
    static const struct { const char *text; uint8_t where, cat; } rules[] = {
        {"nv_", BEGINS, AUDIO_CAT_VOICE}, {"vo_", BEGINS, AUDIO_CAT_VOICE}, {"bgm", WORD, AUDIO_CAT_MUSIC},
        {"_voice", ANYWHERE, AUDIO_CAT_VOICE}, {"voice_", ANYWHERE, AUDIO_CAT_VOICE}, {"_vo_", ANYWHERE, AUDIO_CAT_VOICE},
        {"shoutvoice", ANYWHERE, AUDIO_CAT_VOICE}, {"shoutmsg", ANYWHERE, AUDIO_CAT_VOICE},
    };
    for (size_t r = 0; r < sizeof rules / sizeof *rules; r++) {
        const size_t n = strlen(rules[r].text);
        for (const char *p = name; *p; p++) {
            if (!strncasecmp(p, rules[r].text, n) && (rules[r].where != WORD || ((p == name || !is_letter(p[-1])) && !is_letter(p[n]))))
                return rules[r].cat;
            if (rules[r].where == BEGINS) break;
        }
    }
    return AUDIO_CAT_UNKNOWN;
}

int audio_cat_from_path(const char *path) {
    static const char folder[] = "Sound/Resource/";   // all banks and streams of the game, and nothing else
    if (!path || strncmp(path, folder, sizeof folder - 1)) return AUDIO_CAT_UNKNOWN;
    const int cat = cat_of_name(strrchr(path, '/') + 1);
    return cat ? cat : AUDIO_CAT_SFX;
}

// ---- by address: which category each byte of guest memory was painted with last
typedef struct { uint64_t start, end; uint32_t painted; uint8_t cat; } Span;
enum { SPANS = 4096 };                           // when all are used the ones painted longest ago go
static struct {
    PlatMutex lock;
    Span span[SPANS];                            // by address, none overlapping
    int count;
    uint32_t clock;
} map = {.lock = PLAT_MUTEX_INIT};
static _Atomic uint64_t paints, banks;           // for the log

static int first_ending_at(uint64_t address) {   // the first span with its end at the address or behind it
    int low = 0, high = map.count;
    while (low < high) {
        const int mid = (low + high) / 2;
        if (map.span[mid].end < address) low = mid + 1;
        else high = mid;
    }
    return low;
}

static void replace(int from, int to, const Span *with, int n) {
    memmove(&map.span[from + n], &map.span[to], (size_t)(map.count - to) * sizeof(Span));
    memcpy(&map.span[from], with, (size_t)n * sizeof(Span));
    map.count += n - (to - from);
}

static void forget_oldest(void) {
    int oldest = 0;
    for (int i = 1; i < map.count; i++)
        if (map.clock - map.span[i].painted > map.clock - map.span[oldest].painted) oldest = i;
    replace(oldest, oldest + 1, NULL, 0);
}

void audio_cat_tag_range(uint64_t address, uint64_t bytes, int cat) {
    if (!address || !bytes || address + bytes < address || !known(cat)) return;
    plat_mutex_lock(&map.lock);
    while (map.count > SPANS - 2) forget_oldest();   // painting the middle of a span makes three of it
    Span middle = {address, address + bytes, ++map.clock, (uint8_t)cat};
    const int from = first_ending_at(middle.start);
    int to = from;
    while (to < map.count && map.span[to].start <= middle.end) to++;
    // What sticks out on both sides stays, as part of the new span when it is of the same category. Sounds that are read
    // or decoded piece by piece become one span that way.
    Span with[3];
    int n = 0;
    if (from < to && map.span[from].start < address) {
        const Span *s = &map.span[from];
        if (s->cat == cat) middle.start = s->start;
        else with[n++] = (Span){s->start, address, s->painted, s->cat};
    }
    const int at = n++;
    if (from < to && map.span[to - 1].end > address + bytes) {
        const Span *s = &map.span[to - 1];
        if (s->cat == cat) middle.end = s->end;
        else with[n++] = (Span){address + bytes, s->end, s->painted, s->cat};
    }
    with[at] = middle;
    replace(from, to, with, n);
    plat_mutex_unlock(&map.lock);
    atomic_fetch_add_explicit(&paints, 1, memory_order_relaxed);
}

int audio_cat_lookup(uint64_t address) {
    int cat = AUDIO_CAT_UNKNOWN;
    plat_mutex_lock_shared(&map.lock);
    const int i = first_ending_at(address + 1);
    if (i < map.count && map.span[i].start <= address) cat = map.span[i].cat;
    plat_mutex_unlock_shared(&map.lock);
    return cat;
}

int audio_cat_decoded(int last, uint64_t in, uint64_t out, uint64_t bytes) {
    int cat = audio_cat_lookup(in);
    if (!cat) cat = last ? last : AUDIO_CAT_SFX;
    audio_cat_tag_range(out, bytes, cat);
    return cat;
}

// ---- by coefficients: a hash table of words that hold the category in their two lowest bits and the hash above them
enum { WORDS = 65536, TRIES = 64 };              // a game session has some 20000 sounds
static _Atomic uint64_t word[WORDS];             // 0: free; never freed again
static _Atomic uint64_t added[AUDIO_CAT_VOICE + 1];

static uint64_t hash_of(const uint8_t coefficients[32]) {   // 0 when they are all zero, which is no sound's
    uint64_t part[4], h = 0;
    memcpy(part, coefficients, sizeof part);
    if (!(part[0] | part[1] | part[2] | part[3])) return 0;
    for (int i = 0; i < 4; i++) {
        h = (h ^ part[i]) * 0x9e3779b97f4a7c15ull;
        h ^= h >> 29;
    }
    h &= ~3ull;
    return h ? h : 4;
}

static void learn(const uint8_t coefficients[32], int cat) {
    const uint64_t h = hash_of(coefficients);
    if (!h || !known(cat)) return;
    for (uint64_t i = 0; i < TRIES; i++) {
        _Atomic uint64_t *w = &word[(h >> 32) + i & (WORDS - 1)];
        uint64_t now = 0;
        if (atomic_compare_exchange_strong(w, &now, h | (uint64_t)cat)) {
            atomic_fetch_add_explicit(&added[cat], 1, memory_order_relaxed);
            return;
        }
        if ((now & ~3ull) != h) continue;
        // One sample can be in a voice bank and in an effect bank: it follows the voices then, and music likewise.
        if (cat != AUDIO_CAT_SFX) atomic_store(w, h | (uint64_t)cat);
        return;
    }
}

int audio_cat_lookup_coef(uint64_t coefficients, uint64_t bytes) {
    if (!coefficients || bytes < 32 || !mem_guest_readable(coefficients, 32)) return AUDIO_CAT_UNKNOWN;
    const uint64_t h = hash_of((const uint8_t *)(uintptr_t)coefficients);
    for (uint64_t i = 0; h && i < TRIES; i++) {
        const uint64_t now = atomic_load(&word[(h >> 32) + i & (WORDS - 1)]);
        if (!now) break;
        if ((now & ~3ull) == h) return (int)(now & 3);
    }
    return AUDIO_CAT_UNKNOWN;
}

// ---- sound files
static uint32_t u32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint16_t u16(const uint8_t *p) { uint16_t v; memcpy(&v, p, 2); return v; }

// A sound: "BWAV", the number of channels at 0x0e, and from 0x10 on 0x4c bytes for each: the codec, 1 for ADPCM, and at
// 0x10 the coefficients.
enum { BWAV_CHANNELS = 0x0e, BWAV_INFO = 0x10, BWAV_INFO_BYTES = 0x4c, BWAV_LEAST = 0x40, INFO_COEFFICIENTS = 0x10, CODEC_ADPCM = 1 };
static int is_bwav(const uint8_t *p, uint64_t bytes) { return bytes >= BWAV_LEAST && !memcmp(p, "BWAV", 4); }

void audio_cat_scan_bwav(const void *file, uint64_t bytes, int cat) {
    const uint8_t *p = file;
    if (!p || !is_bwav(p, bytes) || u16(p + BWAV_CHANNELS) > 16) return;
    for (uint64_t c = 0; c < u16(p + BWAV_CHANNELS); c++) {
        const uint64_t info = BWAV_INFO + c * BWAV_INFO_BYTES;
        if (info + INFO_COEFFICIENTS + 32 > bytes) return;
        if (u16(p + info) == CODEC_ADPCM) learn(p + info + INFO_COEFFICIENTS, cat);
    }
}

// A bank: "BARS", the number of sounds at 0x0c, from 0x10 on a hash of 4 bytes for each and then two offsets for each:
// its description ("AMTA") and its BWAV.
typedef struct { const uint8_t *p; uint64_t bytes; uint32_t count; } Bank;
static uint32_t bank_offset(const Bank *b, uint32_t k, int which) { return u32(b->p + 0x10 + 4ull * b->count + 8ull * k + 4u * (unsigned)which); }

// The name in a description lies where the number at 0x24 says, counted from there. It is not searched for: the
// descriptions lie back to back, so a search could find a neighbour's.
static int cat_of_entry(const Bank *b, uint32_t k) {
    enum { NAME = 0x24 };
    const uint64_t at = bank_offset(b, k, 0);
    if (at + NAME + 4 > b->bytes || memcmp(b->p + at, "AMTA", 4)) return AUDIO_CAT_UNKNOWN;
    const uint64_t name = at + NAME + u32(b->p + at + NAME);
    if (name >= b->bytes || !memchr(b->p + name, 0, b->bytes - name)) return AUDIO_CAT_UNKNOWN;
    return cat_of_name((const char *)b->p + name);
}

static uint64_t entry_end(const Bank *b, uint32_t start) {   // where the next sound of the bank begins
    uint64_t end = b->bytes;
    for (uint32_t k = 0; k < b->count; k++) {
        const uint32_t at = bank_offset(b, k, 1);
        if (at > start && at < end) end = at;
    }
    return end;
}

void audio_cat_scan_bars(uint64_t bank, uint64_t bytes, int bank_cat) {
    if (!bank || bytes < 0x10) return;
    atomic_fetch_add_explicit(&banks, 1, memory_order_relaxed);
    audio_cat_tag_range(bank, bytes, bank_cat);
    Bank b = {(const uint8_t *)(uintptr_t)bank, bytes, 0};
    b.count = u32(b.p + 0x0c);
    if (b.count > 16384 || 0x10 + 12ull * b.count > bytes) return;
    for (uint32_t k = 0; k < b.count; k++) {
        const uint32_t at = bank_offset(&b, k, 1);
        if (at >= bytes) continue;
        const int named = cat_of_entry(&b, k), cat = named ? named : bank_cat ? bank_cat : AUDIO_CAT_SFX;
        const int sound = is_bwav(b.p + at, bytes - at);
        if (sound) audio_cat_scan_bwav(b.p + at, bytes - at, cat);
        if (cat != bank_cat && !(sound && u16(b.p + at + BWAV_INFO) == CODEC_ADPCM)) audio_cat_tag_range(bank + at, entry_end(&b, at) - at, cat);
    }
}

void audio_cat_log_tables(void) {
    plat_mutex_lock_shared(&map.lock);
    const int spans = map.count;
    plat_mutex_unlock_shared(&map.lock);
    rt_log("audio: categories known: coefficient tables music %llu, sfx %llu, voice %llu; address ranges %llu, in %d "
           "spans of %d; BARS banks scanned %llu", (unsigned long long)atomic_load(&added[AUDIO_CAT_MUSIC]),
           (unsigned long long)atomic_load(&added[AUDIO_CAT_SFX]), (unsigned long long)atomic_load(&added[AUDIO_CAT_VOICE]),
           (unsigned long long)atomic_load(&paints), spans, SPANS, (unsigned long long)atomic_load(&banks));
}
