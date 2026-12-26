// runtime/sys_text.c: the game's language, the Portuguese text for 1.2.1 and the console's fonts.
#include "system_host.h"
#include MODULE
#define PACK "C:\\game/romfs-pt-br/Mals/EUen.Product.121.sarc.zs"

static const char *language(const char *set_to, const char *locale, const char *pc) {
    static const char *code;
    set("TOTK_LANG", set_to);
    set("TOTK_LOCALE", locale);
    locale_name = pc;
    code = "stopped";
    const char *got = NULL;
    if (!FATAL(got = ov_language())) code = got;
    return code;
}
#define SPEAKS(set_to, locale, pc, want) do { const char *l_ = language(set_to, locale, pc); CHECK(!strcmp(l_, want), "%s, %s, %s: %s, wanted %s", #set_to, #locale, #pc, l_, want); } while (0)

static void languages_test(void) {
    static const char *const as_set[] = {"ja", "en-US", "fr", "de", "it", "es", "ko", "nl", "pt", "ru", "en-GB", "fr-CA", "es-419", "zh-Hans", "zh-Hant"};
    static const struct { const char *locale, *code; } l[] = {
        {"ja-JP", "ja"}, {"de-AT", "de"}, {"it", "it"}, {"nl-BE", "nl"}, {"ru-RU", "ru"}, {"ko-KR", "ko"}, {"sv-SE", "en-US"}, {"", "en-US"}, {"DE", "de"},
        {"fr", "fr"}, {"fr-FR", "fr"}, {"fr-ca", "fr-CA"}, {"fr_CA", "fr-CA"}, {"es", "es"}, {"es-ES", "es"}, {"es-MX", "es-419"}, {"es-419", "es-419"},
        {"en", "en-US"}, {"en-US", "en-US"}, {"en-GB", "en-GB"}, {"en-IE", "en-GB"}, {"en-AU", "en-GB"}, {"en-NZ", "en-GB"}, {"en-CA", "en-US"}, {"en-GB-u-ca-gregory", "en-GB"}, {"en-u-gb", "en-US"},
        {"zh", "zh-Hans"}, {"zh-CN", "zh-Hans"}, {"zh-TW", "zh-Hant"}, {"zh-HK", "zh-Hant"}, {"zh-MO", "zh-Hant"}, {"zh-Hans-TW", "zh-Hans"}, {"zh-hant-CN", "zh-Hant"}, {"zh-SG", "zh-Hans"}, {"zh-Hans-Hant", "zh-Hans"},
        {"english-GB", "en-US"}, {"averyveryverylongword-GB", "en-US"}, {"en--GB", "en-GB"}, {"en-a", "en-US"}, {"es-variant", "es"}, {"es-1a", "es"}};
    for (unsigned i = 0; i < sizeof as_set / sizeof *as_set; i++) SPEAKS(as_set[i], "fr", "de", as_set[i]);
    SPEAKS("auto", "fr", "de", "fr");              // what an earlier Setup called following the system
    for (unsigned i = 0; i < sizeof l / sizeof *l; i++) {
        SPEAKS(NULL, l[i].locale, "en-US", l[i].code);
        SPEAKS("", "", l[i].locale, l[i].code);
        SPEAKS(NULL, NULL, l[i].locale, l[i].code);
    }
    SPEAKS("zh-CN", NULL, "", "zh-Hans");
    SPEAKS("zh-TW", NULL, "", "zh-Hant");
    SPEAKS("english", NULL, "", "stopped");
    SPEAKS("EN-us", NULL, "", "stopped");
    for (game_version = 121; game_version <= 143; game_version += 22) {
        SPEAKS("pt-BR", NULL, "", game_version == 143 ? "pt-BR" : "en-GB");
        SPEAKS("pt", NULL, "", "pt");
        SPEAKS(NULL, "pt-PT", "", game_version == 143 ? "pt-BR" : "en-GB");
        SPEAKS(NULL, NULL, "pt", game_version == 143 ? "pt-BR" : "en-GB");
    }
    game_version = 121;
    language("zh-Hans", NULL, "");
    char eight[9] = {0};
    const uint64_t code = CALL("_ZN2nn2oe18GetDesiredLanguageEv", 0);
    CHECK(!memcmp(&code, "zh-Hans", 8), "in x0");
    language("ja", NULL, "");
    memset(eight, 'z', 9);
    SAME(CALL("_ZN2nn8settings6detail15GetLanguageCodeEPNS0_12LanguageCodeE", AT(eight)), 0);
    CHECK(!memcmp(eight, "ja\0\0\0\0\0\0z", 9), "eight bytes");
    SAME(CALL("_ZN2nn8settings6detail15GetLanguageCodeEPNS0_12LanguageCodeE", 0), 0);
}

static void portuguese(void) {
    char path[256] = "";
    language("pt-BR", NULL, "");
    SAME(ov_pt_br_pack_path(path, sizeof path), 0);
    SAME(ov_pt_br_pack_active(), 0);
    put_file(PACK, "", 0);
    SAME(ov_pt_br_pack_path(path, sizeof path), 1);
    CHECK(!strcmp(path, PACK), "%s", path);
    SAME(ov_pt_br_pack_path(path, sizeof PACK - 1), 0);
    SAME(ov_pt_br_pack_path(path, sizeof PACK), 1);
    SAME(ov_pt_br_pack_path(NULL, 0), 1);
    static const struct { const char *set_to, *locale, *pc; int active; } a[] = {
        {"pt-BR", "", "", 1}, {"pt", "", "", 1}, {"en-GB", "pt-BR", "pt-BR", 0}, {NULL, "pt-PT", "de", 1}, {"", "PT", "de", 1}, {NULL, "de", "pt-BR", 0},
        {NULL, NULL, "pt_BR", 1}, {NULL, "", "Pt-BR", 1}, {NULL, NULL, "ptx", 0}, {NULL, NULL, "p", 0}, {NULL, NULL, "", 0}, {NULL, NULL, "de", 0}};
    for (int i = 0; i < 12; i++) {
        language(a[i].set_to, a[i].locale, a[i].pc);
        CHECK(ov_pt_br_pack_active() == a[i].active, "row %d", i);
    }
    language("pt-BR", NULL, "");
    game_version = 143;
    SAME(ov_pt_br_pack_path(path, sizeof path) + ov_pt_br_pack_active(), 0);
    game_version = 121;
    exe_path = "totk.exe";
    SAME(ov_pt_br_pack_active(), 0);
    exe_path = NULL;
    SAME(ov_pt_br_pack_active(), 0);
    exe_path = "C:\\game\\totk.exe";
}

// A font file of n bytes: head, then a font that begins with `kind`; bytes from the 13th on are 0, 1, 2, ...
static uint8_t *font_file(uint32_t key, uint32_t kind, uint32_t size, int n) {
    static uint8_t f[256];
    const uint32_t word[3] = {0x7f9a0218, size, kind};
    for (int i = 0; i < n; i++) f[i] = (uint8_t)((i < 12 ? word[i / 4] >> (24 - i % 4 * 8) : (uint32_t)i - 12) ^ key >> (24 - i % 4 * 8));
    return f;
}
#define ADDRESS(type) CALL("_ZN2nn2pl20GetSharedFontAddressENS0_14SharedFontTypeE", (uint32_t)(type))
#define SIZE(type) CALL("_ZN2nn2pl17GetSharedFontSizeENS0_14SharedFontTypeE", (uint32_t)(type))
static void fonts_test(void) {
    static const char *const names[6] = {"0-standard", "1-chinese-simplified", "2-chinese-simplified-extension", "3-chinese-traditional", "4-korean", "5-nintendo-extension"};
    char folder[256], path[256];
    CHECK(!strcmp(ov_shared_font_dir(folder, sizeof folder), "C:/dump/romfs/../../firmware/shared-fonts"), "%s", folder);
    put_file("C:\\game/shared-fonts/0-standard.bfttf", "", 0);
    CHECK(!strcmp(ov_shared_font_dir(folder, sizeof folder), "C:\\game/shared-fonts"), "%s", folder);
    set("TOTK_SHARED_FONTS", "D:/fonts");
    CHECK(!strcmp(ov_shared_font_dir(folder, sizeof folder), "D:/fonts"), "%s", folder);
    for (int type = -2; type < 9; type++) {
        const int stopped = FATAL(CALL("_ZN2nn2pl22GetSharedFontLoadStateENS0_14SharedFontTypeE", (uint32_t)type));
        CHECK(stopped == (type < 0 || type > 5) && (stopped || cpu.x[0] == 1), "the state of type %d", type);
    }
    SAME(ov_bfttf_size(font_file(0x12345678, 0x10000, 90, 98), 98), 90);
    SAME(ov_bfttf_size(font_file(0x12345678, 0x4f54544f, 90, 98), 98), 90);
    SAME(ov_bfttf_size(font_file(0x12345678, 0x10001, 90, 98), 98), 0);
    SAME(ov_bfttf_size(font_file(0x12345678, 0x10000, 91, 98), 98), 0);
    SAME(ov_bfttf_size(font_file(0x12345678, 0x10000, 4, 12), 12), 4);
    SAME(ov_bfttf_size(font_file(0x12345678, 0x10000, 3, 11), 11), 0);

    cpu.x[30] = 0x7004;
    CHECK(FATAL(ADDRESS(4)) && strstr(fatal_text, "D:/fonts/4-korean.bfttf, asked for by main+0x7000") && strstr(fatal_text, "extract_fonts.py") && strstr(fatal_text, "TOTK_SHARED_FONTS"), "%s", fatal_text);
    unlock_after_fatal();
    put_file("D:/fonts/4-korean.bfttf", "nothing like a font", 19);
    CHECK(FATAL(SIZE(4)) && strstr(fatal_text, "4-korean.bfttf is not"), "%s", fatal_text);
    unlock_after_fatal();
    memset(files, 0, sizeof files);
    for (int type = 0; type < 6; type++) {
        snprintf(path, sizeof path, "D:/fonts/%s.bfttf", names[type]);
        const uint32_t size = 90 + (uint32_t)type;
        const uint8_t *file = font_file(0x9e3779b9u * (uint32_t)(type + 1), 0x10000, size, (int)size + 8);
        put_file(path, file, size + 8);
        const uint8_t *font = (const uint8_t *)(uintptr_t)ADDRESS(type);
        files[file_at(path)].path[0] = 0;        // read once
        SAME(SIZE(type), size);
        SAME(ADDRESS(type), AT(font));
        CHECK(!memcmp(font - 8, file, 8), "the head stays as it is");
        CHECK(!memcmp(font, "\0\1\0\0", 4), "a font begins");
        for (uint32_t i = 4; i < size; i++) CHECK(font[i] == i - 4, "type %d byte %u is %u", type, i, font[i]);
        CHECK(log_has(path), "in the log");
    }
    SAME(locked, 0);
    CHECK(FATAL(ADDRESS(6)) && FATAL(SIZE(-1)), "no such font");
}

int main(void) {
    languages_test();
    portuguese();
    fonts_test();
    DONE("system_text");
}
