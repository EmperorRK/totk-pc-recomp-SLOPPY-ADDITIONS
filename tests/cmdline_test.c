// The command line: every mode starts its own function, nonsense starts nothing, and the game's folders are found as they
// have to be. cmdline <what> runs one.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cfg.h"
#include "cmdline.h"
#include "crash.h"
#include "platform/platform.h"
#include "selftest.h"
#define WANT(...) do { if (!(__VA_ARGS__)) printf("line %d: %s\n", __LINE__, #__VA_ARGS__), exit(1); } while (0)

#define PROBES(X) X(probe_cfg) X(probe_dpi) X(probe_mods) X(probe_discord) X(probe_playtime) X(probe_gfx_abi) X(probe_astc) X(probe_vkdevice) X(probe_loader) X(probe_kernel) \
    X(probe_ipc) X(probe_services) X(probe_fs) X(probe_draw_distance) X(probe_nvn) X(probe_nvn_tex) X(probe_window) X(probe_shader) X(probe_vkmem) X(probe_vkexec) X(probe_movie) \
    X(selftest) X(vk_pipeline_prepare_shaders) X(vk_pipeline_warm_shaders)
static const char *ran;
#define FAKE(f) int f(void) { return ran = #f, 7; }
PROBES(FAKE)
static int crash_kind = -1;
int probe_crash(int kind) { return crash_kind = kind, ran = "crash", 7; }

static RtConfig c;
static const Mode *read_line(const char *line) {        // words with one space between; "" is not one
    static char words[400], *argv[20];
    int n = 0;
    argv[n++] = "totk.exe";
    strcpy(words, line);
    for (char *p = strtok(words, " "); p; p = strtok(NULL, " ")) argv[n++] = p;
    c = (RtConfig){.exefs = "E", .romfs = "R", .profile = "P"};
    return cmdline_read(n, argv, &c);
}

static void modes(void) {
    static const struct { const char *arg, *fn; } own_name[] = {{"--selftest", "selftest"}, {"--prepare-shaders", "vk_pipeline_prepare_shaders"}, {"--warm-shaders", "vk_pipeline_warm_shaders"}};
    int n = 0;
#define EACH(f) { \
        char arg[60] = "--" #f; \
        for (char *p = arg; *p; p++) if (*p == '_') *p = '-'; \
        for (int i = 0; i < 3; i++) if (!strcmp(own_name[i].fn, #f)) strcpy(arg, own_name[i].arg); \
        const Mode *m = read_line(arg); \
        ran = NULL, n++; \
        WANT(m && m->kind == MODE_PROBE && !strcmp(m->name, arg) && *m->does && m->run() == 7 && !strcmp(ran, #f)); \
    }
    PROBES(EACH)
    WANT(n == 24);
    static const char *const crashes[] = {"--probe-crash-call", "--probe-crash-null", "--probe-crash-host", "--probe-crash-race"};
    for (int i = 0; i < 4; i++) WANT(read_line(crashes[i])->run() == 7 && crash_kind == i);
    WANT(CRASH_IN_LIBRARY == 0 && CRASH_NOWHERE == 1 && CRASH_IN_OURS == 2 && CRASH_TWO_AT_ONCE == 3);
    WANT(read_line("")->kind == MODE_PLAY && !read_line("")->run && !c.seconds && !c.shot && !strcmp(c.exefs, "E") && !strcmp(c.romfs, "R") && !strcmp(c.profile, "P"));
    WANT(read_line("--boot")->kind == MODE_START && !read_line("--boot")->run && !c.plugin_init);
    WANT(read_line("--plugin-init out")->kind == MODE_START && !strcmp(c.plugin_init, "out"));
}

static void values(void) {
    WANT(read_line("--romfs r --probe-fs --profile p --exefs e")->run == probe_fs && !strcmp(c.exefs, "e") && !strcmp(c.romfs, "r") && !strcmp(c.profile, "p"));
    WANT(read_line("--exefs a --exefs b") && !strcmp(c.exefs, "b"));
    WANT(read_line("--seconds 2.5 --shot a.png")->kind == MODE_PLAY && c.seconds == 2.5 && !strcmp(c.shot, "a.png"));
    WANT(read_line("--shot a.png --seconds 1e6") && c.seconds == 1e6);
    WANT(read_line("--exefs --boot") && !strcmp(c.exefs, "--boot"));       // a value may look like anything
    static const char *const nonsense[] = {"--help", "game", "--probe", "--probe-fs2", "--exefs", "--seconds", "--shot", "--seconds 3 --shot", "--plugin-init", "--seconds 0", "--seconds -1", "--seconds nan",
        "--seconds 2s", "--seconds 1000001", "--shot a.png", "--shot a.png --boot", "--boot --seconds 3", "--seconds 3 --probe-fs", "--boot --boot", "--probe-fs --plugin-init x", "--plugin-init x --boot"};
    for (int i = 0; i < (int)(sizeof nonsense / sizeof *nonsense); i++) if (read_line(nonsense[i])) printf("%s makes sense\n", nonsense[i]), exit(1);
}

static void said(void) {                        // the list names all of them
    char text[8000];
    freopen("usage.txt", "wb", stderr);
    WANT(!read_line("--what"));
    fclose(stderr);
    FILE *f = fopen("usage.txt", "rb");
    text[fread(text, 1, sizeof text - 1, f)] = 0;
    fclose(f), remove("usage.txt");
    WANT(!strncmp(text, "totk.exe: --what is unknown\nusage: totk.exe [--exefs DIR]", 50));
    int lines = 0;
    for (char *p = text; (p = strstr(p, "\n  --")); p++) lines++;
    WANT(lines == 24 + 4 + 2 + 1);
    WANT(strstr(text, "\n  --seconds S ") && strstr(text, "\n  --probe-vkmem ") && strstr(text, "\n  --plugin-init "));
}

// ---- folders
static const char *set[3], *there[3];
const char *cfg_get(const char *k) { return !strcmp(k, "TOTK_EXEFS") ? set[0] : !strcmp(k, "TOTK_ROMFS") ? set[1] : !strcmp(k, "TOTK_PROFILE_DIR") ? set[2] : (abort(), NULL); }
static int same(const char *a, const char *b) {
    for (; *a && *b; a++, b++) if (*a != *b && !(strchr("/\\", *a) && strchr("/\\", *b))) return 0;
    return *a == *b;
}
int plat_file_exists(const char *p) { return (there[0] && same(p, there[0])) || (there[1] && same(p, there[1])); }
int plat_dir_exists(const char *p) { return there[2] && same(p, there[2]); }

static void folders(void) {
#define FIND(exe) (c = (RtConfig){.exefs = "E", .romfs = "R", .profile = "P"}, cmdline_folders(exe, &c))
#define ARE(e, r, p) (same(c.exefs, e) && same(c.romfs, r) && same(c.profile, p))
    FIND("C:\\a b\\totk.exe");
    WANT(ARE("E", "R", "P"));
    there[0] = "C:/a b/exefs/main.npdm", there[1] = "C:/a b/romfs/romfs.bin", there[2] = "C:/a b/profile";
    FIND("C:\\a b\\totk.exe");
    WANT(ARE("C:/a b/exefs", "C:/a b/romfs", "C:/a b/profile"));
    there[1] = NULL, FIND("C:\\a b\\totk.exe");
    WANT(ARE("C:/a b/exefs", "R", "C:/a b/profile"));
    there[0] = there[2] = NULL, there[1] = "C:/a b/romfs/romfs.bin", FIND("C:/a b/totk.exe");
    WANT(ARE("E", "C:/a b/romfs", "P"));
    set[0] = "x/y", set[1] = "D:\\r", set[2] = "/home/p", FIND("C:\\a b\\totk.exe");     // whether they are there or not
    WANT(ARE("C:/a b/x/y", "D:/r", "/home/p"));
    set[0] = "", set[1] = "\\\\nas\\r", set[2] = "q", FIND("C:\\a b\\totk.exe");
    WANT(ARE("E", "//nas/r", "C:/a b/q"));
    FIND("totk.exe");
    WANT(ARE("E", "R", "P"));
}

int main(void) {
    modes(), values(), said(), folders();
    return 0;
}
