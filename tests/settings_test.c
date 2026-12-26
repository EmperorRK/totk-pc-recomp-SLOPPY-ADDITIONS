// The settings (runtime/cfg*.c) on a made-up machine: totk.ini read, changed and saved, who wins over whom, old names, the
// handhelds and screens, and several threads at once. tests/settings_test.py builds and runs it in an empty folder.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "cfg_ini.h"
#include "cfg_own.h"
#include "fs.h"
#include "host.h"
#include "platform/platform.h"

const int rt_game_version = 143;
static int fails, checks;
static char logged[1 << 16];
static size_t logged_n;

#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("line %d: ", __LINE__); printf(__VA_ARGS__); puts(""); } } while (0)
static int same(const char *a, const char *b) { return a && b ? !strcmp(a, b) : a == b; }
#define IS(got, want) do { const char *g_ = (got), *w_ = (want); CHECK(same(g_, w_), "%s is %s, not %s", #got, g_ ? g_ : "NULL", w_ ? w_ : "NULL"); } while (0)

void rt_log(const char *fmt, ...) {
    va_list a;
    va_start(a, fmt);
    int n = vsnprintf(logged + logged_n, sizeof logged - logged_n, fmt, a);
    va_end(a);
    logged_n = logged_n + (size_t)n + 2 < sizeof logged ? logged_n + (size_t)n : 0;
    strcpy(logged + logged_n, "\n"), logged_n++;
}
__attribute__((noreturn)) void rt_fatal(const char *fmt, ...) {
    va_list a;
    va_start(a, fmt);
    vprintf(fmt, a);
    va_end(a);
    puts("");
    exit(3);
}

// ---- the machine: what tests/settings_test.py's renames lead here
static char bios[4][64];   // vendor, board vendor, product, board
static int screen_w, screen_h, shaped_prompts;
#ifdef _WIN32
#include <windows.h>
static LONG WINAPI bios_value(HKEY k, LPCSTR sub, LPCSTR name, DWORD flags, LPDWORD type, PVOID out, LPDWORD n) {
    static const char *const names[] = {"SystemManufacturer", "BaseBoardManufacturer", "SystemProductName", "BaseBoardProduct"};
    (void)k, (void)sub, (void)flags, (void)type;
    for (int i = 0; i < 4; i++)
        if (!strcmp(name, names[i]) && *bios[i]) return *n = (DWORD)strlen(bios[i]) + 1, strcpy(out, bios[i]), ERROR_SUCCESS;
    return ERROR_FILE_NOT_FOUND;
}
FARPROC test_proc(HMODULE m, const char *name) { return (void)m, (void)name, (FARPROC)(void *)bios_value; }
#else
FILE *test_open(const char *path, const char *mode) {
    static const char *const names[] = {"sys_vendor", "board_vendor", "product_name", "board_name"};
    for (int i = 0; i < 4; i++)
        if (!strcmp(strrchr(path, '/') + 1, names[i]) && *bios[i]) {
            FILE *f = tmpfile();
            fprintf(f, "%s\n", bios[i]), rewind(f);
            return f;
        }
    return (void)mode, NULL;
}
#endif
int test_screen(int *w, int *h) { return *w = screen_w, *h = screen_h, screen_w > 0; }
int test_exe(char *out, size_t cap) { return snprintf(out, cap, "%s", "./settings_test.exe") < (int)cap; }
int romfs_shaped_prompts_ready(const char *folder, unsigned w, unsigned h) { return (void)folder, (void)w, (void)h, shaped_prompts; }

static void write_ini(const char *text, size_t n) { CHECK(plat_file_write("t.ini", text, n), "cannot write t.ini"); }
static void load(const char *text) {
    write_ini(text, strlen(text));
    cfg_load("t.ini");
}
static void show(const char *what, const char *s, size_t n) {   // every byte visible, a line for each line
    printf("%s\n    ", what);
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '\r') printf("\\r");
        else if (c == '\n') printf("\\n");
        else if (c < 32 || c > 126) printf("\\x%02X", c);
        else putchar(c);
        if (i + 1 < n && (c == '\n' || (c == '\r' && s[i + 1] != '\n'))) printf("\n    ");
    }
    puts("");
}
static void saved_is(int line, const char *want, size_t n) {
    uint64_t got_n = 0;
    CHECK(cfg_save_to("t.ini") && cfg_last_save_ok(), "line %d: the save failed", line);
    char *got = (char *)plat_file_read("t.ini", &got_n);
    int right = got_n == n && (!n || !memcmp(got, want, n));
    CHECK(right, "line %d: a save wrote another file than it should", line);
    if (!right) show("  it is", got ? got : "", (size_t)got_n), show("  and should be", want, n);
    free(got);
}
#define SAVED(text) saved_is(__LINE__, text, sizeof(text) - 1)

// ---- reading
static void reading(void) {
    load("\xEF\xBB\xBF  fps60 = 0  \r\n; c\n# d\n[x]\n[open = 1\nGPU_name=\"My GPU 1\"\rTOTK_Locale\t=\tde\n"
         "lang =\nlog = \"\"\ntrace = a\nTrace = b=c\ntrace =\nno_such = 1\nno equals\n= 5\ncheat_mine = 1\nvolume = \"\"x\"\"");
    IS(cfg_get("TOTK_FPS60"), "0");
    IS(cfg_get("TOTK_GPU_NAME"), "My GPU 1");
    IS(cfg_get("TOTK_LOCALE"), "de");
    IS(cfg_get("TOTK_LANG"), NULL);
    IS(cfg_get("TOTK_TRACE"), "b=c");
    IS(cfg_get("TOTK_no_SUCH"), "1");
    IS(cfg_get("TOTK_VOLUME"), "\"x\"");
    CHECK(strstr(logged, "line 13: unknown key 'no_such'") && strstr(logged, "line 14: no '=' in 'no equals'"), "wrong lines: %s", logged);
    CHECK(!strstr(logged, "cheat_mine") && !strstr(logged, "open") && !strstr(logged, "line 1:"), "too much is reported: %s", logged);
    logged_n = 0, *logged = 0;
    static const char zero[] = "fog = 5\n\0junk\nvolume = 30\0 40\n";
    write_ini(zero, sizeof zero - 1);
    CHECK(cfg_load("t.ini") == 1, "cfg_load");
    IS(cfg_get("TOTK_VOLUME"), "30");
    CHECK(!strstr(logged, "no '='"), "text behind a 0 byte is reported: %s", logged);
    IS(cfg_get("TOTK_TRACE"), NULL);   // the last file's
    CHECK(cfg_load("none.ini") == 0 && !cfg_get("TOTK_FOG"), "a missing file has no settings");
}

// ---- saving
static void saving(void) {
    load("\xEF\xBB\xBF# mine\r\n[Frame Rate]\r\n  FPS60\t=1\t\r\n; keep\r\n\r\n[ input ]\r\n# motion = 1\r\n# rumble = 1\r\n"
         "rumble_curve = 0.6\r\n\r\n[files]\r\nromfs_mods = C:\\mods");
    unsigned v = cfg_version(), s = cfg_set_version();
    cfg_set("TOTK_FPS60", "0"), cfg_set("TOTK_MOTION", "0"), cfg_set("TOTK_RUMBLE_STRENGTH", "80"), cfg_set("TOTK_VOLUME", "40");
    cfg_set("TOTK_AB", "t"), cfg_set("TOTK_BG_MUTE", "0"), cfg_set("TOTK_CHEAT_MINE", "2");
    cfg_set("FPS60", "7"), cfg_set("TOTK_FPS60", NULL);
    CHECK(cfg_version() == v + 7 && cfg_set_version() == s + 7, "seven changes count as %u and %u", cfg_version() - v, cfg_set_version() - s);
#define AFTER "\xEF\xBB\xBF# mine\r\n[Frame Rate]\r\n  FPS60 = 0\r\n; keep\r\n\r\n[ input ]\r\n# motion = 1\r\nmotion = 0\r\n# rumble = 1\r\n" \
         "rumble_curve = 0.6\r\nrumble_strength = 80\r\n\r\n[files]\r\nromfs_mods = C:\\mods\r\n\r\n[audio]\r\nvolume = 40\r\nbg_mute = 0\r\n" \
         "ab = t\r\n\r\n[cheats]\r\ncheat_mine = 2\r\n"
    SAVED(AFTER);
    write_ini("other", 5);
    SAVED("other");   // nothing changed since, so nothing is written
    cfg_set("TOTK_VOLUME", "40");
    SAVED("other");   // nor when it is the same value

    // line ends: each line's own, new ones like the first
    load("volume = 10\r# keep\r[input]\rmotion = 1\r# rumble_strength = 50\r");
    cfg_set("TOTK_VOLUME", "25"), cfg_set("TOTK_RUMBLE_STRENGTH", "60");
    SAVED("volume = 25\r# keep\r[input]\rmotion = 1\r# rumble_strength = 50\rrumble_strength = 60\r");
    static const char *const volume[] = {"VOLUME"}, *const other[] = {"totk_Volume", "Trace"};
    load("\xEF\xBB\xBFvolume = 10\r\n[input]\nmotion = 1\rTOTK_volume = 20\n# keep\r\ntrace = b");
    IS(cfg_get("TOTK_VOLUME"), "20");
    v = cfg_version();
    CHECK(cfg_reset(volume, 1) == 1 && cfg_reset(volume, 1) == 0 && cfg_version() == v + 1, "one reset counts once");
    cfg_set("TOTK_MOTION", "0");
    IS(cfg_get("TOTK_VOLUME"), NULL);
    SAVED("\xEF\xBB\xBF[input]\nmotion = 0\r# keep\r\ntrace = b");
    CHECK(cfg_reset(other, 2) == 1, "names in any case, with and without the prefix");
    SAVED("\xEF\xBB\xBF[input]\nmotion = 0\r# keep\r\n");

    // the last of several lines takes the value; the section's last example wins; other sections' examples do not count
    load("volume = 1\nvolume = 2\n[files]\n# fog = 9\n[display]\n# fog = 1\n#fog=2\n## fog = 3\n\n\n[audio]\n[display]\n; x\n\n");
    cfg_set("TOTK_VOLUME", "3"), cfg_set("TOTK_FOG", "50"), cfg_set("TOTK_FOV", "90");
    SAVED("volume = 1\nvolume = 3\n[files]\n# fog = 9\n[display]\n# fog = 1\n#fog=2\nfog = 50\n## fog = 3\n\n\n[audio]\n[display]\n; x\nfov = 90\n\n");
    cfg_set("TOTK_VOLUME", "4"), cfg_reset(volume, 1), cfg_set("TOTK_VOLUME", "5"), cfg_reset(volume, 1);
    SAVED("[files]\n# fog = 9\n[display]\n# fog = 1\n#fog=2\nfog = 50\n## fog = 3\n\n\n[audio]\n[display]\n; x\nfov = 90\n\n");
    load("volume =\ntrace = 1\n");
    CHECK(cfg_reset(volume, 1) == 0, "it had no value");
    SAVED("trace = 1\n");

    // values that need care: what is set is what the next start reads
    static const char *const texts[] = {" a ", "a ", "\ta", "\"q\"", "\"", "", "a = b", "# no comment", "[x]", "\xC3\xA9"};
    for (size_t i = 0; i < sizeof texts / sizeof *texts; i++) {
        load("coop_mic = one\ncoop_mic = two\n");
        cfg_set("TOTK_COOP_MIC", texts[i]);
        CHECK(cfg_save_to("t.ini") && cfg_load("t.ini"), "save and load");
        IS(cfg_get("TOTK_COOP_MIC"), *texts[i] ? texts[i] : NULL);
    }
    load("coop_mic = one\n");
    cfg_set("TOTK_COOP_MIC", "a\r\nfog = 7");
    SAVED("coop_mic = a  fog = 7\n");

    // failures: nothing is lost, and the next save tries again
    load("volume = 1\n");
    cfg_set("TOTK_VOLUME", "2");
    CHECK(!cfg_save_to("no-such-folder/t.ini") && !cfg_last_save_ok(), "a save to nowhere fails");
    CHECK(plat_file_set_readonly("t.ini", 1) && !cfg_save_to("t.ini") && !cfg_last_save_ok(), "a save to a read-only file fails");
    IS(cfg_get("TOTK_VOLUME"), "2");
    plat_file_set_readonly("t.ini", 0);
    SAVED("volume = 2\n");
    plat_file_delete("t.ini");
    cfg_set("TOTK_VOLUME", "3");
    SAVED("[audio]\nvolume = 3\n");
}

// Every setting reset, as the menu does it: all can be set again and reach the file.
static void reset_all(void) {
    const char **keys = malloc(sizeof *keys * (size_t)cfg_row_count);
    char name[96];
    int missing = 0;
    load("fog = 5\n");
    for (int i = 0; i < cfg_row_count; i++) keys[i] = cfg_meta_at(i)->key;
    CHECK(cfg_reset(keys, cfg_row_count) == 1, "one had a value");
    for (int i = 0; i < cfg_row_count; i++) snprintf(name, sizeof name, "TOTK_%s", keys[i]), cfg_set(name, "1");
    CHECK(cfg_save_to("t.ini") && cfg_load("t.ini"), "save and load");
    for (int i = 0; i < cfg_row_count; i++) {
        snprintf(name, sizeof name, "TOTK_%s", keys[i]);
        missing += !cfg_stored_is_set(name);
    }
    // the three speeds that were cheats are read as their new names, which have a line of their own here
    CHECK(missing == (cfg_meta("CHEAT_CLIMB_SPEED") != 0) + (cfg_meta("CHEAT_SWIM_SPEED") != 0) + (cfg_meta("CHEAT_GLIDER") != 0), "%d settings are lost", missing);
    free(keys);
}

// ---- made-up files whose lines the test knows, so what a save must make of them follows without reading them
enum { KEYS = 6 };
static const char *const key_names[KEYS] = {"fog", "fov", "volume", "motion", "ab", "bg_mute"};
static const char *const key_sections[KEYS] = {"display", "display", "audio", "input", NULL, "audio"};
typedef struct { int what, key, section; char text[64]; const char *end; } Made;   // what: 0 other, 1 setting, 2 example, 3 section, 4 blank
static unsigned dice_state = 1;
static int dice(int n) { return (int)((dice_state = dice_state * 1103515245u + 12345u) >> 16 & 0x7FFF) % n; }

static void random_files(void) {
    static const char *const sections[] = {"display", "audio", "input", "elsewhere"}, *const ends[] = {"\n", "\r\n", "\r"};
    static char file[1 << 16], want[1 << 16];
    for (int round = 0; round < 300; round++) {
        Made m[40];
        int n = dice(40), one_end = dice(4), mark = dice(4) == 0, action[KEYS], order[KEYS], placed[KEYS] = {0};
        size_t at = 0;
        if (mark) at += (size_t)sprintf(file, "\xEF\xBB\xBF");
        for (int i = 0; i < n; i++) {
            Made *l = &m[i];
            int d = dice(10);
            *l = (Made){d < 4 ? 1 : d < 6 ? 2 : d < 8 ? 3 : d < 9 ? 4 : 0, dice(KEYS), dice(4), "", ends[one_end < 3 ? one_end : dice(3)]};
            const char *in = dice(3) ? "" : " \t";
            if (l->what == 1) snprintf(l->text, sizeof l->text, "%s%s%s = %d", in, dice(4) ? "" : "TOTK_", key_names[l->key], dice(100));
            if (l->what == 2) snprintf(l->text, sizeof l->text, "%s%c %s=%d", in, dice(2) ? '#' : ';', key_names[l->key], dice(100));
            if (l->what == 3) snprintf(l->text, sizeof l->text, "%s[%s]", in, sections[l->section]);
            if (l->what == 4) snprintf(l->text, sizeof l->text, "%s", in);
            if (l->what == 0) snprintf(l->text, sizeof l->text, "%s", dice(2) ? "# words" : "words");
            if (i == n - 1 && dice(2) && (*l->text || !i)) l->end = "";
            // a lone CR before a line that is empty and ends in LF would be one line end
            if (i && !*l->text && *l->end == '\n' && !strcmp(m[i - 1].end, "\r")) strcpy(l->text, "#"), l->what = 0;
            at += (size_t)sprintf(file + at, "%s%s", l->text, l->end);
        }
        const char *eol = n && *m[0].end ? m[0].end : "\n";
        write_ini(file, at);
        cfg_load("t.ini");
        for (int k = 0; k < KEYS; k++) order[k] = k;
        for (int k = KEYS - 1; k > 0; k--) { int j = dice(k + 1), t = order[k]; order[k] = order[j], order[j] = t; }
        // Settings that the file has a value for come first when they are saved, in the file's order: change them in that order too.
        int first[KEYS], nf = 0;
        for (int i = 0; i < n; i++)
            if (m[i].what == 1) { int have = 0; for (int j = 0; j < nf; j++) have |= first[j] == m[i].key; if (!have) first[nf++] = m[i].key; }
        for (int k = 0; k < KEYS; k++) { int have = 0; for (int j = 0; j < nf; j++) have |= first[j] == order[k]; if (!have) first[nf++] = order[k]; }
        for (int j = 0; j < KEYS; j++) {
            int k = first[j];
            char name[32];
            snprintf(name, sizeof name, "TOTK_%s", key_names[k]);
            action[k] = dice(3);   // 0 leave, 1 set, 2 reset
            if (action[k] == 1) cfg_set(name, "new");
            if (action[k] == 2) cfg_reset(&key_names[k], 1);
        }
        // what must come of it
        int behind[KEYS];   // the line a new one goes behind, -1: a section of its own at the end, -2: it has a line
        for (int k = 0; k < KEYS; k++) {
            int in = 0, tail = -1, shown = -1, own = -1;
            for (int i = 0; i < n; i++) {
                if (m[i].what == 3) in = key_sections[k] && !strcmp(sections[m[i].section], key_sections[k]);
                if (m[i].what == 1 && m[i].key == k) own = i;
                if (in && m[i].what != 4) tail = i;
                if (in && m[i].what == 2 && m[i].key == k) shown = i;
            }
            behind[k] = own >= 0 ? -2 : shown >= 0 ? shown : tail;
        }
        size_t w = mark ? (size_t)sprintf(want, "\xEF\xBB\xBF") : 0;
#define ADD(...) (w += (size_t)sprintf(want + w, __VA_ARGS__))
#define CLOSE() do { if (w && want[w - 1] != '\n' && want[w - 1] != '\r') ADD("%s", eol); } while (0)
        for (int i = 0; i < n; i++) {
            int k = m[i].key, last = m[i].what == 1;
            for (int j = i + 1; j < n; j++) last &= !(m[j].what == 1 && m[j].key == k);
            if (m[i].what != 1 || !action[k] || (action[k] == 1 && !last)) ADD("%s%s", m[i].text, m[i].end);
            else if (action[k] == 1) ADD("%.*s = new%s", (int)(strchr(m[i].text, '=') - 1 - m[i].text), m[i].text, m[i].end);
            for (int j = 0; j < KEYS; j++)
                if (action[first[j]] == 1 && behind[first[j]] == i) { CLOSE(); ADD("%s = new%s", key_names[first[j]], eol); }
        }
        for (int j = 0; j < KEYS; j++) {
            int k = first[j];
            const char *sec = key_sections[k];
            if (action[k] != 1 || behind[k] != -1 || placed[k]) continue;
            CLOSE();
            if (sec) ADD("%s[%s]%s", w ? eol : "", sec, eol);
            for (int q = j; q < KEYS; q++)
                if (first[q] == k || (sec && action[first[q]] == 1 && behind[first[q]] == -1 && key_sections[first[q]] && !strcmp(key_sections[first[q]], sec)))
                    ADD("%s = new%s", key_names[first[q]], eol), placed[first[q]] = 1;
        }
        want[w] = 0;
        int before = fails;
        saved_is(round, want, w);
        if (fails != before) { show("  made from", file, at); return; }
    }
}

// ---- who wins
static void order(void) {
    load("fog = 5\nvolume = x\nstick_sens = 2x\ndraw_memo = 0\ntotk_drawrest = 1\nrec_copy =\n");
    IS(cfg_get("TOTK_FOG"), "5");
    plat_setenv("TOTK_FOG", "7");
    IS(cfg_get("TOTK_FOG"), "7");
    cfg_set("TOTK_FOG", "9");
    static const char *const fog[] = {"FOG"};
    CHECK(cfg_from_env("TOTK_FOG") && cfg_int("TOTK_FOG") == 7 && cfg_reset(fog, 1) == 0, "the environment wins and holds off a reset");
    plat_setenv("TOTK_FOG", NULL);
    const char *held = cfg_get("TOTK_FOG");
    cfg_set("TOTK_FOG", "10");
    IS(held, "9");
    CHECK(!cfg_from_env("TOTK_FOG") && cfg_int("TOTK_FOG") == 10 && cfg_is_set("TOTK_FOG") && !cfg_is_set("TOTK_FOV"), "set and not set");
    IS(cfg_get("TOTK_FOV"), NULL);
    IS(cfg_value("TOTK_FOV"), "100");
    cfg_set("TOTK_FOV", "");
    IS(cfg_value("TOTK_FOV"), "100");
    plat_setenv("SOME_NAME", "s");
    IS(cfg_get("SOME_NAME"), "s");
    CHECK(cfg_int("TOTK_VOLUME") == 100 && cfg_double("TOTK_STICK_SENS") == 1, "text that is no number gives the default");
    // a group's part takes the group's value; unset, the group's default
    IS(cfg_get("TOTK_DRAWREST"), "0");
    IS(cfg_get("TOTK_ENDHAND"), cfg_meta("REC_COPY")->def);
    IS(cfg_get("TOTK_REC_COPY"), cfg_meta("REC_COPY")->def);
    plat_setenv("TOTK_DRAWREST", "5");
    IS(cfg_get("TOTK_DRAWREST"), "0");
    plat_setenv("TOTK_DRAWREST", NULL);

    static const struct { const char *text; int i; double d; } numbers[] = {
        {"2147483647", 2147483647, 2147483647}, {"-2147483648", -2147483647 - 1, -2147483648.0}, {"2147483648", 100, 2147483648.0},
        {"99999999999999999999", 100, 1e20}, {"-99999999999999999999", 100, -1e20}, {"1.5", 100, 1.5}, {" 17", 17, 17}, {"17 ", 100, 100}, {"+", 100, 100},
        {"", 100, 100}, {"nan", 100, 100}, {"-inf", 100, 100}, {"1e999", 100, 100}, {"-2.5e-1", 100, -.25}, {"1e-9999", 100, 0}, {".5", 100, .5}};
    for (size_t k = 0; k < sizeof numbers / sizeof *numbers; k++) {
        cfg_set("TOTK_FOG", numbers[k].text);
        CHECK(cfg_int("TOTK_FOG") == numbers[k].i && cfg_double("TOTK_FOG") == numbers[k].d, "'%s' is %d and %g", numbers[k].text, cfg_int("TOTK_FOG"), cfg_double("TOTK_FOG"));
    }
    cfg_set("TOTK_FXAA", "0");
    CHECK(!cfg_bool("TOTK_FXAA"), "0 is off");
    cfg_set("TOTK_FXAA", "off");
    CHECK(cfg_bool("TOTK_FXAA"), "all else is on");

    // Inventory+
    load("inventory_plus = 0\narmor_sets = 1\n");
    IS(cfg_value("TOTK_ARMOR_SETS"), "0");
    IS(cfg_get("TOTK_ARMOR_SETS"), "1");
    CHECK(cfg_inventory_member("TOTK_ARMOR_SETS") && !cfg_inventory_member("TOTK_FOG"), "which are Inventory+'s");
    cfg_set("TOTK_INVENTORY_PLUS", "1");
    IS(cfg_value("TOTK_ARMOR_SETS"), "1");

    load("scene_upscaler = fsr4\ndlaa = 1\n");
    IS(cfg_scene_upscaler(), "fsr4");
    load("dlaa = 1\n");
    IS(cfg_scene_upscaler(), "dlss");
    load("scene_upscaler = junk\ndlaa = 1\n");
    IS(cfg_scene_upscaler(), "off");
    load("");
    IS(cfg_scene_upscaler(), "off");
    plat_setenv("TOTK_COOP", "host:1");
    IS(cfg_get("TOTK_COOP"), RT_ONLINE ? "host:1" : NULL);
    plat_setenv("TOTK_COOP", NULL);
}

// ---- look presets and the effects bypass
static void covers(void) {
    load("fog = 50\nvolume = 20\n");
    const CfgMeta *fog = cfg_meta("totk_fog"), *curve = cfg_meta("COLOR_CURVE");
    unsigned v = cfg_version(), s = cfg_set_version();
    CHECK(cfg_overlay_set(fog, "12.6", 1) == 1 && cfg_overlay_set(fog, "12.6", 1) == 0 && !cfg_overlay_set(cfg_meta("VOLUME"), "1", 0), "what counts as a change");
    CHECK(cfg_version() == v, "readers hear of it at the commit");
    cfg_overlay_commit();
    CHECK(cfg_version() == v + 1 && cfg_set_version() == s, "a commit is no change of the player's");
    CHECK(cfg_overlaid("TOTK_FOG") && cfg_int("TOTK_FOG") == 13 && cfg_double("TOTK_FOG") == 12.6 && cfg_stored_int("TOTK_FOG") == 50, "a fade's step");
    IS(cfg_get("TOTK_FOG"), "50");
    const char *kept = NULL;
    for (int round = 0; round < 40; round++) {   // each value again is the same text for good
        char text[8];
        snprintf(text, sizeof text, "v%d", round % 2);
        cfg_overlay_set(curve, text, 0);
        if (round == 0) kept = cfg_value("TOTK_COLOR_CURVE");
        else if (round % 2 == 0) CHECK(cfg_value("TOTK_COLOR_CURVE") == kept, "a value kept twice");
        IS(kept, "v0");
    }
    const char *steps[31];
    for (int i = 0; i < 31; i++) {   // a number stays readable for 32 steps
        char text[16];
        snprintf(text, sizeof text, "%d", 100 + i);
        cfg_overlay_set(fog, text, 1), steps[i] = cfg_value("TOTK_FOG");
    }
    for (int i = 0; i < 31; i++) CHECK(atoi(steps[i]) == 100 + i, "step %d reads %s", i, steps[i]);
    cfg_overlay_set(fog, "a text that is longer than a number", 1);
    const char *lengthy = cfg_value("TOTK_FOG");
    cfg_overlay_set(fog, "5", 1), cfg_overlay_set(fog, "6", 1);
    IS(lengthy, "a text that is longer than a number");
    cfg_overlay_set(fog, fog->def, 0);
    CHECK(!cfg_is_set("TOTK_FOG") && cfg_stored_is_set("TOTK_FOG"), "a preset that has it at its default does not set it");
    cfg_overlay_set(fog, "7", 0);
    CHECK(cfg_is_set("TOTK_FOG"), "a preset sets it");

    cfg_effects_bypass_set(1);
    CHECK(cfg_effects_bypass() && cfg_int("TOTK_FOG") == 100 && cfg_own_int("TOTK_FOG") == 7 && cfg_int("TOTK_VOLUME") == 20, "the bypass is over the preset, for effects alone");
    cfg_effects_bypass_set(0);
    CHECK(cfg_int("TOTK_FOG") == 7, "the bypass is gone");
    plat_setenv("TOTK_FOG", "3");
    cfg_overlay_set(fog, "8", 0);
    CHECK(!cfg_overlaid("TOTK_FOG") && cfg_int("TOTK_FOG") == 3, "the environment wins over a preset");
    plat_setenv("TOTK_FOG", NULL);
    cfg_overlay_set(curve, NULL, 0);
    CHECK(!cfg_overlaid("TOTK_COLOR_CURVE"), "a preset taken away");
    IS(cfg_get("TOTK_FOG"), "50");
    SAVED("fog = 50\nvolume = 20\n");
}

// ---- old names
static void old_names(void) {
    load("[input]\r\npad_layout = Xbox_Prompts\r\n");
    IS(cfg_get("TOTK_PROMPTS"), "xbox");
    SAVED("[input]\r\npad_layout = nintendo\r\nprompts = xbox\r\n");
    load("pad_layout = xbox_prompts\nprompts = pc\n");
    SAVED("pad_layout = nintendo\nprompts = pc\n");
    load("[cheats]\ncheat_climb_speed = 1\ncheat_swim_speed = 1\ncheat_glider = 1.5\n");
    IS(cfg_get("TOTK_CHEAT_GLIDER"), NULL);
    SAVED("[cheats]\nspeed_climb = 2.5\nspeed_swim = 3\nspeed_glider = 4.3\n");
    load("[cheats]\ncheat_climb_speed = 0\ncheat_glider = 3\nspeed_glider = 0.5\ncheat_swim_speed = x\n");
    SAVED("[cheats]\nspeed_glider = 0.5\n");
    load("cheat_glider = 9\n");
    IS(cfg_get("TOTK_SPEED_GLIDER"), "10.0");
}

static void listed(const char *key, const char *value, int env, void *to) {
    char *out = to;
    sprintf(out + strlen(out), "%s=%s%s ", key, value, env ? "!" : "");
}

static void table(void) {
    char text[4096] = "";
    load("volume = 1\nno_such = 2\nfog = 3\n");
    plat_setenv("TOTK_XLATE", "x"), plat_setenv("TOTK_AB", "a"), plat_setenv("TOTK_FOG", "f"), plat_setenv("TOTK_UNHEARD_OF", "u");
    cfg_each_active(listed, text);
    IS(text, "VOLUME=1 NO_SUCH=2 FOG=3 AB=a! DEVICE_PROFILE=auto! FOG=f! XLATE=x! ");
    plat_setenv("TOTK_XLATE", NULL), plat_setenv("TOTK_AB", NULL), plat_setenv("TOTK_FOG", NULL), plat_setenv("TOTK_UNHEARD_OF", NULL);
    CHECK(cfg_meta("totk_Vk_Present") == cfg_meta("VK_PRESENT") && cfg_meta("FOG")->live & CFG_LOOK && !cfg_meta("XLATE") && !cfg_meta("NO_SUCH"), "finding rows");
    for (int i = 0; i < cfg_row_count; i++) CHECK(cfg_meta(cfg_meta_at(i)->key) == cfg_meta_at(i), "%s", cfg_meta_at(i)->key);
    CHECK(!cfg_meta_at(-1) && !cfg_meta_at(cfg_row_count), "the table's ends");
}

// ---- machines. The profile is found once in a run, so each of these is a run of its own: settings_test <scene>
typedef struct { const char *scene, *bios[4], *ini; int w, h, prompts; const char *profile, *output, *fps; unsigned size; const char *label; } Machine;
static const Machine machines[] = {
    {"ally", {"ASUS", "", "ROG Ally RC71L", ""}, "", 1920, 1080, 1, "ally", "1920x1080", "60", 0, "ASUS ROG Ally"},
    {"claw8", {"MSI", "", "Claw 8 AI+", ""}, "", 0, 0, 1, "claw", "1920x1200", "45", 0, "MSI Claw 8"},
    {"claw", {"MSI", "", "CLAW A1M", ""}, "", 0, 0, 1, "claw", "1920x1080", "45", 0, "MSI Claw"},
    {"deck", {"Valve", "", "Jupiter", ""}, "output_res = 1920x1080\n", 1280, 800, 1, "deck", "1920x1080", "40", 0, "Steam Deck"},
    {"valve", {"Valve", "", "Index", ""}, "", 0, 0, 1, "desktop", NULL, NULL, 0, "Entry desktop"},
    {"go", {"", "", "", "83E1"}, "", 0, 0, 1, "legion_go", "1920x1200", "60", 0, "Lenovo Legion Go"},
    {"asked", {"Dell", "", "XPS", ""}, "device_profile = Deck\n", 3440, 1440, 1, "deck", "1280x800", "40", 0, "Entry desktop"},
    {"claws", {"MSI", "", "Claw 8 AI+", ""}, "device_profile = claw\n", 0, 0, 1, "claw", "1920x1080", "45", 0, "MSI Claw 8"},
    {"refused", {"ASUS", "", "ROG Ally", ""}, "device_profile = desktop\n", 0, 0, 1, "desktop", NULL, NULL, 0, "ASUS ROG Ally"},
    {"wide", {"", "", "", ""}, "", 3440, 1440, 1, "desktop", "2560x1080", NULL, 2560, "Entry desktop"},
    {"wide2", {"", "", "", ""}, "prompts = xbox\n", 3440, 1440, 0, "desktop", NULL, NULL, 2560, "Entry desktop"},
    {"wide3", {"", "", "", ""}, "output_res = 1x1\n", 3440, 1440, 1, "desktop", "1x1", NULL, 0, "Entry desktop"},
    {"small", {"", "", "", ""}, "", 1280, 800, 1, "desktop", "1280x800", NULL, 1280, "Entry desktop"},
    {"tall", {"", "", "", ""}, "", 2560, 1600, 1, "desktop", "1920x1200", NULL, 1920, "Entry desktop"},
    {"usual", {"", "", "", ""}, "", 2560, 1440, 1, "desktop", NULL, NULL, 0, "Entry desktop"},
    {"odd", {"", "", "", ""}, "", 2000, 1080, 1, "desktop", NULL, NULL, 0, "Entry desktop"},
};

static void machine(const Machine *m) {
    unsigned size[2] = {0, 0};
    char label[64];
    for (int i = 0; i < 4; i++) strcpy(bios[i], m->bios[i]);
    screen_w = m->w, screen_h = m->h, shaped_prompts = m->prompts;
    CHECK(plat_file_write("totk.ini", m->ini, strlen(m->ini)), "cannot write totk.ini");
    cfg_init();
    IS(cfg_device_profile(), m->profile);
    IS(cfg_get("TOTK_OUTPUT_RES"), m->output);
    IS(cfg_get("TOTK_FPS_LIMIT"), m->fps);
    CHECK(cfg_screen_size(size) == (m->size != 0) && size[0] == m->size, "%s: the screen's size is %u", m->scene, size[0]);
    CHECK(!cfg_is_set("TOTK_FPS_LIMIT"), "a machine's default is no setting of the player's");
    CHECK(cfg_recommended_preset(NULL, 0, 0, label, sizeof label, 0) == 1, "the label alone");
    IS(label, m->label);
}

static void recommended(void) {
    static const struct { const char *card; int w, h; const char *label, *set; } pcs[] = {
        {"NVIDIA GeForce RTX 5070 Ti", 3840, 2160, "High-end desktop", "3840x2160 100 16 1024 2 dlss quality"},
        {"NVIDIA GeForce RTX 5070", 3840, 2160, "Mid-range desktop", "2560x1440 100 16 1024 1 dlss quality"},
        {"NVIDIA GeForce RTX 4090", 1440, 2560, "High-end desktop", "2560x1440 100 16 1024 2 dlss dlaa"},
#ifdef _WIN32
        {"AMD Radeon RX 9070 XT", 0, 0, "High-end desktop", "3840x2160 100 16 1024 2 fsr4 quality"},
#endif
        {"AMD Radeon RX 7900 XTX", 1920, 1080, "High-end desktop", "1920x1080 100 16 1024 2 fsr3 dlaa"},
        {"Intel(R) Arc(TM) A770", 2560, 1080, "Entry desktop", NULL},
        {"NVIDIA GeForce RTX 3050", 2560, 1440, "Entry desktop", "1920x1080 game 8 game 1 fsr3 quality"},
        {NULL, 1280, 720, "Entry desktop", "1920x1080 game 8 game 1 fsr3 quality"},
    };
    static const char *const keys[] = {"OUTPUT_RES", "RENDER_SCALE", "ANISO", "SHADOW_RES", "SHADOW_SCALE", "SCENE_UPSCALER", "DLSS"};
    char label[64], text[1024], got[256], name[64];
    memset(bios, 0, sizeof bios);
    for (size_t i = 0; i < sizeof pcs / sizeof *pcs; i++) {
        load("");
        CHECK(cfg_recommended_preset(pcs[i].card, pcs[i].w, pcs[i].h, label, sizeof label, 1), "not saved");
        IS(label, pcs[i].label);
        *got = 0;
        for (size_t k = 0; k < sizeof keys / sizeof *keys; k++) {
            snprintf(name, sizeof name, "TOTK_%s", keys[k]);
            sprintf(got + strlen(got), "%s%s", k ? " " : "", cfg_get(name));
        }
        if (pcs[i].set) IS(got, pcs[i].set);
        CHECK(cfg_recommended_preview(pcs[i].card, pcs[i].w, pcs[i].h, text, sizeof text) && !*text, "nothing is left to change: %s", text);
    }
    load("fps_limit = 30\noutput_res = 1920x1080\n");
    CHECK(cfg_recommended_preview("x", 0, 0, text, sizeof text), "preview");
    IS(text, "device_profile = desktop (auto)\nfps_limit = 60 (30)\naniso = 8 (game)\nscene_upscaler = fsr3 (off)\ndlss = quality (dlaa)");
    memset(text, 'z', sizeof text);
    CHECK(cfg_recommended_preview("x", 0, 0, text, 20) && strlen(text) == 19 && text[20] == 'z' && text[60] == 'z', "a small room is overrun");
    IS(cfg_get("TOTK_FPS_LIMIT"), "30");
    plat_file_delete("totk.ini");
}

static void shapes(void) {
    static const unsigned c[][4] = {{5120, 2160, 2560, 1080}, {3440, 1440, 3440, 1440}, {1920, 800, 3840, 1600}, {2560, 1600, 1280, 800}, {3000, 2000, 1920, 1280},
        {5120, 1440, 3840, 1080}, {1024, 768, 1440, 1080}, {3120, 1440, 2340, 1080}, {2560, 1200, 2560, 1200}, {1920, 1080, 0, 0}, {1280, 1024, 0, 0},
        {1080, 1920, 0, 0}, {7680, 1440, 0, 0}, {0, 5, 0, 0}, {1366, 768, 0, 0}};
    for (size_t i = 0; i < sizeof c / sizeof *c; i++) {
        unsigned o[2] = {0, 0};
        CHECK(cfg_shape_size(c[i][0], c[i][1], o) == (c[i][2] != 0) && o[0] == c[i][2] && o[1] == c[i][3], "%ux%u takes %ux%u", c[i][0], c[i][1], o[0], o[1]);
    }
}

// ---- threads: some read, some change, one saves; nobody waits for a reader and every text stays whole
static int threads_bad;
static void worker(void *arg) {
    int id = (int)(intptr_t)arg;
    char name[96], text[32];
    for (int i = 0; i < 6000; i++) {
        const CfgMeta *m = cfg_meta_at((i * 31 + id * 7) % 200);
        snprintf(name, sizeof name, "TOTK_%s", m->key);
        const char *v = cfg_value(name), *g = cfg_get(name);
        if (strlen(v) > 40 || (g && *g && strcmp(g, "number") && g[0] == 'n' && strncmp(g, "number ", 7))) __atomic_fetch_add(&threads_bad, 1, __ATOMIC_RELAXED);
        snprintf(text, sizeof text, "number %d", i);
        if (id < 2 && i % 5 == 0) cfg_set(name, text);
        if (id == 2 && i % 5 == 0) cfg_reset(&m->key, 1);
        if (id == 3 && i % 5 == 0) snprintf(name, sizeof name, "TOTK_MADE_%d", i), cfg_set(name, text);
        if (id == 4 && i % 600 == 0) cfg_save_to("threads.ini");
    }
}

static void threads(void) {
    PlatThread *t[7];
    static char before[1 << 18], after[1 << 18];
    load("fog = 1\n");
    for (int i = 0; i < 7; i++) t[i] = plat_thread_new(worker, (void *)(intptr_t)i, "settings");
    for (int i = 0; i < 7; i++) plat_thread_join(t[i]);
    CHECK(!threads_bad, "%d torn texts", threads_bad);
    IS(cfg_get("TOTK_MADE_5995"), "number 5995");
    int made = 0;
    for (int i = 0; i < 6000; i += 5) {
        char name[32];
        snprintf(name, sizeof name, "TOTK_MADE_%d", i);
        made += cfg_get(name) != NULL;
    }
    CHECK(made == 1200, "%d of 1200 new names are there", made);
    CHECK(cfg_save_to("threads.ini"), "save");
    for (int i = 0; i < cfg_row_count; i++) {
        char name[96];
        snprintf(name, sizeof name, "TOTK_%s", cfg_meta_at(i)->key);
        const char *v = cfg_get(name);
        if (v && !strncmp(v, "number", 6)) sprintf(before + strlen(before), "%s=%s\n", name, v);
    }
    CHECK(cfg_load("threads.ini"), "load");
    for (int i = 0; i < cfg_row_count; i++) {
        char name[96];
        snprintf(name, sizeof name, "TOTK_%s", cfg_meta_at(i)->key);
        const char *v = cfg_get(name);
        if (v && !strncmp(v, "number", 6)) sprintf(after + strlen(after), "%s=%s\n", name, v);
    }
    CHECK(*before && !strcmp(before, after), "what the threads left is not what the file has");
}

int main(int argc, char **argv) {
    const char *scene = argc > 1 ? argv[1] : "";
    if (!*scene) {
        plat_setenv("TOTK_DEVICE_PROFILE", "auto");
        reading(), saving(), reset_all(), random_files(), order(), covers(), old_names(), table(), shapes(), threads();
        plat_setenv("TOTK_DEVICE_PROFILE", NULL);
        recommended();
    }
    for (size_t i = 0; i < sizeof machines / sizeof *machines; i++) {
        if (!strcmp(scene, "scenes")) puts(machines[i].scene);
        if (!strcmp(scene, machines[i].scene)) machine(&machines[i]);
    }
    if (strcmp(scene, "scenes")) printf("settings_test %s: %d checks, %d failures\n", scene, checks, fails);
    return fails != 0;
}
