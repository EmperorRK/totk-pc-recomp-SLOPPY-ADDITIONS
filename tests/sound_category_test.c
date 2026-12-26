// Which volume a sound follows: by names, by its coefficients, and by addresses that are loaded over again and again.
#include "services_check.h"
#include "audio_cat.h"
#include "platform/platform.h"

static unsigned version;
static double effects = 100;
void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }
void plat_mutex_lock_shared(PlatMutex *m) { (void)m; }
void plat_mutex_unlock_shared(PlatMutex *m) { (void)m; }
unsigned cfg_version(void) { return version; }
double cfg_double(const char *k) { return !strcmp(k, "TOTK_VOLUME_SFX") ? effects : 100; }
int mem_guest_readable(uint64_t a, uint64_t n) { (void)n; return a != 666; }

enum { NONE, MUSIC, SFX, VOICE };

static void test_names(void) {
    static const struct { const char *path; int want; } all[] = {
        {"Sound/Resource/Stream/BGM_Camp.bwav", MUSIC}, {"Sound/Resource/Cmn_BGM_Geoglyph.bars.zs", MUSIC},
        {"Sound/Resource/Stream/Epilogue_Bgm.bwav", MUSIC}, {"Sound/Resource/Pack_DungeonBoss_Rito_1_VoiceAndBGM.bars.zs", VOICE},
        {"Sound/Resource/Pack_DungeonBoss_Gerudo_2_BGMAndDemo.bars.zs", SFX}, {"Sound/Resource/Stream/NV_Test_Happy00.bwav", VOICE},
        {"Sound/Resource/vo_x.bwav", VOICE}, {"Sound/Resource/Boss_Vo_Attack.bwav", VOICE}, {"Sound/Resource/Servo_1.bwav", SFX},
        {"Sound/Resource/XShoutMsg1.bwav", VOICE}, {"Sound/Resource/UI_Static.bars.zs", SFX}, {"Model/BGM_Camp.bfres", NONE}, {"Sound/Resourc", NONE}, {"", NONE},
    };
    for (size_t i = 0; i < sizeof all / sizeof *all; i++) CHECK(audio_cat_from_path(all[i].path) == all[i].want, "%s: %d", all[i].path, audio_cat_from_path(all[i].path));
    SAME(audio_cat_from_path(NULL), NONE);
}

// The map against one byte per address.
static void test_addresses(void) {
    enum { BASE = 0x10000, LONG = 5000 };
    static uint8_t want[LONG];
    int last = 0;
    for (int i = 0; i < 20000; i++) {
        const uint32_t at = random_bits() % LONG, room = LONG - at, bytes = 1 + random_bits() % (room < 200 ? room : 200);
        if (i % 3) {
            const int cat = 1 + (int)(random_bits() % 3);
            audio_cat_tag_range(BASE + at, bytes, cat);
            memset(want + at, cat, bytes);
        } else {                          // decoded sound takes after the packet, else after the packet before, else effects
            const uint32_t from = random_bits() % (LONG + 500);
            const int cat = from < LONG && want[from] ? want[from] : last ? last : SFX;
            last = audio_cat_decoded(last, BASE + from, BASE + at, bytes);
            SAME(last, cat);
            memset(want + at, cat, bytes);
        }
        for (int k = 0; k < 20; k++) {
            const uint32_t p = random_bits() % LONG;
            CHECK(audio_cat_lookup(BASE + p) == want[p], "step %d, byte %u: %d, wanted %d", i, p, audio_cat_lookup(BASE + p), want[p]);
        }
    }
    SAME(audio_cat_lookup(BASE - 1), NONE);
    SAME(audio_cat_lookup(BASE + LONG), NONE);
    SAME(audio_cat_lookup(0), NONE);
    audio_cat_tag_range(BASE + LONG, 10, NONE);
    audio_cat_tag_range(BASE + LONG, 10, 4);
    audio_cat_tag_range(BASE + LONG, 0, SFX);
    audio_cat_tag_range(UINT64_MAX - 5, 10, SFX);
    SAME(audio_cat_lookup(BASE + LONG), NONE);
    SAME(audio_cat_decoded(0, 5, 0, 10), SFX);   // from nowhere to nowhere
    // Far more sounds than the map holds: the newest stay.
    for (uint64_t i = 0; i < 20000; i++) audio_cat_tag_range(0x1000000 + i * 100, 50, 1 + (int)(i % 3));
    for (uint64_t i = 17000; i < 20000; i++) CHECK(audio_cat_lookup(0x1000000 + i * 100 + 49) == 1 + (int)(i % 3), "sound %llu", (unsigned long long)i);
    SAME(audio_cat_lookup(0x1000000 + 100), NONE);
    SAME(audio_cat_lookup(0x1000000 + 19999 * 100 + 50), NONE);
    for (uint64_t i = 0; i < 20000; i++) audio_cat_tag_range(0x2000000 + i * 100, 100, MUSIC);   // a stream piece by piece is one
    for (uint64_t i = 20000; i > 0; i--) audio_cat_tag_range(0x3000000 + i * 100, 100, VOICE);
    CHECK(audio_cat_lookup(0x2000000) == MUSIC && audio_cat_lookup(0x3000000 + 20000 * 100) == VOICE, "the beginning of a long stream");
}

static void put_sound(uint8_t *p, int channels, int codec, const uint8_t *coefficients) {
    memcpy(p, "BWAV", 4);
    p[0x0e] = (uint8_t)channels;
    for (int c = 0; c < channels; c++) {
        p[0x10 + c * 0x4c] = (uint8_t)codec;
        for (int i = 0; i < 32; i++) p[0x20 + c * 0x4c + i] = (uint8_t)(coefficients ? coefficients[i] + c : 0);
    }
}
static int by_coefficients(const uint8_t *c, int add) {
    uint8_t copy[32];
    for (int i = 0; i < 32; i++) copy[i] = (uint8_t)(c[i] + add);
    return audio_cat_lookup_coef((uintptr_t)copy, 32);
}

static void test_coefficients(void) {
    uint8_t file[AUDIO_CAT_BWAV_HEAD], c[32];
    for (int round = 0; round < 3000; round++) {
        for (int i = 0; i < 32; i++) c[i] = (uint8_t)random_bits();
        memset(file, 0, sizeof file);
        put_sound(file, 3, 1, c);
        const int first = 1 + round % 3, second = 1 + round / 3 % 3;
        audio_cat_scan_bwav(file, sizeof file, first);
        audio_cat_scan_bwav(file, sizeof file, second);
        const int want = second == SFX ? first : second;   // an effect never takes a sound away from the others
        CHECK(by_coefficients(c, 0) == want && by_coefficients(c, 2) == want && by_coefficients(c, 3) == NONE, "round %d: %d", round, by_coefficients(c, 0));
    }
    for (int i = 0; i < 32; i++) c[i] = (uint8_t)(200 + i);
    put_sound(file, 3, 1, c);
    audio_cat_scan_bwav(file, 0x10 + 2 * 0x4c + 0x2f, VOICE);   // the third channel is cut off
    CHECK(by_coefficients(c, 1) == VOICE && by_coefficients(c, 2) == NONE, "a file cut short");
    for (int i = 0; i < 32; i++) c[i] = (uint8_t)(100 + i);
    put_sound(file, 1, 0, c);             // samples that are not ADPCM
    audio_cat_scan_bwav(file, sizeof file, VOICE);
    put_sound(file, 1, 1, c);
    file[0] = 'X';
    audio_cat_scan_bwav(file, sizeof file, VOICE);
    file[0] = 'B', file[0x0f] = 1;        // 257 channels
    audio_cat_scan_bwav(file, sizeof file, VOICE);
    SAME(by_coefficients(c, 0), NONE);
    memset(c, 0, sizeof c);
    put_sound(file, 1, 1, NULL), file[0x0f] = 0;
    audio_cat_scan_bwav(file, sizeof file, VOICE);
    SAME(by_coefficients(c, 0), NONE);
    SAME(audio_cat_lookup_coef(666, 32), NONE);
    SAME(audio_cat_lookup_coef((uintptr_t)c, 31), NONE);
    SAME(audio_cat_lookup_coef(0, 32), NONE);
}

// A bank as the game's: descriptions back to back, each with markers before its name, then the sounds.
typedef struct { const char *name; uint32_t markers; int adpcm, want; } Entry;
static void check_bank(const Entry *e, uint32_t count, int bank_cat) {
    enum { SOUNDS = 8192, EACH = 256 };
    static uint8_t banks[4][16384];
    static int used;
    uint8_t *b = banks[used++], c[32];
    uint32_t at = 0x10 + count * 12;
    memcpy(b, "BARS", 4);
    memcpy(b + 0x0c, &count, 4);
    for (uint32_t k = 0; k < count; k++) {
        const uint32_t sound = SOUNDS + (count - 1 - k) * EACH, name = 4 + e[k].markers;   // the last entry's sound comes first
        memcpy(b + 0x10 + count * 4 + k * 8, &at, 4);
        memcpy(b + 0x14 + count * 4 + k * 8, &sound, 4);
        memcpy(b + at, "AMTA", 4);
        memcpy(b + at + 0x24, &name, 4);
        strcpy((char *)b + at + 0x24 + name, e[k].name);
        at += 0x24 + name + (uint32_t)strlen(e[k].name) + 1;
        for (int i = 0; i < 32; i++) c[i] = (uint8_t)(used * 50 + (int)k * 7 + i);
        put_sound(b + sound, 1, e[k].adpcm, c);
    }
    audio_cat_scan_bars((uintptr_t)b, sizeof banks[0], bank_cat);
    for (uint32_t k = 0; k < count; k++) {
        const uint8_t *sound = b + SOUNDS + (count - 1 - k) * EACH;
        if (e[k].adpcm) CHECK(audio_cat_lookup_coef((uintptr_t)sound + 0x20, 32) == e[k].want, "%s by coefficients", e[k].name);
        else CHECK(audio_cat_lookup((uintptr_t)sound) == e[k].want && audio_cat_lookup((uintptr_t)sound + EACH - 1) == e[k].want, "%s by address: %d", e[k].name, audio_cat_lookup((uintptr_t)sound));
    }
}
static void test_banks(void) {
    static const Entry mixed[] = {
        {"Sys_HeartRecovery_00", 16, 0, SFX}, {"BGM_Boss_Main", 1200, 0, MUSIC}, {"Boss_Step_00", 16, 1, SFX},
        {"Boss_Vo_Attack00", 16, 1, VOICE}, {"Boss_Land_00", 16, 0, SFX}, {"Demo_Bgm", 16, 0, MUSIC},
    };
    check_bank(mixed, 6, SFX);
    static const Entry voices[] = {{"Boss_Attack00", 16, 0, VOICE}, {"BGM_Boss_01", 700, 0, MUSIC}, {"Boss_Attack01", 16, 1, VOICE}};
    check_bank(voices, 3, VOICE);
    static const Entry unnamed[] = {{"Boss_Attack02", 16, 1, SFX}, {"Boss_Attack03", 16, 0, SFX}};
    check_bank(unnamed, 2, NONE);
    uint8_t *broken = malloc(64);         // counts and offsets past the end
    memset(broken, 0xff, 64);
    audio_cat_scan_bars((uintptr_t)broken, 64, NONE);
    memcpy(broken + 0x0c, &(uint32_t){2}, 4);
    audio_cat_scan_bars((uintptr_t)broken, 64, NONE);
    memcpy(broken + 0x18, (const uint32_t[]){20, 56, 60, 63}, 16);
    audio_cat_scan_bars((uintptr_t)broken, 64, SFX);
    audio_cat_scan_bars((uintptr_t)broken, 8, SFX);
}

int main(void) {
    SAME(audio_cat_active(), 0);
    effects = 99;
    SAME(audio_cat_active(), 0);          // read again only after a change of the settings
    version++;
    SAME(audio_cat_active(), 1);
    test_names();
    test_addresses();
    test_coefficients();
    test_banks();
    DONE("sound_category");
}
