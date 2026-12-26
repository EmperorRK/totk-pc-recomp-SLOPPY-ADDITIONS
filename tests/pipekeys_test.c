// pipeline-keys.bin (runtime/vk_pipekeys.c): what is taken down, that each record is there once and whole, and that the file
// stays good when a read, a write or the run breaks off at any point.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "platform/platform.h"

static int fail_read, fail_write, fail_sync, fail_cut, fail_alloc, reads, writes;      // the how manieth fails, 0: none
static size_t t_read(void *p, size_t size, size_t n, FILE *f) { return ++reads == fail_read ? 0 : fread(p, size, n, f); }
static size_t t_write(const void *p, size_t size, size_t n, FILE *f) {
    if (++writes == fail_write) return fwrite(p, 1, 3, f), 0;
    return fwrite(p, size, n, f);
}
static int t_sync(FILE *f) { return plat_file_sync(f) && !fail_sync; }
static int t_cut(const char *p, uint64_t n) { return !fail_cut && plat_file_truncate(p, n); }
static void *t_alloc(size_t n) { return fail_alloc ? NULL : malloc(n); }
#define fread t_read
#define fwrite t_write
#define plat_file_sync t_sync
#define plat_file_truncate t_cut
#define malloc t_alloc
#include "vk_pipekeys.c"
#undef fread
#undef fwrite
#undef plat_file_truncate
#undef malloc

#define CHECK(x) ((x) ? (void)0 : (printf("line %d, step %d: %s\n", __LINE__, step, #x), fflush(stdout), exit(1)))
static int step;
int vk_memx_mode = 1;
void vk_memx_bad(const char *f, int l, size_t n) { (void)f, (void)l, (void)n; }
void rt_log(const char *f, ...) { (void)f; }
static uint8_t ids[64][32];
const uint8_t *gfx_shader_input_id(const GfxShader *s) { return (const uint8_t *)s; }
#define SH(i) ((const GfxShader *)ids[i])

static char name[600];
static void begin(void) {               // as a new run
    vkpk_forget();
    free(have.keys), free(have.vals), have = (nvn_hmap){.klen = 8};
    free(noted), noted = NULL, n_noted = room = 0;
    fail_read = fail_write = fail_sync = fail_cut = fail_alloc = reads = writes = 0;
}
static void put_file(const void *a, size_t na, const void *b, size_t nb) {
    FILE *f = fopen(name, "wb");
    CHECK(f && fwrite(a, 1, na, f) == na && fwrite(b, 1, nb, f) == nb && !fclose(f));
}
static size_t count(void) {             // records in the file, all whole
    int64_t n = plat_file_size(name);
    if (n < 0) return 0;
    CHECK(n >= 16 && (n - 16) % (int64_t)sizeof(VkpkRecord) == 0);
    return (size_t)(n - 16) / sizeof(VkpkRecord);
}
static VkPipeState state(int v, int f, int samples) {
    VkPipeState s;
    memset(&s, 0, sizeof s);
    s.vs = SH(v), s.fs = f < 0 ? NULL : SH(f), s.samples = (uint8_t)samples;
    return s;
}
static void note(int v, int f, int samples) { VkPipeState s = state(v, f, samples); vkpk_note(&s, NULL); }

static void many(void *a) {
    int me = (int)(intptr_t)a;
    for (int i = 0; i < 400; i++) {
        note(1 + i % 20, 1 + (i + me) % 7, 1 + i % 3);
        if (i % 50 == me) vkpk_write();
    }
}

int main(void) {
    const char *tmp = getenv("TEMP") ? getenv("TEMP") : "/tmp";
    snprintf(name, sizeof name, "%s/pipekeys-test-%u.bin", tmp, plat_thread_id());
    for (int i = 1; i < 64; i++) memset(ids[i], i, 32);     // 0: of ours, without an id
    size_t n;
    plat_file_delete(name);

    note(1, 2, 1), vkpk_write(), CHECK(plat_file_size(name) < 0);       // not before it is open
    vkpk_open(name), CHECK(!vkpk_known(&n) && !n);
    vkpk_write(), CHECK(plat_file_size(name) < 0);          // nothing noted, no file
    note(1, 2, 1), note(1, 2, 1), note(1, -1, 1), note(1, 2, 4), note(1, 0, 1);
    VkPipeState s = state(1, 2, 1);
    s.prim_restart = 1, vkpk_note(&s, NULL);                // the first again
    s = state(1, 0, 1), vkpk_note(&s, SH(5));               // ours, made from 5
    s = state(1, 6, 1), vkpk_note(&s, SH(0));
    vkpk_write(), CHECK(count() == 4);
    note(1, 2, 1), note(3, 2, 1), vkpk_write(), vkpk_write(), CHECK(count() == 5);
    begin(), vkpk_open(name);
    const VkpkRecord *r = vkpk_known(&n);
    CHECK(n == 5 && r[0].vs[31] == 1 && r[0].fs[0] == 2 && r[0].has_fs == 1 && r[0].state.samples == 1 && !r[0].state.vs && !r[0].state.fs && !r[0].state.prim_restart);
    CHECK(!r[1].has_fs && !r[1].fs[0] && r[2].state.samples == 4 && r[3].fs[9] == 5 && r[3].has_fs && r[4].vs[0] == 3);
    note(1, 2, 4), note(3, 2, 1), note(4, 4, 4), vkpk_write(), CHECK(count() == 6);         // the known ones are not new
    vkpk_forget(), CHECK(!vkpk_known(&n) && !n);

    // the file as another version, record size or program left it; torn at every place
    uint64_t size;
    uint8_t *whole = plat_file_read(name, &size);
    for (step = 0; step < 3; step++) {
        Head h = HEAD;
        if (step == 0) h.version++;
        if (step == 1) h.record--;
        if (step == 2) h.magic[7] = 'z';
        put_file(&h, sizeof h, whole + 16, (size_t)size - 16);
        begin(), vkpk_open(name), CHECK(!vkpk_known(&n) && !n), note(1, 1, 1), vkpk_write(), CHECK(count() == 1);
        begin(), vkpk_open(name), CHECK(vkpk_known(&n) && n == 1);
    }
    for (step = 0; step <= (int)size; step += step < 40 ? 1 : 61) {
        put_file(whole, (size_t)step, NULL, 0), begin(), vkpk_open(name), vkpk_known(&n);
        CHECK(n == (step < 16 ? 0 : (size_t)(step - 16) / sizeof *r)), note(9, 9, 9), vkpk_write(), CHECK(count() == n + 1);
    }
    // what cannot be read or mended is left as it is
    size_t torn = 16 + 2 * sizeof *r + 7;
    for (step = 0; step < 4; step++) {
        put_file(whole, torn, NULL, 0), begin();
        fail_read = step < 2 ? step + 1 : 0, fail_alloc = step == 2, fail_cut = step == 3;
        vkpk_open(name), vkpk_known(&n), CHECK(n == (step == 3 ? 2 : 0)), fail_alloc = 0;
        note(9, 9, 9), vkpk_write(), CHECK(!writes && plat_file_size(name) == (int64_t)torn);
    }
    char dir[600];
    snprintf(dir, sizeof dir, "%s.d", name), plat_fs_mkdir(dir);
    begin(), vkpk_open(dir), note(9, 9, 9), vkpk_write(), CHECK(!writes);       // there, and no file
    plat_fs_rmdir(dir);
    // a write that breaks off ends the recording; the next run mends the file
    for (step = 0; step < 4; step++) {
        put_file(whole, 16 + 2 * sizeof *r, NULL, 0);
        if (step == 2) plat_file_delete(name);
        begin(), vkpk_open(name);
        fail_write = step == 0 ? 1 : step == 2 ? 2 : 0, fail_sync = step == 1;
        if (step == 3) plat_file_set_readonly(name, 1);
        note(9, 9, 9), vkpk_write(), n = (size_t)writes, note(9, 9, 8), vkpk_write(), CHECK((size_t)writes == n);
        if (step == 3) plat_file_set_readonly(name, 0);
        int64_t now = plat_file_size(name);
        CHECK(now == (step == 0 ? 16 + 2 * (int64_t)sizeof *r + 3 : step == 1 ? 16 + 3 * (int64_t)sizeof *r : step == 2 ? 19 : 16 + 2 * (int64_t)sizeof *r));
        begin(), vkpk_open(name), vkpk_known(&n), CHECK(n == (step == 1 ? 3 : step == 2 ? 0 : 2));
        note(9, 9, 7), vkpk_write(), CHECK(count() == n + 1);
    }
    // threads that note and write at the same time: each once
    plat_file_delete(name), begin(), vkpk_open(name);
    PlatThread *t[8];
    for (int i = 0; i < 8; i++) t[i] = plat_thread_new(many, (void *)(intptr_t)i, "many");
    for (int i = 0; i < 8; i++) plat_thread_join(t[i]);
    vkpk_write();
    int seen[21][8][4] = {0}, all = 0;
    for (int me = 0; me < 8; me++) for (int i = 0; i < 400; i++) seen[1 + i % 20][1 + (i + me) % 7][1 + i % 3] = 1;
    for (int i = 0; i < 21 * 8 * 4; i++) all += (&seen[0][0][0])[i];
    CHECK((int)count() == all);
    begin(), vkpk_open(name), r = vkpk_known(&n);
    for (size_t i = 0; i < n; i++) CHECK(seen[r[i].vs[0]][r[i].fs[0]][r[i].state.samples]-- == 1);
    begin(), plat_file_delete(name), free(whole);
    printf("ok: records of %zu bytes\n", sizeof *r);
    return 0;
}
