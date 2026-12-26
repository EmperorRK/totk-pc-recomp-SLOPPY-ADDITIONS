// The game's language, and the console's fonts it falls back to for Chinese and Korean (nn::pl).
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "ov.h"
#include "platform/platform.h"

// <folder of the exe>/<name>, and whether a file is there.
static int beside_exe(char *path, size_t room, const char *name) {
    char exe[2048];
    char *end = plat_exe_path(exe, sizeof exe) ? plat_last_sep(exe) : NULL;
    if (!end) return 0;
    *end = 0;
    return snprintf(path, room, "%s/%s", exe, name) < (int)room && plat_file_exists(path);
}

// ---- language
// What the game's update has text for, in the console's codes. A language asked for as a locale takes the first row that
// fits; "" fits everything, "-" a locale that names nothing.
static const struct { const char *language, *script, *regions, *code; } languages[] = {
    {"ja", "", "", "ja"}, {"de", "", "", "de"}, {"it", "", "", "it"}, {"nl", "", "", "nl"}, {"ru", "", "", "ru"}, {"ko", "", "", "ko"},
    {"fr", "", "CA", "fr-CA"}, {"fr", "", "", "fr"},
    {"es", "", "- ES", "es"}, {"es", "", "", "es-419"},
    {"en", "", "GB IE AU NZ", "en-GB"},
    {"zh", "Hans", "", "zh-Hans"}, {"zh", "Hant", "", "zh-Hant"}, {"zh", "", "TW HK MO", "zh-Hant"}, {"zh", "", "", "zh-Hans"},
    {"pt", "", "", "pt-BR"},                     // the game has Brazil's text only (from 1.4.3), so Portugal gets it too
    {"", "", "", "en-US"},
};

// Before 1.4.3 there is no Portuguese text. The English that comes closest shows Celsius.
static const char *available(const char *code) { return !strcmp(code, "pt-BR") && !RT_V143 ? "en-GB" : code; }

static int fits(const char *list, const char *word) {
    const char *at = strstr(list, *word ? word : "-");
    return !*list || (at && (at == list || at[-1] == ' '));
}

static const char *language_of_locale(const char *tag) {
    char language[9] = "", script[9] = "", region[9] = "";
    for (int part = 0; *tag; part++) {           // "zh-Hant-TW", "en_GB", "es-419", "en-GB-u-ca-gregory"
        const size_t n = strcspn(tag, "-_");
        char word[9] = "";
        for (size_t i = 0; i < n && i < sizeof word - 1; i++) word[i] = (char)tolower((unsigned char)tag[i]);
        if (!part) strcpy(language, word);
        else if (n == 1) break;                  // what follows a single letter is about calendars and the like
        else if ((n == 2 && isalpha((unsigned char)word[0]) && isalpha((unsigned char)word[1])) || (n == 3 && isdigit((unsigned char)word[0])))
            for (size_t i = 0; i <= n; i++) region[i] = (char)toupper((unsigned char)word[i]);
        else if (n == 4 && !*script) strcpy(script, word), script[0] = (char)toupper((unsigned char)word[0]);
        tag += n + (tag[n] != 0);
    }
    size_t i = 0;
    while ((*languages[i].language && strcmp(languages[i].language, language)) || (*languages[i].script && strcmp(languages[i].script, script)) ||
           !fits(languages[i].regions, region)) i++;
    return available(languages[i].code);
}

const char *ov_language(void) {
    const char *code = cfg_get("TOTK_LANG");
    if (code && *code && strcmp(code, "auto")) {
        // The console's older names for Chinese are in totk.ini files of earlier versions; the game would show Japanese.
        if (!strcmp(code, "zh-CN")) code = "zh-Hans";
        if (!strcmp(code, "zh-TW")) code = "zh-Hant";
        if (!strcmp(code, "pt")) return "pt";
        for (size_t i = 0; i < sizeof languages / sizeof *languages; i++)
            if (!strcmp(code, languages[i].code)) return available(languages[i].code);
        rt_fatal("TOTK_LANG '%s' is not a Switch language code", code);
    }
    const char *locale = cfg_get("TOTK_LOCALE");
    return language_of_locale(locale && *locale ? locale : plat_user_locale());
}

// LanguageCode is 8 bytes. GetDesiredLanguage() returns it in x0; GetLanguageCode(LanguageCode *out), which only mods
// call, writes it.
static uint64_t language_code(void) {
    uint64_t v = 0;
    const char *code = ov_language();
    memcpy(&v, code, strlen(code));
    return v;
}
static void desired_language(Cpu *c) { ret_x(c, language_code()); }
static void system_language(Cpu *c) {
    const uint64_t code = language_code();
    void *out = arg_p(c, 0);
    if (out) memcpy(out, &code, sizeof code);
    ret_x(c, 0);
}

// ---- the Portuguese text of 1.4.3 for an earlier game (ptbr_import.c puts it there). rom_patches.c serves it in place of the
// European English one, which is what `available` picks for Portuguese.
int ov_pt_br_pack_path(char *path, size_t room) {
    char found[2100];
    if (RT_V143 || !beside_exe(found, sizeof found, "romfs-pt-br/Mals/EUen.Product.121.sarc.zs")) return 0;
    return !path || !room || snprintf(path, room, "%s", found) < (int)room;
}

int ov_pt_br_pack_active(void) {
    if (!ov_pt_br_pack_path(NULL, 0)) return 0;
    const char *asked = cfg_get("TOTK_LANG");
    if (asked && *asked) return !strcmp(asked, "pt") || !strcmp(asked, "pt-BR");
    asked = cfg_get("TOTK_LOCALE");
    if (!asked || !*asked) asked = plat_user_locale();
    return tolower((unsigned char)asked[0]) == 'p' && tolower((unsigned char)asked[1]) == 't' && (!asked[2] || asked[2] == '-' || asked[2] == '_');
}

// ---- fonts
// Six files from the console's firmware (tools/extract_fonts.py), by the type the game asks for. A file is an 8-byte
// head and a font, all of it scrambled: every 4 bytes, read as a big-endian number, are XORed with the same key. The
// head is a fixed number, which gives the key away, and the font's size. The console keeps the font readable in memory,
// behind the head, and the game reads it there; given a scrambled one it draws text with the wrong font.
enum { FONTS = 6, HEAD = 8, FONT_MOST = 64 << 20 };
static const char *const font_files[FONTS] = {
    "0-standard.bfttf", "1-chinese-simplified.bfttf", "2-chinese-simplified-extension.bfttf",
    "3-chinese-traditional.bfttf", "4-korean.bfttf", "5-nintendo-extension.bfttf",
};
static struct { PlatMutex lock; uint8_t *file[FONTS]; uint64_t bytes[FONTS]; } fonts = {.lock = PLAT_MUTEX_INIT};

static uint32_t big_endian(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint32_t font_key(const uint8_t *file) { return big_endian(file) ^ 0x7f9a0218u; }

uint64_t ov_bfttf_size(const uint8_t *file, uint64_t bytes) {
    enum { TRUETYPE = 0x00010000, OPENTYPE = 0x4f54544f };   // how a font begins
    if (bytes < HEAD + 4) return 0;
    const uint32_t key = font_key(file), size = big_endian(file + 4) ^ key, kind = big_endian(file + HEAD) ^ key;
    return size == bytes - HEAD && (kind == TRUETYPE || kind == OPENTYPE) ? size : 0;
}

const char *ov_shared_font_dir(char *path, size_t room) {
    const char *set = cfg_get("TOTK_SHARED_FONTS");
    char first[2100];
    if (set && *set) snprintf(path, room, "%s", set);
    else if (beside_exe(first, sizeof first, "shared-fonts/0-standard.bfttf")) {
        *plat_last_sep(first) = 0;
        snprintf(path, room, "%s", first);
    } else snprintf(path, room, "%s/../../firmware/shared-fonts", rt_config()->romfs);
    return path;
}

static void load_font(const Cpu *c, int type) {
    char folder[PLAT_PATH_MAX], path[PLAT_PATH_MAX + 64], from[96];
    snprintf(path, sizeof path, "%s/%s", ov_shared_font_dir(folder, sizeof folder), font_files[type]);
    uint64_t bytes = 0;
    uint8_t *file = plat_file_size(path) <= FONT_MOST ? plat_file_read(path, &bytes) : NULL;
    if (!file)
        rt_fatal("no shared font %s, asked for by %s (needed for Chinese and Korean text); run tools/extract_fonts.py --firmware "
                 "<firmware NCA dir> or set TOTK_SHARED_FONTS", path, ldr_describe(c->x[30] - 4, from, sizeof from));
    const uint64_t size = ov_bfttf_size(file, bytes);
    if (!size) rt_fatal("shared font %s is not a BFTTF font", path);
    uint8_t *to = mem_kernel_alloc(bytes, 16);
    const uint32_t key = font_key(file);
    memcpy(to, file, HEAD);
    for (uint64_t i = HEAD; i < bytes; i++) to[i] = file[i] ^ (uint8_t)(key >> (3 - i % 4) * 8);
    free(file);
    fonts.file[type] = to;
    fonts.bytes[type] = size;
    rt_log("pl: shared font %d: %llu bytes from %s", type, (unsigned long long)size, path);
}

static int font_type(const Cpu *c) {
    const int32_t type = (int32_t)arg_x(c, 0);
    if (type < 0 || type >= FONTS) rt_fatal("nn::pl: shared font type %d", type);
    return type;
}
static int loaded_font(const Cpu *c) {
    const int type = font_type(c);
    plat_mutex_lock(&fonts.lock);
    if (!fonts.file[type]) load_font(c, type);
    plat_mutex_unlock(&fonts.lock);
    return type;
}

// GetSharedFontLoadState(type): always loaded (1). The game would wait for it without end, so a missing file stops the
// game with its name when the font is used.
static void font_state(Cpu *c) { font_type(c); ret_x(c, 1); }
static void font_address(Cpu *c) { ret_x(c, (uint64_t)(uintptr_t)fonts.file[loaded_font(c)] + HEAD); }
static void font_size(Cpu *c) { ret_x(c, fonts.bytes[loaded_font(c)]); }

HOST_OVERRIDE("_ZN2nn2oe18GetDesiredLanguageEv", desired_language);
HOST_OVERRIDE("_ZN2nn8settings6detail15GetLanguageCodeEPNS0_12LanguageCodeE", system_language);
HOST_OVERRIDE("_ZN2nn2pl22GetSharedFontLoadStateENS0_14SharedFontTypeE", font_state);
HOST_OVERRIDE("_ZN2nn2pl20GetSharedFontAddressENS0_14SharedFontTypeE", font_address);
HOST_OVERRIDE("_ZN2nn2pl17GetSharedFontSizeENS0_14SharedFontTypeE", font_size);
