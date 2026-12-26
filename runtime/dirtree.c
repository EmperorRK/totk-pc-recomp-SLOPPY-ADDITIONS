// Whole folders on the host (dirtree.h).
#include "dirtree.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "platform/platform.h"
#include "sha256.h"

enum { PIECE = 1 << 20, RETRY_MS = 50 };

static void *checked(void *p) {
    if (!p) rt_fatal("fs: out of memory for a folder");
    return p;
}

// ---- names and listings
char *tree_join(const char *folder, const char *name) {
    size_t a = strlen(folder), b = strlen(name) + 1;
    char *path = checked(malloc(a + 1 + b));
    memcpy(path, folder, a);
    path[a] = '/';
    return memcpy(path + a + 1, name, b), path;
}

int tree_exists(const char *path) { return plat_fs_kind(path) != PLAT_FS_MISSING; }

int tree_list_add(const char *name, int kind, uint64_t size, void *list) {
    TreeList *l = list;
    if (l->count == l->room) l->entry = checked(realloc(l->entry, (size_t)(l->room = l->room * 2 + 16) * sizeof *l->entry));
    l->entry[l->count++] = (TreeEntry){checked(strdup(name)), kind, size};
    return 1;
}

void tree_list_free(TreeList *l) {
    while (l->count) free(l->entry[--l->count].name);
    free(l->entry);
    *l = (TreeList){0};
}

int tree_list(const char *folder, TreeList *out) {
    *out = (TreeList){0};
    int error = plat_fs_list(folder, tree_list_add, out);
    if (error) tree_list_free(out);
    return error;
}

static int by_name(const void *a, const void *b) { return strcmp(((const TreeEntry *)a)->name, ((const TreeEntry *)b)->name); }

static int list_sorted(const char *folder, TreeList *out) {
    int error = tree_list(folder, out);
    if (out->count > 1) qsort(out->entry, (size_t)out->count, sizeof *out->entry, by_name);
    return error;
}

static const TreeEntry *entry_of(const TreeList *sorted, const char *name) {
    TreeEntry key = {.name = (char *)name};
    return sorted->count ? bsearch(&key, sorted->entry, (size_t)sorted->count, sizeof key, by_name) : NULL;
}

// ---- make, move, delete
int tree_make(const char *path) {
    if (plat_fs_is_dir(path)) return PLAT_FS_OK;
    size_t n = strlen(path);
    while (n && path[n - 1] != '/' && path[n - 1] != '\\') n--;   // the folder above
    while (n && (path[n - 1] == '/' || path[n - 1] == '\\')) n--;
    if (n && path[n - 1] != ':') {
        char *above = checked(strdup(path));
        above[n] = 0;
        int error = tree_make(above);
        free(above);
        if (error) return error;
    }
    int error = plat_fs_mkdir(path);
    return error == PLAT_FS_EXISTS && plat_fs_is_dir(path) ? PLAT_FS_OK : error;   // another thread was first
}

int tree_move(const char *from, const char *to, int wait_ms) {
    for (;; wait_ms -= RETRY_MS) {
        int error = plat_fs_rename(from, to, 1);
        if (error != PLAT_FS_BUSY || wait_ms <= 0) return error;
        plat_sleep_ms(RETRY_MS);
    }
}

static int delete_once(const char *path, char **stuck) {
    int kind = plat_fs_kind(path), error = PLAT_FS_OK;
    if (kind == PLAT_FS_MISSING) return PLAT_FS_OK;
    if (kind == PLAT_FS_DIR) {
        TreeList l;
        error = tree_list(path, &l);
        for (int i = 0; i < l.count; i++) {
            char *inside = tree_join(path, l.entry[i].name);
            int e = delete_once(inside, stuck);   // go on after a failure: what can go goes
            if (!error) error = e;
            free(inside);
        }
        tree_list_free(&l);
        if (!error) error = plat_fs_rmdir(path);
    } else {
        error = plat_fs_unlink(path);
        if (error && kind == PLAT_FS_LINK) error = plat_fs_rmdir(path);   // a link to a folder
    }
    if (error && stuck && !*stuck) *stuck = checked(strdup(path));
    return error;
}

int tree_delete(const char *path, int wait_ms, char **stuck) {
    for (;; wait_ms -= RETRY_MS) {
        if (stuck) *stuck = NULL;
        int error = delete_once(path, stuck);
        if (!error || wait_ms <= 0) return error;
        if (stuck) free(*stuck);
        plat_sleep_ms(RETRY_MS);
    }
}

// ---- files
// Reads the next piece of a file, whole except at the end; -1 on an error.
static int64_t next_piece(PlatFile *f, uint8_t *buf, uint64_t at) {
    int64_t have = 0;
    while (have < PIECE) {
        int64_t n = plat_file_pread(f, buf + have, (uint32_t)(PIECE - have), at + (uint64_t)have);
        if (n < 0) return -1;
        if (!n) break;
        have += n;
    }
    return have;
}

static int copy_file(const char *from, const char *to, TreeCopy *c) {
    int error = PLAT_FS_OK;
    PlatFile *in = plat_fs_open(from, 0, &error), *out = in ? plat_fs_create(to, &error) : NULL;
    uint8_t *buf = checked(malloc(PIECE));
    uint64_t at = 0;
    for (int64_t n = PIECE; out && !error && n == PIECE; at += (uint64_t)n) {
        n = next_piece(in, buf, at);
        if (n < 0 || (n && plat_file_pwrite(out, buf, (uint32_t)n, at) != n)) error = PLAT_FS_ERROR, n = 0;
    }
    if (out && !error && c->durable && !plat_file_fsync(out)) error = PLAT_FS_ERROR;
    free(buf);
    if (in) plat_file_close(in);
    if (out) plat_file_close(out);
    c->written += at;
    return error;
}

// Whether both files hold the same bytes; 0 when one cannot be read.
static int equal_files(const char *a, const char *b) {
    PlatFile *f = plat_fs_open(a, 0, NULL), *g = plat_fs_open(b, 0, NULL);
    PlatFileId x, y;
    int equal = f && g && plat_file_id(f, &x) && plat_file_id(g, &y) && x.size == y.size;
    if (equal && (x.volume != y.volume || x.file_id != y.file_id || !x.file_id)) {   // not one file under two names
        uint8_t *buf = checked(malloc(2 * PIECE));
        int64_t n = PIECE;
        for (uint64_t at = 0; equal && n == PIECE; at += PIECE) {
            n = next_piece(f, buf, at);
            equal = n >= 0 && next_piece(g, buf + PIECE, at) == n && !memcmp(buf, buf + PIECE, (size_t)n);
        }
        free(buf);
    }
    if (f) plat_file_close(f);
    if (g) plat_file_close(g);
    return equal;
}

// ---- copies
static int copy_folder(const char *from, const char *to, const char *like, int top, TreeCopy *c) {
    TreeList l, was = {0};
    int error = list_sorted(from, &l);
    if (!error) error = plat_fs_mkdir(to);
    if (like && list_sorted(like, &was)) like = NULL;
    if (!like) c->same = 0;
    int taken = 0;
    for (int i = 0; i < l.count && !error; i++) {
        const TreeEntry *e = &l.entry[i];
        if (e->kind == PLAT_FS_LINK) continue;
        const TreeEntry *old = entry_of(&was, e->name);
        if (old && old->kind != e->kind) old = NULL;
        taken++;
        char *source = tree_join(from, e->name), *target = tree_join(to, e->name), *twin = old ? tree_join(like, e->name) : NULL;
        int changed = c->files - c->equal;
        if (e->kind == PLAT_FS_DIR) {
            error = copy_folder(source, target, twin, 0, c);
            if (top && !*c->changed && c->files - c->equal > changed && strlen(e->name) < sizeof c->changed) strcpy(c->changed, e->name);
        } else {
            int equal = twin && equal_files(source, twin);
            if (!equal || plat_fs_link(twin, target)) error = copy_file(source, target, c);   // no link across volumes
            c->files++, c->equal += equal;
            if (!equal) c->same = 0;
        }
        free(source), free(target), free(twin);
    }
    if (taken != was.count) c->same = 0;   // something is gone
    tree_list_free(&l), tree_list_free(&was);
    if (!error && c->durable) plat_fs_sync_dir(to);
    return error;
}

int tree_copy(const char *from, const char *to, TreeCopy *c) {
    c->files = c->equal = 0, c->written = 0, *c->changed = 0;
    c->same = 1;
    return copy_folder(from, to, c->like, 1, c);
}

enum { MATCH_MS = 200 };

int tree_match(const char *from, const char *to, int durable) {
    TreeList want, have;
    int error = list_sorted(from, &want), changed = 0;
    if (error) return error;
    error = list_sorted(to, &have);
    for (int i = 0; i < have.count && !error; i++) {
        const TreeEntry *keep = entry_of(&want, have.entry[i].name);
        if (keep && keep->kind == have.entry[i].kind && keep->kind != PLAT_FS_LINK) continue;
        char *gone = tree_join(to, have.entry[i].name);
        error = tree_delete(gone, MATCH_MS, NULL), changed = 1;
        free(gone);
    }
    for (int i = 0; i < want.count && !error; i++) {
        const TreeEntry *e = &want.entry[i], *old = entry_of(&have, e->name);
        if (e->kind == PLAT_FS_LINK) continue;
        char *source = tree_join(from, e->name), *target = tree_join(to, e->name);
        int there = old && old->kind == e->kind;
        if (e->kind == PLAT_FS_DIR) {
            if (!there) error = plat_fs_mkdir(target), changed = 1;
            if (!error) error = tree_match(source, target, durable);
        } else if (!there || !equal_files(source, target)) {
            TreeCopy c = {.durable = durable};
            if (there) error = tree_delete(target, MATCH_MS, NULL);
            if (!error && plat_fs_link(source, target)) error = copy_file(source, target, &c);
            changed = 1;
        }
        free(source), free(target);
    }
    tree_list_free(&want), tree_list_free(&have);
    if (!error && durable && changed) plat_fs_sync_dir(to);
    return error;
}

// ---- hash: for each file "F\0", its path from the top with '/' and a NUL, its size as 8 little-endian bytes, its bytes
static int hash_folder(Sha256 *sha, const char *folder, const char *below, uint8_t *buf, TreeHash *out) {
    TreeList l;
    int error = list_sorted(folder, &l);
    for (int i = 0; i < l.count && !error; i++) {
        const TreeEntry *e = &l.entry[i];
        if (e->kind == PLAT_FS_LINK || (!below && (!strcmp(e->name, "manifest.json") || !strcmp(e->name, "label.txt")))) continue;
        char *path = tree_join(folder, e->name), *name = below ? tree_join(below, e->name) : checked(strdup(e->name));
        if (e->kind == PLAT_FS_DIR) {
            error = hash_folder(sha, path, name, buf, out);
        } else {
            PlatFile *f = plat_fs_open(path, 0, &error);
            PlatFileId id;
            if (f && !plat_file_id(f, &id)) error = PLAT_FS_ERROR;
            if (f && !error) {
                uint8_t size[8];
                for (int k = 0; k < 8; k++) size[k] = (uint8_t)(id.size >> 8 * k);
                sha256_update(sha, "F", 2);
                sha256_update(sha, name, strlen(name) + 1);
                sha256_update(sha, size, sizeof size);
                uint64_t at = 0;
                for (int64_t n = PIECE; n == PIECE; at += (uint64_t)n) {
                    n = next_piece(f, buf, at);
                    if (n < 0) n = 0, error = PLAT_FS_ERROR;
                    sha256_update(sha, buf, (size_t)n);
                }
                if (at != id.size) error = PLAT_FS_ERROR;   // changed meanwhile
                out->files++, out->bytes += id.size;
            }
            if (f) plat_file_close(f);
        }
        free(path), free(name);
    }
    tree_list_free(&l);
    return error;
}

int tree_hash(const char *folder, TreeHash *out) {
    *out = (TreeHash){0};
    Sha256 sha;
    sha256_init(&sha);
    uint8_t *buf = checked(malloc(PIECE)), sum[32];
    int error = hash_folder(&sha, folder, NULL, buf, out);
    free(buf);
    sha256_final(&sha, sum);
    for (int i = 0; i < 32; i++) snprintf(out->hex + 2 * i, 3, "%02x", sum[i]);
    if (error) *out->hex = 0;
    return error;
}
