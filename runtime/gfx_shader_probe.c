// --probe-shader: the shaders of the game's own files through gfx_shader.c and a real translator, into a cache folder that
// is thrown away. Some of each stage are translated; after a start from nothing they all come from that folder; asked for
// once more they are the same ones. A line that makes no sense must not stop the translator.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gfx_translator.h"
#include "host.h"
#include "probe_census.h"

enum { PER_STAGE = 11, STAGES = 3 };

static int remove_file(const char *name, int kind, uint64_t size, void *folder) {
    char path[PLAT_PATH_MAX * 2];
    (void)size, snprintf(path, sizeof path, "%s/%s", (const char *)folder, name);
    if (kind == PLAT_FS_FILE) plat_fs_unlink(path);
    return 1;
}
static void remove_cache(char *folder) {
    char in[PLAT_PATH_MAX + 8];
    snprintf(in, sizeof in, "%s/in", folder);
    plat_fs_list(in, remove_file, in), plat_fs_rmdir(in);
    plat_fs_list(folder, remove_file, folder), plat_fs_rmdir(folder);
}

// So many of a stage, from all over the census.
static size_t choose(const Census *c, const char *stage, const CensusJob **out) {
    size_t of = 0, n = 0, seen = 0;
    for (size_t i = 0; i < c->jobs; i++) of += (size_t)census_is(c->job[i].stage, stage);
    for (size_t i = 0; i < c->jobs && n < PER_STAGE; i++)
        if (census_is(c->job[i].stage, stage) && seen++ == n * of / PER_STAGE) out[n++] = &c->job[i];
    return n;
}

// What is wrong, or NULL. *bad: the shader it is wrong with.
static const char *check(const Census *c, const CensusJob **job, size_t n, const CensusJob **bad) {
    const GfxShader *made[PER_STAGE * STAGES];
    uint64_t asked = gfxtr_asked(), words, size[PER_STAGE * STAGES];
    char reply[1024];
    for (size_t i = 0; i < n; i++) {
        *bad = job[i];
        if (!(made[i] = census_shader(c, job[i]))) return "is not translated";
        gfx_shader_spirv(made[i], &size[i]);
    }
    if (gfxtr_asked() - asked != n) return "is the last, and the translator was not asked once for each";

    gfx_shader_drop_memory(), asked = gfxtr_asked();
    for (int again = 0; again < 2; again++)
        for (size_t i = 0; i < n; i++) {
            const GfxShader *s = census_shader(c, job[i]);
            *bad = job[i];
            if (!s) return "is not found in the cache";
            if (again && s != made[i]) return "is another one when it is asked for again";
            if (gfx_shader_spirv(s, &words), words != size[i]) return "has another length from the cache";
            made[i] = s;
        }
    if (gfxtr_asked() != asked) return "is the last, and the translator was asked for what is in the cache";
    if (gfx_shader_failures()) return "is the last, and a translation has failed";

    static const char *const nonsense[] = {"this is not json", "{\"job\":{\"stage\":\"ps\"},\"out\":\"x\"}"};
    for (int i = 0; i < 2; i++)
        if (!gfxtr_ask(nonsense[i], reply, sizeof reply) || strncmp(reply, "fail ", 5)) return "is the last, and the translator does not refuse a line without sense";
    for (size_t i = 0; i < c->jobs; i++) {      // one that was not asked for yet
        size_t k = 0;
        while (k < n && job[k] != &c->job[i]) k++;
        if (k == n) return *bad = &c->job[i], census_shader(c, *bad) ? NULL : "is not translated after two lines without sense";
    }
    return NULL;
}

int probe_shader(void) {
    static Census census;
    static const char *const stage[STAGES] = {"vs", "ps", "cs"};
    const CensusJob *job[PER_STAGE * STAGES], *bad = NULL;
    char temp[PLAT_PATH_MAX], folder[PLAT_PATH_MAX];
    size_t n = 0;
    if (!census_open(&census)) return printf("probe-shader: FAILED: no build/v%d/shaders above the program (tools/shader_census.py --version v%d)\n", rt_game_version, rt_game_version), 1;
    for (int i = 0; i < STAGES; i++) n += choose(&census, stage[i], job + n);
    snprintf(folder, sizeof folder, "%s/totk-shader-probe-%u", plat_temp_dir(temp, sizeof temp) ? temp : ".", plat_process_id());
    if (!n || !plat_setenv("TOTK_SHADER_CACHE", folder)) return printf("probe-shader: FAILED: %s\n", n ? "TOTK_SHADER_CACHE cannot be set" : "the census has no shaders"), 1;
    const char *wrong = check(&census, job, n, &bad);
    remove_cache(folder);
    if (wrong) printf("probe-shader: FAILED: %.*s %s\n", (int)bad->key.n, bad->key.at, wrong);
    else printf("probe-shader: passed (%zu shaders)\n", n);
    return wrong != NULL;
}
