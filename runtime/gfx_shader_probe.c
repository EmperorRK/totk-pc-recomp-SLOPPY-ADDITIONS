// --probe-shader: the translation of shaders and its cache (gfx_shader.c) with 32 shaders of the game. Needs the translator and
// a census of the game's shaders (tools/shader_census.py); uses a cache folder of its own, which it removes.
//   1. Each shader is asked of the translator once and gives SPIR-V.
//   2. With memory forgotten, all come from the disk and the translator hears nothing.
//   3. Asked again, each is the same object.
//   4. The translator refuses requests that make no sense, and goes on translating.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gfx.h"
#include "host.h"
#include "platform/platform.h"
#include "probe_census.h"

// gfx_shader.c, for this probe alone
int gfx_shader_raw_request(const char *line, char *reply, size_t reply_size);
uint64_t gfx_shader_requests(void);
uint64_t gfx_shader_cache_hits(void);
void gfx_shader_drop_memory(void);

enum { SHADERS = 32, PATH_ROOM = PLAT_PATH_MAX * 2 };
enum { CONSTANTS_AT = 0x700, LENGTH_AT = 0x704 };   // in a shader's control data
static const struct { int stage, n; const char *name; } share[] = {{GFX_STAGE_VS, 11, "vs"}, {GFX_STAGE_FS, 11, "ps"}, {GFX_STAGE_CS, 10, "cs"}};

typedef struct { const CensusShader *of; const char *stage; const uint8_t *control, *code; uint32_t constants, length; } Sample;

static int bad(const char *f, ...) {   // 0
    va_list a;
    va_start(a, f);
    printf("probe-shader: FAILED: "), vprintf(f, a), printf("\n");
    va_end(a);
    return 0;
}

// The folder of a census, build/v<version>/shaders in the nearest folder above the program that has one: of the version that
// runs, else of any other, which serves a probe as well.
int probe_census_dir(char *dir, size_t n) {
    const int versions[] = {rt_game_version, 121, 143, 110};
    for (size_t v = 0; v < sizeof versions / sizeof *versions; v++) {
        char at[PATH_ROOM], file[PATH_ROOM + 48];
        const int len = plat_exe_path(at, sizeof at);
        if (!len || len >= (int)sizeof at) return 0;
        for (char *cut; (cut = plat_last_sep(at));) {
            *cut = 0;
            snprintf(file, sizeof file, "%s/build/v%d/shaders/jobs.json", at, versions[v]);
            if (plat_file_exists(file)) return snprintf(dir, n, "%s/build/v%d/shaders", at, versions[v]) < (int)n;
        }
    }
    return 0;
}

// The shaders of each stage, as far apart in the census as they get.
static int choose(const Census *c, Sample *out) {
    int got = 0;
    for (size_t k = 0; k < sizeof share / sizeof *share; k++) {
        int all = 0, nth = 0, taken = 0;
        for (int i = 0; i < c->n; i++) all += c->shader[i].stage == share[k].stage;
        if (all < share[k].n) return bad("the census has %d shaders of stage %s, not %d", all, share[k].name, share[k].n);
        for (int i = 0; i < c->n && taken < share[k].n; i++) {
            const CensusShader *s = &c->shader[i];
            if (s->stage != share[k].stage || nth++ != (int)((int64_t)taken * all / share[k].n)) continue;
            const prog_t *p = census_program(c, &s, 1);
            if (!p) return bad("no code of shader %.64s", s->key);
            Sample *o = &out[got++];
            *o = (Sample){.of = s, .stage = share[k].name, .control = (const uint8_t *)(uintptr_t)p->sd[0].control, .code = (const uint8_t *)(uintptr_t)p->sd[0].data};
            memcpy(&o->constants, o->control + CONSTANTS_AT, 4), memcpy(&o->length, o->control + LENGTH_AT, 4);
            taken++;
        }
    }
    return 1;
}

static const GfxShader *shader(const Sample *s) {
    GfxShaderAnswers a = {0};
    for (int i = 0; i < 3 && s->of->stage == GFX_STAGE_CS; i++) a.local[i] = (uint16_t)s->of->group[i];
    return gfx_shader_get(s->of->stage, s->control, s->code, s->length, s->code + s->constants, &a);
}

static int all_shaders(const Sample *s, const GfxShader **out, const char *from) {
    for (int i = 0; i < SHADERS; i++) {
        uint64_t words = 0;
        if (!(out[i] = shader(&s[i]))) return bad("shader %.64s does not come from the %s", s[i].of->key, from);
        const uint32_t *w = gfx_shader_spirv(out[i], &words);
        if (!w || words < 5 || w[0] != 0x07230203) return bad("shader %.64s from the %s is no SPIR-V", s[i].of->key, from);
    }
    return 1;
}

static const char *quoted(char *out, const char *path) {   // for JSON
    char *o = out;
    for (; *path; path++) *o++ = *path == '\\' ? '/' : *path;   // every system's functions take this one
    *o = 0;
    return out;
}

static int requests(const Census *c, const Sample *s, const char *cache) {
    static const char *const senseless[] = {"this is not json", "{\"job\":{\"stage\":\"ps\"},\"out\":\"x\"}"};
    char reply[4096], code[PATH_ROOM], out[PATH_ROOM];
    for (int i = 0; i < 2; i++) {
        if (!gfx_shader_raw_request(senseless[i], reply, sizeof reply)) return bad("the translator is gone after: %s", senseless[i]);
        if (strncmp(reply, "fail ", 5)) return bad("the translator answers \"%s\" to: %s", reply, senseless[i]);
    }
    const uint32_t n = s->length - s->constants;
    char *hex = calloc(1, 2 * (size_t)n + 1), *line = hex ? malloc(2 * (size_t)n + 2 * PATH_ROOM + 512) : NULL;
    if (!line) return free(hex), bad("out of memory");
    for (uint32_t i = 0; i < n; i++) snprintf(hex + 2 * i, 3, "%02x", s->code[s->constants + i]);
    // a key of its own, or the answer might be a file that is there already
    sprintf(line, "{\"job\":{\"key\":\"%.64sa\",\"stage\":\"%s\",\"debug\":false,\"c1\":\"%s\",\"code\":\"%s/code/%.64s.code\"},\"out\":\"%s\"}",
            s->of->key, s->stage, hex, quoted(code, c->root), s->of->key, quoted(out, cache));
    const int there = gfx_shader_raw_request(line, reply, sizeof reply);
    free(hex), free(line);
    if (!there) return bad("the translator does not answer a good request after the senseless ones");
    return strncmp(reply, "ok ", 3) ? bad("the translator answers \"%s\" to a good request after the senseless ones", reply) : 1;
}

static int check(const Census *c, const char *cache, uint64_t *hits) {
    static Sample sample[SHADERS];
    const GfxShader *first[SHADERS], *second[SHADERS];
    if (!choose(c, sample)) return 0;
    uint64_t asked = gfx_shader_requests();
    if (!all_shaders(sample, first, "translator")) return 0;
    if (gfx_shader_requests() - asked != SHADERS) return bad("%llu requests for %d shaders", (unsigned long long)(gfx_shader_requests() - asked), SHADERS);
    gfx_shader_drop_memory();
    asked = gfx_shader_requests(), *hits = gfx_shader_cache_hits();
    if (!all_shaders(sample, second, "disk")) return 0;
    *hits = gfx_shader_cache_hits() - *hits;
    if (*hits != SHADERS) return bad("%llu of %d shaders came from the disk", (unsigned long long)*hits, SHADERS);
    for (int i = 0; i < SHADERS; i++) if (shader(&sample[i]) != second[i]) return bad("shader %.64s is another one when asked for again", sample[i].of->key);
    if (gfx_shader_requests() != asked) return bad("the translator was asked for shaders that were there");
    if (gfx_shader_failures()) return bad("%llu translations failed", (unsigned long long)gfx_shader_failures());
    return requests(c, sample, cache);
}

static void remove_folder(char *dir);
static int remove_one(const char *name, int kind, uint64_t size, void *dir) {
    char path[PATH_ROOM];
    (void)size;
    if (snprintf(path, sizeof path, "%s/%s", (const char *)dir, name) >= (int)sizeof path) return 1;
    if (kind == PLAT_FS_DIR) remove_folder(path);   // a link is not one
    else plat_fs_unlink(path);
    return 1;
}
static void remove_folder(char *dir) { plat_fs_list(dir, remove_one, dir), plat_fs_rmdir(dir); }

int probe_shader(void) {
    Census c;
    char tmp[PLAT_PATH_MAX], cache[PLAT_PATH_MAX + 48];
    uint64_t hits = 0;
    if (!census_open(&c)) return bad("no build/v%d/shaders/jobs.json above the program (python tools/shader_census.py --version v%d)", rt_game_version, rt_game_version), 1;
    if (!plat_temp_dir(tmp, sizeof tmp)) strcpy(tmp, ".");
    snprintf(cache, sizeof cache, "%s/totk-shader-probe-%u", tmp, plat_process_id());
    const int ok = plat_setenv("TOTK_SHADER_CACHE", cache) ? check(&c, cache, &hits) : bad("cannot set TOTK_SHADER_CACHE");
    remove_folder(cache);
    census_close(&c);
    if (ok) printf("probe-shader: passed (%d shaders, %llu cache hits, service survived malformed request)\n", SHADERS, (unsigned long long)hits);
    return !ok;
}
