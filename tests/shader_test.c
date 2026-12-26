// The shaders the renderer asks for (runtime/gfx_shader.c), with the real cache folder and names and a translator made up
// here: who gets which, how often it is asked, what happens at once from many threads, and when something goes wrong.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sha256.c"
#include "gfx.h"
#include "gfx_met.h"
#include "gfx_store.h"
#include "gfx_translator.h"
#include "host.h"
#include "platform/platform.h"

#define CHECK(x) ((x) ? (void)0 : (printf("line %d, step %d: %s\n", __LINE__, step, #x), fflush(stdout), plat_exit(1)))
static int step;
int vk_memx_mode = 1;
void vk_memx_bad(const char *f, int l, size_t n) { (void)f, (void)l, (void)n; }
void rt_log(const char *f, ...) { (void)f; }
_Noreturn void rt_fatal(const char *f, ...) { printf("fatal: %s\n", f), fflush(stdout), plat_exit(2); }
int rt_knob(const char *name, const char *def) { CHECK(!strcmp(name, "XLATE_KEEP")); return atoi(def); }
static const char *cfg_id = "one", *cfg_cache, *cfg_program = "a program";
const char *cfg_get(const char *name) { return !strcmp(name, "TOTK_XLATE_ID") ? cfg_id : !strcmp(name, "TOTK_SHADER_CACHE") ? cfg_cache : !strcmp(name, "TOTK_XLATE") ? cfg_program : NULL; }
static int32_t away, waits;
int kern_core_away(void) { plat_inc32(&away); return 77; }
void kern_core_back(int *core) { CHECK(*core == 77), __atomic_sub_fetch(&away, 1, __ATOMIC_RELAXED); }
uint64_t perf_begin(void) { return 5; }
void perf_end(int what, uint64_t t) { CHECK(what == PERF_XLATE && t == 5), plat_inc32(&waits); }

// What stands in a shader's words decides what these do.
enum { TONEMAP = 0x70e3 };
static int32_t audits, hdr, color, smooth;
static int has(const uint32_t *w, uint64_t n, uint32_t what) {
    for (uint64_t i = 5; i < n; i++) if (w[i] == what) return 1;
    return 0;
}
void vk_scene_audit_shader(const uint32_t *w, uint64_t n, int *is) { plat_inc32(&audits), *is = has(w, n, TONEMAP); }
void vk_hdr_shader_swap(uint32_t **w, uint64_t *n) { CHECK(w && n && *n), plat_inc32(&hdr); }
void vk_color_shader_swap(uint32_t **w, uint64_t *n) { CHECK(w && n && *n), plat_inc32(&color); }
const GfxShader *vk_cel_make_variant(const GfxShader *s, const char *text) {
    uint64_t n;
    const uint32_t *w = gfx_shader_spirv(s, &n);
    plat_inc32(&smooth), CHECK(text == gfx_shader_reflection(s)), plat_sleep_ms(20);
    return gfx_shader_own(w, n, text);
}

static struct { int32_t n; uint8_t code_id[8], id[32], answers[GFXPR_ANSWERS]; uint32_t stage, length, c1_len; const uint8_t *control, *code, *c1; } noted;
void gfxmet_note(const GfxMet *m) {
    static PlatMutex lock = PLAT_MUTEX_INIT;
    plat_mutex_lock(&lock);
    noted.n++, noted.stage = m->stage, noted.length = m->length, noted.c1_len = m->c1_len, noted.control = m->control, noted.code = m->code, noted.c1 = m->c1;
    memcpy(noted.code_id, m->code_hash, 8), memcpy(noted.id, m->input_id, 32), memcpy(noted.answers, m->answers, GFXPR_ANSWERS);
    plat_mutex_unlock(&lock);
}

// ---- the translator. The first byte of the code it gets says what it does, the second names the shader.
static char opened[600];
static int32_t asked, now, most_now, hosts, slow;
static uint8_t order[4000];
void gfxtr_open(const char *program) { snprintf(opened, sizeof opened, "%s", program); }
void gfxtr_host(const GfxHost *h) { CHECK(h->float64 == 1 && h->zero_locals == 1 && h->sbuf_align == 16 && h->subgroup[2] == 9 && h->gather_bits == 3), hosts++; }
int gfxtr_most(void) { return 2; }
char *gfxtr_request(const GfxProgram *p, const GfxShaderAnswers *a, const uint8_t key[32], const char *code, const char *folder) {
    char *line = malloc(1500), hex[65];
    gfxst_hex(key, hex), CHECK(!strcmp(folder, gfxst_dir()) && p->length == 196 && p->control[0x704] == 196 && (p->c1[0] == 1 || p->c1[10] == 9));
    sprintf(line, "%s %d %d %u %s", hex, p->stage, a->tex_type[0], p->length, code);
    return line;
}
static void put(const char *hex, const char *ending, const void *data, size_t n) {
    char path[900];
    snprintf(path, sizeof path, "%s/%s%s", gfxst_dir(), hex, ending), CHECK(plat_file_write(path, data, n));
}
static uint64_t module(uint32_t *w, uint32_t a, uint32_t b, uint32_t c) {     // with a gradient sample
    static const uint32_t body[] = {5 << 16 | 80, 1, 20, 101, 102, 5 << 16 | 80, 1, 21, 103, 104, 5 << 16 | 80, 2, 22, 103, 104, 8 << 16 | 88, 3, 23, 4, 6, 4, 20, 21, 8 << 16 | 88, 3, 24, 4, 6, 2, 20, 21, 8 << 16 | 88, 3, 25, 4, 6, 4, 20, 22};
    w[0] = 0x07230203, w[1] = 0x10300, w[2] = 0, w[3] = 30, w[4] = 0, memcpy(w + 5, body, sizeof body);
    uint64_t n = 5 + sizeof body / 4;
    return w[n++] = 4 << 16 | 1, w[n++] = a, w[n++] = b, w[n++] = c, n;
}
int gfxtr_ask(const char *line, char *reply, size_t cap) {
    char hex[65], text[300];
    int stage, tex, at;
    unsigned length;
    uint32_t w[100];
    uint64_t size = 0;
    CHECK(away > 0 && cap > 100 && sscanf(line, "%64s %d %d %u %n", hex, &stage, &tex, &length, &at) == 4);
    uint8_t *code = plat_file_read(line + at, &size);
    CHECK(code && size == length - (stage == GFX_STAGE_CS ? 0 : 0x30));
    int32_t n = plat_inc32(&now), k = plat_inc32(&asked);
    for (int32_t m = most_now; n > m && !__atomic_compare_exchange_n(&most_now, &m, n, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED);) {}
    order[k % 4000] = code[1];
    if (slow) plat_sleep_ms((uint32_t)slow);
    uint64_t words = module(w, code[1], (uint32_t)tex, code[0] == 't' ? TONEMAP : 0);
    snprintf(text, sizeof text, "{\"stage\":\"%s\",\"tex_queried\":[0],\"mvprev_banks\":6,\"textures\":[{\"binding\":%d,\"handle\":8}]}", stage == GFX_STAGE_VS ? "vs" : stage == GFX_STAGE_FS ? "ps" : "cs", code[1]);
    strcpy(reply, code[0] == 'f' ? "fail on purpose" : "ok done");
    if (code[0] == 'd') words -= 2;
    if (code[0] == 'D') text[20] = 0;
    put(hex, ".spv", w, words * 4);
    if (code[0] != 'h') put(hex, ".res.json", text, strlen(text) + (code[0] == 'D' ? 9 : 0));
    int ok = code[0] != 'x';
    free(code), __atomic_sub_fetch(&now, 1, __ATOMIC_RELAXED);
    return ok;
}

// ---- programs

typedef struct { uint8_t control[GFXPR_CONTROL], code[200]; int stage; } Program;
static Program program(int stage, char what, int name) {
    static uint32_t c1 = 180, length = 196;
    Program p = {.stage = stage};
    int skip = stage == GFX_STAGE_CS ? 0 : 0x30;
    memcpy(p.control + 0x700, &c1, 4), memcpy(p.control + 0x704, &length, 4);
    p.code[skip] = (uint8_t)what, p.code[skip + 1] = (uint8_t)name, p.code[190] = 9;
    return p;
}
static GfxShaderAnswers tex(int slot0, int slot5) { return (GfxShaderAnswers){.tex_type = {[0] = (uint8_t)slot0, [5] = (uint8_t)slot5}}; }
static const GfxShader *get(const Program *p, GfxShaderAnswers a) { return gfx_shader_get(p->stage, p->control, p->code, sizeof p->code, NULL, &a); }
static const GfxShader *later(const Program *p, GfxShaderAnswers a, int *pending) { return gfx_shader_get_async(p->stage, p->control, p->code, sizeof p->code, &a, pending); }
static const GfxShader *await(const Program *p, GfxShaderAnswers a) { return gfx_shader_await(p->stage, p->control, p->code, sizeof p->code, &a); }
static int shows(const GfxShader *s, int name, int slot0) {        // the right one, and its gradients turned once
    uint64_t n;
    const uint32_t *w = gfx_shader_spirv(s, &n);
    static const uint32_t turned[] = {5 << 16 | 80, 1, 30, 101, 103, 5 << 16 | 80, 1, 31, 102, 104, 8 << 16 | 88, 3, 23, 4, 6, 4, 30, 31, 8 << 16 | 88, 3, 24, 4, 6, 2, 20, 21, 8 << 16 | 88, 3, 25, 4, 6, 4, 20, 22};
    return n == 5 + 49 + 4 && w[3] == 32 && !memcmp(w + 5 + 15, turned, sizeof turned) && w[n - 3] == (uint32_t)name && w[n - 2] == (uint32_t)slot0;
}
static int ask_count(void) { return __atomic_exchange_n(&asked, 0, __ATOMIC_RELAXED); }
static int file_count(const char *name, void *ctx) { return (void)name, ++*(int *)ctx, 1; }
static int files(const char *ending) {
    int n = 0;
    plat_file_list(gfxst_dir(), ending, file_count, &n);
    return n;
}
static uint64_t failures;
static int failed(int n) { uint64_t was = failures; return (failures = gfx_shader_failures()) - was == (uint64_t)n; }
static void drop(int kind, const uint8_t *name) {
    char path[900];
    gfxst_path(kind, name, path, sizeof path), plat_file_delete(path);
}

// ---- many at once

typedef struct { const Program *p; GfxShaderAnswers a; const GfxShader *s; int how; } Caller;
static int32_t ready;
static void caller(void *arg) {
    Caller *c = arg;
    plat_inc32(&ready);
    while (__atomic_load_n(&ready, __ATOMIC_RELAXED) < 8) {}
    c->s = c->how == 0 ? get(c->p, c->a) : c->how == 1 ? await(c->p, c->a) : gfx_shader_cel_off(c->s);
}
static void eight(Caller c[8]) {
    PlatThread *t[8];
    ready = 0;
    for (int i = 0; i < 8; i++) CHECK((t[i] = plat_thread_new(caller, &c[i], "caller")));
    for (int i = 0; i < 8; i++) plat_thread_join(t[i]);
}

static void copy(const char *from, const char *to) {
    uint64_t n;
    uint8_t *f = plat_file_read(from, &n);
    CHECK(f && plat_file_write(to, f, n)), free(f);
}
static int says(const char *exe, const char *want_program, const char *want_cache) {     // where a game at exe looks
    char line[1300], got[1300], want[1300];
    snprintf(line, sizeof line, "\"\"%s\" paths\"", exe);
    FILE *f = _popen(line, "r");
    CHECK(f && fgets(got, sizeof got, f)), _pclose(f);
    for (char *c = got; *c; c++) if (*c == '\\') *c = '/';
    snprintf(want, sizeof want, "%s|%s\n", want_program, want_cache);
    for (char *c = want; *c; c++) if (*c == '\\') *c = '/';
    if (strcmp(got, want)) printf("got  %swant %s", got, want);
    return !strcmp(got, want);
}

int main(int argc, char **argv) {
    char dir[600], path[900], other[900], exe[900];
    if (argc > 1) return cfg_program = "", cfg_cache = "", gfx_shader_open(), printf("%s|%s\n", opened, gfxst_dir()), 0;
    CHECK(plat_temp_dir(path, sizeof path)), snprintf(dir, sizeof dir, "%s/shader_test_%u", path, plat_process_id());
    static char cache[700];
    snprintf(cache, sizeof cache, "%s/cache", dir), cfg_cache = cache;
    CHECK(plat_exe_path(exe, sizeof exe) && argv[0]);
    int pending = 5;
    const GfxShaderAnswers none = {0};

    step = 1;                           // nothing that can be asked
    uint8_t key[32], id[32] = {0}, t0[32];
    gfx_shader_open(), gfxpr_key(id, t0);
    gfx_shader_set_host(1, 16, (uint32_t[3]){32, 32, 9}, 3, 1), CHECK(hosts == 1 && !strcmp(opened, "a program") && !strcmp(gfxst_dir(), cache));
    gfx_shader_set_host(0, 1, (uint32_t[3]){1, 1, 1}, 1, 0), CHECK(hosts == 1), gfxpr_key(id, key), CHECK(memcmp(key, t0, 32));
    Program p = program(GFX_STAGE_FS, 'n', 1), q;
    CHECK(!gfx_shader_get(GFX_STAGE_GS, p.control, p.code, 200, NULL, NULL) && !gfx_shader_get(GFX_STAGE_FS, p.control, p.code, 195, NULL, NULL) && failed(2));
    CHECK(!gfx_shader_get_async(GFX_STAGE_FS, p.control, p.code, 195, &none, &pending) && !pending && !gfx_shader_await(GFX_STAGE_FS, p.control, p.code, 195, &none) && failed(2) && !asked && !noted.n);

    step = 2;                           // one, and what is left of it
    GfxShaderAnswers a = tex(4, 0), b;
    const GfxShader *s = get(&p, a), *t;
    CHECK(s && shows(s, 1, 4) && ask_count() == 1 && !away && failed(0));
    CHECK(files(".code") == 0 && files(".spv") == 1 && files(".res.json") == 1 && files(".use") == 1);
    GfxProgram gp;
    GfxUse use = {1, 0, 0}, u;
    CHECK(!gfxpr_make(&gp, p.stage, p.control, p.code, 200, NULL) && gfxpr_use(gp.hash, &u) && !memcmp(&u, &use, sizeof u));
    gfxpr_input_id(&gp, &a, &use, id), gfxpr_key(id, key);
    CHECK(!memcmp(gfx_shader_key(s), key, 32) && !memcmp(gfx_shader_input_id(s), id, 32) && gfxst_has(GFXST_SPIRV, key) && gfxst_has(GFXST_REFLECTION, key) && gfxst_has(GFXST_INPUTS, id));
    uint64_t code_id = 0;
    for (int i = 0; i < 8; i++) code_id = code_id << 8 | gp.hash[i];
    uint8_t packed[GFXPR_ANSWERS];
    gfxpr_pack(&a, packed);
    CHECK(gfx_shader_code_id(s) == code_id && noted.n == 1 && !memcmp(noted.id, id, 32) && !memcmp(noted.code_id, gp.hash, 8) && !memcmp(noted.answers, packed, sizeof packed));
    CHECK(noted.stage == GFX_STAGE_FS && noted.length == 196 && noted.c1_len == 16 && noted.control == p.control && noted.code == p.code && noted.c1 == p.code + 180);
    uint64_t keys, made;
    gfx_shader_counts(&keys, &made), CHECK(keys == 1 && made == 1);

    step = 3;                           // again
    CHECK(get(&p, a) == s && noted.n == 2 && later(&p, a, &pending) == s && !pending && await(&p, a) == s && noted.n == 4 && !waits);
    b = tex(4, 7), CHECK(get(&p, b) == s && later(&p, b, &pending) == s && !asked);              // an answer that does not matter
    b = tex(3, 0), t = get(&p, b), CHECK(t && t != s && shows(t, 1, 3) && ask_count() == 1 && files(".spv") == 2 && gfx_shader_code_id(t) == code_id);
    uint8_t c1[16] = {1};
    CHECK((t = gfx_shader_get(p.stage, p.control, p.code, 200, c1, &a)) && t != s && ask_count() == 1 && noted.c1 == c1 && gfx_shader_code_id(t) != code_id);
    gfx_shader_counts(&keys, &made), CHECK(keys == 3 && made == 3);

    step = 4;                           // from the disk
    int was = audits;
    gfx_shader_drop_memory(), gfx_shader_counts(&keys, &made), CHECK(!keys);
    s = get(&p, tex(4, 9)), CHECK(s && shows(s, 1, 4) && !asked && audits == was + 1 && hdr == audits && color == audits && !memcmp(gfx_shader_input_id(s), id, 32) && !memcmp(gfx_shader_key(s), key, 32) && gfx_shader_code_id(s) == code_id);
    int owned = 5;
    CHECK(gfx_shader_load_input(id, 0) == s && gfx_shader_load_private(id, &owned) == s && !owned);
    gfx_shader_drop_memory();
    t = gfx_shader_load_private(id, &owned), CHECK(t && owned == 1 && shows(t, 1, 4)), gfx_shader_counts(&keys, &made), CHECK(!keys), gfx_shader_release_private(t);
    CHECK((s = later(&p, a, &pending)) && !pending && shows(s, 1, 4) && !gfx_shader_code_id(NULL));
    gfx_shader_drop_memory(), s = gfx_shader_load_input(id, 0), CHECK(s && shows(s, 1, 4) && !gfx_shader_code_id(s) && get(&p, a) == s && gfx_shader_code_id(s) == code_id && !asked);
    memset(key, 3, 32), CHECK(!gfx_shader_load_input(key, 0) && !gfx_shader_load_input(key, 1) && !gfx_shader_load_private(key, &owned) && !owned && !asked && failed(0));

    step = 5;                           // damaged on the disk: made again
    memcpy(key, gfx_shader_key(s), 32), gfxst_path(GFXST_SPIRV, key, path, sizeof path);
    for (int k = 0; k < 4; k++) {
        gfx_shader_drop_memory();
        if (k == 0) plat_file_truncate(path, 64);
        if (k == 1) drop(GFXST_REFLECTION, key);
        if (k == 2) drop(GFXST_SPIRV, key);
        if (k == 3) gfxst_path(GFXST_REFLECTION, key, other, sizeof other), plat_file_truncate(other, 30);
        if (k == 1) CHECK(!gfx_shader_load_input(id, 0) && !asked);
        s = k & 1 ? gfx_shader_load_input(id, 1) : get(&p, a), CHECK(s && shows(s, 1, 4) && ask_count() == 1 && !memcmp(gfx_shader_key(s), key, 32) && !memcmp(gfx_shader_input_id(s), id, 32));
    }
    gfx_shader_drop_memory(), CHECK(get(&p, a) && !asked && failed(0));

    step = 6;                           // what does not work
    q = program(GFX_STAGE_VS, 'f', 2);
    int n_files = files(".spv");
    CHECK(!get(&q, a) && failed(1) && ask_count() == 1 && !get(&q, a) && failed(1) && ask_count() == 1 && files(".spv") == n_files && files(".res.json") == n_files && !files(".code"));
    CHECK(!later(&q, a, &pending) && pending == 1);
    for (int i = 0; i < 2000 && pending; i++) plat_sleep_ms(1), CHECK(!later(&q, a, &pending));
    CHECK(!pending && failed(1) && ask_count() == 1 && !await(&q, a) && !later(&q, a, &pending) && !pending && !asked && !gfx_shader_async_done());
    static const char bad[] = "xdDh";
    for (int i = 0; bad[i]; i++) {
        q = program(GFX_STAGE_VS, bad[i], 3), CHECK(!get(&q, a) && failed(1) && ask_count() == 1 && !await(&q, a) && failed(1) && ask_count() == 1 && !await(&q, a) && failed(0) && !asked);
        CHECK(!files(".code") && !gfxpr_make(&gp, q.stage, q.control, q.code, 200, NULL) && !gfxpr_use(gp.hash, &u));
    }
    CHECK(waits > 0);

    step = 7;                           // later: the game's own memory may change at once
    q = program(GFX_STAGE_CS, 'n', 4), slow = 30, waits = 0;
    Program r = q;
    uint64_t done = gfx_shader_async_done();
    CHECK(!later(&r, a, &pending) && pending == 1), memset(&r, 0xee, sizeof r);
    CHECK(!later(&q, a, &pending) && pending == 1 && !waits);
    s = await(&q, a), CHECK(s && shows(s, 4, 4) && waits == 1 && ask_count() == 1 && gfx_shader_async_done() == done + 1 && noted.code == q.code && gfx_shader_stage(s) == GFX_STAGE_CS);
    CHECK(later(&q, tex(4, 1), &pending) == s && !pending && gfx_shader_code_id(s));
    b = tex(6, 0), CHECK(!later(&q, b, &pending) && pending), s = await(&q, b), CHECK(s && shows(s, 4, 6) && ask_count() == 1);      // now its use is known

    step = 8;                           // whoever is waited for goes first, the others in their order
    slow = 25, most_now = 0;
    Program row[12];
    for (int i = 0; i < 12; i++) row[i] = program(GFX_STAGE_FS, 'n', 100 + i), CHECK(!later(&row[i], a, &pending) && pending);
    s = await(&row[11], a), CHECK(s && shows(s, 111, 4) && asked <= 6);
    for (int i = 0; i < 12; i++) CHECK((s = await(&row[i], a)) && shows(s, 100 + i, 4));
    CHECK(asked == 12);
    int at = 0;
    for (int i = 1; i <= 12; i++) if (order[i] == 111) at = i;
    CHECK(at >= 1 && at <= 5 && most_now == 2);
    for (int i = 1, k = 0; i <= 12; i++) if (i != at) CHECK(abs(order[i] - 100 - k) <= 1), k++;      // two at a time: neighbours may change places
    for (int i = 0; i < 4; i++) row[i] = program(GFX_STAGE_FS, 'n', 120 + i), CHECK(!later(&row[i], a, &pending) && pending);     // the queue still ends where it ends
    for (int i = 0; i < 4; i++) CHECK((s = await(&row[i], a)) && shows(s, 120 + i, 4));
    CHECK(ask_count() == 16);

    step = 9;                           // many threads, one shader
    slow = 40;
    for (int how = 0; how < 2; how++) {
        Caller c[8];
        q = program(GFX_STAGE_FS, 'n', 10 + how);
        for (int i = 0; i < 8; i++) c[i] = (Caller){&q, tex(4, how ? 0 : i), NULL, how};
        eight(c), CHECK(ask_count() == 1 && c[0].s && shows(c[0].s, 10 + how, 4));
        for (int i = 1; i < 8; i++) CHECK(c[i].s == c[0].s);
        q = program(GFX_STAGE_FS, 'n', 20 + how);
        for (int i = 0; i < 8; i++) c[i] = (Caller){&q, tex(1 + i % 2, 0), NULL, how};
        eight(c), CHECK(ask_count() == 2);
        for (int i = 0; i < 8; i++) CHECK(c[i].s && shows(c[i].s, 20 + how, 1 + i % 2) && c[i].s == c[i % 2].s);
        gfx_shader_drop_memory();
        eight(c);
        for (int i = 0; i < 8; i++) CHECK(c[i].s && shows(c[i].s, 20 + how, 1 + i % 2) && c[i].s == c[i % 2].s);
        CHECK(!asked && !away);
    }
    Program eight_of[8];
    Caller c[8];
    most_now = 0;
    for (int i = 0; i < 8; i++) eight_of[i] = program(GFX_STAGE_FS, 'n', 30 + i), c[i] = (Caller){&eight_of[i], a, NULL, 0};
    eight(c), CHECK(ask_count() == 8 && most_now >= 6);          // different ones do not wait for each other
    for (int i = 0; i < 8; i++) CHECK(c[i].s && shows(c[i].s, 30 + i, 4));
    slow = 0;

    step = 10;                          // tonemap and the smooth one
    q = program(GFX_STAGE_FS, 't', 40), s = get(&q, a), CHECK(s && gfx_shader_is_tonemap(s) == 1 && !gfx_shader_is_tonemap(get(&p, a)) && !gfx_shader_is_tonemap(NULL));
    for (int i = 0; i < 8; i++) c[i] = (Caller){NULL, a, s, 2};
    smooth = 0, eight(c), CHECK(smooth == 1 && c[0].s && c[0].s != s && shows(c[0].s, 40, 4));      // its gradients are not turned back
    for (int i = 1; i < 8; i++) CHECK(c[i].s == c[0].s);
    CHECK(gfx_shader_cel_off(s) == c[0].s && !gfx_shader_cel_off(NULL));
    q = program(GFX_STAGE_VS, 't', 41), was = audits, s = get(&q, a), CHECK(s && !gfx_shader_is_tonemap(s) && audits == was && !gfx_shader_cel_off(s) && smooth == 1 && ask_count() == 2);

    step = 11;                          // ours
    uint32_t w[100];
    uint64_t n = module(w, 1, 2, 3), n2;
    static const char text[] = "{\"stage\":\"ps\",\"cbufs\":[{\"binding\":2,\"slot\":3},{}],\"img_queried\":[7],\"mvprev_banks\":9}";
    s = gfx_shader_own(w, n, text), CHECK(s && !gfx_shader_code_id(s) && !memcmp(gfx_shader_spirv(s, &n2), w, n * 4) && n2 == n && gfx_shader_spirv(s, NULL) != w && !strcmp(gfx_shader_reflection(s), text) && gfx_shader_reflection(s) != text);
    uint8_t both[600];
    memcpy(both, w, n * 4), memcpy(both + n * 4, text, sizeof text - 1), sha256(both, n * 4 + sizeof text - 1, key), CHECK(!memcmp(key, gfx_shader_key(s), 32));
    memset(id, 0, 32), CHECK(!memcmp(gfx_shader_input_id(s), id, 32) && !asked);
    const GfxShaderRes *res = NULL;
    CHECK(gfx_shader_resources(s, GFX_RES_UBO, &res) == 2 && res[0].slot == 3 && gfx_shader_resources(s, GFX_RES_UBO, NULL) == 2 && !gfx_shader_resources(s, GFX_RES_KINDS, &res) && !gfx_shader_resources(s, -1, &res));
    CHECK(gfx_shader_slot_mask(s) == 1u << 7 && gfx_shader_mvprev_banks(s) == 9 && gfx_shader_stage(s) == GFX_STAGE_FS);
    CHECK(!gfx_shader_own(w, n - 1, text) && !gfx_shader_own(w, 0, text) && !gfx_shader_own(w, n, "{") && failed(0));
    static const uint32_t io[] = {0x07230203, 0x10300, 0, 20, 0, 4 << 16 | 71, 5, 30, 3, 4 << 16 | 71, 6, 30, 9, 3 << 16 | 22, 1, 32, 4 << 16 | 32, 2, 1, 1, 4 << 16 | 59, 2, 5, 1, 4 << 16 | 59, 2, 6, 3};
    GfxShaderIo in[32], out[32];
    s = gfx_shader_own(io, sizeof io / 4, text), CHECK(s && gfx_shader_inputs(s, in) == 8 && in[3].comps == 1 && gfx_shader_outputs(s, out) == 512 && out[9].comps == 1 && gfx_shader_inputs(s, NULL) == 8 && gfx_shader_outputs(s, NULL) == 512);

    step = 12;                          // another translator: the same requests, under new names
    s = get(&p, a), memcpy(id, gfx_shader_input_id(s), 32), memcpy(key, gfx_shader_key(s), 32);
    gfx_shader_drop_memory(), cfg_id = "two", gfxpr_open("a program");
    CHECK(!gfx_shader_load_input(id, 0) && !asked), s = gfx_shader_load_input(id, 1), CHECK(s && shows(s, 1, 4) && ask_count() == 1 && !memcmp(gfx_shader_input_id(s), id, 32) && memcmp(gfx_shader_key(s), key, 32));
    CHECK(get(&p, tex(4, 3)) == s && !asked), t = get(&p, tex(3, 3)), CHECK(t && shows(t, 1, 3) && ask_count() == 1);

    step = 13;                          // a pack: it goes first, unless what it holds is damaged
    uint8_t *spv, *res_json, head[16 + 2 * 48] = "TKSPACK1", *e = head + 16;
    uint64_t spv_n, res_n, from = sizeof head;
    memcpy(key, gfx_shader_key(s), 32), spv = gfxst_read(GFXST_SPIRV, key, GFXST_LOOSE, &spv_n), res_json = gfxst_read(GFXST_REFLECTION, key, GFXST_LOOSE, &res_n), CHECK(spv && res_json);
    head[8] = 2;
    for (int i = 0; i < 2; i++, e += 48) {
        uint32_t kind = i ? GFXST_REFLECTION : GFXST_SPIRV, size = (uint32_t)(i ? res_n : spv_n);
        memcpy(e, key, 32), memcpy(e + 32, &kind, 4), memcpy(e + 36, &size, 4), memcpy(e + 40, &from, 8), from += size;
    }
    uint8_t *mark = spv + spv_n - 8;    // by itself lies one that can be told from the packed one
    for (int k = 0; k < 2; k++) {
        char pack[900];
        snprintf(path, sizeof path, "%s/%d", dir, k), plat_file_mkdir_p(path), snprintf(pack, sizeof pack, "%s/shader-cache.pack", path);
        FILE *f = fopen(pack, "wb");
        *mark = 4, spv[0] ^= (uint8_t)k;
        CHECK(f && fwrite(head, sizeof head, 1, f) && fwrite(spv, spv_n, 1, f) && fwrite(res_json, res_n, 1, f)), fclose(f);
        *mark = 99, spv[0] ^= (uint8_t)k;
        gfx_shader_drop_memory(), gfxst_open(path);
        CHECK(gfxst_write(GFXST_SPIRV, key, spv, spv_n) && gfxst_write(GFXST_REFLECTION, key, res_json, res_n));
        s = gfx_shader_load_input(id, 0), CHECK(s && !asked && shows(s, 1, k ? 99 : 4));
    }
    free(spv), free(res_json);

    step = 14;                          // where a game looks for its cache and the translator
    char game[900], root[900];
    snprintf(root, sizeof root, "%s/r", dir), snprintf(path, sizeof path, "%s/r/game/v1", dir), plat_file_mkdir_p(path);
    snprintf(game, sizeof game, "%s/x.exe", path), copy(exe, game), snprintf(other, sizeof other, "%s/shader-cache", path);
    CHECK(says(game, "", other));
    snprintf(path, sizeof path, "%s/build/xlate", root), plat_file_mkdir_p(path), strcat(path, "/totk_xlate.exe"), CHECK(plat_file_write(path, "x", 1)), CHECK(says(game, path, other));
    snprintf(path, sizeof path, "%s/game/build/xlate", root), plat_file_mkdir_p(path), strcat(path, "/totk_xlate.exe"), CHECK(plat_file_write(path, "x", 1)), CHECK(says(game, path, other));
    snprintf(path, sizeof path, "%s/game/v1/totk_xlate.exe", root), CHECK(plat_file_write(path, "x", 1)), CHECK(says(game, path, other));

    CHECK(!away), snprintf(path, sizeof path, "rmdir /s /q \"%s\" 2>nul", dir), CHECK(*dir);
    for (char *c = path + 11; *c; c++) if (*c == '/') *c = '\\';
    system(path), printf("ok\n"), fflush(stdout);
    plat_exit(0);
}
