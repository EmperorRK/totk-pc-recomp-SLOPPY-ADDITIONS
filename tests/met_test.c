// The files of the shaders met in play (runtime/gfx_met.c): what is noted is there once and whole in the next run, programs
// always before the answers that need them, and a read, a write or a run that breaks off at any point costs no more than
// what was not yet written.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "platform/platform.h"

static int fail_read, fail_write, fail_alloc, fail_cut, fail_remove, reads, writes, allocs;     // the how manieth fails, 0: none
static size_t t_read(void *p, size_t size, size_t n, FILE *f) { return ++reads == fail_read ? 0 : fread(p, size, n, f); }
static size_t t_write(const void *p, size_t size, size_t n, FILE *f) {
    if (++writes == fail_write) return fwrite(p, 1, 3, f), 0;
    return fwrite(p, size, n, f);
}
static void *t_alloc(void *p, size_t n) { return ++allocs == fail_alloc ? NULL : realloc(p, n); }
static int t_cut(const char *p, uint64_t n) { return !fail_cut && plat_file_truncate(p, n); }
static int t_remove(const char *p) { return fail_remove ? -1 : remove(p); }
#include "nvn_hmap.h"
#define fread t_read
#define fwrite t_write
#define realloc t_alloc
#define malloc(n) t_alloc(NULL, n)
#define plat_file_truncate t_cut
#define remove t_remove
#include "gfx_met.c"
#undef fread
#undef fwrite
#undef realloc
#undef malloc
#undef plat_file_truncate
#undef remove

#define CHECK(x) ((x) ? (void)0 : (printf("line %d, step %d: %s\n", __LINE__, step, #x), fflush(stdout), exit(1)))
static int step;
int vk_memx_mode = 1;
void vk_memx_bad(const char *f, int l, size_t n) { (void)f, (void)l, (void)n; }
void rt_log(const char *f, ...) { (void)f; }

static char dir[600], a_name[700], p_name[700], r_name[700];
static uint8_t bytes[70000];

typedef struct { uint8_t hash[32], id[32], answers[GFXPR_ANSWERS]; GfxMet m; } Shader;
// The i-th shader; three each share a program. Ids that agree in their first 8 bytes are still different ones.
static const GfxMet *shader(int i) {
    static Shader s;
    int p = i / 3;
    memset(&s, 0, sizeof s);
    s.hash[0] = 7, s.hash[9] = (uint8_t)p, s.id[0] = 9, s.id[31] = (uint8_t)i, s.id[30] = (uint8_t)(i >> 8);
    for (int k = 0; k < GFXPR_ANSWERS; k++) s.answers[k] = (uint8_t)(i * 5 + k);
    uint32_t length = 100 + (uint32_t)p * 37, c1 = p % 4 ? (uint32_t)p : 0;
    s.m = (GfxMet){.stage = p % 2 ? 4 : 5, .priority = (uint32_t)i % 3, .length = length, .c1_len = c1, .code_hash = s.hash, .input_id = s.id,
                   .answers = s.answers, .control = bytes + p, .code = bytes + 3000 + p, .c1 = bytes + 9000 + p};
    return &s.m;
}
static int same(const GfxMet *x, const GfxMet *y) {
    return x->stage == y->stage && x->priority == y->priority && x->length == y->length && x->c1_len == y->c1_len &&
           !memcmp(x->code_hash, y->code_hash, 32) && !memcmp(x->input_id, y->input_id, 32) && !memcmp(x->answers, y->answers, GFXPR_ANSWERS) &&
           !memcmp(x->control, y->control, GFXPR_CONTROL) && !memcmp(x->code, y->code, x->length) && (!x->c1_len || !memcmp(x->c1, y->c1, x->c1_len));
}

static void run(void) {                 // begins one
    File *f[] = {&answers, &programs};
    for (int i = 0; i < 2; i++) forget(&f[i]->have), free(f[i]->fresh), f[i]->fresh = NULL, f[i]->n = f[i]->room = 0, f[i]->n_fresh = 0, f[i]->path[0] = 0;
    open = 0, fail_read = fail_write = fail_alloc = fail_cut = fail_remove = reads = writes = allocs = 0, folder[0] = 0;
}
static void clean(void) { run(), plat_file_delete(a_name), plat_file_delete(p_name), plat_file_delete(r_name); }
static void begin(void) {
    char keys[700];
    snprintf(keys, sizeof keys, "%s/pipeline-keys.bin", dir);
    gfxmet_open(keys);
}
static void put(const char *name, const void *p, size_t n) { CHECK(plat_file_write(name, p, n)); }
static uint32_t seen;                   // which of the first 32 shaders the files have, each at most once and right
static size_t look(void) {
    GfxMetList l;
    seen = 0;
    if (!gfxmet_load(&l, a_name, p_name)) return 0;
    for (size_t i = 0; i < l.n; i++) {
        GfxMet m;
        CHECK(gfxmet_at(&l, i, &m));
        int k = m.input_id[31] | m.input_id[30] << 8;
        CHECK(same(&m, shader(k)));
        if (k < 32) CHECK(!(seen >> k & 1)), seen |= 1u << k;
    }
    size_t n = l.n;
    gfxmet_unload(&l), CHECK(!l.answers && !l.programs && !l.index);
    return n;
}

int main(void) {
    snprintf(dir, sizeof dir, "%s/met_test_%u", getenv("TEMP") ? getenv("TEMP") : "/tmp", (unsigned)plat_now_ns());
    plat_file_mkdir_p(dir);
    snprintf(a_name, sizeof a_name, "%s/shader-answers.bin", dir), snprintf(p_name, sizeof p_name, "%s/shader-programs.bin", dir);
    snprintf(r_name, sizeof r_name, "%s/shader-prepared.bin", dir);
    for (size_t i = 0; i < sizeof bytes; i++) bytes[i] = (uint8_t)(i * 2654435761u >> 13);
    GfxMetList l;
    GfxWarmEnt *w;
    GfxMet m;

    // nothing before the start
    step = 1, clean();
    gfxmet_note(shader(1)), gfxmet_write(), CHECK(!answers.n && !plat_file_exists(a_name) && !gfxmet_load_own(&l) && !gfxmet_all(&w) && !w);
    gfxmet_open(NULL), gfxmet_open(""), CHECK(!open && !answers.path[0]);
    begin(), CHECK(open && !strcmp(answers.path, a_name) && !strcmp(programs.path, p_name) && !gfxmet_load_own(&l));
    gfxmet_write(), CHECK(!plat_file_exists(a_name) && !plat_file_exists(p_name));
    run(), gfxmet_open("keys.bin"), CHECK(!strcmp(answers.path, "./shader-answers.bin") && !gfxmet_all(&w)), free(w);
    begin(), CHECK(answers.path[0] == '.');
    clean(), plat_file_mkdir_p(a_name), begin(), CHECK(!open), plat_fs_rmdir(a_name);

    // the bytes, as tools/prepare_shaders.py writes them
    step = 2, clean(), begin();
    const GfxMet *s = shader(5);
    gfxmet_note(s), gfxmet_note(s), gfxmet_write();
    uint64_t na, np;
    uint8_t *fa = plat_file_read(a_name, &na), *fp = plat_file_read(p_name, &np);
    uint32_t v[3];
    CHECK(na == 16 + 216 && !memcmp(fa, "TOTKSANS\1\0\0\0\xd8\0\0\0\4\0\0\0", 20) && !memcmp(fa + 20, s->code_hash, 32));
    CHECK(!memcmp(fa + 52, s->input_id, 32) && !memcmp(fa + 84, s->answers, 147) && fa[231] == 2);
    memcpy(v, fp + 16, 12), CHECK(!memcmp(fp, "TOTKSPRG\1\0\0\0\0\0\0\0", 16) && v[0] == 4 && v[1] == 137 && v[2] == 1);
    CHECK(np == 16 + 44 + 0x880 + 138 && !memcmp(fp + 28, s->code_hash, 32) && !memcmp(fp + 60, s->control, 0x880));
    CHECK(!memcmp(fp + 60 + 0x880, s->code, 137) && fp[np - 1] == s->c1[0]);

    // every place where the last run may have stopped writing
    step = 3;
    const uint64_t edge[] = {0, 16, 28, 60, 60 + 0x880, np, np + 16, np + 20, np + 52, np + 84, np + 231, np + na};
    for (uint64_t cut = 0; cut <= na + np; cut++) {
        int near = cut % 397 == 0;      // each byte around the ends of things, and some of those between
        for (int i = 0; i < 12; i++) near |= cut + 2 > edge[i] && cut < edge[i] + 2;
        if (!near) continue;
        clean();
        put(p_name, fp, cut < np ? cut : np);
        if (cut > np) put(a_name, fa, cut - np);
        begin(), CHECK(open);
        int64_t left = plat_file_size(p_name);
        CHECK(left == (int64_t)(cut >= np ? np : cut >= 16 ? 16 : cut ? -1 : 0));
        CHECK(answers.have.n == (cut == na + np));
        gfxmet_note(shader(5)), gfxmet_note(shader(4)), gfxmet_note(shader(6)), gfxmet_write();
        CHECK(look() == 3 && seen == 0x70);
    }
    free(fp);

    // a run after a run; many
    step = 4, clean();
    for (int r = 0; r < 5; r++) {
        run(), begin(), CHECK((int)answers.have.n == r * 100 && (int)programs.have.n == (r * 100 + 2) / 3);
        for (int i = 0; i < 50; i++) gfxmet_note(shader(r * 100 + i));
        gfxmet_write(), CHECK(!answers.n && !answers.fresh && !programs.n);
        for (int i = 0; i < 100; i++) gfxmet_note(shader(r * 100 + i));
        CHECK(answers.n_fresh == 50 && answers.n == 50 * ANSWERS && programs.n_fresh == (r * 100 + 102) / 3 - (r * 100 + 52) / 3);
        gfxmet_write(), gfxmet_write();
        CHECK(look() == (size_t)(r + 1) * 100 && seen == ~0u);
    }
    CHECK(gfxmet_load_own(&l) && l.n == 500 && l.n_programs == 167), gfxmet_unload(&l);

    // a read that fails leaves the files as they are, and nothing is added
    step = 5;
    int64_t size_a = plat_file_size(a_name), size_p = plat_file_size(p_name);
    for (int i = 1; i <= 4; i++) {
        run(), fail_read = i, begin(), CHECK(!open);
        gfxmet_note(shader(900)), gfxmet_write();
        CHECK(plat_file_size(a_name) == size_a && plat_file_size(p_name) == size_p);
    }
    run(), fail_read = 5, begin(), CHECK(open);
    run(), fail_alloc = 1, begin(), CHECK(!open && plat_file_size(p_name) == size_p);
    run(), fail_read = 2, CHECK(!gfxmet_load(&l, a_name, p_name) && !l.answers && !l.programs);
    run(), fail_read = 4, CHECK(!gfxmet_load(&l, a_name, p_name) && !l.answers && !l.programs);

    // a write that fails: nothing after it, no answers without their program, and the next run goes on
    step = 6;
    for (int old = 0; old < 2; old++)
        for (int i = 1; i <= (old ? 2 : 4); i++) {
            clean(), begin();
            if (old) gfxmet_note(shader(1)), gfxmet_write();
            writes = 0, fail_write = i, gfxmet_note(shader(5)), gfxmet_write(), CHECK(!open && writes == i);
            if (i <= (old ? 1 : 2)) CHECK(plat_file_size(a_name) == (old ? 16 + 216 : -1));
            gfxmet_note(shader(6)), gfxmet_write(), CHECK(writes == i && !answers.fresh);
            run(), begin(), CHECK(open), gfxmet_note(shader(5)), gfxmet_write();
            CHECK(look() == (size_t)1 + (size_t)old && seen == (old ? 0x22u : 0x20u));
        }

    // no memory for a record: it and all after it are left out
    step = 7;
    for (int i = 1; i <= 2; i++) {
        clean(), begin(), gfxmet_note(shader(1)), gfxmet_write();
        allocs = 0, fail_alloc = i, gfxmet_note(shader(5)), CHECK(!open), gfxmet_write(), CHECK(look() == 1);
    }

    // a torn end that cannot be cut off; another version, also one that cannot be removed
    step = 8, clean(), put(a_name, fa, na - 1);
    fail_cut = 1, begin(), CHECK(!open && plat_file_size(a_name) == (int64_t)na - 1);
    for (int at = 0; at < 16; at += 5) {
        clean(), fa[at]++, put(a_name, fa, na);
        CHECK(!gfxmet_load(&l, a_name, p_name) && plat_file_size(a_name) == (int64_t)na);
        fail_remove = 1, begin(), CHECK(!open && plat_file_size(a_name) == (int64_t)na);
        run(), begin(), CHECK(open && !plat_file_exists(a_name));
        gfxmet_note(shader(5)), gfxmet_write(), CHECK(look() == 1);
        fa[at]--;
    }

    // sizes that no program has end the file; answers without a program are told, and taken down again
    step = 9;
    for (int i = 0; i < 2; i++) {
        clean(), begin(), gfxmet_note(shader(5)), gfxmet_note(shader(9)), gfxmet_write();
        fp = plat_file_read(p_name, &np);
        memcpy(v, i ? (uint32_t[]){20, 21} : (uint32_t[]){~0u, 0}, 8), memcpy(fp + 20, v, 8);
        put(p_name, fp, np), free(fp);
        CHECK(gfxmet_load(&l, a_name, p_name) && l.n == 2 && !l.n_programs && !gfxmet_at(&l, 0, &m) && m.stage == 4 && !m.control && !memcmp(m.input_id, shader(5)->input_id, 32));
        gfxmet_unload(&l);
        run(), begin(), CHECK(plat_file_size(p_name) == 16 && !answers.have.n), gfxmet_note(shader(5)), gfxmet_write();
        CHECK(gfxmet_load(&l, a_name, p_name) && l.n == 3 && l.n_programs == 1 && gfxmet_at(&l, 0, &m) && same(&m, shader(5)) && !gfxmet_at(&l, 1, &m)), gfxmet_unload(&l);
    }

    // what an installer prepared, alone and behind what was met
    step = 10, clean();
    GfxWarmEnt e[4] = {{{1}, 5, 0}, {{2}, 4, 2}, {{3}, 0, 1}, {{0}, 4, 1}};
    memcpy(e[3].iid, shader(5)->input_id, 32);
    CHECK(!gfxmet_prepared(dir, &w) && !w);
    CHECK(gfxmet_prepared_write(dir, e, 4) && plat_file_size(r_name) == 16 + 4 * 36);
    uint64_t nr;
    uint8_t *fr = plat_file_read(r_name, &nr);
    CHECK(!memcmp(fr, "TOTKSPRP\1\0\0\0\x24\0\0\0\5\0\0\0\1\0", 22) && fr[16 + 36] == 4 && fr[17 + 36] == 2), free(fr);
    CHECK(gfxmet_prepared(dir, &w) == 4);
    for (int i = 0; i < 4; i++) CHECK(!memcmp(w[i].iid, e[i].iid, 32) && w[i].stage == e[i].stage && w[i].prio == e[i].prio);
    free(w);
    begin(), CHECK(gfxmet_all(&w) == 4 && w[1].prio == 3), free(w);
    gfxmet_note(shader(5)), gfxmet_note(shader(0)), gfxmet_write();
    CHECK(gfxmet_all(&w) == 5 && !memcmp(w[0].iid, shader(5)->input_id, 32) && w[0].stage == 4 && !w[0].prio);
    CHECK(!memcmp(w[1].iid, shader(0)->input_id, 32) && w[1].stage == 5 && w[2].iid[0] == 1 && w[2].prio == 1 && w[3].prio == 3 && w[4].prio == 2), free(w);
    CHECK(gfxmet_prepared_write(dir, NULL, 0) && !gfxmet_prepared(dir, &w) && !w);
    CHECK(!gfxmet_prepared_write("Z:/no/such/folder", e, 4));

    free(fa), clean();
    plat_fs_rmdir(dir);
    printf("ok\n");
    return 0;
}
