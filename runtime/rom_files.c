// The bytes behind the game's RomFS (rom_files.h).
#include "rom_files.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zstd.h>

#include "cfg.h"
#include "host.h"
#include "sarc.h"
#include "sha256.h"

enum { PART = 8 << 20, WHOLE_MAX = 64 << 20, UNPACKED_MAX = 256 << 20, THREADS = 8, DICTIONARIES = 4 };

RomIndex rom;
OverlayList overlays;

void rom_need(int ok, const char *what) {
    if (!ok) rt_fatal("RomFS: %s", what);
}

int rom_ends(const char *s, const char *tail) {
    size_t n = strlen(s), k = strlen(tail);
    return n >= k && !memcmp(s + n - k, tail, k);
}

// ---- several threads: each takes the next number until none are left
typedef struct { void (*item)(size_t, void *); void *ctx; size_t n, next; } Work;

static void work(void *arg) {
    Work *w = arg;
    for (;;) {
        size_t k = __atomic_fetch_add(&w->next, 1, __ATOMIC_RELAXED);
        if (k >= w->n) return;
        w->item(k, w->ctx);
    }
}

void rom_each(size_t n, void (*item)(size_t k, void *ctx), void *ctx, const char *thread_name) {
    Work w = {item, ctx, n, 0};
    size_t helpers = plat_cpu_usable(), worth = n / 64;   // a few items are not worth a thread
    helpers = helpers > THREADS ? THREADS - 1 : helpers ? helpers - 1 : 0;
    if (helpers > worth) helpers = worth;
    PlatThread *t[THREADS];
    for (size_t i = 0; i < helpers; i++) t[i] = plat_thread_new(work, &w, thread_name);
    work(&w);
    for (size_t i = 0; i < helpers; i++) if (t[i]) plat_thread_join(t[i]);
}

// ---- files on disk
int64_t rom_pread(PlatFile *f, void *buf, uint32_t n, uint64_t off) {
    mem_thaw((uintptr_t)buf, n);   // the system's write into a frozen page would fail, where the game's own would fault
    int64_t got = plat_file_pread(f, buf, n, off);
    if (got == -2) rt_log("RomFS: read of %u bytes into %p refused: the buffer is not writable", n, buf);
    return got;
}

int rom_stamp(const char *path, PlatFileId *id) {
    PlatFile *f = plat_file_open(path);
    if (!f) return 0;
    int ok = plat_file_id(f, id);
    plat_file_close(f);
    return ok;
}

int rom_same(const PlatFileId *a, const PlatFileId *b) {
    return a->volume == b->volume && a->file_id == b->file_id && a->size == b->size && a->write_time == b->write_time &&
           a->create_time == b->create_time;
}

int rom_sha(PlatFile *f, uint64_t off, uint64_t n, char hex[65]) {
    uint8_t *part = malloc(PART), sum[32];
    Sha256 h;
    sha256_init(&h);
    uint64_t done = 0;
    while (part && done < n) {
        int64_t got = plat_file_pread(f, part, n - done < PART ? (uint32_t)(n - done) : PART, off + done);
        if (got <= 0) break;
        sha256_update(&h, part, (size_t)got);
        done += (uint64_t)got;
    }
    int ok = part && done == n;
    free(part);
    sha256_final(&h, sum);
    *hex = 0;
    for (int i = 0; ok && i < 32; i++) snprintf(hex + 2 * i, 3, "%02x", sum[i]);
    return ok;
}

int rom_file_sha(const char *path, char hex[65]) {
    PlatFile *f = plat_file_open(path);
    PlatFileId id;
    *hex = 0;
    if (!f) return 0;
    int ok = plat_file_id(f, &id) && rom_sha(f, 0, id.size, hex);
    plat_file_close(f);
    return ok;
}

// ---- the image
static struct { char path[2048]; PlatFile *f; const uint8_t *map; } image;

const char *rom_image_path(void) { return image.path; }
const uint8_t *rom_image_map(void) { return image.map; }
PlatFile *rom_image_file(void) { return image.f; }
void rom_image_stamp(PlatFileId *id) { rom_need(plat_file_id(image.f, id), "file information"); }

void rom_image_open(const char *path, uint64_t size) {
    rom_need(snprintf(image.path, sizeof image.path, "%s", path) < (int)sizeof image.path, "image path");
    if (!(image.f = plat_file_open(path)))
        rt_fatal("RomFS image %s missing; put romfs.bin into the romfs folder next to totk or set TOTK_ROMFS", path);
    PlatFileId id;
    rom_image_stamp(&id);
    if (id.size != size)
        rt_fatal("RomFS image %s has %llu bytes, the index was built for %llu", path, (unsigned long long)id.size,
                 (unsigned long long)size);
    rt_log("RomFS image %s: size ok (%llu bytes)", path, (unsigned long long)size);
    const char *map = cfg_get("TOTK_ROMFS_MMAP");
    if (!map || !strcmp(map, "0")) return;
    image.map = plat_file_map(image.f);
    rt_log(image.map ? "RomFS: mapped read path enabled" : "RomFS: mapping failed; using positional reads");
}

void rom_image_verify(const char *sha256, const char *dir) {
    const char *how = cfg_get("TOTK_ROMFS_VERIFY"), *other = cfg_get("TOTK_ROMFS_PROOF_DIR");
    int always = how && !strcmp(how, "force");
    if (!always && (!how || strcmp(how, "full"))) return;
    char path[2100], proof[256], hex[65];
    rom_need(snprintf(path, sizeof path, "%s/.romfs-verified-v1", other && *other ? other : dir) < (int)sizeof path,
             "proof path");
    // the proof: the checksum, and the file it was found on
    PlatFileId id, after;
    rom_image_stamp(&id);
    int n = snprintf(proof, sizeof proof, "%s\n%llx %llx %llu %llu %llu\n", sha256, (unsigned long long)id.volume,
                     (unsigned long long)id.file_id, (unsigned long long)id.size, (unsigned long long)id.write_time,
                     (unsigned long long)id.create_time);
    uint64_t had_n = 0;
    uint8_t *had = always ? NULL : plat_file_read(path, &had_n);
    int done = had && had_n == (uint64_t)n && !memcmp(had, proof, (size_t)n);
    free(had);
    if (done) {
        rt_log("RomFS unchanged since its full SHA-256 check (%s)", path);
        return;
    }
    rt_log("RomFS: verifying the SHA-256 of %s (%llu bytes)", image.path, (unsigned long long)id.size);
    rom_need(rom_sha(image.f, 0, id.size, hex), "read of the image");
    if (strcmp(hex, sha256))
        rt_fatal("RomFS image %s has SHA-256 %s, the extraction recorded %s (extract it again)", image.path, hex, sha256);
    rom_image_stamp(&after);
    rom_need(rom_same(&id, &after), "image changed during verification");
    plat_file_write_atomic(path, proof, (size_t)n);
    rt_log("RomFS: image SHA-256 ok");
}

int rom_image_sha(uint64_t off, uint64_t n, char hex[65]) { return rom_sha(image.f, off, n, hex); }

int rom_image_read(void *buf, uint64_t n, uint64_t off) {
    for (uint64_t done = 0; done < n;) {
        uint64_t left = n - done;
        int64_t got = rom_pread(image.f, (uint8_t *)buf + done, left < WHOLE_MAX ? (uint32_t)left : WHOLE_MAX, off + done);
        if (got <= 0) return 0;
        done += (uint64_t)got;
    }
    return 1;
}

// ---- whole files
void *rom_original(uint64_t file, size_t *n) {
    if (file >= rom.n) return NULL;
    RomFile f = rom_file(&rom, file);
    void *p = f.size && f.size <= WHOLE_MAX ? malloc((size_t)f.size) : NULL;
    if (p && !rom_image_read(p, f.size, f.offset)) free(p), p = NULL;
    *n = p ? (size_t)f.size : 0;
    return p;
}

void *rom_served(const char *name, size_t *n, const char *keeps) {
    uint64_t file = rom_find_all(&rom, name), size = 0;
    const Overlay *o = overlay_find(&overlays, file, name);
    void *p = NULL;
    *n = 0;
    if (!o) p = rom_original(file, n);
    else if (o->id.size <= WHOLE_MAX && (p = plat_file_read(o->path, &size))) *n = (size_t)size;
    if (!p && keeps) rt_log(o || file != ROM_NONE ? "RomFS: cannot read %s; %s" : "RomFS: %s missing; %s", name, keeps);
    return p;
}

Overlay *rom_make(const char *name, void *out, size_t n, const char *sub, const char *what, const char *keeps) {
    char dir[2100], path[2200];
    const char *slash = strrchr(name, '/');
    rom_need(snprintf(dir, sizeof dir, "%s/%s", rt_config()->profile, sub) < (int)sizeof dir &&
             snprintf(path, sizeof path, "%s/%s", dir, slash ? slash + 1 : name) < (int)sizeof path, "path of a made file");
    plat_file_mkdir_p(dir);
    // The same bytes from an earlier start stay, so that the file keeps its times and rom_sizes.c sees nothing new.
    uint64_t had_n = 0;
    void *had = plat_file_read(path, &had_n);
    int ok = (had && had_n == n && !memcmp(had, out, n)) || plat_file_write(path, out, n);
    free(had);
    free(out);
    PlatFileId id;
    if (!ok || !rom_stamp(path, &id)) {
        rt_log("RomFS: cannot write %s; %s", path, keeps);
        return NULL;
    }
    uint64_t file = rom_find(&rom, name);
    int over = overlay_find(&overlays, file, name) != NULL;
    if (what)
        rt_log("RomFS overlay: %s (%zu bytes, %s) replaces %s", path, n, what, over ? "the mod's file" : "the original");
    return overlay_serve(&overlays, file, name, path, &id);
}

// ---- zstd
static struct {
    PlatMutex lock;
    int read, n;
    struct { char *name; ZSTD_DDict *unpack; ZSTD_CDict *pack; unsigned id; void *bytes; size_t size; } at[DICTIONARIES];
} dict = {.lock = PLAT_MUTEX_INIT};

static uint8_t *unpack(const void *z, size_t n, const ZSTD_DDict *with, size_t *out_n) {
    unsigned long long size = ZSTD_getFrameContentSize(z, n);
    if (size == ZSTD_CONTENTSIZE_UNKNOWN || size == ZSTD_CONTENTSIZE_ERROR || size > UNPACKED_MAX) return NULL;
    uint8_t *out = malloc((size_t)size + 1);
    ZSTD_DCtx *c = ZSTD_createDCtx();
    size_t got = !out || !c ? (size_t)-1 : with ? ZSTD_decompress_usingDDict(c, out, (size_t)size, z, n, with)
                                                : ZSTD_decompressDCtx(c, out, (size_t)size, z, n);
    ZSTD_freeDCtx(c);
    if (got == size) {
        *out_n = got;
        return out;
    }
    free(out);
    return NULL;
}

static void add_dictionary(const char *name, const uint8_t *data, size_t size, void *ctx) {
    (void)ctx;
    if (dict.n == DICTIONARIES || !rom_ends(name, ".zsdic")) return;
    ZSTD_DDict *d = ZSTD_createDDict(data, size);
    char *called = strdup(name);
    void *bytes = malloc(size);
    if (!d || !called || !bytes) {
        ZSTD_freeDDict(d), free(called), free(bytes);
        return;
    }
    memcpy(bytes, data, size);
    dict.at[dict.n].name = called, dict.at[dict.n].unpack = d, dict.at[dict.n].id = ZSTD_getDictID_fromDDict(d);
    dict.at[dict.n].bytes = bytes, dict.at[dict.n++].size = size;
}

int rom_dictionaries(void) {
    plat_mutex_lock(&dict.lock);
    if (!dict.read) {
        size_t n, raw_n;
        void *z = rom_served("Pack/ZsDic.pack.zs", &n, "files packed with its dictionaries stay as they are");
        uint8_t *raw = z ? unpack(z, n, NULL, &raw_n) : NULL;   // this one is packed without
        if (raw) sarc_each(raw, raw_n, add_dictionary, NULL);
        free(z), free(raw);
        dict.read = 1;
    }
    plat_mutex_unlock(&dict.lock);
    return dict.n;
}

uint8_t *rom_unpack(const void *z, size_t n, size_t *out_n) {
    unsigned id = ZSTD_getDictID_fromFrame(z, n);
    *out_n = 0;
    if (!id) return unpack(z, n, NULL, out_n);
    for (int i = rom_dictionaries() - 1; i >= 0; i--)
        if (dict.at[i].id == id) return unpack(z, n, dict.at[i].unpack, out_n);
    return NULL;
}

void *rom_pack(const void *raw, size_t n, const char *dictionary, size_t *out_n) {
    const ZSTD_CDict *with = NULL;
    for (int i = dictionary ? rom_dictionaries() - 1 : -1; i >= 0 && !with; i--) {
        if (!rom_ends(dict.at[i].name, dictionary)) continue;
        plat_mutex_lock(&dict.lock);
        if (!dict.at[i].pack) dict.at[i].pack = ZSTD_createCDict(dict.at[i].bytes, dict.at[i].size, 1);
        with = dict.at[i].pack;
        plat_mutex_unlock(&dict.lock);
    }
    *out_n = 0;
    if (dictionary && !with) return NULL;
    size_t room = ZSTD_compressBound(n);
    void *out = malloc(room);
    ZSTD_CCtx *c = ZSTD_createCCtx();
    size_t got = !out || !c ? (size_t)-1 : with ? ZSTD_compress_usingCDict(c, out, room, raw, n, with)
                                                : ZSTD_compressCCtx(c, out, room, raw, n, 3);
    ZSTD_freeCCtx(c);
    if (ZSTD_isError(got)) {
        free(out);
        return NULL;
    }
    *out_n = got;
    return out;
}
