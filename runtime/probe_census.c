#include "probe_census.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"

int probe_census_dir(char *dir, size_t n) {
    const char *const version[] = {RT_V143 ? "v143" : RT_V110 ? "v110" : "v121", "v121", "v143", "v110"};
    char above[PLAT_PATH_MAX], file[PLAT_PATH_MAX * 2];
    for (int i = 0; i < 4; i++) {
        if (!plat_exe_path(above, sizeof above)) return 0;
        for (char *end; (end = plat_last_sep(above));) {
            *end = 0;
            int at = snprintf(file, sizeof file, "%s/build/%s/shaders/jobs.json", above, version[i]) - (int)strlen("/jobs.json");
            if (plat_file_exists(file)) return snprintf(dir, n, "%.*s", at, file) < (int)n;
        }
    }
    return 0;
}

int census_is(CensusText t, const char *s) { return t.n == strlen(s) && !memcmp(t.at, s, t.n); }

static const char *text_at(const char *p, CensusText *t) {        // p: its opening quote; returns what comes after the closing one
    const char *end = p + 1;
    while (*end && *end != '"') end += end[0] == '\\' && end[1] ? 2 : 1;
    *t = (CensusText){p + 1, (size_t)(end - p - 1)};
    return *end ? end + 1 : end;
}

// jobs.json: {id: {"job": {"key": .., "stage": .., "c1": .., "local": [..]}, "source": ..}, ..}. Only the names count, not how
// deep they are; "key" is a job's first.
int census_open(Census *c) {
    char path[sizeof c->folder + 16];
    if (!probe_census_dir(c->folder, sizeof c->folder)) return 0;
    snprintf(path, sizeof path, "%s/jobs.json", c->folder);
    uint64_t n;
    char *raw = (char *)plat_file_read(path, &n);
    if (!raw || !(c->text = malloc(n + 1))) return free(raw), 0;
    memcpy(c->text, raw, n), c->text[n] = 0, free(raw);
    size_t room = 0;
    for (const char *p = c->text; (p = strchr(p, '"'));) {
        CensusText name, value = {0};
        p = text_at(p, &name), p += strspn(p, " \r\n");
        if (*p != ':') continue;
        p++, p += strspn(p, " \r\n");
        const char *list = *p == '[' ? p + 1 : NULL;
        if (*p == '"') p = text_at(p, &value);
        if (census_is(name, "key")) {
            if (c->jobs == room) {
                CensusJob *more = realloc(c->job, (room = room ? room * 2 : 4096) * sizeof *more);
                if (!more) return 0;
                c->job = more;
            }
            c->job[c->jobs++] = (CensusJob){.key = value, .local = {1, 1, 1}};
        }
        CensusJob *j = c->jobs ? &c->job[c->jobs - 1] : NULL;
        if (!j) continue;
        if (census_is(name, "stage")) j->stage = value;
        if (census_is(name, "c1")) j->c1 = value;
        if (census_is(name, "source")) j->source = value;
        if (census_is(name, "local") && list)
            for (int i = 0; i < 3; i++) j->local[i] = (uint32_t)strtoul(list, (char **)&list, 10), list += strspn(list, ", \r\n");
    }
    return c->jobs != 0;
}

static unsigned digit(char c) { return (unsigned)(c <= '9' ? c - '0' : (c | 32) - 'a' + 10); }

// Its code, for a drawing stage behind a header, the constants it was compiled with at its end, and a control block that
// says where those are.
const GfxShader *census_shader(const Census *c, const CensusJob *j) {
    static uint8_t constants[8192];
    int stage = census_is(j->stage, "vs") ? GFX_STAGE_VS : census_is(j->stage, "ps") ? GFX_STAGE_FS : GFX_STAGE_CS;
    char path[sizeof c->folder + 128];
    uint64_t body;
    snprintf(path, sizeof path, "%s/code/%.*s.code", c->folder, (int)j->key.n, j->key.at);
    uint8_t *read = plat_file_read(path, &body);
    uint32_t header = stage == GFX_STAGE_CS ? 0 : 0x30, n = (uint32_t)(j->c1.n / 2), size = header + (uint32_t)body;
    uint8_t *code = read && n <= sizeof constants && n <= size ? calloc(1, size) : NULL;
    const GfxShader *s = NULL;
    if (code) {
        uint8_t control[0x880] = {0};
        const uint32_t place[2] = {size - n, size};
        GfxShaderAnswers answers = {0};
        memcpy(code + header, read, body), memcpy(control + 0x700, place, sizeof place);
        for (uint32_t i = 0; i < n; i++) constants[i] = (uint8_t)(digit(j->c1.at[2 * i]) << 4 | digit(j->c1.at[2 * i + 1]));
        for (int i = 0; stage == GFX_STAGE_CS && i < 3; i++) answers.local[i] = (uint16_t)j->local[i];
        s = gfx_shader_get(stage, control, code, size, constants, &answers);
    }
    free(code), free(read);
    return s;
}
