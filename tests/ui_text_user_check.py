"""Check community translation files (runtime/ui_text_user.c) against the real menu catalog (runtime/ui_text*.c).

python tests/ui_text_user_check.py [--cc clang]

Compiles the loader and the catalog into a small harness with stub settings and file functions, writes translation
files into a temporary lang folder and checks: a new language and its credits, the menu language following it, a
correction of a built-in language, English left alone, an unknown id, placeholders that differ from the English (left
out, so a file cannot crash the menu), escapes, a shipped file and the player's own file for the same language, the
template export and its round trip, and Reload.
"""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import lang_file  # noqa: E402
import ui_text_ids  # noqa: E402

MSYS_BIN = Path(r'C:\msys64\ucrt64\bin')

HARNESS = r"""
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "cfg.h"
#include "host.h"
#include "ov.h"
#include "platform/platform.h"
#include "ui_text.h"
#include "ui_text_user.h"

static char g_exe[1024], g_menu_lang[32];
static void seen_text(void *want, const char *text) { if (*(const char **)want && !strcmp(*(const char **)want, text)) *(const char **)want = NULL; }
static unsigned g_cfg_version = 1;
const char rt_port_label[] = "9.9.9";
const char *cfg_value(const char *name) { return !strcmp(name, "TOTK_MENU_LANG") ? g_menu_lang : NULL; }
unsigned cfg_version(void) { return g_cfg_version; }
const char *ov_language(void) { return "en-US"; }
const char *plat_ui_language(void) { return "en-US"; }
void rt_log(const char *fmt, ...) { (void)fmt; }
void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }
int plat_exe_path(char *out, size_t cap) { return snprintf(out, cap, "%s", g_exe) < (int)cap; }
void plat_file_mkdir_p(const char *path) { mkdir(path); }
int plat_file_list(const char *dir, const char *ext, int (*cb)(const char *name, void *ctx), void *ctx) {
    DIR *d = opendir(dir);
    if (!d) return 0;
    for (struct dirent *e; (e = readdir(d));) {
        size_t n = strlen(e->d_name), k = strlen(ext);
        if (n > k && !strcmp(e->d_name + n - k, ext) && !cb(e->d_name, ctx)) break;
    }
    closedir(d);
    return 1;
}
uint8_t *plat_file_read(const char *path, uint64_t *size) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc((size_t)n + 1);
    if (fread(b, 1, (size_t)n, f) != (size_t)n) n = 0;
    b[n] = 0;
    fclose(f);
    *size = (uint64_t)n;
    return b;
}
int plat_file_write(const char *path, const void *data, size_t n) {
    FILE *f = fopen(path, "wb");
    if (!f) return 0;
    int ok = fwrite(data, 1, n, f) == n;
    return fclose(f) == 0 && ok;
}

static int fails;
#define CHECK(cond, what) do { if (!(cond)) { printf("FAIL %s\n", what); fails++; } else printf("ok   %s\n", what); } while (0)

static void put(const char *dir, const char *name, const char *text) {
    char p[1200];
    snprintf(p, sizeof p, "%s/%s", dir, name);
    plat_file_write(p, text, strlen(text));
}

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    char dir[1100];
    snprintf(g_exe, sizeof g_exe, "%s/totk.exe", argv[1]);
    snprintf(dir, sizeof dir, "%s/lang", argv[1]);
    mkdir(dir);
    put(dir, "pl.txt",
        "\xEF\xBB\xBF# a note\n"
        "@language = pl\n@name = Polski\n@translators = Jan Kowalski\n@discord = jank\n@version = 1.7.0\n\n"
        "UI_MENU_TITLE = Ustawienia\n"
        "UI_MENU_CONTINUE   =   Kontynuuj  \r\n"
        "UI_MENU_VERSION = TotK Recomp %d, gra %s\n"        /* the English has %s, %s: left out */
        "UI_MENU_NO_SUCH_ID = x\n"                          /* unknown: left out */
        "no equals sign\n"                                  /* left out */
        "UI_MENU_QUIT =\n"                                  /* empty: English stays */
        "UI_MENU_OV_GAME_PCT = gra %.0f%%\n"
        "UI_MENU_TRANSLATIONS_HOWTO = Linia 1\\nLinia 2 \\\\ koniec\n");
    put(dir, "de.txt", "@language = de\n@translators = Anna\nUI_MENU_CONTINUE = Weiterspielen\n");
    put(dir, "en.txt", "@language = en\nUI_MENU_CONTINUE = Hacked\n");
    put(dir, "fi.txt", "@language = fi\n@name = Suomi (oma)\n@translators = Player\nUI_MENU_TITLE = Omat\n");
    put(dir, "template-pl.txt", "@language = qq\nUI_MENU_TITLE = no\n");
    put(dir, "nolang.txt", "UI_MENU_TITLE = no\n");
    ui_text_user_reload();

    const UiUserLang *pl = ui_text_user_find("pl");
    CHECK(pl && !strcmp(pl->name, "Polski") && !strcmp(pl->translators, "Jan Kowalski") && !strcmp(pl->discord, "jank"),
          "a new language with its name and credits");
    CHECK(pl && pl->strings == 4 && pl->skipped == 3 && !pl->builtin && !pl->shipped, "pl: 4 strings, 3 lines left out");
    CHECK(!strcmp(ui_text_in("pl", UI_MENU_TITLE), "Ustawienia") && !strcmp(ui_text_in("pl", UI_MENU_CONTINUE), "Kontynuuj"),
          "pl text, trimmed");
    CHECK(!strcmp(ui_text_in("pl", UI_MENU_VERSION), ui_text_in("en", UI_MENU_VERSION)),
          "a value with other placeholders falls back to English");
    CHECK(!strcmp(ui_text_in("pl", UI_MENU_QUIT), ui_text_in("en", UI_MENU_QUIT)), "an empty value falls back to English");
    CHECK(!strcmp(ui_text_in("pl", UI_MENU_OV_GAME_PCT), "gra %.0f%%"), "%% and a precision are kept");
    CHECK(!strcmp(ui_text_in("pl", UI_MENU_TRANSLATIONS_HOWTO), "Linia 1\nLinia 2 \\ koniec"), "escapes");
    CHECK(!strcmp(menu_lang_name("pl"), "Polski") && !strcmp(menu_lang_name("de"), "Deutsch"), "language names");

    const UiUserLang *de = ui_text_user_find("de");
    CHECK(de && de->builtin && !strcmp(ui_text_in("de", UI_MENU_CONTINUE), "Weiterspielen") &&
          strcmp(ui_text_in("de", UI_MENU_TITLE), ui_text_in("en", UI_MENU_TITLE)),
          "a correction file wins over the built-in German, the rest stays German");
    CHECK(!strcmp(ui_text_in("en", UI_MENU_CONTINUE), "Continue"), "English is never replaced");
    CHECK(!ui_text_user_find("qq") && ui_text_user_count() == 4, "template-*.txt and a file without @language are ignored");
    const UiUserLang *fi = ui_text_user_find("fi");
    CHECK(fi && !fi->shipped && !strcmp(ui_text_in("fi", UI_MENU_TITLE), "Omat"),
          "the player's file wins over the shipped one");
    const UiUserLang *sv = ui_text_user_find("sv");
    CHECK(sv && sv->shipped && !strcmp(sv->translators, "Shipped Person") && !strcmp(ui_text_in("sv", UI_MENU_TITLE), "Inst"),
          "a shipped file is read");
    const char *who = "Jan Kowalski";
    ui_text_visit("pl", seen_text, &who);
    CHECK(!who, "the font builder is given the credits too");

    strcpy(g_menu_lang, "pl"), g_cfg_version++;
    CHECK(!strcmp(menu_text_lang(), "pl") && !strcmp(menu_text(UI_MENU_TITLE), "Ustawienia"), "the menu follows pl");
    strcpy(g_menu_lang, "pl-PL"), g_cfg_version++;
    CHECK(!strcmp(menu_text_lang(), "pl"), "pl-PL finds pl");

    char path[1200];
    CHECK(ui_text_user_export("pl", path, sizeof path), "export");
    uint64_t n = 0;
    char *t = (char *)plat_file_read(path, &n);
    CHECK(t && strstr(t, "@language = pl\n@name = Polski\n@translators = Jan Kowalski\n"), "template header");
    CHECK(t && strstr(t, "\n# English: Settings\nUI_MENU_TITLE = Ustawienia\n"), "template: English and the current text");
    CHECK(t && strstr(t, "\nUI_MENU_TRANSLATIONS_HOWTO = Linia 1\\nLinia 2 \\\\ koniec\n"), "template: escapes");
    CHECK(t && strstr(t, "\nUI_MENU_QUIT = \n"), "template: an untranslated text has an empty value");
    CHECK(ui_text_user_export("de", path, sizeof path), "export de");
    t = (char *)plat_file_read(path, &n);
    CHECK(t && strstr(t, "\nUI_MENU_CONTINUE = Weiterspielen\n") && strstr(t, "\n@name = Deutsch\n"),
          "a German template starts from the built-in text and the corrections");
    // round trip: the export read back as a language file gives the same text
    put(dir, "de.txt", t);
    unsigned g = ui_text_user_generation();
    ui_text_user_reload();
    CHECK(ui_text_user_generation() != g, "Reload changes the generation");
    de = ui_text_user_find("de");
    CHECK(de && de->skipped == 0 && !strcmp(ui_text_in("de", UI_MENU_CONTINUE), "Weiterspielen"),
          "the exported template reads back without a skipped line");
    int same = 1;
    for (int id = UI_MENU_FIRST; id <= UI_MENU_LAST_ID; id++)
        if (ui_text_builtin("de", (UiTextId)id) && id != UI_MENU_CONTINUE)
            same &= ui_text_user_get("de", (UiTextId)id) && !strcmp(ui_text_user_get("de", (UiTextId)id), ui_text_in("de", (UiTextId)id));
    CHECK(same, "the round trip keeps every German string");
    printf("%s\n", fails ? "FAILED" : "all passed");
    return fails != 0;
}
"""

SHIPPED = ('@language = sv\n@name = Svenska\n@translators = Shipped Person\nUI_MENU_TITLE = Inst\n',
           '@language = fi\n@name = Suomi\n@translators = Shipped\nUI_MENU_TITLE = Asetukset\n')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--cc')
    args = ap.parse_args()
    env = dict(os.environ)
    if MSYS_BIN.exists():
        env['PATH'] = str(MSYS_BIN) + os.pathsep + env.get('PATH', '')
    cc = args.cc or shutil.which('clang', path=env['PATH'])
    if not cc:
        print('ui_text_user_check: no clang')
        return 1
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        inc = tmp / 'inc'
        (inc / 'ship').mkdir(parents=True)
        (inc / 'ui_text_ids.inc').write_text(ui_text_ids.include_text(ui_text_ids.id_names()), encoding='utf-8')
        (inc / 'ship' / 'sv.txt').write_text(SHIPPED[0], encoding='utf-8')
        (inc / 'ship' / 'fi.txt').write_text(SHIPPED[1], encoding='utf-8')
        (inc / 'ui_text_shipped.inc').write_text(ui_text_ids.shipped_text(inc / 'ship'), encoding='utf-8')
        (tmp / 'harness.c').write_text(HARNESS, encoding='utf-8')
        rt = ROOT / 'runtime'
        exe = tmp / 'check.exe'
        srcs = [tmp / 'harness.c', rt / 'ui_text_user.c', rt / 'ui_text.c', *sorted(rt.glob('ui_text_langs*.c'))]
        subprocess.check_call([cc, '-std=gnu17', '-O1', '-Wall', '-Wextra', '-Werror', '-Wno-unused-parameter',
                               '-I', str(rt), '-I', str(inc), *map(str, srcs), '-o', str(exe)], env=env)
        run = tmp / 'run'
        run.mkdir()
        r = subprocess.run([str(exe), str(run).replace('\\', '/')], env=env, capture_output=True, text=True,
                           encoding='utf-8')
        print(r.stdout, end='')
        print(r.stderr, end='', file=sys.stderr)
        return r.returncode or tool_checks(tmp)


def tool_checks(tmp):
    """tools/lang_file.py reads the catalog as the game does: a template filled from every built-in language checks
    clean, and a bad placeholder, an unknown id and a missing @language are reported."""
    fails = 0
    for lang in lang_file.CATALOG:
        if lang == 'en':
            continue
        f = tmp / f'{lang}.txt'
        lang_file.main(['new', lang, '--from', lang, '-o', str(f)])
        r = lang_file.check(f)
        bad = r['problems'] + r['fatal'] + r['changed_english']
        ok = r['ok'] and not bad and r['strings'] > r['total'] // 2
        fails += not ok
        print(f"{'ok  ' if ok else 'FAIL'} lang_file: the {lang} template checks clean ({r['strings']} texts){bad[:3]}")
    f = tmp / 'bad.txt'
    f.write_text('@name = X\nUI_MENU_VERSION = %d\nUI_MENU_NOPE = y\n', encoding='utf-8')
    r = lang_file.check(f)
    ok = (not r['ok'] and any('placeholders' in p for p in r['problems']) and
          any('UI_MENU_NOPE' in p for p in r['problems']))
    fails += not ok
    print(f"{'ok  ' if ok else 'FAIL'} lang_file: a bad file is refused with its problems")
    print('lang_file: all passed' if not fails else 'lang_file: FAILED')
    return 1 if fails else 0


if __name__ == '__main__':
    sys.exit(main())
