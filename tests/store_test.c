// The shader cache's files (runtime/gfx_store.c): packed and lying by themselves, against a list of what there is; packs
// that are cut off or wrong; and reading all of a kind when some reads fail.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "platform/platform.h"

static uint64_t bad_from, bad_to;       // the pack cannot be read here
static int32_t reads, fail_alloc;
static int64_t t_pread(PlatFile *f, void *to, uint32_t n, uint64_t at) {
    plat_inc32(&reads);
    return at < bad_to && at + n > bad_from ? -1 : plat_file_pread(f, to, n, at);
}
static void *t_malloc(size_t n) { return fail_alloc ? NULL : malloc(n); }
#define plat_file_pread t_pread
#define malloc t_malloc
#include "gfx_store.c"
#undef malloc

#define CHECK(x) ((x) ? (void)0 : (printf("line %d, step %d: %s\n", __LINE__, step, #x), fflush(stdout), exit(1)))
static int step;
void rt_log(const char *f, ...) { (void)f; }

enum { MANY = 600 };
typedef struct { uint8_t name[32]; int kind, packed, loose; uint32_t size; uint8_t what; uint64_t at; } File;     // loose: 2 other contents
static File file[MANY];
static int n_files;
static uint8_t image[4 << 20];
static size_t image_size;
static char dir[600], pack_name[700];

static uint8_t byte_of(const File *f, uint32_t i, int loose) { return (uint8_t)(f->what + i * 7 + (loose && f->loose == 2 ? 1 : 0)); }
static int by_name(const void *a, const void *b) {
    const File *x = a, *y = b;
    return x->kind != y->kind ? x->kind - y->kind : memcmp(x->name, y->name, 32);
}
static uint32_t dice(void) { static uint32_t s = 5; return s = s * 1664525 + 1013904223, s >> 8; }

static int put_pack(const void *d, size_t n) {
    if (pack) plat_file_close(pack), pack = NULL;
    return plat_file_write(pack_name, d, n);
}
static void make_pack(int gaps) {       // what the tool would write
    uint32_t n = 0;
    qsort(file, (size_t)n_files, sizeof *file, by_name);
    for (int i = 0; i < n_files; i++) n += (uint32_t)file[i].packed;
    memcpy(image, "TKSPACK1", 8), memcpy(image + 8, &n, 4), memset(image + 12, 0, 4);
    uint8_t *e = image + 16;
    uint64_t at = 16 + 48 * (uint64_t)n;
    for (int i = 0; i < n_files; i++) {
        File *f = &file[i];
        if (!f->packed) continue;
        if (gaps && dice() % 9 == 0) at += 3;
        f->at = at;
        memcpy(e, f->name, 32), memcpy(e + 32, &f->kind, 4), memcpy(e + 36, &f->size, 4), memcpy(e + 40, &at, 8), e += 48;
        for (uint32_t k = 0; k < f->size; k++) image[at++] = byte_of(f, k, 0);
    }
    image_size = at;
    CHECK(at < sizeof image && put_pack(image, image_size));
}
static void reopen(void) {
    if (pack) plat_file_close(pack);
    free(entry), entry = NULL, pack = NULL, n_entries = 0, folder[0] = 0, bad_from = bad_to = 0, reads = 0;
    gfxst_open(dir);
}
static int right(const File *f, const uint8_t *d, uint64_t size, int loose) {
    if (size != f->size) return 0;
    for (uint32_t i = 0; i < size; i++) if (d[i] != byte_of(f, i, loose)) return 0;
    return 1;
}
static void put_loose(const File *f) {
    static uint8_t d[200000];
    for (uint32_t i = 0; i < f->size; i++) d[i] = byte_of(f, i, 1);
    CHECK(gfxst_write(f->kind, f->name, d, f->size));
}

static int told[MANY][2], told_kind;
static void tell(const uint8_t name[32], const uint8_t *d, uint64_t size, void *ctx) {
    CHECK(ctx == told);
    File key = {.kind = told_kind};
    memcpy(key.name, name, 32);
    File *f = bsearch(&key, file, (size_t)n_files, sizeof *file, by_name);
    CHECK(f);
    int i = (int)(f - file), loose = f->packed && !told[i][0] && right(f, d, size, 0) ? 0 : 1;
    CHECK(right(f, d, size, loose)), told[i][loose]++;
}
static void check_all(void) {
    char path[ROOM];
    for (int i = 0; i < n_files; i++) {
        const File *f = &file[i];
        uint64_t size = 77;
        for (int where = 1; where <= 3; where++) {
            uint8_t *d = gfxst_read(f->kind, f->name, where, &size);
            int is = f->size && f->packed && where & 1 ? 1 : f->size && f->loose && where & 2 ? 2 : 0;
            CHECK(!d == !is);
            if (d) CHECK(right(f, d, size, is == 2) && !d[size]);
            free(d);
        }
        CHECK(gfxst_has(f->kind, f->name) == (f->packed || f->loose));
        CHECK(!gfxst_has(f->kind % 4 + 1, f->name) && !gfxst_has(f->kind - 1, f->name));
        gfxst_path(f->kind, f->name, path, sizeof path), CHECK(plat_file_exists(path) == !!f->loose);
    }
    for (int kind = 1; kind <= 4; kind++) {
        size_t n;
        uint8_t (*name)[32] = gfxst_names(kind, &n);
        int want = 0, k;
        for (int i = 0; i < n_files; i++) {
            if (file[i].kind != kind || !(file[i].packed || file[i].loose)) continue;
            for (k = 0; k < (int)n && memcmp(name[k], file[i].name, 32); k++) {}
            CHECK(k < (int)n), want++;
        }
        CHECK((int)n == want), free(name);
        memset(told, 0, sizeof told), told_kind = kind;
        gfxst_read_all(kind, tell, told);
        for (int i = 0; i < n_files; i++) {
            if (file[i].kind != kind || !file[i].size) continue;
            int gone = file[i].packed && file[i].at < bad_to && file[i].at + file[i].size > bad_from;
            CHECK(told[i][0] == (file[i].packed && !gone) && told[i][1] == !!file[i].loose);
        }
    }
}

int main(void) {
    char path[ROOM], hex[65];
    uint8_t name[32], *d;
    uint64_t size;
    snprintf(dir, sizeof dir, "%s/store_test_%u", getenv("TEMP") ? getenv("TEMP") : "/tmp", (unsigned)plat_now_ns());
    snprintf(pack_name, sizeof pack_name, "%s/shader-cache.pack", dir);

    step = 1;                           // names
    for (int i = 0; i < 32; i++) name[i] = (uint8_t)(i * 8 + i / 2);
    gfxst_hex(name, hex), CHECK(strlen(hex) == 64);
    uint8_t back[32];
    CHECK(gfxst_unhex(hex, back) && !memcmp(back, name, 32) && hex[0] == '0' && hex[2] == '0' && hex[3] == '8' && hex[4] == '1' && hex[5] == '1');
    for (int i = 0; i < 64; i++) if (hex[i] >= 'a') hex[i] = (char)(hex[i] - 32);
    CHECK(gfxst_unhex(hex, back) && !memcmp(back, name, 32));
    for (int i = 0; i < 64; i++)
        for (const char *c = "/:@G`g \xc1"; ; c++) {
            char old = hex[i];
            hex[i] = *c, CHECK(!gfxst_unhex(hex, back)), hex[i] = old;
            if (!*c) break;
        }

    step = 2;                           // no folder; an empty one that does not exist yet
    gfxst_open(""), CHECK(!*gfxst_dir() && !gfxst_has(1, name) && !gfxst_write(1, name, "x", 1) && !gfxst_read(1, name, 3, &size));
    size_t n;
    free(gfxst_names(1, &n)), CHECK(!n);
    reopen(), CHECK(!strcmp(gfxst_dir(), dir) && !gfxst_has(1, name)), free(gfxst_names(4, &n)), CHECK(!n);
    CHECK(gfxst_write(4, name, "abc", 3) && gfxst_has(4, name));
    gfxst_path(4, name, path, sizeof path), CHECK(strstr(path, "/in/0008") && !strcmp(path + strlen(path) - 3, ".in")), plat_file_delete(path);
    static const char *const end[] = {".spv", ".res.json", ".use"};
    for (int i = 1; i < 4; i++) gfxst_path(i, name, path, sizeof path), CHECK(!strcmp(path + strlen(dir) + 65, end[i - 1]) && path[strlen(dir)] == '/');

    for (int r = 0; r < 6; r++) {       // many of all kinds
        step = 10 + r;
        n_files = r < 2 ? r * 3 : MANY;
        for (int i = 0; i < n_files; i++) {
            File *f = &file[i];
            *f = (File){.kind = r == 1 ? 2 : 1 + (int)(dice() % 4), .what = (uint8_t)dice()};
            for (int k = 0; k < 32; k++) f->name[k] = (uint8_t)(r == 5 && k < 28 ? 0 : dice());
            int place = (int)(dice() % 8);
            f->packed = place < 5 || place == 7, f->loose = place < 3 ? 0 : place < 5 ? 1 + place % 2 : place < 7;
            f->size = dice() % 40 == 0 ? 0 : f->kind == 3 ? 20 : dice() % 60 == 0 ? 60000 + dice() % 12000 : dice() % 900;
        }
        make_pack(r & 1), reopen();
        for (int i = 0; i < n_files; i++) if (file[i].loose) put_loose(&file[i]);
        CHECK(n_entries || r == 0);
        plat_file_write((snprintf(path, sizeof path, "%s/%.64s", dir, "zz"), strcat(path, ".use")), "x", 1);
        gfxst_path(3, name, path, sizeof path), strcpy(path + strlen(path) - 4, "x.use"), plat_file_write(path, "x", 1);
        check_all(), plat_file_delete(path);
        if (r == 2) {                   // masks are read in few goes
            for (int i = 0; i < n_files; i++) told[i][0] = told[i][1] = 0;
            reads = 0, told_kind = 3, gfxst_read_all(3, tell, told), CHECK(reads == 1);
        }
        if (r > 1) {                    // one bad place: only the files there are lost
            uint64_t mid = 0;
            for (int i = n_files * 5 / 8; i < n_files; i++) if (file[i].kind == 3 && file[i].packed && file[i].size) { mid = file[i].at + 5; break; }
            CHECK(mid), bad_from = mid, bad_to = mid + 30;
            for (int kind = 3; kind <= 3; kind++) {
                memset(told, 0, sizeof told), told_kind = kind, gfxst_read_all(kind, tell, told);
                int lost = 0;
                for (int i = 0; i < n_files; i++)
                    if (file[i].kind == kind && file[i].size && file[i].packed) {
                        int gone = file[i].at < bad_to && file[i].at + file[i].size > bad_from;
                        CHECK(told[i][0] + told[i][1] == !gone + !!file[i].loose), lost += gone;
                        // the one lying by itself takes its place
                        if (gone) d = gfxst_read(kind, file[i].name, 3, &size), CHECK(!d == !file[i].loose && (!d || right(&file[i], d, size, 1))), free(d);
                    }
                CHECK(lost >= 1 && lost <= 3);
            }
            bad_from = bad_to = 0;
        }
        for (int i = 0; i < n_files; i++) gfxst_path(file[i].kind, file[i].name, path, sizeof path), plat_file_delete(path);
    }

    step = 20;                          // packs that are not whole are not used at all
    n_files = 40;
    for (int i = 0; i < n_files; i++) file[i].packed = 1, file[i].loose = 0, file[i].size = 50;
    make_pack(0), reopen(), CHECK(n_entries == 40);
    for (size_t cut = 0; cut < image_size; cut += cut < 20 ? 1 : 41) put_pack(image, cut), reopen(), CHECK(!n_entries && !pack && !gfxst_has(file[0].kind, file[0].name));
    put_pack(image, image_size - 1), reopen(), CHECK(!n_entries);
    struct { size_t at; uint64_t to; int bytes; } wrong[] = {{0, 'X', 1}, {8, 0xffffffff, 4}, {16 + 40, ~0ull - 20, 8}, {16 + 40, image_size + 1, 8}, {16 + 48 * 5 + 36, 0xfffffff0, 4},
                                                            {16 + 48 * 39 + 32, 0, 4}};
    for (int i = 0; i < 6; i++) {
        uint8_t old[8];
        memcpy(old, image + wrong[i].at, 8), memcpy(image + wrong[i].at, &wrong[i].to, (size_t)wrong[i].bytes);
        put_pack(image, image_size), reopen(), CHECK(!n_entries && !pack && !entry);
        memcpy(image + wrong[i].at, old, 8);
    }
    memcpy(name, image + 16, 32), memcpy(image + 16, image + 64, 32);       // twice the same
    if (!memcmp(image + 48, image + 96, 4)) put_pack(image, image_size), reopen(), CHECK(!n_entries);
    memcpy(image + 16, name, 32), put_pack(image, image_size);
    reopen(), CHECK(n_entries == 40), fail_alloc = 1, CHECK(!gfxst_read(file[0].kind, file[0].name, 1, &size)), reopen(), CHECK(!n_entries), fail_alloc = 0;

    if (pack) plat_file_close(pack);
    plat_file_delete(pack_name), snprintf(path, sizeof path, "%s/zz.use", dir), plat_file_delete(path);
    snprintf(path, sizeof path, "%s/in", dir), plat_fs_rmdir(path), plat_fs_rmdir(dir);
    printf("ok\n");
    return 0;
}
