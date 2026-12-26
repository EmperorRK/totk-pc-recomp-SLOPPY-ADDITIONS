#include "vk_pipekeys.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "nvn_hmap.h"
#include "platform/platform.h"

typedef struct { char magic[8]; uint32_t version, record; } Head;
static const Head HEAD = {{'T', 'O', 'T', 'K', 'P', 'K', 'E', 'Y'}, VKPK_VERSION, sizeof(VkpkRecord)};
enum { SHUT, NEW, GOOD };               // nothing is written; the file gets a head first; records go to its end

static PlatMutex lock = PLAT_MUTEX_INIT, writing = PLAT_MUTEX_INIT;     // all below; the file, taken first
static char path[PLAT_PATH_MAX * 2];
static int file;
static nvn_hmap have = {.klen = 8};     // the hashes of the records there are
static VkpkRecord *known, *noted;
static size_t n_known;
static uint32_t n_noted, room;

static int is_new(const VkpkRecord *r) {
    uint64_t h = nvn_hm_hash(r, sizeof *r);
    return !nvn_hm_put(&have, &h, &have);
}

static void shut(const char *what) {
    file = SHUT;
    rt_log("vk_pipekeys: cannot %s %s; this run's new pipelines are not recorded", what, path);
}

void vkpk_open(const char *to) {
    snprintf(path, sizeof path, "%s", to);
    file = NEW;
    FILE *f = fopen(path, "rb");
    if (!f) {
        if (errno != ENOENT) shut("read");
        return;
    }
    Head h;
    long size = fseek(f, 0, SEEK_END) ? -1 : ftell(f);
    int ok = size >= 0 && !fseek(f, 0, SEEK_SET), ours = 0;
    if (ok && size >= (long)sizeof h) ok = fread(&h, sizeof h, 1, f) == 1, ours = ok && !memcmp(&h, &HEAD, sizeof h);
    size_t n = ours ? ((size_t)size - sizeof h) / sizeof *known : 0;
    if (n) ok = (known = malloc(n * sizeof *known)) && fread(known, sizeof *known, n, f) == n;
    fclose(f);
    if (!ok) {
        free(known), known = NULL;
        shut("read");
    } else if (!ours) {
        rt_log("vk_pipekeys: %s is of another version and will be written anew", path);
    } else {
        file = GOOD, n_known = n;
        for (size_t i = 0; i < n; i++) is_new(&known[i]);
        // An end that is no whole record is cut off, or all that is written after it would be out of step. The rest stays
        // as it is on the disk, so that nothing is lost if this run breaks off too.
        uint64_t whole = sizeof h + n * sizeof *known;
        if (whole != (uint64_t)size && !plat_file_truncate(path, whole)) shut("mend");
    }
}

const VkpkRecord *vkpk_known(size_t *n) { return *n = n_known, known; }
void vkpk_forget(void) { free(known), known = NULL, n_known = 0; }

void vkpk_note(const VkPipeState *s, const GfxShader *game_fs) {
    static const uint8_t none[32];
    const GfxShader *fs = game_fs ? game_fs : s->fs;
    if (fs && !memcmp(gfx_shader_input_id(fs), none, 32)) return;       // one of ours: there is nothing of the game's to load
    VkpkRecord r;
    memset(&r, 0, sizeof r);
    memcpy(r.vs, gfx_shader_input_id(s->vs), 32);
    if (fs) memcpy(r.fs, gfx_shader_input_id(fs), 32), r.has_fs = 1;
    r.state = *s, r.state.vs = r.state.fs = NULL;
    r.state.prim_restart = 0;           // set by a command, no other pipeline
    plat_mutex_lock(&lock);
    if (file != SHUT && is_new(&r)) {
        VkpkRecord *more = n_noted < room ? noted : realloc(noted, (room + 64) * sizeof r);
        if (more) {
            if (n_noted == room) room += 64;
            noted = more, noted[n_noted++] = r;
        }
    }
    plat_mutex_unlock(&lock);
}

void vkpk_write(void) {
    if (!__atomic_load_n(&n_noted, __ATOMIC_RELAXED)) return;
    plat_mutex_lock(&writing);
    plat_mutex_lock(&lock);
    VkpkRecord *r = noted;
    uint32_t n = file == SHUT ? 0 : n_noted;
    int head = file == NEW;
    noted = NULL, n_noted = room = 0;
    plat_mutex_unlock(&lock);
    if (n) {
        FILE *f = fopen(path, head ? "wb" : "ab");
        int ok = f && (!head || fwrite(&HEAD, sizeof HEAD, 1, f) == 1) && fwrite(r, sizeof *r, n, f) == n && plat_file_sync(f);
        if (f && fclose(f)) ok = 0;
        plat_mutex_lock(&lock);
        if (ok) file = GOOD;
        else shut("write");             // it may end in half a record, which the next start mends
        plat_mutex_unlock(&lock);
    }
    free(r);
    plat_mutex_unlock(&writing);
}
