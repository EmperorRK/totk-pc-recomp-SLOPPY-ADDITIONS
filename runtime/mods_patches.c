// Mod patches: a fix the setup makes from the player's own copy of a mod (installer/core/modparts.py; the first is Zgw,
// the recomp no-cel-shading changes for ZGW's Zelda) lives beside totk.exe in mod-patches/<id>/, never in the mods folder, so no
// reorder, re-merge or mod update moves it below its mod. <id>/patch.txt names the target mod's folder (target=), the
// menu text (label=) and every file of the target it was made from (source=<RomFS path> TAB <size> TAB <SHA-256>);
// <id>/romfs holds the files. rom_mods.c serves them directly above the target while the target is used, the patch is
// switched on and every source file still has its size and SHA-256. A patch is on unless its id is in
// TOTK_MOD_PATCHES_OFF; one with the line default=off is off unless its id is in TOTK_MOD_PATCHES_ON. A patch.txt line when=cel_off (ZgwSkin's)
// limits it further to runs that start with cel shading off (TOTK_CEL_SHADING = 0): the game picks its files once, at
// start, so a later change of that setting moves the patch in or out at the next start. A target whose files changed (a mod
// update) keeps its own files until the setup makes the patch again: a patch made for other files is no fix for these.
// A mod can have several patches (MOD_PATCHES_MAX); the menu shows their switches under the mod, with desc= as the
// description. Where two give the same file, the one with the higher order= (then the later folder name) serves it, and
// rom_mods.c logs it: whole files are served, never a mix of the two.
// The port's own changes to what a mod does (ModPatch.code) stand in the same list: code built into the game instead of
// files, listed under the mod whose files show it can use them, off by default and switched at once.
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <zstd.h>

#include "cfg.h"
#include "host.h"
#include "mods_list.h"
#include "platform/platform.h"
#include "sha256.h"

// 1 when the source line "<path>\t<size>\t<sha256>" names a file of romfs with that size and SHA-256.
static int patch_source_same(const char *romfs, const char *line, size_t len) {
    char rel[1024], hex[65];
    unsigned long long size;
    const char *t1 = memchr(line, '\t', len);
    if (!t1 || (size_t)(t1 - line) >= sizeof rel) return 0;
    snprintf(rel, sizeof rel, "%.*s", (int)(t1 - line), line);
    if (sscanf(t1 + 1, "%llu\t%64[0-9a-f]", &size, hex) != 2 || strlen(hex) != 64 || strstr(rel, "..")) return 0;
    char path[3200];
    if (snprintf(path, sizeof path, "%s/%s", romfs, rel) >= (int)sizeof path) return 0;
    PlatFile *f = plat_file_open(path);
    if (!f) return 0;
    PlatFileId id;
    if (!plat_file_id(f, &id) || id.size != size) {
        plat_file_close(f);
        return 0;
    }
    uint8_t *data = size ? malloc((size_t)size) : NULL;
    if (size && !data) {
        plat_file_close(f);
        return 0;
    }
    uint64_t off = 0;
    int ok = 1;
    while (off < size) {
        uint32_t chunk = size - off > (16u << 20) ? (16u << 20) : (uint32_t)(size - off);
        int64_t got = plat_file_pread(f, data + off, chunk, off);
        if (got <= 0) {
            ok = 0;
            break;
        }
        off += (uint64_t)got;
    }
    plat_file_close(f);
    int same = 0;
    if (ok) {
        uint8_t d[32];
        char got[65];
        sha256(data, (size_t)size, d);
        for (int i = 0; i < 32; i++) snprintf(got + 2 * i, 3, "%02x", d[i]);
        same = !strcmp(got, hex);
    }
    free(data);
    return same;
}

typedef struct { const char *line; size_t len; } PatchSrc;
typedef struct {
    const char *romfs;
    const PatchSrc *srcs;
    int count;
    int next;
    int bad;   // lowest failing index, or count while all match
} PatchSrcWork;

static void patch_source_worker(void *arg) {
    PatchSrcWork *w = arg;
    for (;;) {
        int i = __atomic_fetch_add(&w->next, 1, __ATOMIC_RELAXED);
        if (i >= w->count || i >= __atomic_load_n(&w->bad, __ATOMIC_RELAXED)) break;
        if (!patch_source_same(w->romfs, w->srcs[i].line, w->srcs[i].len)) {
            int cur = __atomic_load_n(&w->bad, __ATOMIC_RELAXED);
            while (i < cur && !__atomic_compare_exchange_n(&w->bad, &cur, i, 1, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {}
            break;
        }
    }
}

// Whether the switches in totk.ini have the patch folder name on.
static int patch_wanted(const char *name, int default_off) {
    return default_off ? mods_listed(cfg_get("TOTK_MOD_PATCHES_ON"), name) : !mods_listed(cfg_get("TOTK_MOD_PATCHES_OFF"), name);
}

// 1 when the patch.txt text has the whole line `want`.
static int patch_line(const char *txt, const char *want) {
    size_t n = strlen(want);
    for (const char *line = txt; *line;) {
        size_t len = strcspn(line, "\r\n");
        if (len == n && !memcmp(line, want, n)) return 1;
        line += len;
        line += strspn(line, "\r\n");
    }
    return 0;
}

int mods_patch_maps_used(const char *path) {
    char file[2400];
    if (snprintf(file, sizeof file, "%s/patch.txt", path) >= (int)sizeof file) return 1;
    uint64_t n = 0;
    char *txt = (char *)plat_file_read(file, &n);
    if (!txt) return 1;
    const char *name = strrchr(path, '/');
    int used = !patch_line(txt, "default=off") || patch_wanted(name ? name + 1 : path, 1);
    free(txt);
    return used;
}

typedef struct { const char *base; } PatchScan;

// One folder of mod-patches/: its patch.txt and romfs/, given to the mod it targets.
static int patch_scan_cb(const char *name, int kind, uint64_t size, void *ctx) {
    (void)size;
    const PatchScan *ps = ctx;
    if (kind != PLAT_FS_DIR || strlen(name) >= sizeof ((ModPatch *)0)->id) return 1;
    char path[2400], romfs[2400];
    if (snprintf(path, sizeof path, "%s/%s/patch.txt", ps->base, name) >= (int)sizeof path ||
        snprintf(romfs, sizeof romfs, "%s/%s/romfs", ps->base, name) >= (int)sizeof romfs || !plat_dir_exists(romfs))
        return 1;
    uint64_t n = 0;
    char *txt = (char *)plat_file_read(path, &n);
    if (!txt) return 1;
    ModInfo *m = NULL;
    for (const char *line = txt; *line && !m;) {   // target= first, then the rest of the file
        const char *end = strchr(line, '\n');
        size_t len = end ? (size_t)(end - line) : strlen(line);
        if (len && line[len - 1] == '\r') len--;
        if (len > 7 && !memcmp(line, "target=", 7))
            for (int i = 0; i < mod_list.n; i++)
                if (strlen(mod_list.at[i].name) == len - 7 && !memcmp(mod_list.at[i].name, line + 7, len - 7)) m = &mod_list.at[i];
        line = end ? end + 1 : line + strlen(line);
    }
    if (!m || m->patch_count >= MOD_PATCHES_MAX || !m->romfs[0]) {
        if (!m) rt_log("mods: patch %s: its mod is not in the mods folder; not used", name);
        else if (m->romfs[0]) rt_log("mods: patch %s: %s has %d patches already; not used", name, m->name, m->patch_count);
        free(txt);
        return 1;
    }
    ModPatch *grown = realloc(m->patches, (size_t)(m->patch_count + 1) * sizeof *grown);
    if (!grown) {
        free(txt);
        return 1;
    }
    m->patches = grown;
    ModPatch *p = &m->patches[m->patch_count++];
    memset(p, 0, sizeof *p);
    int sources = 0, cap = 0, same = 1;
    PatchSrc *srcs = NULL;
    for (const char *line = txt; *line;) {
        const char *end = strchr(line, '\n');
        size_t len = end ? (size_t)(end - line) : strlen(line);
        if (len && line[len - 1] == '\r') len--;
        if (len > 6 && !memcmp(line, "label=", 6)) snprintf(p->label, sizeof p->label, "%.*s", (int)(len - 6), line + 6);
        if (len > 5 && !memcmp(line, "desc=", 5)) snprintf(p->desc, sizeof p->desc, "%.*s", (int)(len - 5), line + 5);
        if (len > 6 && !memcmp(line, "order=", 6)) p->order = atoi(line + 6);
        if (len == 12 && !memcmp(line, "when=cel_off", 12)) p->cel_off = 1;
        if (len == 11 && !memcmp(line, "default=off", 11)) p->default_off = 1;
        if (len > 7 && !memcmp(line, "source=", 7)) {
            if (sources == cap) {
                int ncap = cap ? cap * 2 : 64;
                PatchSrc *ns = realloc(srcs, (size_t)ncap * sizeof *srcs);
                if (ns) srcs = ns, cap = ncap;
            }
            if (sources < cap) srcs[sources++] = (PatchSrc){line + 7, len - 7};
            else same = 0;
        }
        line = end ? end + 1 : line + strlen(line);
    }
    if (same && sources > 0) {
        PatchSrcWork w = {m->romfs, srcs, sources, 0, sources};
        int cpus = (int)plat_cpu_usable();
        int nthreads = cpus > 8 ? 8 : cpus;
        if (nthreads > sources) nthreads = sources;
        PlatThread *th[8] = {0};
        int spawned = 0;
        for (int t = 1; t < nthreads; t++)
            if ((th[spawned] = plat_thread_new(patch_source_worker, &w, "patch check"))) spawned++;
        patch_source_worker(&w);
        for (int t = 0; t < spawned; t++) plat_thread_join(th[t]);
        if (w.bad < sources) {
            same = 0;
            rt_log("mods: patch %s: %.*s of %s is not the file it was made from", name,
                   (int)strcspn(srcs[w.bad].line, "\t"), srcs[w.bad].line, m->name);
        }
    }
    free(srcs);
    free(txt);
    snprintf(p->romfs, sizeof p->romfs, "%s", romfs);
    snprintf(p->id, sizeof p->id, "%s", name);
    if (!p->label[0]) snprintf(p->label, sizeof p->label, "%s", name);
    p->want = patch_wanted(name, p->default_off);
    p->state = !sources || !same ? MOD_PATCH_STALE : p->want ? MOD_PATCH_ON : MOD_PATCH_OFF;
    p->start_state = p->state;
    p->idle = p->cel_off && cfg_bool("TOTK_CEL_SHADING");
    if (p->idle && p->state == MOD_PATCH_ON)
        rt_log("mods: patch %s: made for cel shading off, which is on at start; not used this run", name);
    rt_log("mods: patch %s for %s: %s (%d source files)", name, m->name,
           p->state == MOD_PATCH_ON ? "on" : p->state == MOD_PATCH_STALE ? "made from other files; not used"
           : p->default_off ? "off (its default)" : "switched off", sources);
    return 1;
}

// The patches of one mod, the lowest first: by patch.txt's order=, then by folder name, so the folder listing's order
// (which differs between file systems) never decides which patch wins a file.
static int patch_order(const void *a, const void *b) {
    const ModPatch *x = a, *y = b;
    return x->order != y->order ? (x->order > y->order) - (x->order < y->order) : strcmp(x->id, y->id);
}

// The port's own code patches, given to the mods that can use them.
static _Atomic unsigned code_live;   // bit ModPatch.code: its mod runs since the start
static _Atomic unsigned code_on;     // bit ModPatch.code: switched on

int mods_code_patch_on(int code) { return (atomic_load(&code_live) & atomic_load(&code_on)) >> code & 1; }

static const struct { int code; const char *id, *set; } code_patches[] = {   // set: the code sites it needs, NULL none
    {MOD_PATCH_POSE_WHEEL, "zgw-pose-wheel", "zgw_wheel"},
    {MOD_PATCH_POSE_PLAY, "zgw-pose-play", "anim_player"},
    {MOD_PATCH_FACE_PLAY, "zgw-face-play", "anim_player"},
    {MOD_PATCH_IDLE_POSES, "zgw-idle-poses", "anim_player"},
    {MOD_PATCH_AUTO_GEAR, "zgw-auto-gear", NULL},
    {MOD_PATCH_AUTO_HOOD, "zgw-auto-hood", "armor_sets"},
};

static char zgw_poses[2200];
const char *mods_zgw_poses(void) { return zgw_poses[0] ? zgw_poses : NULL; }

static void code_patch_add(ModInfo *m, int code, const char *id) {
    if (m->patch_count >= MOD_PATCHES_MAX) return;
    ModPatch *grown = realloc(m->patches, (size_t)(m->patch_count + 1) * sizeof *grown);
    if (!grown) return;
    m->patches = grown;
    ModPatch *p = &m->patches[m->patch_count++];
    memset(p, 0, sizeof *p);
    snprintf(p->id, sizeof p->id, "%s", id);
    snprintf(p->label, sizeof p->label, "%s", id);   // the menu has its own text for it
    p->code = code;
    p->default_off = 1;
    p->want = patch_wanted(p->id, 1);
    p->state = p->start_state = p->want ? MOD_PATCH_ON : MOD_PATCH_OFF;
    if (m->enabled && m->problem == MOD_OK) atomic_fetch_or(&code_live, 1u << p->code);
    if (p->want) atomic_fetch_or(&code_on, 1u << p->code);
    rt_log("mods: patch %s for %s: %s (built in)", p->id, m->name, p->want ? "on" : "off (its default)");
}

static void code_patches_scan(void) {
    for (int i = 0; i < mod_list.n; i++) {
        ModInfo *m = &mod_list.at[i];
        char path[2200];
        // ZGW, under whatever name: a merged folder or archive has its pose menu's list and its plugin too
        if (!m->romfs[0] || !(m->kind & MOD_SUBSDK) || m->without_code ||
            snprintf(path, sizeof path, "%s/PoseWheel/zgw-pose-wheel.json", m->romfs) >= (int)sizeof path ||
            !plat_file_exists(path))
            continue;
        if (!zgw_poses[0] && m->enabled && m->problem == MOD_OK) snprintf(zgw_poses, sizeof zgw_poses, "%s", path);
        for (size_t k = 0; k < sizeof code_patches / sizeof *code_patches; k++)
            if (!code_patches[k].set || rt_patch_set(code_patches[k].set) >= 0)   // built for this game version
                code_patch_add(m, code_patches[k].code, code_patches[k].id);
    }
}

void mods_patches_find(void) {
    code_patches_scan();
    char base[2100];
    if (!mods_beside_exe(base, sizeof base, "mod-patches") || !plat_dir_exists(base)) return;
    PatchScan ps = {base};
    plat_fs_list(base, patch_scan_cb, &ps);
    for (int i = 0; i < mod_list.n; i++)
        if (mod_list.at[i].patch_count > 1) qsort(mod_list.at[i].patches, (size_t)mod_list.at[i].patch_count, sizeof(ModPatch), patch_order);
}

// ---- texture heap room for mod patches (mods_patch_tex_kib)
// ZgwSkin's patch enlarges ZGW's textures for Zelda: her face colour from 512 to 2048, her eyes from 128 to 512, her
// skin's normal, occlusion and specular maps to the colour's size, and a full mip chain on every map. These textures
// stream into the game's TextureHeap. ZGW alone nearly fills that heap at its shipped size, so with the patch on and no
// texture pack growing it the game ran out of texture memory: armour in the inventory never finished loading and the
// panic Blood Moon came back again and again (issue #318). So the texture heap grows by what the patch's textures
// unpack to beyond the files they replace, every variant counted. mem_init sizes the pool before mods_scan runs
// (heap_growth.c settle_textures), so this reads the patches the way mods_peek_romfs reads the mods: without the
// source check, which only costs a stale patch some unused room.

// The bytes a .txtg file's surfaces unpack to (one zstd frame each, txtg.py has the layout); 0 when the file is
// missing or not a TexToGo texture. Reads only the header, surface size table and 18-byte zstd frame headers instead
// of loading the whole texture into memory.
static uint64_t txtg_unpacked(const char *path) {
    PlatFile *f = plat_file_open(path);
    if (!f) return 0;
    PlatFileId id;
    uint8_t hdr[0x50];
    if (!plat_file_id(f, &id) || id.size < sizeof hdr ||
        plat_file_pread(f, hdr, sizeof hdr, 0) != (int64_t)sizeof hdr || memcmp(hdr + 4, "6PK0", 4)) {
        plat_file_close(f);
        return 0;
    }
    uint32_t layers = (uint32_t)(hdr[12] | hdr[13] << 8), mips = hdr[14], count = layers * mips;
    uint64_t at = 0x50 + 12ull * count;
    if (!count || at > id.size) {
        plat_file_close(f);
        return 0;
    }
    uint8_t small[8 * 64];
    size_t tbytes = (size_t)count * 8;
    uint8_t *pairs = count <= 64 ? small : malloc(tbytes);
    if (!pairs || plat_file_pread(f, pairs, (uint32_t)tbytes, 0x50 + 4ull * count) != (int64_t)tbytes) {
        if (pairs != small) free(pairs);
        plat_file_close(f);
        return 0;
    }
    uint64_t sum = 0;
    for (uint32_t i = 0; i < count && at <= id.size; i++) {
        const uint8_t *pair = pairs + 8ull * i;
        uint32_t size = (uint32_t)(pair[0] | pair[1] << 8 | pair[2] << 16 | (uint32_t)pair[3] << 24);
        if (size > id.size - at) break;
        uint8_t fh[18];   // ZSTD_FRAMEHEADERSIZE_MAX
        uint32_t want = size < sizeof fh ? size : (uint32_t)sizeof fh;
        if (plat_file_pread(f, fh, want, at) != (int64_t)want) break;
        unsigned long long raw = ZSTD_getFrameContentSize(fh, want);
        if (raw != ZSTD_CONTENTSIZE_UNKNOWN && raw != ZSTD_CONTENTSIZE_ERROR) sum += raw;
        at += size;
    }
    if (pairs != small) free(pairs);
    plat_file_close(f);
    return sum;
}

typedef struct { const char *target; char romfs[2048]; } PatchTarget;

static void patch_target_cb(const char *name, const char *romfs, void *ctx) {
    PatchTarget *pt = ctx;
    if (!pt->romfs[0] && !strcmp(name, pt->target)) snprintf(pt->romfs, sizeof pt->romfs, "%s", romfs);
}

typedef struct { const char *patch_tex, *target_tex; uint64_t grow; } PatchTex;

static int patch_tex_cb(const char *name, int kind, uint64_t size, void *ctx) {
    (void)size;
    PatchTex *pt = ctx;
    size_t n = strlen(name);
    if (kind != PLAT_FS_FILE || n < 6 || strcasecmp(name + n - 5, ".txtg")) return 1;
    char a[2600], b[2600];
    if (snprintf(a, sizeof a, "%s/%s", pt->patch_tex, name) >= (int)sizeof a ||
        snprintf(b, sizeof b, "%s/%s", pt->target_tex, name) >= (int)sizeof b)
        return 1;
    uint64_t now = txtg_unpacked(a), was = txtg_unpacked(b);
    if (now > was) pt->grow += now - was;
    return 1;
}

static struct { const char *base; uint64_t kib; } PT;

// One folder of mod-patches/: its growth added to PT.kib when this start will use it (patch_scan_cb's rules but the
// source check: its target switched on, the patch not switched off, cel shading off for a when=cel_off patch).
static int patch_tex_dir_cb(const char *name, int kind, uint64_t size, void *ctx) {
    (void)size, (void)ctx;
    if (kind != PLAT_FS_DIR) return 1;
    char path[2400];
    if (snprintf(path, sizeof path, "%s/%s/patch.txt", PT.base, name) >= (int)sizeof path) return 1;
    uint64_t n = 0;
    char *txt = (char *)plat_file_read(path, &n);
    if (!txt) return 1;
    char target[256] = "";
    int cel_off = 0;
    for (const char *line = txt; *line;) {
        const char *end = strchr(line, '\n');
        size_t len = end ? (size_t)(end - line) : strlen(line);
        if (len && line[len - 1] == '\r') len--;
        if (len > 7 && len - 7 < sizeof target && !memcmp(line, "target=", 7))
            snprintf(target, sizeof target, "%.*s", (int)(len - 7), line + 7);
        if (len == 12 && !memcmp(line, "when=cel_off", 12)) cel_off = 1;
        line = end ? end + 1 : line + strlen(line);
    }
    int wanted = patch_wanted(name, patch_line(txt, "default=off"));
    free(txt);
    if (!wanted || !target[0] || (cel_off && cfg_bool("TOTK_CEL_SHADING"))) return 1;
    PatchTarget tg = {target, ""};
    mods_peek_romfs(patch_target_cb, &tg);   // only switched-on mods
    if (!tg.romfs[0]) return 1;
    char patch_tex[2400], target_tex[2100];
    if (snprintf(patch_tex, sizeof patch_tex, "%s/%s/romfs/TexToGo", PT.base, name) >= (int)sizeof patch_tex ||
        snprintf(target_tex, sizeof target_tex, "%s/TexToGo", tg.romfs) >= (int)sizeof target_tex ||
        !plat_dir_exists(patch_tex))
        return 1;
    PatchTex pt = {patch_tex, target_tex, 0};
    plat_fs_list(patch_tex, patch_tex_cb, &pt);
    uint64_t kib = (pt.grow + 1023) >> 10;
    if (kib) {
        PT.kib += kib;
        rt_log("mods: patch %s: its textures unpack to %llu KiB more than %s's; the texture heap grows by that",
               name, (unsigned long long)kib, target);
    }
    return 1;
}

uint64_t mods_patch_tex_kib(void) {
    static int done;
    if (done) return PT.kib;
    done = 1;
    char base[2100];
    if (!mods_beside_exe(base, sizeof base, "mod-patches") || !plat_dir_exists(base)) return 0;
    PT.base = base;
    plat_fs_list(base, patch_tex_dir_cb, NULL);
    PT.base = NULL;
    PT.kib = (PT.kib + 1023) & ~1023ull;   // whole MiB, as the setting is
    if (PT.kib && !rt_knob("PATCH_TEX_ROOM", "1")) {   // test switch: 0 leaves the room out (the #318 baseline)
        rt_log("mods: TOTK_PATCH_TEX_ROOM=0: the texture heap does not grow for the mod patches");
        PT.kib = 0;
    }
    return PT.kib;
}

// ---- the menu
void mods_set_patch(int i, int p, int on) {
    if (i < 0 || i >= mod_list.n || p < 0 || p >= mod_list.at[i].patch_count || mod_list.at[i].patches[p].state == MOD_PATCH_STALE) return;
    mod_list.at[i].patches[p].want = on != 0;
    mod_list.at[i].patches[p].state = on ? MOD_PATCH_ON : MOD_PATCH_OFF;
    int code = mod_list.at[i].patches[p].code;
    if (code) {   // one switch for every mod that lists it: they share the id in totk.ini
        for (int m = 0; m < mod_list.n; m++)
            for (int k = 0; k < mod_list.at[m].patch_count; k++)
                if (mod_list.at[m].patches[k].code == code)
                    mod_list.at[m].patches[k].want = on != 0, mod_list.at[m].patches[k].state = mod_list.at[i].patches[p].state;
        if (on) atomic_fetch_or(&code_on, 1u << code);
        else atomic_fetch_and(&code_on, ~(1u << code));
    }
    mods_write_keys();
}

// ZGW often lies in the mods folder twice, merged into another mod and switched off on its own. Both list the code
// patches, which are one set of switches, so the menu shows them once: under a mod that is used, else under one that is
// switched on but cannot run yet, else under one that is off; the first in the list of its kind.
int mods_code_patch_row(void) {
    int row = -1, best = -1;
    for (int i = 0; i < mod_list.n; i++) {
        const ModInfo *m = &mod_list.at[i];
        int has = 0, use = !m->enabled ? 0 : m->problem == MOD_OK ? 2 : 1;
        for (int k = 0; k < m->patch_count && !has; k++) has = m->patches[k].code != 0;
        if (has && use > best) row = i, best = use;
    }
    return row;
}

int mods_cel_patch_waiting(void) {
    int cel_on = cfg_own_bool("TOTK_CEL_SHADING") != 0;   // not what an effects bypass shows for a moment
    for (int i = 0; i < mod_list.n; i++)
        for (int k = 0; mod_list.at[i].enabled && k < mod_list.at[i].patch_count; k++) {
            const ModPatch *p = &mod_list.at[i].patches[k];
            if (p->cel_off && p->state == MOD_PATCH_ON && p->idle != cel_on) return 1;
        }
    return 0;
}

void mods_patches_reset(void) {
    for (int i = 0; i < mod_list.n; i++) free(mod_list.at[i].patches);
    atomic_store(&code_live, 0);
    atomic_store(&code_on, 0);
}
