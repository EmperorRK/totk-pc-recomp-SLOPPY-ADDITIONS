#include "gfx_met.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "nvn_hmap.h"
#include "platform/platform.h"

typedef struct { char name[8]; uint32_t version, record; } Head;
enum { ANSWERS = 4 + 32 + 32 + GFXPR_ANSWERS + 1, PROGRAM = 12 + 32 + GFXPR_CONTROL, PREPARED = 4 + 32 };
static const Head HEAD_ANSWERS = {{'T', 'O', 'T', 'K', 'S', 'A', 'N', 'S'}, 1, ANSWERS},
                  HEAD_PROGRAMS = {{'T', 'O', 'T', 'K', 'S', 'P', 'R', 'G'}, 1, 0},
                  HEAD_PREPARED = {{'T', 'O', 'T', 'K', 'S', 'P', 'R', 'P'}, 1, PREPARED};

typedef struct {
    const Head *head;
    char path[PLAT_PATH_MAX + 32];
    nvn_hmap have;                      // the input ids or code hashes that are in the file or in fresh
    uint8_t *fresh;                     // records for its end
    size_t n, room;
    uint32_t n_fresh;
} File;
static File answers = {.head = &HEAD_ANSWERS, .have = {.klen = 32}}, programs = {.head = &HEAD_PROGRAMS, .have = {.klen = 32}};
static char folder[PLAT_PATH_MAX];
static int open;                        // 0: nothing is taken down
static PlatMutex lock = PLAT_MUTEX_INIT, disk = PLAT_MUTEX_INIT;     // all above; the files, taken first

static int is_new(nvn_hmap *m, const uint8_t id[32]) { return !nvn_hm_put(m, id, m); }
static void forget(nvn_hmap *m) { free(m->keys), free(m->vals), *m = (nvn_hmap){.klen = 32}; }

static void give_up(const char *what, const char *path) {
    __atomic_store_n(&open, 0, __ATOMIC_RELAXED);
    rt_log("gfx_met: cannot %s %s; the shaders met in this run are not recorded", what, path);
}

// ---- reading

// The bytes of the program record at the start of p, or 0 when n bytes do not hold all of one.
static size_t program_size(const uint8_t *p, size_t n) {
    uint32_t size[2];
    if (n < PROGRAM) return 0;
    memcpy(size, p + 4, 8);
    size_t all = PROGRAM + (size_t)size[0] + size[1];
    return size[1] <= size[0] && all <= n ? all : 0;
}
static size_t whole_records(const Head *h, const uint8_t *p, size_t n) {      // the bytes up to where the last whole one ends
    if (h->record) return n / h->record * h->record;
    size_t at = 0;
    for (size_t one; (one = program_size(p + at, n - at)); at += one) {}
    return at;
}

enum { FAILED = -1, NONE, FOREIGN, GOOD };
// The records of a file, for free(). *whole and *size: the bytes of the whole ones and of all there is behind the head.
static int read_file(const char *path, const Head *want, uint8_t **records, size_t *whole, size_t *size) {
    *records = NULL, *whole = *size = 0;
    FILE *f = fopen(path, "rb");
    if (!f) return errno == ENOENT ? NONE : FAILED;
    Head h;
    int64_t n = plat_fseek64(f, 0, SEEK_END) ? -1 : plat_ftell64(f);
    int is = n < 0 || plat_fseek64(f, 0, SEEK_SET) ? FAILED : !n ? NONE : n < (int64_t)sizeof h ? FOREIGN : GOOD;
    if (is == GOOD) is = fread(&h, sizeof h, 1, f) != 1 ? FAILED : memcmp(&h, want, sizeof h) ? FOREIGN : GOOD;
    if (is == GOOD) {
        *size = (size_t)n - sizeof h;
        *records = malloc(*size + 1);
        if (!*records || fread(*records, 1, *size, f) != *size) free(*records), *records = NULL, *size = 0, is = FAILED;
        else *whole = whole_records(want, *records, *size);
    }
    fclose(f);
    return is;
}

int gfxmet_load(GfxMetList *l, const char *from, const char *code) {
    size_t n, more, bytes;
    *l = (GfxMetList){0};
    nvn_hmap *index = malloc(sizeof *index);
    if (!index || read_file(from, &HEAD_ANSWERS, &l->answers, &n, &more) != GOOD ||
        read_file(code, &HEAD_PROGRAMS, &l->programs, &bytes, &more) != GOOD) {
        free(index), gfxmet_unload(l);
        return 0;
    }
    nvn_hm_init(index, 32);
    l->index = index, l->n = n / ANSWERS;
    for (size_t at = 0; at < bytes; at += program_size(l->programs + at, bytes - at))
        nvn_hm_put(index, l->programs + at + 12, l->programs + at);
    l->n_programs = index->n;
    return 1;
}

int gfxmet_load_own(GfxMetList *l) {
    *l = (GfxMetList){0};
    plat_mutex_lock(&disk);             // not while a record is half written
    int ok = gfxmet_load(l, answers.path, programs.path);
    plat_mutex_unlock(&disk);
    return ok;
}

int gfxmet_at(const GfxMetList *l, size_t i, GfxMet *m) {
    const uint8_t *a = l->answers + i * ANSWERS, *p = nvn_hm_get(l->index, a + 4);
    *m = (GfxMet){.code_hash = a + 4, .input_id = a + 36, .answers = a + 68, .priority = a[ANSWERS - 1]};
    memcpy(&m->stage, a, 4);
    if (!p) return 0;
    memcpy(&m->stage, p, 4), memcpy(&m->length, p + 4, 4), memcpy(&m->c1_len, p + 8, 4);
    m->control = p + 44, m->code = p + PROGRAM, m->c1 = m->code + m->length;
    return 1;
}

void gfxmet_unload(GfxMetList *l) {
    if (l->index) forget(l->index);
    free(l->index), free(l->answers), free(l->programs), *l = (GfxMetList){0};
}

// ---- taking down

// Reads what earlier runs left in a file, and makes its end fit for more. 0: hands off, it may be good and unreadable.
static int take_up(File *f, uint8_t **records, size_t *whole) {
    size_t size;
    int is = read_file(f->path, f->head, records, whole, &size);
    if (is == FAILED) return give_up("read", f->path), 0;
    if (is == FOREIGN) {
        rt_log("gfx_met: %s is of another version and is begun anew", f->path);
        if (remove(f->path)) return give_up("remove", f->path), 0;
    }
    // Records after half a record would be out of step, so what a broken off run left of one goes.
    if (*whole != size && !plat_file_truncate(f->path, sizeof(Head) + *whole)) return give_up("mend", f->path), 0;
    return 1;
}

void gfxmet_open(const char *beside) {
    if (!beside || !*beside || answers.path[0]) return;
    const char *slash = plat_last_sep(beside);
    snprintf(folder, sizeof folder, "%.*s", slash ? (int)(slash - beside + 1) : 2, slash ? beside : "./");
    snprintf(answers.path, sizeof answers.path, "%sshader-answers.bin", folder);
    snprintf(programs.path, sizeof programs.path, "%sshader-programs.bin", folder);
    uint8_t *code = NULL, *met = NULL;
    size_t n_code, n_met;
    plat_mutex_lock(&lock);
    if (take_up(&programs, &code, &n_code) && take_up(&answers, &met, &n_met)) {
        for (size_t at = 0; at < n_code; at += program_size(code + at, n_code - at)) is_new(&programs.have, code + at + 12);
        for (size_t at = 0; at < n_met; at += ANSWERS)       // one whose program was lost is worth taking down again
            if (nvn_hm_get(&programs.have, met + at + 4)) is_new(&answers.have, met + at + 36);
        rt_log("gfx_met: %u shaders of %u programs were met before (%s)", answers.have.n, programs.have.n, answers.path);
        __atomic_store_n(&open, 1, __ATOMIC_RELAXED);
    }
    plat_mutex_unlock(&lock);
    free(code), free(met);
}

static uint8_t *append(File *f, size_t n) {                  // room for a record of n bytes; NULL: no memory
    if (f->n + n > f->room) {
        size_t room = f->n + n + f->room + (64 << 10);
        uint8_t *more = realloc(f->fresh, room);
        if (!more) return NULL;
        f->fresh = more, f->room = room;
    }
    f->n += n, f->n_fresh++;
    return f->fresh + f->n - n;
}

void gfxmet_note(const GfxMet *m) {
    if (!__atomic_load_n(&open, __ATOMIC_RELAXED)) return;
    plat_mutex_lock(&lock);
    if (open && is_new(&answers.have, m->input_id)) {
        uint32_t head[3] = {m->stage, m->length, m->c1_len};
        uint8_t *p = NULL, *a = append(&answers, ANSWERS);
        int add = is_new(&programs.have, m->code_hash);
        if (add) p = append(&programs, PROGRAM + (size_t)m->length + m->c1_len);
        if (a) {
            memcpy(a, &m->stage, 4), memcpy(a + 4, m->code_hash, 32), memcpy(a + 36, m->input_id, 32);
            memcpy(a + 68, m->answers, GFXPR_ANSWERS), a[ANSWERS - 1] = (uint8_t)m->priority;
        }
        if (p) {
            memcpy(p, head, 12), memcpy(p + 12, m->code_hash, 32), memcpy(p + 44, m->control, GFXPR_CONTROL);
            memcpy(p + PROGRAM, m->code, m->length);
            memcpy(p + PROGRAM + m->length, m->c1, m->c1_len);
        }
        if (!a || (add && !p)) give_up("hold what goes to", answers.path);
    }
    plat_mutex_unlock(&lock);
}

static int write_end(const File *f, const uint8_t *records, size_t n) {
    FILE *to = n ? fopen(f->path, "ab") : NULL;
    if (!to) return !n;
    int ok = !plat_fseek64(to, 0, SEEK_END);
    if (ok && !plat_ftell64(to)) ok = fwrite(f->head, sizeof *f->head, 1, to) == 1;
    ok = ok && fwrite(records, 1, n, to) == n;
    return !fclose(to) && ok;
}

void gfxmet_write(void) {
    if (!__atomic_load_n(&open, __ATOMIC_RELAXED)) return;
    plat_mutex_lock(&disk);
    plat_mutex_lock(&lock);             // not held while writing: who draws waits for it
    File a = answers, p = programs;
    int go = open;
    answers.fresh = programs.fresh = NULL, answers.n = answers.room = programs.n = programs.room = 0;
    answers.n_fresh = programs.n_fresh = 0;
    plat_mutex_unlock(&lock);
    // Programs first, and nothing more after a failure: answers would lack their program, or follow half a record.
    const File *bad = !go ? NULL : !write_end(&p, p.fresh, p.n) ? &p : !write_end(&a, a.fresh, a.n) ? &a : NULL;
    if (bad) {
        plat_mutex_lock(&lock);
        give_up("write", bad->path);
        plat_mutex_unlock(&lock);
    } else if (go && a.n) {
        rt_log("gfx_met: %u more shaders and %u programs recorded, %u in all", a.n_fresh, p.n_fresh, a.have.n);
    }
    plat_mutex_unlock(&disk);
    free(a.fresh), free(p.fresh);
}

// ---- what to make ahead

int gfxmet_prepared_write(const char *dir, const GfxWarmEnt *e, size_t n) {
    char path[PLAT_PATH_MAX + 32];
    snprintf(path, sizeof path, "%s/shader-prepared.bin", dir);
    uint8_t *f = calloc(sizeof(Head) + n * PREPARED, 1);
    if (!f) return 0;
    memcpy(f, &HEAD_PREPARED, sizeof(Head));
    for (size_t i = 0; i < n; i++) {
        uint8_t *r = f + sizeof(Head) + i * PREPARED;
        r[0] = e[i].stage, r[1] = e[i].prio, memcpy(r + 4, e[i].iid, 32);
    }
    int ok = plat_file_write_atomic(path, f, sizeof(Head) + n * PREPARED);
    free(f);
    return ok;
}

size_t gfxmet_prepared(const char *dir, GfxWarmEnt **e) {
    char path[PLAT_PATH_MAX + 32];
    snprintf(path, sizeof path, "%s/shader-prepared.bin", dir);
    uint8_t *f;
    size_t n, size;
    read_file(path, &HEAD_PREPARED, &f, &n, &size);
    n /= PREPARED, *e = n ? malloc(n * sizeof **e) : NULL;
    if (!*e) n = 0;
    for (size_t i = 0; i < n; i++) {
        const uint8_t *r = f + i * PREPARED;
        (*e)[i].stage = r[0], (*e)[i].prio = r[1], memcpy((*e)[i].iid, r + 4, 32);
    }
    free(f);
    return n;
}

size_t gfxmet_all(GfxWarmEnt **e) {
    *e = NULL;
    if (!answers.path[0]) return 0;
    GfxWarmEnt *ready;
    uint8_t *met;
    size_t bytes, size, n = 0, n_ready = gfxmet_prepared(folder, &ready);
    plat_mutex_lock(&disk);
    read_file(answers.path, &HEAD_ANSWERS, &met, &bytes, &size);
    plat_mutex_unlock(&disk);
    nvn_hmap seen = {.klen = 32};
    GfxWarmEnt *all = malloc((bytes / ANSWERS + n_ready + 1) * sizeof *all);
    for (size_t at = 0; all && at < bytes; at += ANSWERS)
        if (is_new(&seen, met + at + 36)) all[n].stage = met[at], all[n].prio = 0, memcpy(all[n++].iid, met + at + 36, 32);
    for (size_t i = 0; all && i < n_ready; i++)
        if (is_new(&seen, ready[i].iid)) all[n] = ready[i], all[n++].prio++;
    rt_log("gfx_met: %zu shaders to make ahead, %zu of them met in play, %zu prepared", n, bytes / ANSWERS, n_ready);
    forget(&seen), free(ready), free(met);
    return *e = all, n;
}
