#pragma once

// The macros every language array of the ui_text catalog shares and the twelve non-English arrays that live
// in ui_text_langs.c and ui_text_langs_*.c. ui_text.c holds English, the keyboard-only row and the lookup. A new string gets
// an id in ui_text.h and an entry in every language that has one; a missing entry falls back to English.

// The language names are the same in every row.
#define LANG_NAMES \
    [UI_MENU_LANGNAME_EN] = "English", [UI_MENU_LANGNAME_JA] = "日本語", [UI_MENU_LANGNAME_FR] = "Français", \
    [UI_MENU_LANGNAME_DE] = "Deutsch", [UI_MENU_LANGNAME_IT] = "Italiano", [UI_MENU_LANGNAME_ES] = "Español", \
    [UI_MENU_LANGNAME_NL] = "Nederlands", [UI_MENU_LANGNAME_RU] = "Русский", \
    [UI_MENU_LANGNAME_ZH_HANS] = "简体中文", [UI_MENU_LANGNAME_ZH_HANT] = "繁體中文", [UI_MENU_LANGNAME_KO] = "한국어", \
    [UI_MENU_LANGNAME_PT_BR] = "Português (Brasil)", [UI_MENU_LANGNAME_VI] = "Tiếng Việt", [UI_MENU_LANGNAME_EN_GB] = "English (UK)", \
    [UI_MENU_LANGNAME_FR_CA] = "Français (Canada)", [UI_MENU_LANGNAME_ES_419] = "Español (Latinoamérica)"

// SWKBD: TITLE, PROMPT, DEFAULT_NAME (at most 9 UTF-16 units, no '@' '%' '\'), OK, CANCEL, PAD_HINT.
#define SWKBD(title, prompt, name, ok, cancel, hint) \
    [UI_SWKBD_TITLE] = title, [UI_SWKBD_PROMPT] = prompt, [UI_SWKBD_DEFAULT_NAME] = name, [UI_SWKBD_OK] = ok, \
    [UI_SWKBD_CANCEL] = cancel, [UI_SWKBD_PAD_HINT] = hint, LANG_NAMES

// The DLSS model file and the executable, as the player sees them on this platform.
#ifdef _WIN32
#define DLSS_FILE "nvngx_dlss.dll"
#define EXE_FILE "totk.exe"
#else
#define DLSS_FILE "libnvidia-ngx-dlss.so"
#define EXE_FILE "totk"
#endif
// AMD's FSR 4 libraries (Windows only), as the setup downloads them next to the executable.
#define FFX_FILES "amd_fidelityfx_loader_vk.dll, amd_fidelityfx_upscaler_vk.dll"

extern const char *const text_ru[UI_TEXT_COUNT];
extern const char *const text_pt_br[UI_TEXT_COUNT];
extern const char *const text_zh_hans[UI_TEXT_COUNT];
extern const char *const text_zh_hant[UI_TEXT_COUNT];
extern const char *const text_de[UI_TEXT_COUNT];
extern const char *const text_fr[UI_TEXT_COUNT];
extern const char *const text_es[UI_TEXT_COUNT];
extern const char *const text_it[UI_TEXT_COUNT];
extern const char *const text_nl[UI_TEXT_COUNT];
extern const char *const text_ja[UI_TEXT_COUNT];
extern const char *const text_ko[UI_TEXT_COUNT];
extern const char *const text_vi[UI_TEXT_COUNT];
