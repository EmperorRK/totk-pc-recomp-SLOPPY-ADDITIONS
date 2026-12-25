// A font for a language that the menu's own font lacks, on Linux (platform.h, plat_font_path). Distributions and
// sandboxes keep theirs in different places, and fontconfig is what knows them all; it is loaded when it is there. Where
// it is not, the places the Noto fonts usually lie in are tried.
#include "plat_linux.h"
#include <stdio.h>
#include <string.h>

#include "cfg.h"

// The name fontconfig has for each language of the menu, and a character that a font for it must have.
static const struct { const char *lang, *tag; uint32_t letter; } languages[] = {
    {"ja", "ja", 0x65e5}, {"ko", "ko", 0xd55c}, {"zh-Hans", "zh-cn", 0x8bbe}, {"zh-Hant", "zh-tw", 0x8a2d}};

// What is used of fontconfig 2.0. Its own types stay opaque; results are 0 for success, other calls return 0 on failure.
static struct {
    void *(*read)(const char *text);                                                    // FcNameParse: a pattern
    void *(*config)(void);                                                              // FcConfigGetCurrent: loads it the first time
    int (*substitute)(void *config, void *pattern, int kind);                           // FcConfigSubstitute
    void (*defaults)(void *pattern);                                                    // FcDefaultSubstitute
    void *(*match)(void *config, void *pattern, int *result);                           // FcFontMatch: a new pattern
    int (*text)(const void *pattern, const char *name, int which, char **out);          // FcPatternGetString
    int (*letters)(const void *pattern, const char *name, int which, void **out);       // FcPatternGetCharSet
    int (*has)(const void *letters, uint32_t letter);                                   // FcCharSetHasChar
    void (*destroy)(void *pattern);                                                     // FcPatternDestroy
    int there;
} fc;
static void fc_load(void *unused) {
    (void)unused;
    static const char *const names[] = {"FcNameParse", "FcConfigGetCurrent", "FcConfigSubstitute", "FcDefaultSubstitute", "FcFontMatch",
                                        "FcPatternGetString", "FcPatternGetCharSet", "FcCharSetHasChar", "FcPatternDestroy"};
    void **to = (void **)&fc, *lib = plat_lib_open("libfontconfig.so.1");
    int (*init)(void);
    *(void **)&init = plat_lib_sym(lib, "FcInit");
    fc.there = init && init();
    for (size_t i = 0; i < sizeof names / sizeof *names; i++)
        if (!(to[i] = plat_lib_sym(lib, names[i]))) fc.there = 0;
}

// The best font fontconfig has for a language. It always finds one, so whether that has the letter is looked at after.
static int ask_fontconfig(const char *tag, uint32_t letter, char *out, size_t cap) {
    static PlatOnce once = PLAT_ONCE_INIT;
    char wanted[64], *file;
    void *letters;
    int result = 0, ok = 0;
    plat_once(&once, fc_load, NULL);
    void *config = fc.there ? fc.config() : NULL;
    if (!config) return 0;
    snprintf(wanted, sizeof wanted, "sans-serif:lang=%s:charset=%x", tag, letter);
    void *pattern = fc.read(wanted);
    if (!pattern) return 0;
    fc.substitute(config, pattern, 0);
    fc.defaults(pattern);
    void *font = fc.match(config, pattern, &result);
    if (font && !fc.letters(font, "charset", 0, &letters) && fc.has(letters, letter) && !fc.text(font, "file", 0, &file))
        ok = (size_t)snprintf(out, cap, "%s", file) < cap && plat_file_exists(out);
    if (font) fc.destroy(font);
    fc.destroy(pattern);
    return ok;
}

int plat_font_path(const char *lang, char *out, size_t cap) {
    static const char *const folders[] = {"noto-cjk", "opentype/noto", "google-noto-cjk", "noto", "truetype/noto"};
    size_t l = 0;
    while (l < sizeof languages / sizeof *languages && strcmp(lang, languages[l].lang)) l++;
    if (l == sizeof languages / sizeof *languages) return 0;
    if (plat_getenv("TOTK_MENU_FONT", out, cap) && plat_file_exists(out)) return 1;
    // menu_font_fontconfig=0 is for a player whose fontconfig picks a file that the menu cannot read
    if (cfg_bool("TOTK_MENU_FONT_FONTCONFIG") && ask_fontconfig(languages[l].tag, languages[l].letter, out, cap)) return 1;
    for (size_t i = 0; i < sizeof folders / sizeof *folders; i++)
        if ((size_t)snprintf(out, cap, "/usr/share/fonts/%s/NotoSansCJK-Regular.ttc", folders[i]) < cap && plat_file_exists(out)) return 1;
    return 0;
}
