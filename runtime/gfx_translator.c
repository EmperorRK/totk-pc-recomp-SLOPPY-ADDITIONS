#include "gfx_translator.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "gfx_reflect.h"
#include "gfx_store.h"
#include "host.h"
#include "platform/platform.h"

static char program[PLAT_PATH_MAX];
static GfxHost host = {.float64 = 1, .subgroup = {32, 32, 32}};
static uint64_t asked;

void gfxtr_open(const char *path) { snprintf(program, sizeof program, "%s", path); }
void gfxtr_host(const GfxHost *h) { host = *h; }
uint64_t gfxtr_asked(void) { return __atomic_load_n(&asked, __ATOMIC_RELAXED); }

// ---- the processes

enum { MOST = 32 };
typedef struct {
    PlatChild *child;                   // NULL: not started, or it ended
    size_t from, to;                    // in[from..to): read from it, and nobody's yet
    char in[4096];
} Process;

static PlatMutex lock = PLAT_MUTEX_INIT;
static PlatCond freed = PLAT_COND_INIT;
static Process *idle[MOST];
static int n_idle, n_all, limit;        // n_all: with those that work. limit 0: gfxtr_most()

int gfxtr_most(void) {
    const char *own = cfg_get("TOTK_XLATE_PROCS");
    int n = own && *own ? atoi(own) : 2;
    return n < 1 ? 1 : n > MOST ? MOST : n;
}

static void end(Process *p) {
    if (p && p->child) plat_child_stop(p->child);
    free(p);
}

static Process *take(void) {            // for give_back(); NULL: no memory
    plat_mutex_lock(&lock);
    while (!n_idle && n_all >= (limit ? limit : gfxtr_most())) plat_cond_wait(&freed, &lock);
    Process *p = n_idle ? idle[--n_idle] : NULL;
    if (!p) n_all++;
    plat_mutex_unlock(&lock);
    return p ? p : calloc(1, sizeof *p);
}
static void give_back(Process *p) {
    plat_mutex_lock(&lock);
    int stays = p && p->child && n_all <= (limit ? limit : gfxtr_most());
    if (stays) idle[n_idle++] = p;
    else n_all--;
    plat_mutex_unlock(&lock);
    plat_cond_broadcast(&freed);
    if (!stays) end(p);
}

void gfxtr_limit(int n) {
    Process *over[MOST];
    int n_over = 0;
    plat_mutex_lock(&lock);
    limit = n < 0 ? 1 : n > MOST ? MOST : n;
    for (int most = limit ? limit : gfxtr_most(); n_idle && n_all > most; n_all--) over[n_over++] = idle[--n_idle];
    plat_mutex_unlock(&lock);
    plat_cond_broadcast(&freed);
    while (n_over) end(over[--n_over]);
}

static int start(Process *p) {
    uint32_t error = 0;
    p->from = p->to = 0;
    if (!program[0] || !plat_file_exists(program)) rt_log("gfx_translator: %s is not there (TOTK_XLATE names another)", program[0] ? program : "totk_xlate");
    else if (!(p->child = plat_child_start(program, "--serve", &error))) rt_log("gfx_translator: %s cannot be started (error %u)", program, error);
    return p->child != NULL;
}

static int exchange(Process *p, const char *line, char *reply, size_t cap) {
    if (!p->child && !start(p)) return 0;
    __atomic_add_fetch(&asked, 1, __ATOMIC_RELAXED);
    if (!plat_child_write(p->child, line, strlen(line)) || !plat_child_write(p->child, "\n", 1)) return 0;
    for (size_t n = 0;;) {
        if (p->from == p->to) {
            long got = plat_child_read(p->child, p->in, sizeof p->in);
            if (got <= 0) return 0;
            p->from = 0, p->to = (size_t)got;
        }
        char c = p->in[p->from++];
        if (c == '\n') {
            if (n && reply[n - 1] == '\r') n--;
            return reply[n] = 0, 1;
        }
        if (n + 1 < cap) reply[n++] = c;
    }
}

int gfxtr_ask(const char *line, char *reply, size_t cap) {
    uint64_t start_at = perf_begin();   // TOTK_TRACE=perf
    Process *p = take();
    int ok = 0;
    for (int go = 0; p && !ok && go < 2; go++) {
        ok = exchange(p, line, reply, cap);
        if (!ok && p->child) plat_child_stop(p->child), p->child = NULL;
    }
    give_back(p);
    perf_end(PERF_XLATE, start_at);
    return ok;
}

// ---- the request

typedef struct { char *s; size_t n, room; } Line;       // s NULL after it was out of memory

static void add(Line *l, const char *format, ...) {
    va_list a;
    while (l->s) {
        va_start(a, format);
        size_t n = (size_t)vsnprintf(l->s + l->n, l->room - l->n, format, a);
        va_end(a);
        if (n < l->room - l->n) {
            l->n += n;
            return;
        }
        char *more = realloc(l->s, l->room = 2 * l->room + n);
        if (!more) free(l->s);
        l->s = more;
    }
}

// A string in quotes. All but plain ASCII goes as \u with UTF-16 numbers, whatever code page the other side reads in.
static void quoted(Line *l, const char *s) {
    add(l, "\"");
    while (*s) {
        uint32_t c = (uint8_t)*s++;
        for (int more = c < 0xc0 ? 0 : c < 0xe0 ? 1 : c < 0xf0 ? 2 : 3, k = more; k; k--) {
            if (k == more) c &= 0x3fu >> more;
            if ((*s & 0xc0) == 0x80) c = c << 6 | (*s++ & 0x3f);
        }
        if (c >= 0x10000) add(l, "\\u%04x\\u%04x", 0xd7c0 + (c >> 10), 0xdc00 | (c & 0x3ff));
        else if (c < 0x20 || c > 0x7e) add(l, "\\u%04x", c);
        else add(l, c == '"' || c == '\\' ? "\\%c" : "%c", (int)c);
    }
    add(l, "\"");
}

static const char *kind_name(int kind) {
    static const char *const name[] = {[GFX_TEX_1D] = "1d", [GFX_TEX_1D_ARRAY] = "1darray", [GFX_TEX_BUFFER] = "buffer", [GFX_TEX_2D] = "2d", [GFX_TEX_2D_ARRAY] = "2darray",
        [GFX_TEX_2D_MS] = "2dms", [GFX_TEX_2D_MS_ARRAY] = "2dmsarray", [GFX_TEX_3D] = "3d", [GFX_TEX_CUBE] = "cube", [GFX_TEX_CUBE_ARRAY] = "cubearray"};
    return kind < (int)(sizeof name / sizeof *name) ? name[kind] : NULL;
}
static const char *number_name(int type) { return type == GFX_TYPE_SINT ? "sint" : type == GFX_TYPE_UINT ? "uint" : "float"; }

static void numbers(Line *l, const char *name, const uint8_t *type, int n) {     // those that are not the usual float
    add(l, ",\"%s\":{", name);
    for (int i = 0, some = 0; i < n; i++) if (type[i]) add(l, "%s\"%d\":\"%s\"", some++ ? "," : "", i, number_name(type[i]));
    add(l, "}");
}

char *gfxtr_request(const GfxProgram *p, const GfxShaderAnswers *a, const uint8_t key[32], const char *code, const char *folder) {
    static const char *const stage[] = {[GFX_STAGE_VS] = "vs", [GFX_STAGE_FS] = "ps", [GFX_STAGE_CS] = "cs"};
    Line l = {malloc(4096), 0, 4096};
    char hex[65];
    gfxst_hex(key, hex);
    add(&l, "{\"job\":{\"key\":\"%s\",\"stage\":\"%s\",\"debug\":false,\"code\":", hex, stage[p->stage]);
    quoted(&l, code);
    add(&l, ",\"c1\":\"");
    for (uint32_t i = 0; i < p->c1_len; i++) add(&l, "%02x", p->c1[i]);
    add(&l, "\"");
    if (a) {
        add(&l, ",\"tex\":{");
        for (int i = 0, some = 0; i < 32; i++) if (kind_name(a->tex_type[i])) add(&l, "%s\"%d\":\"%s\"", some++ ? "," : "", i, kind_name(a->tex_type[i]));
        add(&l, "},\"img\":{");
        for (int i = 0, some = 0; i < 32; i++) {
            const char *kind = kind_name(a->img_type[i]), *format = gfxre_format(a->img_format[i]);
            if (kind) add(&l, "%s\"%d\":{\"type\":\"%s\",\"fmt\":\"%s\"}", some++ ? "," : "", i, kind, format ? format : "R8G8B8A8Unorm");
        }
        add(&l, "}");
        numbers(&l, "attr", a->attr_type, 32), numbers(&l, "fout", a->frag_out_type, 8);
        add(&l, ",\"shared\":%u", a->shared_bytes);
    }
    if (p->stage == GFX_STAGE_CS) {     // the size of a group: as it is dispatched, or as the program says
        uint32_t size[3];
        memcpy(size, p->control + 0x748, sizeof size);
        for (int i = 0; i < 3 && a && (a->local[0] | a->local[1] | a->local[2]); i++) size[i] = a->local[i];
        add(&l, ",\"local\":[%u,%u,%u]", size[0], size[1], size[2]);
    }
    // Set by the driver for shaders that write memory and are to be tested for depth before they run. Tested after, the
    // draws of the G-buffer that ask for the depth pass's very depth fail along outlines.
    if (p->stage == GFX_STAGE_FS && p->control[0x718] & 1) add(&l, ",\"early_fragment_tests\":true");
    uint32_t group = host.subgroup[p->stage == GFX_STAGE_VS ? 0 : p->stage == GFX_STAGE_FS ? 1 : 2];
    if (!host.float64) add(&l, ",\"softfloat64\":true");
    if (a && a->mvprev && p->stage == GFX_STAGE_VS) add(&l, ",\"mvprev\":true");
    if (host.sbuf_align) add(&l, ",\"sbuf_align\":%u", host.sbuf_align);
    if (group != 32) add(&l, ",\"subgroup\":%u", group);
    if (host.gather_bits) add(&l, ",\"gather_bias\":%u", host.gather_bits);
    if (host.zero_locals) add(&l, ",\"zero_locals\":true");
    add(&l, "},\"out\":");
    quoted(&l, folder);
    add(&l, "}");
    return l.s;
}
