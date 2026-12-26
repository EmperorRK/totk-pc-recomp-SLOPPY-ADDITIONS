// The save backups (save_backup.h).
#include "save_backup.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "cfg.h"
#include "dirtree.h"
#include "host.h"
#include "platform/platform.h"

enum { TIME_LEN = 19, NAME_CAP = 64, WAIT_MS = 2000 };   // YYYYMMDD-HHMMSS-mmm

// ---- names
// Reads exactly n digits; -1 when there are fewer.
static int number_at(const char *s, int n) {
    int v = 0;
    for (int i = 0; i < n; i++) {
        if (s[i] < '0' || s[i] > '9') return -1;
        v = v * 10 + s[i] - '0';
    }
    return v;
}

static int is_time(const char *s) {
    if (strlen(s) < TIME_LEN || s[8] != '-' || s[15] != '-' || number_at(s + 16, 3) < 0) return 0;
    int year = number_at(s, 4), month = number_at(s + 4, 2), day = number_at(s + 6, 2);
    int hour = number_at(s + 9, 2), minute = number_at(s + 11, 2), second = number_at(s + 13, 2);
    if (year < 1 || month < 1 || month > 12 || day < 1 || hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 59)
        return 0;
    int longest = month == 2 ? 28 + (year % 4 == 0 && (year % 100 != 0 || year % 400 == 0)) : 30 + (month + month / 8) % 2;
    return day <= longest;
}

BackupName save_backup_name(const char *name) {
    static const struct { const char *reason; int kind; } reasons[] = {
        {"commit", BACKUP_COMMIT},   {"boot", BACKUP_START},        {"manual", BACKUP_KEPT},    {"pre-edit", BACKUP_KEPT},
        {"pre-import", BACKUP_KEPT}, {"pre-restore", BACKUP_KEPT}, {"pre-update", BACKUP_KEPT},
    };
    BackupName n = {0};
    if (!is_time(name)) return n;
    const char *s = name + TIME_LEN;
    size_t digits = *s == '-' ? strspn(s + 1, "0123456789") : 0;
    if (digits) {
        if (digits > 18) return n;
        unsigned long long number = strtoull(s + 1, NULL, 10);
        if (!number || (s[1] == '0' && digits != 3)) return n;   // 1 or 001, not 01
        n.number = number, s += 1 + digits;
    }
    if (!*s) {
        n.kind = BACKUP_COMMIT, n.bare = 1;
        return n;
    }
    for (size_t i = 0; i < sizeof reasons / sizeof *reasons; i++)
        if (*s == '-' && !strcmp(s + 1, reasons[i].reason)) n.kind = reasons[i].kind;
    return n;
}

int save_backup_order(const char *a, const char *b) {
    int order = strncmp(a, b, TIME_LEN);
    if (order) return order;
    unsigned long long x = save_backup_name(a).number, y = save_backup_name(b).number;
    return x != y ? (x < y ? -1 : 1) : strcmp(a, b);
}

const char *save_backup_game(int version) {
    switch (version) {
    case 110: return "1.1.0";
    case 121: return "1.2.1";
    case 143: return "1.4.3";
    default: return "unknown";
    }
}

// ---- the store
static int by_order(const void *a, const void *b) { return save_backup_order(((const TreeEntry *)a)->name, ((const TreeEntry *)b)->name); }

// The backups in the store, oldest first. 0 when it cannot be read whole: then nothing may be named or deleted by it.
static int backups(const BackupStore *store, TreeList *out) {
    int error = tree_list(store->folder, out), n = 0;
    if (error) {
        rt_log("fs: the save backups cannot be listed; none is made or deleted now");
        return 0;
    }
    for (int i = 0; i < out->count; i++) {
        TreeEntry e = out->entry[i];
        if (e.kind == PLAT_FS_DIR && strlen(e.name) < NAME_CAP && save_backup_name(e.name).kind) out->entry[n++] = e;
        else free(e.name);
    }
    out->count = n;
    if (n > 1) qsort(out->entry, (size_t)n, sizeof *out->entry, by_order);
    return 1;
}

static int kept_backups(int kind) {
    int n = cfg_int(kind == BACKUP_COMMIT ? "TOTK_SAVE_BACKUPS" : "TOTK_SAVE_BOOT_BACKUPS");
    if (kind == BACKUP_COMMIT && n < 1) n = 3;
    return n < 0 ? 0 : n > 50 ? 50 : n;
}

// Deletes a backup of the store, or with name NULL what is left of one whose deletion was cut off. It is renamed first,
// so that half a backup never stands there under a backup's name.
static void delete_backup(const BackupStore *store, const char *name) {
    char *going = tree_join(store->folder, ".deleted"), *path = name ? tree_join(store->folder, name) : NULL;
    tree_delete(going, 0, NULL);
    if (path && !tree_move(path, going, 0)) tree_delete(going, 0, NULL);   // one that is held counts again next time
    free(going), free(path);
}

static void delete_oldest(const BackupStore *store, int kind) {
    TreeList l;
    if (!backups(store, &l)) return;
    int over = -kept_backups(kind);
    for (int i = 0; i < l.count; i++) over += save_backup_name(l.entry[i].name).kind == kind;
    for (int i = 0; i < l.count && over > 0; i++) {
        if (save_backup_name(l.entry[i].name).kind != kind) continue;
        delete_backup(store, l.entry[i].name);
        over--;
    }
    tree_list_free(&l);
}

// ---- manifest.json
static int write_manifest(const char *folder, const BackupStore *store, const char *reason, const char *created, const TreeHash *h) {
    char text[512];
    int n = snprintf(text, sizeof text,
                     "{\n  \"format\": 1,\n  \"reason\": \"%s\",\n  \"created_utc\": \"%s\",\n  \"user\": \"%s\",\n"
                     "  \"game_version\": \"%s\",\n  \"hash\": \"%s\",\n  \"files\": %d,\n  \"size\": %llu\n}\n",
                     reason, created, store->user, store->game, h->hex, h->files, (unsigned long long)h->bytes);
    char *path = tree_join(folder, "manifest.json");
    int ok = n > 0 && n < (int)sizeof text && plat_file_write(path, text, (size_t)n) && plat_file_flush(path);
    free(path);
    return ok;
}

// The value of a key in the manifest, a string without its quotes or a number; "" when it has none.
static void manifest_value(const char *text, const char *key, char *out, size_t cap) {
    *out = 0;
    size_t n = strlen(key);
    for (const char *s = text; (s = strchr(s, '"')); s++) {
        if (strncmp(s + 1, key, n) || s[1 + n] != '"') continue;
        s += n + 2, s += strspn(s, " \t\r\n");
        if (*s != ':') continue;
        s++, s += strspn(s, " \t\r\n");
        s += *s == '"';
        size_t len = strcspn(s, "\"\\,\r\n}");
        if (len < cap) memcpy(out, s, len), out[len] = 0;
        return;
    }
}

// The hash of the save in a backup: 1 with *hex, 0 when the backup is not whole, -1 when it is another user's.
static int backup_hash(const BackupStore *store, const char *name, char hex[65]) {
    char *folder = tree_join(store->folder, name), *path = tree_join(folder, "manifest.json");
    uint64_t size = 0;
    char *text = (char *)plat_file_read(path, &size), format[8], user[64], hash[72];
    int found = 0;
    if (text && size <= 16384) {
        manifest_value(text, "format", format, sizeof format);
        manifest_value(text, "user", user, sizeof user);
        manifest_value(text, "hash", hash, sizeof hash);
        if (!strcmp(format, "1")) found = *user && strcmp(user, store->user) ? -1 : strlen(hash) == 64;
        if (found > 0) memcpy(hex, hash, 65);
    }
    TreeHash h;
    if (!found && save_backup_name(name).bare && !tree_hash(folder, &h) && h.files) memcpy(hex, h.hex, 65), found = 1;
    free(text), free(folder), free(path);
    return found;
}

// ---- making one
// The name of a new backup, after every one the game made even if the clock went back, and the time for its manifest.
static char *new_backup(const BackupStore *store, const TreeList *l, const char *reason, char created[32]) {
    uint64_t ms = plat_unix_time_ns() / 1000000u;
    struct tm t;
    plat_gmtime((int64_t)(ms / 1000u), &t);
    int year = t.tm_year + 1900, month = t.tm_mon + 1, thousandth = (int)(ms % 1000u);
    char when[TIME_LEN + 32];
    snprintf(created, 32, "%04d-%02d-%02dT%02d:%02d:%02d.%03dZ", year % 10000, month, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec, thousandth);
    snprintf(when, sizeof when, "%04d%02d%02d-%02d%02d%02d-%03d", year % 10000, month, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec, thousandth);
    unsigned long long number = 0;
    for (int i = l->count; i-- > 0;) {
        BackupName last = save_backup_name(l->entry[i].name);
        if (last.kind == BACKUP_KEPT) continue;
        if (strncmp(when, l->entry[i].name, TIME_LEN) <= 0) memcpy(when, l->entry[i].name, TIME_LEN), number = last.number + 1;
        break;
    }
    for (;; number++) {
        char name[NAME_CAP + 32];
        if (number) snprintf(name, sizeof name, "%.19s-%03llu-%s", when, number, reason);
        else snprintf(name, sizeof name, "%.19s-%s", when, reason);
        char *path = tree_join(store->folder, name);
        if (!tree_exists(path)) return path;
        free(path);
    }
}

int save_backup_take(const BackupStore *store, const char *save) {
    TreeList l;
    tree_make(store->folder);   // the player may have deleted it meanwhile
    if (!backups(store, &l)) return 0;
    char created[32], *path = new_backup(store, &l, "commit", created);
    tree_list_free(&l);
    TreeHash h;
    // without a manifest it is still the player's save: the store shows it as not whole
    if (tree_hash(save, &h) || !write_manifest(save, store, "commit", created, &h)) rt_log("fs: a save backup has no manifest");
    int moved = !tree_move(save, path, WAIT_MS);
    free(path);
    if (moved) delete_oldest(store, BACKUP_COMMIT);
    return moved;
}

void save_backup_start(const BackupStore *store, const char *save, const char *staging) {
    tree_delete(staging, WAIT_MS, NULL);   // of a start that ended early
    delete_backup(store, NULL);
    TreeHash now;
    TreeList l;
    if (!kept_backups(BACKUP_START) || !tree_exists(save) || tree_hash(save, &now) || !now.files || !backups(store, &l)) return;
    const char *same = NULL;
    for (int i = l.count; i-- > 0;) {
        char hex[65];
        if (backup_hash(store, l.entry[i].name, hex) <= 0) continue;
        if (!strcmp(hex, now.hex)) same = l.entry[i].name;
        break;   // the newest whole one decides
    }
    if (same) {
        rt_log("fs: boot snapshot skipped (save matches %s)", same);
        tree_list_free(&l);
        return;
    }
    char created[32], *path = new_backup(store, &l, "boot", created);
    tree_list_free(&l);
    TreeCopy copy = {.like = save, .durable = 1};   // hard links: a committed save's files are never written in place
    if (tree_copy(save, staging, &copy) || !write_manifest(staging, store, "boot", created, &now) || tree_move(staging, path, WAIT_MS)) {
        rt_log("fs: boot snapshot failed; skipped");
        tree_delete(staging, WAIT_MS, NULL);
    } else {
        rt_log("fs: boot snapshot %s (%d files, %.1f MiB)", path + strlen(store->folder) + 1, now.files, now.bytes / 1048576.0);
        delete_oldest(store, BACKUP_START);
    }
    free(path);
}
