#include "gfx_program.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "gfx_store.h"
#include "host.h"
#include "nvn_hmap.h"
#include "platform/platform.h"
#include "sha256.h"

enum { INPUT_VERSION = 1, KEY_VERSION = 4, USE_VERSION = 1 };    // another one drops all kept inputs; all shaders; all uses
static uint8_t translator[32];

// ---- names

static void named(Sha256 *s, const char *magic, uint32_t version) {
    sha256_init(s), sha256_update(s, magic, 4);
    if (version) sha256_update(s, &version, 4);
}

const char *gfxpr_make(GfxProgram *p, int stage, const uint8_t *control, const uint8_t *code, uint64_t size, const uint8_t *c1) {
    uint32_t at, length, word = (uint32_t)stage;
    if (stage != GFX_STAGE_VS && stage != GFX_STAGE_FS && stage != GFX_STAGE_CS) return "its stage is not translated";
    memcpy(&at, control + 0x700, 4), memcpy(&length, control + 0x704, 4);
    if (!code || length > size || at > length || !length || (stage != GFX_STAGE_CS && length <= 0x30)) return "its control section is wrong";
    *p = (GfxProgram){.stage = stage, .length = length, .c1_len = length - at, .control = control, .code = code, .c1 = c1 ? c1 : code + at};
    Sha256 s;
    uint64_t all = length;
    sha256_init(&s), sha256_update(&s, &word, 4), sha256_update(&s, control, GFXPR_CONTROL);
    sha256_update(&s, &all, 8), sha256_update(&s, code, length);
    sha256_update(&s, &p->c1_len, 4), sha256_update(&s, p->c1, p->c1_len);
    sha256_final(&s, p->hash);
    return NULL;
}

void gfxpr_pack(const GfxShaderAnswers *a, uint8_t out[GFXPR_ANSWERS]) {
    static const GfxShaderAnswers none;
    if (!a) a = &none;
    memcpy(out, a->tex_type, 32), memcpy(out + 32, a->img_type, 32), memcpy(out + 64, a->img_format, 32);
    memcpy(out + 96, a->attr_type, 32), memcpy(out + 128, a->frag_out_type, 8);
    memcpy(out + 136, a->local, 6), memcpy(out + 142, &a->shared_bytes, 4);
    out[146] = (uint8_t)(a->depth_minus_w | (a->mvprev ? 0x80 : 0));
}
void gfxpr_unpack(const uint8_t in[GFXPR_ANSWERS], GfxShaderAnswers *a) {
    memset(a, 0, sizeof *a);
    memcpy(a->tex_type, in, 32), memcpy(a->img_type, in + 32, 32), memcpy(a->img_format, in + 64, 32);
    memcpy(a->attr_type, in + 96, 32), memcpy(a->frag_out_type, in + 128, 8);
    memcpy(a->local, in + 136, 6), memcpy(&a->shared_bytes, in + 142, 4);
    a->depth_minus_w = in[146] & 0x7f, a->mvprev = in[146] >> 7;
}

void gfxpr_input_id(const GfxProgram *p, const GfxShaderAnswers *a, const GfxUse *u, uint8_t id[32]) {
    uint8_t all[GFXPR_ANSWERS];
    gfxpr_pack(a, all);
    for (int i = 0; i < 32; i++) {
        if (!(u->slots >> i & 1)) all[i] = all[32 + i] = all[64 + i] = 0;
        if (!(u->attrs >> i & 1)) all[96 + i] = 0;
        if (i < 8 && !(u->fouts >> i & 1)) all[128 + i] = 0;
    }
    all[146] &= 0x80;                   // the translator does not ask for depth_minus_w. mvprev is no answer but another shader
    Sha256 s;
    named(&s, "TKSI", INPUT_VERSION), sha256_update(&s, p->hash, 32), sha256_update(&s, all, sizeof all), sha256_final(&s, id);
}
void gfxpr_key(const uint8_t id[32], uint8_t key[32]) {
    Sha256 s;
    named(&s, "TKSK", KEY_VERSION), sha256_update(&s, translator, 32), sha256_update(&s, id, 32), sha256_final(&s, key);
}
void gfxpr_working_key(const GfxProgram *p, const GfxShaderAnswers *a, uint8_t key[32]) {
    uint8_t all[GFXPR_ANSWERS];
    Sha256 s;
    gfxpr_pack(a, all);
    named(&s, "TKSP", KEY_VERSION), sha256_update(&s, translator, 32), sha256_update(&s, p->hash, 32);
    sha256_update(&s, all, sizeof all), sha256_final(&s, key);
}
static void use_name(const uint8_t code_hash[32], uint8_t name[32]) {
    Sha256 s;
    named(&s, "TKSU", 0), sha256_update(&s, translator, 32), sha256_update(&s, code_hash, 32), sha256_final(&s, name);
}

// ---- uses. A draw with a new program asks for its use, and must not wait for the disk: opening a file takes 0.1 ms, but
// up to 40 while the translator and the pipeline cache write. So a thread reads all there are at the start. By then only
// their names are known, from which no code hash can be told: hence two tables.

static PlatMutex lock = PLAT_MUTEX_INIT;
static nvn_hmap known = {.klen = 32};           // code hash: a GfxUse, or none when it was looked for in vain
static const GfxUse none;
static nvn_hmap by_name = {.klen = 32};         // use name: a GfxUse. The thread's until all_read, then nobody changes it
static int all_read;

static int is_use(const uint8_t *file, uint64_t size, GfxUse *u) {
    uint32_t version;
    if (!file || size != 20 || memcmp(file, "TKUM", 4) || (memcpy(&version, file + 4, 4), version != USE_VERSION)) return 0;
    memcpy(u, file + 8, 12);
    return 1;
}

static void add_use(const uint8_t name[32], const uint8_t *file, uint64_t size, void *n_bad) {
    GfxUse *u = malloc(sizeof *u);
    if (u && is_use(file, size, u)) {
        if (!nvn_hm_get(&by_name, name)) nvn_hm_put(&by_name, name, u), u = NULL;       // the packed one comes first and stays
    } else {
        ++*(int *)n_bad;
    }
    free(u);
}
static void read_uses(void *unused) {
    (void)unused;
    int bad = 0;
    uint64_t start = plat_now_ms();
    plat_thread_priority(PLAT_PRIO_BELOW_NORMAL);
    gfxst_read_all(GFXST_USE, add_use, &bad);
    __atomic_store_n(&all_read, 1, __ATOMIC_RELEASE);
    rt_log("gfx_program: what %u programs ask for was read in %llu ms beside the start (%d files unusable)", by_name.n, (unsigned long long)(plat_now_ms() - start), bad);
}

static void learn(const uint8_t code_hash[32], const GfxUse *u) {        // u NULL: there is none
    GfxUse *own = u ? malloc(sizeof *own) : (GfxUse *)&none;
    if (!own) return;
    if (u) *own = *u;
    plat_mutex_lock(&lock);
    GfxUse *old = nvn_hm_put(&known, code_hash, own);
    if (old && old != &none) {
        if (u) *old = *u;               // kept, as nothing says that nobody reads it. The new one goes
        nvn_hm_put(&known, code_hash, old);
        if (u) free(own);
    }
    plat_mutex_unlock(&lock);
}

int gfxpr_use(const uint8_t code_hash[32], GfxUse *u) {
    plat_mutex_lock_shared(&lock);
    const GfxUse *at = nvn_hm_get(&known, code_hash);
    if (at) *u = *at;
    plat_mutex_unlock_shared(&lock);
    if (at) return at != &none;
    uint8_t name[32];
    int is;
    use_name(code_hash, name);
    if (__atomic_load_n(&all_read, __ATOMIC_ACQUIRE)) {
        if ((is = (at = nvn_hm_get(&by_name, name)) != NULL)) *u = *at;
    } else {
        uint64_t size;
        uint8_t *file = gfxst_read(GFXST_USE, name, GFXST_ANY, &size);
        is = is_use(file, size, u);
        free(file);
    }
    learn(code_hash, is ? u : NULL);
    return is;
}

void gfxpr_use_is(const uint8_t code_hash[32], const GfxUse *u, int write) {
    if (write) {
        uint8_t name[32], file[20] = {'T', 'K', 'U', 'M', USE_VERSION};
        use_name(code_hash, name), memcpy(file + 8, u, 12);
        gfxst_write(GFXST_USE, name, file, sizeof file);
    }
    learn(code_hash, u);
}

void gfxpr_forget(void) {               // by_name lacks what this run wrote: from now on the files are asked
    plat_mutex_lock(&lock);
    __atomic_store_n(&all_read, 0, __ATOMIC_RELEASE);
    for (uint32_t i = 0; i < known.cap; i++)
        if (known.vals[i] && known.vals[i] != &none) free(known.vals[i]);
    free(known.keys), free(known.vals), nvn_hm_init(&known, 32);
    plat_mutex_unlock(&lock);
}

// ---- the translator

static int blank_after(const char *p) {
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    return !*p;
}

void gfxpr_open(const char *program) {
    const char *own = cfg_get("TOTK_XLATE_ID"), *from = "TOTK_XLATE_ID";
    if (own && *own) {
        if (!gfxst_unhex(own, translator) || !blank_after(own + 64)) sha256(own, strlen(own), translator);
    } else {
        char path[PLAT_PATH_MAX + 8], hex[65];
        const char *dot = strrchr(program, '.'), *slash = plat_last_sep(program);
        snprintf(path, sizeof path, "%.*s.id", dot && dot > slash ? (int)(dot - program) : (int)strlen(program), program);
        uint64_t size;
        char *id = (char *)plat_file_read(path, &size);
        from = path;
        if (!id || !gfxst_unhex(id, translator) || !blank_after(id + 64)) {
            uint8_t *all = plat_file_read(program, &size);
            from = all ? "the hash of the program, without its .id file" : "there is no translator";
            if (all) sha256(all, (size_t)size, translator);
            else memset(translator, 0, 32);
            free(all);
        }
        free(id);
        gfxst_hex(translator, hex);
        rt_log("gfx_program: translator %.16s (%s)", hex, from);
    }
    if (*gfxst_dir()) plat_thread_spawn(read_uses, NULL, "shader uses", 0);
}

void gfxpr_host(const GfxHost *h) {
    char text[128];
    if (h->float64 && !h->zero_locals && !h->sbuf_align && !h->gather_bits && h->subgroup[0] == 32 && h->subgroup[1] == 32 && h->subgroup[2] == 32) return;
    int n = snprintf(text, sizeof text, "TKHO f64=%d sbuf=%u sg=%u,%u,%u", h->float64, h->sbuf_align, h->subgroup[0], h->subgroup[1], h->subgroup[2]);
    if (h->gather_bits) n += snprintf(text + n, sizeof text - (size_t)n, " gather=%u", h->gather_bits);
    if (h->zero_locals) n += snprintf(text + n, sizeof text - (size_t)n, " zero_locals");
    Sha256 s;
    sha256_init(&s), sha256_update(&s, translator, 32), sha256_update(&s, text, (size_t)n), sha256_final(&s, translator);
    rt_log("gfx_program: this device gets shaders of its own (%s)", text + 5);
}

// ---- kept requests

typedef struct { char magic[4]; uint32_t version, stage, length, c1_len, answers; } Kept;

int gfxpr_keep(const uint8_t id[32], const GfxProgram *p, const GfxShaderAnswers *a) {
    if (gfxst_has(GFXST_INPUTS, id)) return 1;
    Kept h = {{'T', 'K', 'S', 'I'}, INPUT_VERSION, (uint32_t)p->stage, p->length, p->c1_len, sizeof *a};
    size_t fixed = sizeof h + sizeof *a + GFXPR_CONTROL, size = fixed + p->length + p->c1_len;
    uint8_t *file = calloc(size, 1);
    if (!file) return 0;
    memcpy(file, &h, sizeof h);
    if (a) memcpy(file + sizeof h, a, sizeof *a);
    memcpy(file + sizeof h + sizeof *a, p->control, GFXPR_CONTROL);
    memcpy(file + fixed, p->code, p->length), memcpy(file + fixed + p->length, p->c1, p->c1_len);
    int ok = gfxst_write(GFXST_INPUTS, id, file, size);
    free(file);
    return ok;
}

uint8_t *gfxpr_kept(const uint8_t id[32], GfxProgram *p, GfxShaderAnswers *a) {
    uint64_t size;
    Kept h;
    size_t fixed = sizeof h + sizeof *a + GFXPR_CONTROL;
    uint8_t *file = gfxst_read(GFXST_INPUTS, id, GFXST_ANY, &size);
    if (file && size > fixed) {
        memcpy(&h, file, sizeof h);
        const uint8_t *control = file + sizeof h + sizeof *a, *code = file + fixed;
        if (!memcmp(h.magic, "TKSI", 4) && h.version == INPUT_VERSION && h.answers == sizeof *a && size == fixed + (uint64_t)h.length + h.c1_len &&
            !gfxpr_make(p, (int)h.stage, control, code, h.length, code + h.length) && p->length == h.length && p->c1_len == h.c1_len) {
            memcpy(a, file + sizeof h, sizeof *a);
            return file;
        }
    }
    free(file);
    return NULL;
}
