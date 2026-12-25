// Some of what mods bring must be built into the game: cheats and ExeFS patches that change instructions, code modules,
// merged archives. When the enabled mods and this build differ in that, the game starts the setup in its place, which
// builds the game again and starts it.
//
// The setup leaves the command for that in build-cache/rebuild.txt (installer/steps.py write_rebuild_command), an
// argument per line. The program may be given from the install folder, and the command runs there.
//
// It must not go round in circles: a rebuild that failed or was cancelled leaves everything as it was. So
// build-cache/rebuild.skip gets a key of what waits before the setup starts, and nothing is started for the same key
// again until the player asks for it in the menu (cheats_rebuild_allow). mods_rebuild = off and scripted runs never
// start it.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "cheats.h"
#include "fnv.h"
#include "host.h"
#include "mods.h"
#include "platform/platform.h"

enum { ARGS_MAX = 31 };

// build-cache/<name> beside the program, or with name NULL the folder itself, with its separator; 0 when unknown
static int beside(const char *name, char *out, size_t n) {
    if (!plat_exe_path(out, n)) return 0;
    char *end = plat_last_sep(out);
    if (!end) return 0;
    size_t left = n - (size_t)(++end - out);
    return snprintf(end, left, name ? "build-cache/%s" : "%s", name ? name : "") < (int)left;
}

// How many patch files, code modules and archives wait
static int files_waiting(uint32_t *key) {
    int n = mods_exefs_pending(key);
    n += mods_merge_pending(key);
    return n + ldr_plugins_gone(key);   // built in, but the mod is gone
}

int cheats_rebuild_pending(void) {
    char command[PLAT_PATH_MAX];
    uint32_t key = 0;
    return beside("rebuild.txt", command, sizeof command) && plat_file_exists(command) &&
           (files_waiting(&key) || cheats_waiting(&key));
}

void cheats_rebuild_allow(void) {
    char skip[PLAT_PATH_MAX];
    if (beside("rebuild.skip", skip, sizeof skip)) plat_fs_unlink(skip);
}

// Why no rebuild may start, NULL when one may
static const char *held_back(const char *skip, const char *key) {
    const RtConfig *run = rt_config();
    uint64_t n = 0;
    if (!strcmp(cfg_value("TOTK_MODS_REBUILD"), "off")) return "mods_rebuild = off";
    if (run->seconds || run->boot) return "a scripted run";
    char *tried = (char *)plat_file_read(skip, &n);
    int same = tried && n >= 8 && !memcmp(tried, key, 8);
    free(tried);
    return same ? "the last rebuild for them failed or was cancelled" : NULL;
}

// The command's lines as arguments, in place; their number
static int split(char *text, const char **args) {
    int n = 0;
    for (char *line = strtok(text, "\r\n"); line && n < ARGS_MAX; line = strtok(NULL, "\r\n")) args[n++] = line;
    args[n] = NULL;
    return n;
}

void mods_rebuild_start(void) {
    char folder[PLAT_PATH_MAX], command[PLAT_PATH_MAX], skip[PLAT_PATH_MAX], program[2 * PLAT_PATH_MAX], name[16], what[128];
    const char *args[ARGS_MAX + 1];
    uint32_t key = FNV_START;
    uint64_t n = 0;
    int cheats = cheats_waiting(&key), files = files_waiting(&key);
    if ((!cheats && !files) || !beside(NULL, folder, sizeof folder) || !beside("rebuild.txt", command, sizeof command) ||
        !beside("rebuild.skip", skip, sizeof skip))
        return;
    snprintf(name, sizeof name, "%08X", key);
    snprintf(what, sizeof what, "%d code cheats and %d ExeFS patch files or plugins differ from the build", cheats, files);
    const char *why = held_back(skip, name);
    char *text = why ? NULL : (char *)plat_file_read(command, &n);
    if (!why && !text) why = "no build-cache/rebuild.txt (a build without the setup)";
    if (why) {
        rt_log("cheats: %s; no rebuild: %s", what, why);
        return;
    }
    int count = split(text, args);
    if (count > 1 && !plat_path_absolute(args[0])) {
        // The system would look for it from the folder a shortcut has set
        snprintf(program, sizeof program, "%s%s", folder, args[0]);
        args[0] = program;
    }
    if (count < 2 || !plat_file_write(skip, name, strlen(name))) {
        rt_log("cheats: %s; cannot start the rebuild (%s)", what, command);
        free(text);
        return;
    }
    rt_log("cheats: %s; starting the rebuild: %s", what, args[0]);
    int started = plat_spawn(args, folder);
    free(text);
    if (!started) {
        plat_fs_unlink(skip);   // it was not tried
        rt_log("cheats: the rebuild did not start (%s); the game starts with the code it has", command);
        return;
    }
    prof_write();   // plat_exit skips what atexit would do
    plat_exit(0);
}
