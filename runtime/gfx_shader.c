// The game's shaders as the renderer gets them: from memory, from the cache on the disk (gfx_store.h) or from the
// translator (gfx_translator.h), and under what names (gfx_program.h). Translating takes 50 ms to some seconds, so a draw
// asks with gfx_shader_get_async, does without, and has it later; what was drawn in earlier runs is there from the start
// (gfx_ahead.c).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "gfx.h"
#include "gfx_met.h"
#include "gfx_program.h"
#include "gfx_reflect.h"
#include "gfx_store.h"
#include "gfx_translator.h"
#include "host.h"
#include "nvn_hmap.h"
#include "platform/platform.h"
#include "sha256.h"
#include "vk_color_grade.h"
#include "vk_scene.h"

struct GfxShader {
    uint8_t key[32], id[32];            // id 0: one of ours
    uint64_t code_id;
    uint32_t *spirv;
    uint64_t words;
    char *text;                         // its .res.json
    GfxReflection r;
    int is_tonemap;
    PlatOnce cel_once;
    const GfxShader *cel_off;
};

static uint64_t n_translated, n_failed, n_later;

static const GfxShader *fail(const uint8_t key[32], const char *why) {
    char hex[65] = "";
    if (key) gfxst_hex(key, hex);
    __atomic_add_fetch(&n_failed, 1, __ATOMIC_RELAXED);
    rt_log("gfx_shader: no shader %s: %s", hex, why);
    return NULL;
}

// ---- where things are

static void find_paths(void *unused) {
    (void)unused;
    char dir[PLAT_PATH_MAX] = "", up[PLAT_PATH_MAX], path[PLAT_PATH_MAX + 40] = "", cache[PLAT_PATH_MAX + 40] = "";
    char *slash = plat_exe_path(dir, sizeof dir) ? plat_last_sep(dir) : NULL;
    if (slash) *slash = 0, snprintf(cache, sizeof cache, "%s/shader-cache", dir);
    // The translator lies beside the game when it is installed, and above it in build/xlate where it was built.
    if (slash) snprintf(path, sizeof path, "%s/totk_xlate" PLAT_EXE_SUFFIX, dir);
    for (strcpy(up, slash ? dir : ""); slash && !plat_file_exists(path); *slash = 0) {
        if (!(slash = plat_last_sep(up))) {
            *path = 0;
            break;
        }
        snprintf(path, sizeof path, "%.*s/build/xlate/totk_xlate" PLAT_EXE_SUFFIX, (int)(slash - up), up);
    }
    const char *own = cfg_get("TOTK_XLATE"), *own_cache = cfg_get("TOTK_SHADER_CACHE");
    gfxst_open(own_cache && *own_cache ? own_cache : cache);
    gfxtr_open(own && *own ? own : path);
    gfxpr_open(own && *own ? own : path);
}
void gfx_shader_open(void) {
    static PlatOnce once = PLAT_ONCE_INIT;
    plat_once(&once, find_paths, NULL);
}

void gfx_shader_set_host(int float64, uint32_t sbuf_align, const uint32_t subgroup[3], uint32_t gather_bits, int zero_locals) {
    static int32_t done;
    GfxHost h = {float64, zero_locals, sbuf_align, {subgroup[0], subgroup[1], subgroup[2]}, gather_bits};
    gfx_shader_open();
    if (!plat_xchg32(&done, 1)) gfxtr_host(&h), gfxpr_host(&h);
}

// ---- shaders in memory

static PlatMutex lock = PLAT_MUTEX_INIT;
static nvn_hmap shaders = {.klen = 32};         // by cache key; one that is in it stays for good

static void release(GfxShader *s) {
    if (s) gfxre_free(&s->r), free(s->spirv), free(s->text), free(s);
}

static GfxShader *in_memory(const uint8_t key[32]) {
    plat_mutex_lock_shared(&lock);
    GfxShader *s = nvn_hm_get(&shaders, key);
    plat_mutex_unlock_shared(&lock);
    return s;
}
static GfxShader *enter(GfxShader *s) {         // s, or the one that somebody else entered meanwhile
    plat_mutex_lock(&lock);
    GfxShader *there = nvn_hm_get(&shaders, s->key);
    if (!there) nvn_hm_put(&shaders, s->key, s);
    plat_mutex_unlock(&lock);
    if (there) release(s);
    return there ? there : s;
}

// Every gradient sample (OpImageSampleExplicitLod with Grad) whose two gradients are each built from two components gets
// them transposed, dx = (a, c) and dy = (b, d) from dx = (a, b) and dy = (c, d), by two new OpCompositeConstruct before
// it. TotK's shaders fill a TXD's gradient registers per coordinate (du/dx, du/dy, dv/dx, dv/dy), and the translator
// (Ryujinx, InstEmitTexture EmitTxd) builds dx = (first two registers), dy = (last two) = (du/dx, du/dy) and
// (dv/dx, dv/dy): a mip level chosen from the wrong derivatives, too sharp on terrain faces turned across the screen,
// which crawled in patches that followed the faces (1.4.3, the Depths). TOTK_TXD_TRANSPOSE=0 turns it off.
// Applied to the SPIR-V after it is loaded, so the shader cache is untouched. Never twice: that would undo it.
enum { OP_COMPOSITE_CONSTRUCT = 80, OP_SAMPLE_EXPLICIT = 88, IO_GRAD = 4 };

static void patch_txd_transpose(uint32_t **spirv, uint64_t *words) {
    static int on = -1;
    static volatile int32_t n_logged;
    if (on < 0) {
        const char *e = cfg_get("TOTK_TXD_TRANSPOSE");
        on = !(e && *e == '0');
    }
    uint32_t *w = *spirv;
    uint64_t n = *words;
    if (!on || n < 5) return;
    uint32_t bound = w[3] < (1u << 20) ? w[3] : (1u << 20);
    uint64_t *cc = calloc(bound, sizeof *cc);   // word index of a 2-constituent OpCompositeConstruct defining the id
    int found = 0;
    if (!cc) return;
    for (uint64_t i = 5; i < n;) {
        uint32_t op = w[i] & 0xffff, len = w[i] >> 16;
        if (!len || i + len > n) goto out;
        if (op == OP_COMPOSITE_CONSTRUCT && len == 5 && w[i + 2] < bound) cc[w[i + 2]] = i;
        if (op == OP_SAMPLE_EXPLICIT && len >= 8 && w[i + 5] == IO_GRAD && w[i + 6] < bound && w[i + 7] < bound &&
            cc[w[i + 6]] && cc[w[i + 7]] && w[cc[w[i + 6]] + 1] == w[cc[w[i + 7]] + 1])
            found++;
        i += len;
    }
    if (!found) goto out;
    uint32_t *o = malloc((n + (uint64_t)found * 10) * sizeof *o);
    if (!o) goto out;
    uint64_t k = 0;
    uint32_t next = w[3];
    for (uint64_t i = 0; i < 5; i++) o[k++] = w[i];
    for (uint64_t i = 5; i < n;) {
        uint32_t op = w[i] & 0xffff, len = w[i] >> 16;
        if (op == OP_SAMPLE_EXPLICIT && len >= 8 && w[i + 5] == IO_GRAD && w[i + 6] < bound && w[i + 7] < bound &&
            cc[w[i + 6]] && cc[w[i + 7]] && w[cc[w[i + 6]] + 1] == w[cc[w[i + 7]] + 1]) {
            const uint32_t *dx = w + cc[w[i + 6]], *dy = w + cc[w[i + 7]];   // [hdr, type, id, a, b], [hdr, type, id, c, d]
            uint32_t ndx = next++, ndy = next++;
            o[k++] = 5u << 16 | OP_COMPOSITE_CONSTRUCT, o[k++] = dx[1], o[k++] = ndx, o[k++] = dx[3], o[k++] = dy[3];
            o[k++] = 5u << 16 | OP_COMPOSITE_CONSTRUCT, o[k++] = dx[1], o[k++] = ndy, o[k++] = dx[4], o[k++] = dy[4];
            for (uint32_t j = 0; j < len; j++) o[k++] = w[i + j];
            o[k - len + 6] = ndx, o[k - len + 7] = ndy;
        } else {
            for (uint32_t j = 0; j < len; j++) o[k++] = w[i + j];
        }
        i += len;
    }
    o[3] = next;
    free(w);
    *spirv = o, *words = k;
    if (plat_inc32(&n_logged) <= 4) rt_log("gfx_shader: %d gradient samples now read their derivatives per coordinate", found);
out:
    free(cc);
}

// Takes spirv and text, which are for free(). NULL: they are not a whole shader.
static GfxShader *make(uint32_t *spirv, uint64_t bytes, char *text, uint64_t text_size) {
    GfxShader *s = spirv && text && bytes % 4 == 0 ? calloc(1, sizeof *s) : NULL;
    if (s && gfxre_read(&s->r, spirv, bytes / 4, text, text_size)) return s->spirv = spirv, s->words = bytes / 4, s->text = text, s;
    free(s), free(spirv), free(text);
    return NULL;
}

static GfxShader *load(const uint8_t key[32], const uint8_t id[32]) {
    // Both files from the same place: a new translation, lying by itself, replaces a packed one that is damaged.
    for (int where = GFXST_PACKED; where <= GFXST_LOOSE; where++) {
        uint64_t size = 0, text_size = 0;
        char *text = (char *)gfxst_read(GFXST_REFLECTION, key, where, &text_size);
        if (!text) continue;
        GfxShader *s = make((uint32_t *)gfxst_read(GFXST_SPIRV, key, where, &size), size, text, text_size);
        if (!s) {
            static uint32_t n;
            if (__atomic_fetch_add(&n, 1, __ATOMIC_RELAXED) < 5) rt_log("gfx_shader: a shader in the cache is damaged (%02x%02x%02x%02x...) and is translated again", key[0], key[1], key[2], key[3]);
            continue;
        }
        memcpy(s->key, key, 32), memcpy(s->id, id, 32);
        patch_txd_transpose(&s->spirv, &s->words);
        if (s->r.stage == GFX_STAGE_FS) {       // the game's tonemap gives way to ours
            vk_scene_audit_shader(s->spirv, s->words, &s->is_tonemap);
            vk_hdr_shader_swap(&s->spirv, &s->words);
            vk_color_shader_swap(&s->spirv, &s->words);
        }
        return s;
    }
    return NULL;
}

// ---- asking

typedef struct {
    GfxProgram p;
    GfxShaderAnswers a;
    int named;                          // 0: nobody knows yet what the program asks for, and key is only a working key
    uint8_t id[32], key[32];
} Ask;

static void name(Ask *k) {
    GfxUse u;
    if ((k->named = gfxpr_use(k->p.hash, &u))) gfxpr_input_id(&k->p, &k->a, &u, k->id), gfxpr_key(k->id, k->key);
    else gfxpr_working_key(&k->p, &k->a, k->key);
}

static int make_ask(Ask *k, int stage, const uint8_t *control, const uint8_t *code, uint64_t size, const uint8_t *c1, const GfxShaderAnswers *a) {
    gfx_shader_open();
    const char *wrong = gfxpr_make(&k->p, stage, control, code, size, c1);
    if (!wrong && !*gfxst_dir()) wrong = "there is no folder for the cache";
    if (wrong) return fail(NULL, wrong), 0;
    memset(&k->a, 0, sizeof k->a);
    if (a) k->a = *a;
    name(k);
    return 1;
}

static const GfxShader *find(const Ask *k) {
    if (!k->named) return NULL;
    GfxShader *s = in_memory(k->key);
    return s ? s : (s = load(k->key, k->id)) ? enter(s) : NULL;
}

// Every shader a caller gets for a program: it learns which code it is of, and the next run that it was asked for.
static const GfxShader *met(const Ask *k, const GfxShader *s) {
    if (!s) return NULL;
    uint8_t answers[GFXPR_ANSWERS];
    if (!__atomic_load_n(&s->code_id, __ATOMIC_RELAXED)) {
        uint64_t id = 0;
        for (int i = 0; i < 8; i++) id = id << 8 | k->p.hash[i];
        __atomic_store_n(&((GfxShader *)s)->code_id, id, __ATOMIC_RELAXED);     // the same from whoever comes first
    }
    gfxpr_pack(&k->a, answers);
    gfxmet_note(&(GfxMet){.stage = (uint32_t)k->p.stage, .length = k->p.length, .c1_len = k->p.c1_len, .code_hash = k->p.hash, .input_id = s->id,
                          .answers = answers, .control = k->p.control, .code = k->p.code, .c1 = k->p.c1});
    return s;
}

// ---- translating

// The translator's two files get their lasting names. 0: they are gone.
static int rename_files(const uint8_t from[32], const uint8_t to[32]) {
    char a[PLAT_PATH_MAX + 80], b[PLAT_PATH_MAX + 80];
    int ok = 1;
    for (int kind = GFXST_SPIRV; kind <= GFXST_REFLECTION; kind++) {
        gfxst_path(kind, from, a, sizeof a), gfxst_path(kind, to, b, sizeof b);
        ok = ok && plat_file_replace(a, b);
        if (!ok) plat_file_delete(a);
    }
    return ok;
}

static const GfxShader *translate_now(Ask *k) {
    char hex[65], code[PLAT_PATH_MAX + 80], job[PLAT_PATH_MAX + 80], path[PLAT_PATH_MAX + 80], reply[1024];
    const uint32_t skip = k->p.stage == GFX_STAGE_CS ? 0 : 0x30;                // a graphics program has a head for the hardware
    // TOTK_XLATE_KEEP=1: the requests for last frame's positions stay in the cache folder, for totk_xlate --serve < x.job
    int keep = k->a.mvprev && rt_knob("XLATE_KEEP", "0");
    gfxst_hex(k->key, hex);
    snprintf(code, sizeof code, "%s/%s.code", gfxst_dir(), hex), snprintf(job, sizeof job, "%s/%s.job", gfxst_dir(), hex);
    plat_file_mkdir_p(gfxst_dir());
    if (!plat_file_write(code, k->p.code + skip, k->p.length - skip)) return fail(k->key, "its code cannot be written to the cache folder");
    char *request = gfxtr_request(&k->p, &k->a, k->key, code, gfxst_dir());
    int ok = request && gfxtr_ask(request, reply, sizeof reply);
    if (request && keep) plat_file_write(job, request, strlen(request));
    if (!keep) plat_file_delete(code);
    free(request);
    if (!ok) return fail(k->key, "the translator does not answer");
    int good = !strncmp(reply, "ok ", 3);
    for (int kind = GFXST_SPIRV; kind <= GFXST_REFLECTION; kind++) {
        gfxst_path(kind, k->key, path, sizeof path);
        if (good) plat_file_flush(path);
        else plat_file_delete(path);
    }
    if (!good) return fail(k->key, reply);

    GfxShader *s = load(k->key, k->id);
    if (!s) return fail(k->key, "what the translator wrote is not whole");
    if (!k->named) {
        gfxpr_input_id(&k->p, &k->a, &s->r.use, s->id), gfxpr_key(s->id, s->key);
        gfxpr_use_is(k->p.hash, &s->r.use, rename_files(k->key, s->key));      // written last: it says that the shader is there
    }
    gfxpr_keep(s->id, &k->p, &k->a);
    __atomic_add_fetch(&n_translated, 1, __ATOMIC_RELAXED);
    return enter(s);
}

// One at a time of each shader, and of each program as long as what it asks for is not known: the second then finds what
// the first made, perhaps for other answers that do not matter.
static const GfxShader *translate(Ask *k) {
    static PlatMutex mine = PLAT_MUTEX_INIT;
    static PlatCond done = PLAT_COND_INIT;
    static nvn_hmap busy = {.klen = 32};
    uint8_t what[32];
    int away = kern_core_away();
    memcpy(what, k->named ? k->key : k->p.hash, 32);
    plat_mutex_lock(&mine);
    while (nvn_hm_get(&busy, what)) plat_cond_wait(&done, &mine);
    nvn_hm_put(&busy, what, k);
    plat_mutex_unlock(&mine);
    if (!k->named) name(k);
    const GfxShader *s = find(k);
    if (!s) s = translate_now(k);
    plat_mutex_lock(&mine);
    nvn_hm_del(&busy, what);
    plat_mutex_unlock(&mine);
    plat_cond_broadcast(&done);
    kern_core_back(&away);
    return s;
}

const GfxShader *gfx_shader_get(int stage, const uint8_t *control, const uint8_t *code, uint64_t code_size, const uint8_t *c1, const GfxShaderAnswers *a) {
    Ask k;
    if (!make_ask(&k, stage, control, code, code_size, c1, a)) return NULL;
    const GfxShader *s = find(&k);
    return met(&k, s ? s : translate(&k));
}

// ---- later: a queue, and as many threads as there are translators

typedef struct Job {
    struct Job *next;
    int urgent;                         // somebody waits for it
    uint8_t key[32];
    Ask k;
    uint8_t copy[];                     // control section and code: the game may be done with its own by then
} Job;
static PlatMutex queue = PLAT_MUTEX_INIT;
static PlatCond more = PLAT_COND_INIT, less = PLAT_COND_INIT;
static Job *first, **last = &first;
static nvn_hmap jobs = {.klen = 32};            // by key, until they are done; or for good, when it did not work
static Job failed;

static Job *next_job(void) {
    Job **at = &first;
    while (*at && !(*at)->urgent) at = &(*at)->next;
    if (!*at) at = &first;
    Job *j = *at;
    if (j && !(*at = j->next)) last = at;
    return j;
}

static void work(void *unused) {
    (void)unused;
    for (;;) {
        Job *j;
        plat_mutex_lock(&queue);
        while (!(j = next_job())) plat_cond_wait(&more, &queue);
        plat_mutex_unlock(&queue);
        const GfxShader *s = translate(&j->k);
        plat_mutex_lock(&queue);
        if (s) nvn_hm_del(&jobs, j->key), n_later++;
        else nvn_hm_put(&jobs, j->key, &failed);
        plat_mutex_unlock(&queue);
        plat_cond_broadcast(&less);
        free(j);
    }
}

static int workers(void) {              // with queue held. 0: there is no thread for it
    static int n = -1;
    if (n < 0) {
        n = 0;
        for (int i = gfxtr_most(); i; i--) n += plat_thread_spawn(work, NULL, "xlate", 0) != 0;
        rt_log("gfx_shader: %d threads translate beside the game", n);
    }
    return n;
}

// What became of k: a shader, or *pending 1, or neither, when it cannot be had.
static const GfxShader *ask_later(Ask *k, int *pending) {
    const GfxShader *s = k->named ? in_memory(k->key) : NULL;
    if (s) return s;                    // nearly always, for every draw
    plat_mutex_lock_shared(&queue);
    const Job *there = nvn_hm_get(&jobs, k->key);
    plat_mutex_unlock_shared(&queue);
    if (there) return *pending = there != &failed, NULL;
    if ((s = find(k))) return s;
    Job *j = malloc(sizeof *j + GFXPR_CONTROL + k->p.length);
    if (j) {
        *j = (Job){.k = *k};
        memcpy(j->key, k->key, 32);     // k's own changes when its use becomes known
        memcpy(j->copy, k->p.control, GFXPR_CONTROL), memcpy(j->copy + GFXPR_CONTROL, k->p.code, k->p.length);
        j->k.p.control = j->copy, j->k.p.code = j->copy + GFXPR_CONTROL, j->k.p.c1 = j->k.p.code + k->p.length - k->p.c1_len;
        plat_mutex_lock(&queue);
        there = nvn_hm_get(&jobs, k->key);      // by another thread, since we looked
        int add = !there && workers();
        if (add) nvn_hm_put(&jobs, j->key, j), *last = j, last = &j->next;
        plat_mutex_unlock(&queue);
        if (add) plat_cond_signal(&more);
        else free(j);
        if (add || there) return *pending = there != &failed, NULL;
    }
    return translate(k);
}

const GfxShader *gfx_shader_get_async(int stage, const uint8_t *control, const uint8_t *code, uint64_t code_size, const GfxShaderAnswers *a, int *pending) {
    Ask k;
    *pending = 0;
    return make_ask(&k, stage, control, code, code_size, NULL, a) ? met(&k, ask_later(&k, pending)) : NULL;
}

const GfxShader *gfx_shader_await(int stage, const uint8_t *control, const uint8_t *code, uint64_t code_size, const GfxShaderAnswers *a) {
    Ask k;
    int pending = 0;
    if (!make_ask(&k, stage, control, code, code_size, NULL, a)) return NULL;
    const GfxShader *s = ask_later(&k, &pending);
    if (pending) {
        uint64_t start = perf_begin();
        Job *j;
        plat_mutex_lock(&queue);
        while ((j = nvn_hm_get(&jobs, k.key)) && j != &failed) j->urgent = 1, plat_cond_wait(&less, &queue);
        plat_mutex_unlock(&queue);
        perf_end(PERF_XLATE, start);
        if (!j) name(&k), s = find(&k);
    }
    return met(&k, s);
}

uint64_t gfx_shader_async_done(void) { return __atomic_load_n(&n_later, __ATOMIC_RELAXED); }
uint64_t gfx_shader_failures(void) { return __atomic_load_n(&n_failed, __ATOMIC_RELAXED); }
void gfx_shader_counts(uint64_t *keys, uint64_t *translated) { *keys = shaders.n, *translated = __atomic_load_n(&n_translated, __ATOMIC_RELAXED); }

// ---- by input id: what earlier runs drew

const GfxShader *gfx_shader_load_input(const uint8_t iid[32], int xlate) {
    uint8_t key[32];
    gfx_shader_open();
    gfxpr_key(iid, key);
    GfxShader *s = in_memory(key);
    if (s) return s;
    if ((s = load(key, iid))) return enter(s);
    Ask k;
    uint8_t *file = xlate ? gfxpr_kept(iid, &k.p, &k.a) : NULL;
    const GfxShader *made = NULL;
    if (file) name(&k), made = (made = find(&k)) ? made : translate(&k);
    free(file);
    return made;
}

const GfxShader *gfx_shader_load_private(const uint8_t iid[32], int *owned) {
    uint8_t key[32];
    gfx_shader_open();
    gfxpr_key(iid, key);
    GfxShader *s = in_memory(key);
    *owned = !s && (s = load(key, iid));
    return s;
}
void gfx_shader_release_private(const GfxShader *s) { release((GfxShader *)s); }

// ---- of our own

const GfxShader *gfx_shader_own(const uint32_t *spirv, uint64_t words, const char *res_json) {
    size_t n = strlen(res_json);
    uint32_t *code = malloc(words * 4 + 1);
    char *text = malloc(n + 1);
    if (!code || !text) rt_fatal("gfx_shader: out of memory");
    memcpy(code, spirv, words * 4), memcpy(text, res_json, n + 1);
    GfxShader *s = make(code, words * 4, text, n);
    if (!s) return NULL;
    Sha256 h;
    sha256_init(&h), sha256_update(&h, spirv, words * 4), sha256_update(&h, res_json, n), sha256_final(&h, s->key);
    return s;
}

static void make_smooth(void *shader) {
    GfxShader *s = shader;
    s->cel_off = vk_cel_make_variant(s, s->text);
}
const GfxShader *gfx_shader_cel_off(const GfxShader *s) {
    if (!s || s->r.stage != GFX_STAGE_FS) return NULL;
    plat_once(&((GfxShader *)s)->cel_once, make_smooth, (void *)s);
    return s->cel_off;
}

// ---- what one is

const uint8_t *gfx_shader_key(const GfxShader *s) { return s->key; }
const uint8_t *gfx_shader_input_id(const GfxShader *s) { return s->id; }
uint64_t gfx_shader_code_id(const GfxShader *s) { return s ? __atomic_load_n(&s->code_id, __ATOMIC_RELAXED) : 0; }
const uint32_t *gfx_shader_spirv(const GfxShader *s, uint64_t *words) { return words ? *words = s->words, s->spirv : s->spirv; }
const char *gfx_shader_reflection(const GfxShader *s) { return s->text; }
int gfx_shader_is_tonemap(const GfxShader *s) { return s && s->is_tonemap; }
int gfx_shader_stage(const GfxShader *s) { return s->r.stage; }
uint32_t gfx_shader_slot_mask(const GfxShader *s) { return s->r.use.slots; }
uint32_t gfx_shader_mvprev_banks(const GfxShader *s) { return s->r.mvprev_banks; }
int gfx_shader_resources(const GfxShader *s, int kind, const GfxShaderRes **res) {
    if (kind < 0 || kind >= GFX_RES_KINDS) return 0;
    if (res) *res = s->r.res[kind];
    return s->r.n[kind];
}
uint32_t gfx_shader_inputs(const GfxShader *s, GfxShaderIo io[32]) {
    if (io) memcpy(io, s->r.in, sizeof s->r.in);
    return s->r.in_mask;
}
uint32_t gfx_shader_outputs(const GfxShader *s, GfxShaderIo io[32]) {
    if (io) memcpy(io, s->r.out, sizeof s->r.out);
    return s->r.out_mask;
}

void gfx_shader_drop_memory(void) {
    plat_mutex_lock(&lock);
    for (uint32_t i = 0; i < shaders.cap; i++) release(shaders.vals[i]);
    free(shaders.keys), free(shaders.vals), nvn_hm_init(&shaders, 32);
    plat_mutex_unlock(&lock);
    gfxpr_forget();
}
