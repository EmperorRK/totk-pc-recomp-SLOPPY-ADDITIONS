// Reads the shader census (probe_census.h): jobs.json, of which only a few fields matter, and one file of code a shader.
#include "probe_census.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gfx.h"
#include "host.h"
#include "nvn_api.h"
#include "platform/platform.h"

static char *whole_file(const char *path, long *size) {         // with a 0 behind it
    FILE *f = fopen(path, "rb");
    char *data = NULL;
    if (!f) return NULL;
    if (!fseek(f, 0, SEEK_END) && (*size = ftell(f)) >= 0 && !fseek(f, 0, SEEK_SET) && (data = malloc((size_t)*size + 1))) {
        data[fread(data, 1, (size_t)*size, f)] = 0;
    }
    fclose(f);
    return data;
}

// Behind `name` between from and to; NULL: it is not there
static const char *behind(const char *from, const char *to, const char *name) {
    const size_t n = strlen(name);
    for (; from && to - from >= (ptrdiff_t)n; from++) {
        from = memchr(from, name[0], (size_t)(to - from) - n + 1);
        if (from && !memcmp(from, name, n)) return from + n;
        if (!from) break;
    }
    return NULL;
}
static int text_len(const char *s, const char *to) {            // up to the closing quote
    const char *end = s ? memchr(s, '"', (size_t)(to - s)) : NULL;
    return end ? (int)(end - s) : -1;
}

// {"<key>": {"job": {"key": "..", "stage": "vs|ps|cs", .., "c1": "<hex>", "local": [x, y, z]}, "source": "..", ..}, ..}
static int read_job(const char *job, const char *all_end, CensusShader *s, const char **next) {
    const char *end = memchr(job, '}', (size_t)(all_end - job));
    *next = end;
    if (!end) return 0;
    const char *stage = behind(job, end, "\"stage\": \""), *constants = behind(job, end, "\"c1\": \""), *group = behind(job, end, "\"local\": [");
    s->key = behind(job, end, "\"key\": \"");
    const char *after = memchr(end, '{', (size_t)(all_end - end));      // the next shader
    s->source = behind(end, after ? after : all_end, "\"source\": \"");
    s->source_len = text_len(s->source, all_end);
    int hex = text_len(constants, end);
    if (text_len(s->key, end) != 64 || !stage || hex < 0 || s->source_len < 0) return 0;
    s->stage = *stage == 'v' ? GFX_STAGE_VS : *stage == 'p' ? GFX_STAGE_FS : GFX_STAGE_CS;
    s->constants = (uint32_t)hex / 2;
    s->group[0] = s->group[1] = s->group[2] = 1;
    if (group) sscanf(group, "%u , %u , %u", &s->group[0], &s->group[1], &s->group[2]);
    return 1;
}

static int by_source(const void *x, const void *y) {
    const CensusShader *a = x, *b = y;
    int d = a->source_len - b->source_len;
    if (!d) d = memcmp(a->source, b->source, (size_t)a->source_len);
    if (!d) d = a->stage - b->stage;
    return d ? d : memcmp(a->key, b->key, 64);
}

int census_open(Census *c) {
    char root[PLAT_PATH_MAX * 2], path[PLAT_PATH_MAX * 2 + 16];
    long size;
    int room = 0;
    *c = (Census){0};
    if (!probe_census_dir(root, sizeof root)) return 0;
    snprintf(path, sizeof path, "%s/jobs.json", root);
    if (!(c->text = whole_file(path, &size))) return 0;
    const char *end = c->text + size;
    for (const char *at = c->text; (at = behind(at, end, "\"job\": {"));) {
        if (c->n == room) c->shader = realloc(c->shader, sizeof *c->shader * (size_t)(room = room ? room * 2 : 4096));
        if (!c->shader) rt_fatal("probe: out of memory for the shader census");
        c->n += read_job(at, end, &c->shader[c->n], &at);
        if (!at) break;
    }
    if (c->n) qsort(c->shader, (size_t)c->n, sizeof *c->shader, by_source);
    c->root = strdup(root);
    if (c->n && c->root) return 1;
    census_close(c);
    return 0;
}

void census_close(Census *c) { free(c->root), free(c->text), free(c->shader), *c = (Census){0}; }

prog_t *census_program(const Census *c, const CensusShader *const *s, int n) {
    enum { HEADER = 0x30, CONTROL = 0x880, CONSTANTS_AT = 0x700, LENGTH_AT = 0x704, STAGE_AT = 0x714, GROUP_AT = 0x748 };
    static uint64_t serial = 0x7000;
    prog_t *p = calloc(1, sizeof *p);
    if (!p) return NULL;
    p->magic = NVN_PROG_MAGIC, p->serial = ++serial;
    for (int i = 0; i < n; i++) {
        char path[PLAT_PATH_MAX * 2 + 96];
        long size;
        snprintf(path, sizeof path, "%s/code/%.64s.code", c->root, s[i]->key);
        char *body = whole_file(path, &size);
        const int compute = s[i]->stage == GFX_STAGE_CS;
        // The file leaves out the header of a graphics shader, which the translator does not read
        const uint32_t header = compute ? 0 : HEADER, length = header + (uint32_t)size;
        uint8_t *code = body ? calloc(1, length) : NULL, *control = calloc(1, CONTROL);
        if (!code || !control || s[i]->constants > length) { free(body), free(code), free(control), free(p); return NULL; }
        memcpy(code + header, body, (size_t)size), free(body);
        const uint32_t constants = length - s[i]->constants, stage = compute ? 5 : s[i]->stage == GFX_STAGE_FS;
        memcpy(control + CONSTANTS_AT, &constants, 4), memcpy(control + LENGTH_AT, &length, 4), memcpy(control + STAGE_AT, &stage, 4);
        if (compute) memcpy(control + GROUP_AT, s[i]->group, sizeof s[i]->group);
        p->sd[p->nstage].data = (uintptr_t)code, p->sd[p->nstage++].control = control;
    }
    return p;
}
