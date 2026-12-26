// The menu's texts (runtime/ui_text*.c): none is missing in English or too long for its
// place, a format takes the same values in every language, and a language code or the system's language finds the right row.
#include "services_check.h"

#include "cfg.h"
#include "ov.h"
#include "platform/platform.h"
#include "ui_text.h"
#include "ui_text_user.h"

static const char *menu_setting = "", *system_language = "en-US", *game_language = "en-US";
static unsigned version;
const char *cfg_value(const char *name) { return strcmp(name, "TOTK_MENU_LANG") ? "" : menu_setting; }
unsigned cfg_version(void) { return version; }
const char *plat_ui_language(void) { return system_language; }
const char *ov_language(void) { return game_language; }
// no translation files (tests/ui_text_user_check.py has those)
const UiUserLang *ui_text_user_find(const char *code) { (void)code; return NULL; }
const char *ui_text_user_get(const char *lang, UiTextId id) { (void)lang, (void)id; return NULL; }
void ui_text_user_visit(const char *lang, void (*visit)(void *, const char *), void *ctx) { (void)lang, (void)visit, (void)ctx; }
unsigned ui_text_user_generation(void) { return 0; }

static const char *const langs[] = {"en", "ru", "pt-BR", "vi", "zh-Hans", "zh-Hant", "de", "fr", "es", "it", "nl", "ja", "ko", "pt"};
enum { LANGS = sizeof langs / sizeof *langs, WITH_MENU = 13 };   // the last has the keyboard's texts only

// The conversions of a printf format, in order: "%s, %.1f" is "s.1f". A percent sign before a space is only text ("the 1% low").
static void conversions(const char *text, char out[64]) {
    size_t n = 0;
    for (const char *p = text; (p = strchr(p, '%')); p++) {
        size_t k = strspn(p + 1, "-+#0123456789.lhz*");
        if (p[1] == '%') { p++; continue; }
        if (!p[1 + k] || !strchr("diouxXeEfgGcsp", p[1 + k])) continue;
        for (size_t i = 1; i <= k + 1 && n < 62; i++) out[n++] = p[i];
        p += k;
    }
    out[n] = 0;
}

static int same_text(const char *a, const char *b) { return !strcmp(a, b); }
static const char *menu_in(const char *setting, const char *of_system) {   // the language the menu shows
    menu_setting = setting, system_language = of_system, version++;
    const char *lang = menu_text_lang();
    CHECK(menu_text(UI_MENU_TITLE) == ui_text_in(lang, UI_MENU_TITLE) && menu_text(UI_MENU_CONTINUE) == ui_text_in(lang, UI_MENU_CONTINUE),
          "menu_text is not in %s", lang);
    return lang;
}

int main(void) {
    // A text one language does not have yet is shown in English (translations are filled in before a release), so only the
    // English ones must all be there. A format must take the same values in every language, or the menu crashes.
    for (int id = 0; id < UI_TEXT_COUNT; id++)
        for (int l = 0; l < LANGS; l++) {
            const char *text = ui_text_in(langs[l], id);
            char en[64], other[64];
            CHECK(*text, "%s: text %d is empty", langs[l], id);
            // the description pane keeps the whole text and a note after it (ui/option_rows.cpp desc_set)
            CHECK(strlen(text) + 256 < UI_DESC_BYTES, "%s: text %d is too long for its pane", langs[l], id);
            conversions(ui_text_in("en", id), en);
            conversions(text, other);
            CHECK(same_text(en, other), "%s: text %d takes \"%s\", the English one \"%s\"", langs[l], id, other, en);
        }
    CHECK(strstr(ui_text_in("ko", UI_MENU_OV_GAME_PCT), "%%"), "the percent sign is gone");
    CHECK(!ui_text_defined("en", UI_TEXT_COUNT) && !*ui_text_in("ru", UI_TEXT_COUNT) && !*ui_text_in("en", (UiTextId)-1), "an id outside gives a text");
    for (int l = 1; l < WITH_MENU; l++) CHECK(!same_text(ui_text_in(langs[l], UI_MENU_CONTINUE), ui_text_in("en", UI_MENU_CONTINUE)), "%s shows the English menu", langs[l]);
    for (int id = UI_MENU_LANGNAME_EN; id <= UI_MENU_LANGNAME_VI; id++)
        for (int l = 0; l < LANGS; l++) CHECK(same_text(ui_text_in(langs[l], id), ui_text_in("en", id)), "%s calls language %d otherwise", langs[l], id);
    CHECK(same_text(menu_lang_name("ru"), "Русский") && same_text(menu_lang_name("xx"), "xx"), "the name of a language");

    // the game's languages: the Brazilian texts came with 1.4.3
    UiGameLang old_list[32], new_list[32];
    const int n121 = ui_text_game_langs(121, old_list, 32), n143 = ui_text_game_langs(143, new_list, 32);
    SAME(n121, 14); SAME(n143, 15);
    for (int i = 0, k = 0; i < n143; i++) {
        for (int j = 0; j < i; j++) CHECK(strcmp(new_list[i].code, new_list[j].code), "%s twice", new_list[i].code);
        if (same_text(new_list[i].code, "pt-BR")) SAME(new_list[i].name, UI_MENU_LANGNAME_PT_BR);
        else CHECK(k < n121 && same_text(new_list[i].code, old_list[k++].code), "%s is not in the 1.2.1 list", new_list[i].code);
    }
    SAME(ui_text_game_langs(143, new_list, 3), 3);

    static const struct { const char *code, *row; } codes[] = {
        {"en-US", "en"}, {"en-GB", "en"}, {"fr-CA", "fr"}, {"es-419", "es"}, {"zh-CN", "zh-Hans"}, {"zh-TW", "zh-Hant"}, {"ja", "ja"},
        {"pt-BR", "pt-BR"}, {"pt-br", "pt-BR"}, {"pt_BR", "pt-BR"}, {"pt_BR.UTF-8", "pt-BR"}, {"pt_BR@latin", "pt-BR"}, {"pt-Latn-BR", "pt-BR"},
        {"PT_latn_br", "pt-BR"}, {"pt-BR-u-ca-gregory", "pt-BR"}, {"pt-BR-x-pt", "pt-BR"}, {"pt", "pt"}, {"pt-PT", "pt"}, {"pt-Latn", "pt"},
        {"pt-076", "pt"}, {"pt-PT-BR", "pt"}, {"pt-PT-u-rg-brzzzz", "pt"}, {"pt-u-rg-BR", "pt"}, {"pt-x-BR", "pt"}, {"pt_BRazil", "pt"},
        {"pt_Latn_PT.UTF-8", "pt"}, {"pt.BR", "pt"}, {"ptx-BR", "ptx-BR"},
    };
    for (int i = 0; i < (int)(sizeof codes / sizeof *codes); i++)
        CHECK(same_text(ui_text_lang(codes[i].code), codes[i].row), "%s is %s", codes[i].code, ui_text_lang(codes[i].code));

    static const struct { const char *setting, *system, *menu; } menus[] = {
        {"ru", "de-DE", "ru"}, {"pt-BR", "", "pt-BR"}, {"en", "ru-RU", "en"}, {"zh-Hans", "", "zh-Hans"}, {"ja", "", "ja"}, {"de-DE", "", "de"},
        {"zh-TW", "", "zh-Hant"}, {"", "ru-RU", "ru"}, {"", "pt-BR", "pt-BR"}, {"", "pt-PT", "en"}, {"", "zh-CN", "zh-Hans"},
        {"", "zh-Hans-SG", "zh-Hans"}, {"", "sv-SE", "en"}, {"", "", "en"}, {"xx", "ru-RU", "en"}, {"", "vi-VN", "vi"},
    };
    for (int i = 0; i < (int)(sizeof menus / sizeof *menus); i++) {
        const char *got = menu_in(menus[i].setting, menus[i].system);
        CHECK(same_text(got, menus[i].menu), "setting \"%s\", system \"%s\": %s", menus[i].setting, menus[i].system, got);
    }
    CHECK(same_text(ui_text_in("ru", UI_SWKBD_OK), "ОК"), "the Russian row is another language's");
    // the keyboard follows the game's language, not the menu's
    game_language = "de";
    CHECK(same_text(ui_text(UI_SWKBD_CANCEL), "Abbrechen"), "the German keyboard says %s", ui_text(UI_SWKBD_CANCEL));
    CHECK(strcmp(ui_text_in("pt", UI_SWKBD_PROMPT), ui_text_in("pt-BR", UI_SWKBD_PROMPT)), "one keyboard for both kinds of Portuguese");
    DONE("ui_catalog");
}
