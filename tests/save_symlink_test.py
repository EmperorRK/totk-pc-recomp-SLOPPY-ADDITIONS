"""Tests for symlink/junction profile and save directories (#1605, #1044).

Compiles the production platform layer (runtime/platform) and the save-transaction tree/commit helpers from runtime/fs_host.c
with minimal stubs, then exercises real OS symlinks (POSIX) or NTFS junctions
(Windows) across plat_fs_is_dir, make_dir, swap_in_inplace, and save_recover.

    python tests/save_symlink_test.py [--cc path/to/clang]
"""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

import platform_layer

ROOT = Path(__file__).resolve().parents[1]

HARNESS = r'''
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#define COPY_CHUNK (256u * 1024u)
static void sync_dir_of(const char *path) { (void)path; }
#else
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <unistd.h>
#define COPY_CHUNK (256u * 1024u)
static void sync_dir_of(const char *path) { (void)path; }
#endif

#include <assert.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "platform/platform.h"
#include "cfg.h"
#include "sha256.h"

// The calls of the save code that this test answers itself: a clock of which no two readings are the same, and no waiting.
#define plat_unix_time_ns test_unix_time_ns
#define plat_sleep_ms(ms) ((void)(ms))
static uint64_t test_unix_time_ns(void) {
    static uint64_t seq;
    return (1767225600ull + ++seq) * 1000000000ull;
}
static void rt_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}
const int rt_game_version = 143;
int cfg_int(const char *name) { (void)name; return 3; }
const char *cfg_get(const char *name) { (void)name; return NULL; }
static int fatal_hits = 0;
static _Noreturn void rt_fatal(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    fatal_hits++;
    exit(70);
}

FS_LIMITS

static char save_root[1100], work_root[1100];
static void need(int c, const char *m) { if (!c) rt_fatal("fs: %s", m); }
typedef struct { char *name; int kind; uint64_t size; } Listed;
typedef struct { Listed *e; int n, cap; } Listing;

static int listing_add(const char *name, int kind, uint64_t size, void *ctx) {
    Listing *l = ctx;
    if (l->n == l->cap) {
        l->cap = l->cap ? l->cap * 2 : 16;
        l->e = realloc(l->e, (size_t)l->cap * sizeof *l->e);
        need(l->e != NULL, "listing");
    }
    l->e[l->n++] = (Listed){strdup(name), kind, size};
    return 1;
}
static int list_dir(const char *dir, Listing *l) {
    *l = (Listing){0};
    return plat_fs_list(dir, listing_add, l);
}
static void listing_free(Listed *e, int n) {
    for (int i = 0; i < n; i++) free(e[i].name);
    free(e);
}
static char *join(const char *dir, const char *name) {
    size_t a = strlen(dir), b = strlen(name);
    char *p = malloc(a + 1 + b + 1);
    need(p != NULL, "path");
    memcpy(p, dir, a);
    p[a] = '/';
    memcpy(p + a + 1, name, b + 1);
    return p;
}

FS_DIR_SLICE
FS_TX_SLICE

static void write_bytes(const char *path, const char *data) {
    plat_fs_unlink(path);
    int err = 0;
    PlatFile *f = plat_fs_create(path, &err);
    assert(f != NULL);
    size_t n = strlen(data);
    assert(plat_file_pwrite(f, data, (uint32_t)n, 0) == (int64_t)n);
    plat_file_close(f);
}

static void read_bytes(const char *path, char *buf, size_t cap) {
    int err = 0;
    PlatFile *f = plat_fs_open(path, 0, &err);
    assert(f != NULL);
    int64_t n = plat_file_pread(f, buf, (uint32_t)(cap - 1), 0);
    assert(n >= 0);
    buf[n] = 0;
    plat_file_close(f);
}

int main(int argc, char **argv) {
    assert(argc == 7);
    const char *real_dir = argv[1];
    const char *dir_link = argv[2];
    const char *broken_link = argv[3];
    const char *reg_file = argv[4];
    const char *prof_dir = argv[5];
    const char *uid_target = argv[6];

    assert(plat_fs_is_dir(real_dir) == 1);
    assert(plat_fs_is_dir(dir_link) == 1);
    assert(plat_fs_kind(dir_link) == PLAT_FS_LINK);
    assert(plat_fs_is_dir(broken_link) == 0);
    assert(plat_fs_is_dir(reg_file) == 0);
    assert(plat_fs_is_dir("/nonexistent_totk_symlink_probe_path") == 0);

    assert(make_dir(dir_link) == 1);
    assert(make_dir(broken_link) == 0);
    assert(make_dir(reg_file) == 0);

    // Subdirectory inside a linked parent directory succeeds with make_dir.
    char sub[1100];
    snprintf(sub, sizeof sub, "%s/sub_inside_link", dir_link);
    assert(make_dir(sub) == 1);
    assert(plat_fs_is_dir(sub) == 1);

    // Exercise swap_in() and save_recover() with save_root = <prof>/save/<uid> as a link.
    snprintf(save_root, sizeof save_root, "%s/save/e94b3e15160cbfde92c08fd6f9918fe9", prof_dir);
    snprintf(tx_root, sizeof tx_root, "%s/save-tx", prof_dir);
    snprintf(backup_root, sizeof backup_root, "%s/save-backup", prof_dir);
    snprintf(work_root, sizeof work_root, "%s/work", tx_root);
    snprintf(new_root, sizeof new_root, "%s/new", tx_root);
    snprintf(old_root, sizeof old_root, "%s/old", tx_root);
    make_dirs(tx_root);
    make_dirs(backup_root);

    // Commit v1 via ready-1 into symlink/junction save_root.
    char r1[1100], r1s0[1100], r1s1[1100], p[1100];
    snprintf(r1, sizeof r1, "%s/ready-0000000001", tx_root);
    snprintf(r1s0, sizeof r1s0, "%s/slot_00", r1);
    snprintf(r1s1, sizeof r1s1, "%s/slot_01", r1);
    make_dirs(r1s0);
    make_dirs(r1s1);
    snprintf(p, sizeof p, "%s/progress.sav", r1s0); write_bytes(p, "v1-progress");
    snprintf(p, sizeof p, "%s/keep.sav", r1s1);     write_bytes(p, "unchanged");
    snprintf(ready_root, sizeof ready_root, "%s", r1);
    assert(swap_in() == 0);
    assert(plat_fs_kind(save_root) == PLAT_FS_LINK);
    assert(!exists(r1));
    char buf[64];
    snprintf(p, sizeof p, "%s/slot_00/progress.sav", uid_target); read_bytes(p, buf, sizeof buf);
    assert(strcmp(buf, "v1-progress") == 0);

    // Commit v2: modify slot_00/progress.sav, drop slot_01, add album/a.sav.
    char r2[1100], r2s0[1100], r2al[1100];
    snprintf(r2, sizeof r2, "%s/ready-0000000002", tx_root);
    snprintf(r2s0, sizeof r2s0, "%s/slot_00", r2);
    snprintf(r2al, sizeof r2al, "%s/album", r2);
    make_dirs(r2s0);
    make_dirs(r2al);
    snprintf(p, sizeof p, "%s/progress.sav", r2s0); write_bytes(p, "v2-progress");
    snprintf(p, sizeof p, "%s/a.sav", r2al);        write_bytes(p, "album-1");
    snprintf(ready_root, sizeof ready_root, "%s", r2);
    assert(swap_in() == 0);
    assert(plat_fs_kind(save_root) == PLAT_FS_LINK);
    snprintf(p, sizeof p, "%s/slot_00/progress.sav", uid_target); read_bytes(p, buf, sizeof buf);
    assert(strcmp(buf, "v2-progress") == 0);
    snprintf(p, sizeof p, "%s/album/a.sav", uid_target); read_bytes(p, buf, sizeof buf);
    assert(strcmp(buf, "album-1") == 0);
    snprintf(p, sizeof p, "%s/slot_01", uid_target);
    assert(!exists(p));

    // Simulated crash in swap_in() step 1 (before sync), followed by save_recover().
    char r3[1100], r3s0[1100];
    snprintf(r3, sizeof r3, "%s/ready-0000000003", tx_root);
    snprintf(r3s0, sizeof r3s0, "%s/slot_00", r3);
    make_dirs(r3s0);
    snprintf(p, sizeof p, "%s/progress.sav", r3s0); write_bytes(p, "v3-recovered");
    snprintf(ready_root, sizeof ready_root, "%s", r3);
    tx_crash_at = 1; tx_step = 0; tx_dead = 0;
    assert(swap_in() == -1);
    tx_crash_at = 0; tx_step = 0; tx_dead = 0;
    save_recover();
    assert(plat_fs_kind(save_root) == PLAT_FS_LINK);
    snprintf(p, sizeof p, "%s/slot_00/progress.sav", uid_target); read_bytes(p, buf, sizeof buf);
    assert(strcmp(buf, "v3-recovered") == 0);

    // At every interruption the published ready tree rolls forward; backups never mix two versions.
    snprintf(p, sizeof p, "%s/peer", uid_target); write_bytes(p, "v3-recovered");
    for (int k = 1; k < 40; k++) {
        char value[64], names[64][64], cutoff[64] = "";
        int count = probe_backup_names(names, 64, BK_COMMIT);
        if (count) snprintf(cutoff, sizeof cutoff, "%s", names[count - 1]);
        snprintf(value, sizeof value, "generation-%d", k);
        make_dirs(r3s0);
        snprintf(p, sizeof p, "%s/progress.sav", r3s0); write_bytes(p, value);
        snprintf(p, sizeof p, "%s/peer", r3); write_bytes(p, value);
        snprintf(ready_root, sizeof ready_root, "%s", r3);
        tx_step = tx_dead = 0; tx_crash_at = k;
        int result = swap_in(), died = tx_dead;
        tx_step = tx_dead = tx_crash_at = 0;
        assert(!result || died);
        save_recover();
        snprintf(p, sizeof p, "%s/slot_00/progress.sav", uid_target); read_bytes(p, buf, sizeof buf);
        assert(!strcmp(buf, value));
        snprintf(p, sizeof p, "%s/peer", uid_target); read_bytes(p, buf, sizeof buf);
        assert(!strcmp(buf, value));
        count = probe_backup_names(names, 64, BK_COMMIT);
        for (int j = 0; j < count; j++) {
            if (strcmp(names[j], cutoff) <= 0) continue;
            char *dir = join(backup_root, names[j]);
            char *one = join(dir, "peer"), *two = join(dir, "slot_00/progress.sav");
            assert(exists(one) && exists(two) && same_file(one, two));
            free(one); free(two); free(dir);
        }
        if (!died) break;
        assert(k < 39);
    }

    // Across volumes equal files have distinct identities. Only the changed slot may drive quicksave.
    snprintf(p, sizeof p, "%s/album", uid_target); make_dirs(p);
    snprintf(p, sizeof p, "%s/album/image", uid_target); write_bytes(p, "same");
    int files = 0, unchanged = 0;
    uint64_t written = 0;
    assert(!copy_tree(save_root, work_root, NULL, 0, &files, &unchanged, &written));
    files = unchanged = 0;
    changed_slot[0] = 0;
    assert(!copy_tree(work_root, new_root, save_root, 1, &files, &unchanged, &written));
    assert(files == 3 && unchanged == files && !changed_slot[0] && same_tree(new_root, save_root));
    assert(!remove_tree(new_root));
    snprintf(p, sizeof p, "%s/slot_00/progress.sav", work_root); write_bytes(p, "changed");
    files = unchanged = 0;
    assert(!copy_tree(work_root, new_root, save_root, 1, &files, &unchanged, &written));
    assert(files == 3 && unchanged == 2 && !strcmp(changed_slot, "slot_00"));

    // A cleanup interrupted after retirement must never replay the remaining album over the slot.
    char applied[1200];
    snprintf(applied, sizeof applied, "%s/applied", tx_root);
    assert(!move_dir(new_root, applied, MOVE_TRIES));
    snprintf(p, sizeof p, "%s/slot_00", applied); assert(!remove_tree(p));
    save_recover();
    snprintf(p, sizeof p, "%s/slot_00/progress.sav", uid_target);
    assert(exists(p) && !exists(applied));

    printf("save symlink test passed\n");
    return 0;
}
'''


def between(src: str, start: str, end: str) -> str:
    i = src.index(start)
    j = src.index(end, i)
    return src[i:j]


def extract_sources():
    fs_src = (ROOT / 'runtime/fs_host.c').read_text(encoding='utf-8')
    fs_dir = between(fs_src, '// ---- host directories', '// ---- save transactions')
    fs_tx_combined = between(fs_src, 'static char tx_root[1100]', '    if (exists(work_root)) {') + '    return;\n}\n'

    limits = '\n'.join(l for l in fs_src.splitlines() if l.startswith(('#define SAVE_BACKUPS_DEFAULT', '#define SAVE_BOOT_BACKUPS_DEFAULT')))
    names = 'static int probe_backup_names(' + between(fs_src, 'static int probe_backup_names(', '\n}\n').split('(', 1)[1] + '\n}\n'
    return fs_dir, fs_tx_combined + names, limits


def make_dir_link(link_path: Path, target_path: Path):
    if os.name == 'nt':
        import _winapi
        _winapi.CreateJunction(str(target_path), str(link_path))
    else:
        os.symlink(target_path, link_path)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--cc', default=os.environ.get('CC', 'clang'))
    args = p.parse_args()
    cc = shutil.which(args.cc) or args.cc
    if not shutil.which(cc) and not Path(cc).exists():
        sys.exit(f'compiler not found: {args.cc}')

    fs_dir, fs_tx, limits = extract_sources()
    src = (
        HARNESS.replace('FS_DIR_SLICE', fs_dir)
        .replace('FS_TX_SLICE', fs_tx)
        .replace('FS_LIMITS', limits)
    )

    with tempfile.TemporaryDirectory(prefix='totk-save-symlink-') as td:
        td_path = Path(td)
        c_file = td_path / 'harness.c'
        exe = td_path / ('harness.exe' if os.name == 'nt' else 'harness')
        c_file.write_text(src, encoding='utf-8')
        subprocess.run([cc, '-O2', '-Wall', '-Wextra', '-Wno-unused-function', '-Wno-unused-variable',
                        '-Wno-unused-but-set-variable', *platform_layer.flags(td_path), str(c_file), str(ROOT / 'runtime/sha256.c'), *map(str, platform_layer.sources()),
                        str(td_path / 'stub.c'), '-o', str(exe), *platform_layer.LIBS], check=True)

        real_dir = td_path / 'real_dir'
        real_dir.mkdir()
        dir_link = td_path / 'dir_link'
        make_dir_link(dir_link, real_dir)

        missing_target = td_path / 'missing_target'
        missing_target.mkdir()
        broken_link = td_path / 'broken_link'
        make_dir_link(broken_link, missing_target)
        missing_target.rmdir()

        reg_file = td_path / 'regular.txt'
        reg_file.write_text('hi', encoding='utf-8')

        prof_dir = td_path / 'profile'
        (prof_dir / 'save').mkdir(parents=True)
        # Set this to a directory on another volume to force the hard-link fallback.
        with tempfile.TemporaryDirectory(dir=os.environ.get('TOTK_TEST_SAVE_VOLUME') or td_path) as target:
            uid_target = Path(target)
            uid_link = prof_dir / 'save' / 'e94b3e15160cbfde92c08fd6f9918fe9'
            make_dir_link(uid_link, uid_target)

            res = subprocess.run([str(exe), str(real_dir), str(dir_link), str(broken_link),
                                  str(reg_file), str(prof_dir), str(uid_target)], check=False, text=True)
            sys.exit(res.returncode)


if __name__ == '__main__':
    main()
