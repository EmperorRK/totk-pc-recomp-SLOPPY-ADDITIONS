// The command line: see cmdline.h.
#include "cmdline.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cfg.h"
#include "crash.h"
#include "platform/platform.h"
#include "selftest.h"

static int crash_in_library(void) { return probe_crash(CRASH_IN_LIBRARY); }
static int crash_nowhere(void) { return probe_crash(CRASH_NOWHERE); }
static int crash_in_ours(void) { return probe_crash(CRASH_IN_OURS); }
static int crash_two(void) { return probe_crash(CRASH_TWO_AT_ONCE); }

static const Mode modes[] = {
    {NULL, NULL, MODE_PLAY, NULL},
    {"--boot", NULL, MODE_START, "the game up to its first graphics call"},
    {"--plugin-init", NULL, MODE_START, "the start of the mods' plugins alone, recorded in the folder that follows (plugin_record.c)"},
    {"--prepare-shaders", vk_pipeline_prepare_shaders, MODE_PROBE, "translate the shaders (tools/prepare_shaders.py)"},
    {"--warm-shaders", vk_pipeline_warm_shaders, MODE_PROBE, "and make their pipelines (tools/build_game.py)"},
    // Without game files
    {"--selftest", selftest, MODE_PROBE, "the memory layout, the table of functions and calls into ours"},
    {"--probe-cfg", probe_cfg, MODE_PROBE, "totk.ini"},
#ifdef _WIN32
    {"--probe-dpi", probe_dpi, MODE_PROBE, "whether Windows leaves our pixels alone, and the monitor's size"},
#endif
    {"--probe-mods", probe_mods, MODE_PROBE, "the mods folder, its order and switches, and the size table of packs (restbl_probe.c)"},
    {"--probe-discord", probe_discord, MODE_PROBE, "what Discord is told, when it runs"},
    {"--probe-playtime", probe_playtime, MODE_PROBE, "the play time's file"},
    {"--probe-gfx-abi", probe_gfx_abi, MODE_PROBE, "the sizes of NVN's objects"},
    {"--probe-astc", probe_astc, MODE_PROBE, "ASTC textures unpacked by the GPU and by the CPU"},
    {"--probe-vkdevice", probe_vkdevice, MODE_PROBE, "the graphics card and what it can do"},
    {"--probe-crash-call", crash_in_library, MODE_PROBE, "crash in the C library"},
    {"--probe-crash-null", crash_nowhere, MODE_PROBE, "crash at address 0"},
    {"--probe-crash-host", crash_in_ours, MODE_PROBE, "crash in our code"},
    {"--probe-crash-race", crash_two, MODE_PROBE, "crash in two threads at once"},
    // With them
    {"--probe-loader", probe_loader, MODE_PROBE, "the game's modules in memory"},
    {"--probe-kernel", probe_kernel, MODE_PROBE, "threads, events, memory calls and the crash report"},
    {"--probe-ipc", probe_ipc, MODE_PROBE, "messages to the console's services"},
    {"--probe-services", probe_services, MODE_PROBE, "those services"},
    {"--probe-fs", probe_fs, MODE_PROBE, "files and saves"},
    {"--probe-draw-distance", probe_draw_distance, MODE_PROBE, "the edits of the draw distance"},
    {"--probe-nvn", probe_nvn, MODE_PROBE, "the graphics calls"},
    {"--probe-nvn-tex", probe_nvn_tex, MODE_PROBE, "the layouts of textures"},
    {"--probe-window", probe_window, MODE_PROBE, "the window"},
    {"--probe-shader", probe_shader, MODE_PROBE, "the shader translator"},
    {"--probe-vkmem", probe_vkmem, MODE_PROBE, "video memory"},
    {"--probe-vkexec", probe_vkexec, MODE_PROBE, "drawing"},
    {"--probe-movie", probe_movie, MODE_PROBE, "one movie"},
};
enum { MODES = sizeof modes / sizeof *modes };

static const Mode *usage(const char *exe, const char *why, const char *what) {
    if (why) fprintf(stderr, "%s: %s %s\n", exe, what, why);
    fprintf(stderr, "usage: %s [--exefs DIR] [--romfs DIR] [--profile DIR] [--seconds S [--shot PNG] | <one of these>]\n"
                    "  %-22s play until the world's clock has run S seconds, then stop; --shot saves the last picture\n", exe, "--seconds S");
    for (const Mode *m = modes + 1; m < modes + MODES; m++) fprintf(stderr, "  %-22s %s\n", m->name, m->does);
    return NULL;
}

const Mode *cmdline_read(int argc, char **argv, RtConfig *c) {
    const Mode *mode = modes;
    const char *seconds = NULL;
    const struct { const char *name, **to; } values[] = {{"--exefs", &c->exefs}, {"--romfs", &c->romfs}, {"--profile", &c->profile}, {"--seconds", &seconds}, {"--shot", &c->shot}};
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i], **to = NULL;
        for (int k = 0; k < 5; k++) if (!strcmp(a, values[k].name)) to = values[k].to;
        if (!to) {
            const Mode *m = modes + 1;
            while (m < modes + MODES && strcmp(a, m->name)) m++;
            if (m == modes + MODES) return usage(argv[0], strcmp(a, "--help") ? "is unknown" : NULL, a);
            if (mode != modes) return usage(argv[0], "is one too many", a);
            mode = m;
            if (strcmp(a, "--plugin-init")) continue;
            to = &c->plugin_init;
        }
        if (++i == argc) return usage(argv[0], "needs a value", a);
        *to = argv[i];
    }
    if (seconds) {
        char *end;
        c->seconds = strtod(seconds, &end);
        if (*end || !(c->seconds > 0 && c->seconds <= 1e6)) return usage(argv[0], "is no number of seconds", seconds);
    }
    if (c->shot && !seconds) return usage(argv[0], "goes with --seconds", "--shot");
    if (seconds && mode != modes) return usage(argv[0], "does not go with --seconds", mode->name);
    return mode;
}

// ---- folders
typedef struct { char path[PLAT_PATH_MAX * 2]; } Folder;

static void folder(const char *beside, int n, const char *setting, const char *name, const char *file, Folder *own, const char **to) {
    const char *v = cfg_get(setting);
    if (v && *v) {
        int whole = *v == '/' || *v == '\\' || v[1] == ':';
        snprintf(own->path, sizeof own->path, "%.*s%s", whole ? 0 : n, beside, v);
        *to = own->path;
        return;
    }
    char sign[sizeof own->path + 32];           // the file that shows it is the right folder
    snprintf(own->path, sizeof own->path, "%.*s%s", n, beside, name);
    snprintf(sign, sizeof sign, "%s/%s", own->path, file ? file : "");
    if (file ? plat_file_exists(sign) : plat_dir_exists(own->path)) *to = own->path;
}

void cmdline_folders(const char *exe, RtConfig *c) {
    static Folder exefs, romfs, profile;
    const char *sep = plat_last_sep(exe);
    if (!sep) return;
    int n = (int)(sep - exe) + 1;
    folder(exe, n, "TOTK_EXEFS", "exefs", "main.npdm", &exefs, &c->exefs);
    folder(exe, n, "TOTK_ROMFS", "romfs", "romfs.bin", &romfs, &c->romfs);
    folder(exe, n, "TOTK_PROFILE_DIR", "profile", NULL, &profile, &c->profile);
}
