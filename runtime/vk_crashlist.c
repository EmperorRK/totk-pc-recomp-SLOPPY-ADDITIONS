#include "vk_crashlist.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "platform/platform.h"

enum { SLOT = 64 };                             // bytes: the id, the stage, zeros (tools/prepare_shaders.py reads it too)
static PlatFile *journal;
static uint8_t (*listed)[32];
static size_t n_listed;

static const char *in(const char *dir, const char *name, char *to, size_t n) { return snprintf(to, n, "%s/%s", dir, name), to; }
#define JOURNAL "shader-prepare-journal.bin"
#define LIST "shader-prepare-skip.txt"
#define PATH(var, name) char var##_[PLAT_PATH_MAX * 2 + 48]; const char *var = in(dir, name, var##_, sizeof var##_)

static int is_zero(const uint8_t *p, size_t n) {
    while (n && !p[n - 1]) n--;
    return !n;
}

// Lines for what the journal names, on this GPU. How many.
static int lines_of(const uint8_t *j, uint64_t n, const char *gpu, FILE *to) {
    static const char *const STAGE[] = {[GFX_STAGE_VS] = "vertex", [GFX_STAGE_FS] = "fragment", [GFX_STAGE_CS] = "compute"};
    int lines = 0;
    for (; n > 32; j += SLOT, n -= n < SLOT ? n : SLOT) {
        if (is_zero(j, 32)) continue;
        for (int i = 0; i < 32; i++) fprintf(to, "%02x", j[i]);
        const char *stage = j[32] < sizeof STAGE / sizeof *STAGE ? STAGE[j[32]] : NULL;
        fprintf(to, " %s %s\n", stage ? stage : "other", gpu), lines++;
    }
    return lines;
}

static void read_list(char *text, const char *gpu) {
    for (char *line = text, *end; *line; line = end) {
        end = line + strcspn(line, "\n");
        if (*end) *end++ = 0;
        char id[65], stage[16], on[32];
        uint8_t b[32];
        if (sscanf(line, "%64[0-9a-fA-F] %15s %31s", id, stage, on) != 3 || strlen(id) != 64 || strcmp(on, gpu)) continue;
        for (int i = 0; i < 32; i++) b[i] = (uint8_t)strtoul((char[3]){id[2 * i], id[2 * i + 1]}, NULL, 16);
        void *more = realloc(listed, (n_listed + 1) * sizeof *listed);
        if (more) listed = more, memcpy(listed[n_listed++], b, 32);
    }
}

void vkcl_open(const char *dir, const VkPhysicalDeviceProperties *p) {
    static int opened;
    if (opened++) return;
    PATH(from, JOURNAL);
    PATH(list, LIST);
    char gpu[32];
    snprintf(gpu, sizeof gpu, "%04x:%04x:%08x", p->vendorID, p->deviceID, p->driverVersion);
    uint64_t n = 0;
    uint8_t *j = plat_file_read(from, &n);
    if (j) {
        int is_there = plat_file_exists(list), lines = 0, ok = 1;
        FILE *f = is_zero(j, (size_t)n) ? NULL : fopen(list, "ab");
        if (f) {
            if (!is_there) fprintf(f, "# Shaders that the graphics driver was building when it crashed: id, stage, GPU vendor:device:driver version.\n"
                                      "# They are not built ahead of the game on that GPU and driver. Delete this file to have them built again.\n");
            else fputc('\n', f);        // its last line may have no end
            lines = lines_of(j, n, gpu, f);
            ok = !ferror(f) && plat_file_sync(f);
            ok = !fclose(f) && ok;
        } else ok = is_zero(j, (size_t)n);
        if (lines) rt_log("vk_crashlist: the driver crashed while it built %d shaders ahead; from now on they wait for a draw (%s)", lines, list);
        if (ok) plat_file_delete(from);
        else rt_log("vk_crashlist: cannot write %s; the next start tries again", list);
        free(j);
    }
    char *text = (char *)plat_file_read(list, &n);
    if (text) read_list(text, gpu);
    free(text);
    if (n_listed) rt_log("vk_crashlist: %zu shaders are not built ahead on this GPU and driver (%s)", n_listed, list);
}

int vkcl_listed(const uint8_t id[32]) {
    size_t i = 0;
    while (i < n_listed && memcmp(listed[i], id, 32)) i++;
    return i < n_listed;
}

void vkcl_begin(const char *dir) {
    PATH(to, JOURNAL);
    journal = plat_fs_create(to, NULL);
    if (!journal) rt_log("vk_crashlist: cannot create %s; a crash of the driver will leave no trace", to);
}

void vkcl_at(int slot, const uint8_t id[32], int stage) {
    uint8_t s[SLOT] = {0};
    if (!journal || slot < 0 || slot >= VKCL_SLOTS) return;
    if (id) memcpy(s, id, 32), s[32] = (uint8_t)stage;
    plat_file_pwrite(journal, s, sizeof s, (uint64_t)slot * SLOT);      // with the system at once, which outlives the process
}

void vkcl_end(const char *dir) {
    PATH(from, JOURNAL);
    if (!journal) return;
    plat_file_close(journal), journal = NULL;
    plat_file_delete(from);
}
