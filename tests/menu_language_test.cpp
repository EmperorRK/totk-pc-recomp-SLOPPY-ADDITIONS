// Which language the port's texts come in (runtime/ui_text.c), with the real catalog. Settings, system and translation files are
// made up here; the files themselves are tests/ui_text_user_check.py's.
#include <string.h>

extern "C" {
#include "cfg.h"
#include "ui_text.h"
#include "ui_text_user.h"
}
#include "menu_parts_check.h"

static char g_set[64];
static const char *g_system = "en-US", *g_game = "en-US";
static unsigned g_version = 1, g_files_read;
static const UiUserLang g_polish = {"pl", "Polski", "", "", "", 0, 0, 0, 0}, g_german = {"de", "Mein Deutsch", "", "", "", 0, 0, 1, 0};

extern "C" {
const char *cfg_value(const char *) { return g_set; }
unsigned cfg_version(void) { return g_version; }
const char *ov_language(void) { return g_game; }
const char *plat_ui_language(void) { return g_system; }
const UiUserLang *ui_text_user_find(const char *code) {
    return !g_files_read ? nullptr : !strcmp(code, "pl") ? &g_polish : !strcmp(code, "de") ? &g_german : nullptr;
}
const char *ui_text_user_get(const char *lang, UiTextId id) {
    return id == UI_MENU_ON && (ui_text_user_find(lang) || !strcmp(lang, "en")) ? "from a file" : nullptr;
}
void ui_text_user_visit(const char *lang, void (*visit)(void *, const char *), void *ctx) { if (ui_text_user_find(lang)) visit(ctx, "Polski"); }
unsigned ui_text_user_generation(void) { return g_files_read; }
}

static std::string menu(const char *set, const char *system) {
    snprintf(g_set, sizeof g_set, "%s", set);
    g_system = system;
    g_version++;
    return menu_text_lang();
}

static void count(void *n, const char *text) { CHECK(*text); ++*(int *)n; }

int main(void) {
    // From the setting, else from the system, else English
    SAME(menu("de", "fr-FR"), "de");
    SAME(menu("", "fr-FR"), "fr");
    SAME(menu("", nullptr), "en");
    SAME(menu("", ""), "en");
    SAME(menu("", "sv-SE"), "en");
    SAME(menu("en-GB", "de-DE"), "en");
    SAME(menu("", "ru-RU"), "ru");
    SAME(menu("", "vi-VN"), "vi");
    // Portuguese: only Brazil's has a menu; Portugal's has the texts inside the game
    for (const char *brazil : {"pt-BR", "pt_BR.UTF-8", "PT-br", "pt-Latn-BR"}) SAME(menu("", brazil), "pt-BR");
    for (const char *portugal : {"pt-PT", "pt"}) SAME(menu("", portugal), "en");
    // Chinese
    SAME(menu("", "zh-CN"), "zh-Hans");
    SAME(menu("", "zh-TW"), "zh-Hant");
    for (const char *other : {"zh", "zh-SG", "zh-Hans-CN"}) SAME(menu("", other), "zh-Hans");
    // Tags that lead nowhere
    for (const char *odd : {"-", "-de", "averyveryverylongtag-DE", "x"}) SAME(menu("", odd), "en");

    // The answer is no string of the settings, which may be overwritten at any time.
    SAME(menu("vi", "en-US"), "vi");   // no language of the game, so ui_text_lang hands the setting's own string on
    const char *lang = menu_text_lang();
    memset(g_set, 'x', 2);
    SAME(lang, "vi");
    // A change of a setting is seen at once, and nothing is chosen again without one.
    snprintf(g_set, sizeof g_set, "it");
    SAME(menu_text_lang(), "vi");
    g_version++;
    SAME(menu_text_lang(), "it");
    SAME(menu_text(UI_MENU_TITLE), ui_text_in("it", UI_MENU_TITLE));

    // Translation files: a language of their own, and corrections of a built-in one, but never of English
    SAME(menu("pl-PL", "en-US"), "en");
    g_files_read = 1;
    SAME(menu_text_lang(), "pl");
    SAME(menu_text(UI_MENU_ON), "from a file");
    SAME(menu_text(UI_MENU_TITLE), ui_text_in("en", UI_MENU_TITLE));
    SAME(ui_text_in("de", UI_MENU_ON), "from a file");
    CHECK(strcmp(ui_text_in("en", UI_MENU_ON), "from a file"));
    CHECK(ui_text_defined("pl", UI_MENU_ON) && !ui_text_builtin("pl", UI_MENU_ON) && !ui_text_defined("pl", UI_MENU_TITLE));

    // Gaps are filled with English
    CHECK(!ui_text_builtin("pt", UI_MENU_TITLE) && ui_text_builtin("pt", UI_SWKBD_CANCEL));
    SAME(ui_text_in("pt", UI_MENU_TITLE), ui_text_in("en", UI_MENU_TITLE));
    SAME(ui_text_in("xx", UI_MENU_TITLE), ui_text_in("en", UI_MENU_TITLE));
    SAME(ui_text_in("de", UI_TEXT_COUNT), "");
    SAME(ui_text_in("de", (UiTextId)-1), "");
    CHECK(!ui_text_defined("de", UI_TEXT_COUNT) && !ui_text_builtin("en", (UiTextId)-1));
    for (int id = 0; id < UI_TEXT_COUNT; id++) CHECK(*ui_text_in("en", (UiTextId)id));

    // The game's language
    g_game = "pt-PT";
    SAME(ui_text(UI_SWKBD_CANCEL), "Cancelar");
    CHECK(strcmp(ui_text(UI_GAME_EXIT), ui_text_in("pt-BR", UI_GAME_EXIT)));
    g_game = "fr-CA";
    SAME(ui_text(UI_SWKBD_CANCEL), ui_text_in("fr", UI_SWKBD_CANCEL));
    SAME(ui_text_lang("es-419"), "es");
    SAME(ui_text_lang("sv"), "sv");

    SAME(menu_lang_name("ja"), "日本語");
    SAME(menu_lang_name("de"), "Deutsch");
    SAME(menu_lang_name("pl"), "Polski");
    SAME(menu_lang_name("pt"), "pt");
    SAME(menu_lang_name("xx"), "xx");

    UiGameLang langs[32];
    CHECK(ui_text_game_langs(121, langs, 32) == 14);
    for (int i = 0; i < 14; i++) CHECK(strcmp(langs[i].code, "pt-BR") && strcmp(langs[i].code, "zh-CN"));
    CHECK(ui_text_game_langs(143, langs, 32) == 15 && !strcmp(langs[9].code, "pt-BR") && langs[9].name == UI_MENU_LANGNAME_PT_BR);
    CHECK(!strcmp(langs[0].code, "en-US") && !strcmp(langs[14].code, "ko"));
    langs[3].code = "untouched";
    CHECK(ui_text_game_langs(143, langs, 3) == 3 && !strcmp(langs[3].code, "untouched") && ui_text_game_langs(143, langs, 0) == 0);

    // For the font: only what a language has itself
    int own = 0, english = 0, file = 0, none = 0;
    ui_text_visit("pt", count, &own), ui_text_visit("en", count, &english), ui_text_visit("pl", count, &file), ui_text_visit("xx", count, &none);
    CHECK(own > 10 && own < 60 && english == UI_TEXT_COUNT && file == 1 && none == 0);
    return checked();
}
