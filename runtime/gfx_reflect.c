#include "gfx_reflect.h"

#include <stdlib.h>
#include <string.h>

// In the order of the translator's own numbers for them, from 1 on.
static const char *const format[] = {
    "R8Unorm", "R8Snorm", "R8Uint", "R8Sint",
    "R16Float", "R16Unorm", "R16Snorm", "R16Uint", "R16Sint",
    "R32Float", "R32Uint", "R32Sint",
    "R8G8Unorm", "R8G8Snorm", "R8G8Uint", "R8G8Sint",
    "R16G16Float", "R16G16Unorm", "R16G16Snorm", "R16G16Uint", "R16G16Sint",
    "R32G32Float", "R32G32Uint", "R32G32Sint",
    "R8G8B8A8Unorm", "R8G8B8A8Snorm", "R8G8B8A8Uint", "R8G8B8A8Sint",
    "R16G16B16A16Float", "R16G16B16A16Unorm", "R16G16B16A16Snorm", "R16G16B16A16Uint", "R16G16B16A16Sint",
    "R32G32B32A32Float", "R32G32B32A32Uint", "R32G32B32A32Sint",
    "R10G10B10A2Unorm", "R10G10B10A2Uint", "R11G11B10Float"};
enum { FORMATS = sizeof format / sizeof *format };

const char *gfxre_format(int code) { return code > 0 && code <= FORMATS ? format[code - 1] : NULL; }

// ---- the text. One walk from front to back; at says where it is, NULL after something that is no JSON.

typedef struct { const char *at; } Text;
typedef struct { const char *s; size_t n; } Name;

static int is(Name a, const char *b) { return a.n == strlen(b) && !memcmp(a.s, b, a.n); }

static char next(Text *t) {             // the next character that is no space, not yet taken
    if (!t->at) return 0;
    t->at += strspn(t->at, " \t\r\n");
    return *t->at;
}
static int take(Text *t, char c) {
    if (next(t) != c) return t->at = NULL, 0;
    return t->at++, 1;
}
static Name string(Text *t) {           // as it is written: nothing here has an escape that matters
    Name s = {"", 0};
    if (!take(t, '"')) return s;
    const char *from = t->at;
    for (; *t->at != '"'; t->at++) {
        if (*t->at == '\\') t->at++;
        if (!*t->at) return t->at = NULL, s;
    }
    return (Name){from, (size_t)(t->at++ - from)};
}
// Goes through a list: for (int n = 0; item(t, '[', &n);) takes one value each time.
static int item(Text *t, char open, int *n) {
    if (!*n) {
        if (!take(t, open)) return 0;
    } else if (next(t) == ',') {
        return ++t->at, ++*n;
    }
    if (next(t) == open + 2) return ++t->at, 0;       // ] is 2 after [, and } after {
    return *n ? (t->at = NULL, 0) : ++*n;
}
static int member(Text *t, int *n, Name *name) {
    if (!item(t, '{', n)) return 0;
    *name = string(t);
    return take(t, ':');
}
static void skip(Text *t, int depth) {
    int n = 0;
    Name name;
    char c = next(t);
    if (depth > 20) t->at = NULL;
    else if (c == '"') string(t);
    else if (c == '[') while (item(t, '[', &n)) skip(t, depth + 1);
    else if (c == '{') while (member(t, &n, &name)) skip(t, depth + 1);
    else if (c) {
        size_t len = strspn(t->at, "+-.0123456789abcdefghijklmnopqrstuvwxyzE");       // a number, true, false or null
        t->at = len ? t->at + len : NULL;
    }
}
static long number(Text *t, long otherwise) {
    char c = next(t), *end;
    if (c != '-' && !(c >= '0' && c <= '9')) return skip(t, 0), otherwise;
    long v = strtol(t->at, &end, 10);
    return skip(t, 0), v;
}
static uint32_t bits(Text *t) {         // of a list of numbers
    uint32_t set = 0;
    for (int n = 0; item(t, '[', &n);) {
        long v = number(t, -1);
        if (v >= 0 && v < 32) set |= 1u << v;
    }
    return set;
}

// Which of the game's bindings a handle in constant buffer 2 stands for: NVN's driver keeps them there in three tables.
static int slot_of(int kind, int buffer, uint32_t handle, int separate) {
    static const struct { uint32_t from, to; } table[] = {{0x20, 0x120}, {0x120, 0x168}, {0x168, 0x568}};    // textures with their sampler, images, textures alone
    int which = kind == GFX_RES_IMG ? 1 : separate ? 2 : 0;
    uint32_t at = (handle & 0x3fff) * 4;
    if ((buffer >= 0 && buffer != 2) || at < table[which].from || at >= table[which].to) return -1;
    return (int)(at - table[which].from) / 8;
}

static GfxShaderRes resource(Text *t, int kind) {
    int buffer = kind == GFX_RES_UBO || kind == GFX_RES_SSBO, slot = -1;
    long handle = 0;
    GfxShaderRes r = {.count = 1, .cbuf_slot = buffer && kind == GFX_RES_UBO ? 0 : -1};
    Name name;
    for (int n = 0; member(t, &n, &name);) {
        if (is(name, "binding")) r.binding = (uint16_t)number(t, 0);
        else if (is(name, "slot") && buffer) slot = (int)number(t, -1);
        else if (is(name, "cb_slot") && kind == GFX_RES_SSBO) r.cbuf_slot = (int8_t)number(t, -1);
        else if (is(name, "cb_offset") && kind == GFX_RES_SSBO) handle = number(t, 0);
        else if (is(name, "flags") && kind != GFX_RES_UBO) r.flags = (uint8_t)number(t, 0);
        else if (buffer) skip(t, 0);
        else if (is(name, "type")) r.type = (uint16_t)number(t, 0);
        else if (is(name, "cbuf_slot")) r.cbuf_slot = (int8_t)number(t, -1);
        else if (is(name, "handle")) handle = number(t, 0);
        else if (is(name, "array")) r.count = (uint16_t)number(t, 1);
        else if (is(name, "separate")) r.separate = next(t) == 't', skip(t, 0);
        else if (is(name, "format") && next(t) == '"') {
            Name f = string(t);
            for (int i = 0; i < FORMATS; i++) if (is(f, format[i])) r.format = (uint8_t)(i + 1);
        } else skip(t, 0);
    }
    r.handle = (uint16_t)handle;
    r.slot = (int16_t)(buffer ? slot : slot_of(kind, r.cbuf_slot, (uint32_t)handle, r.separate));
    return r;
}

static int read_text(GfxReflection *r, const char *text, uint64_t size) {
    static const char *const list[GFX_RES_KINDS] = {"cbufs", "sbufs", "textures", "images"};
    if (strlen(text) != size) return 0;
    Text t = {text};
    Name name;
    r->stage = -1;
    for (int n = 0; member(&t, &n, &name);) {
        int kind = 0;
        while (kind < GFX_RES_KINDS && !is(name, list[kind])) kind++;
        if (kind < GFX_RES_KINDS) {
            for (int k = 0; item(&t, '[', &k);) {
                if (!(r->n[kind] & (r->n[kind] - 1))) {         // room for 1, 2, 4, 8 and so on
                    GfxShaderRes *more = realloc(r->res[kind], (r->n[kind] ? 2 * (size_t)r->n[kind] : 1) * sizeof *more);
                    if (!more) return 0;
                    r->res[kind] = more;
                }
                r->res[kind][r->n[kind]++] = resource(&t, kind);
            }
        } else if (is(name, "stage")) {
            name = string(&t);
            r->stage = is(name, "vs") ? GFX_STAGE_VS : is(name, "ps") ? GFX_STAGE_FS : is(name, "cs") ? GFX_STAGE_CS : -1;
        } else if (is(name, "tex_queried") || is(name, "img_queried")) r->use.slots |= bits(&t);
        else if (is(name, "mvprev_banks")) r->mvprev_banks = (uint32_t)number(&t, 0);
        else skip(&t, 0);
    }
    return !next(&t) && t.at && r->stage >= 0;
}

// ---- the module (SPIR-V 1.6, chapters 2.3 and 3)

enum { EXECUTION_MODE = 16, TYPE_INT = 21, TYPE_FLOAT, TYPE_VECTOR, TYPE_ARRAY = 28, TYPE_POINTER = 32, VARIABLE = 59, DECORATE = 71 };
enum { LOCAL_SIZE = 17, LOCATION = 30, COMPONENT = 31, INPUT = 1, OUTPUT = 3 };

typedef struct {                        // of an id
    GfxShaderIo io;                     // as a type; packed as a variable
    uint8_t place;                      // its location and 1
    uint32_t to;                        // a pointer: to this type
} Id;

static int read_module(GfxReflection *r, const uint32_t *w, uint64_t n) {
    r->local[0] = r->local[1] = r->local[2] = 1;
    if (n < 5 || w[0] != 0x07230203) return 0;
    uint64_t at = 5;
    while (at < n && w[at] >> 16) at += w[at] >> 16;
    if (at != n) return 0;
    uint32_t ids = w[3] < 1u << 20 ? w[3] : 1u << 20;           // the translator stays far below
    Id *id = calloc((size_t)ids + 2, sizeof *id);
    if (!id) return 0;
    for (at = 5; at < n; at += w[at] >> 16) {
        // The first two are ids in most of these. For one that the table has no room for there are two places at its end:
        // what is written goes to the last, what is read comes from the other, which stays empty.
        uint32_t len = w[at] >> 16, a[4] = {0};
        for (uint32_t i = 1; i < len && i <= 4; i++) a[i - 1] = w[at + i];
        Id *own = &id[a[0] < ids ? a[0] : ids + 1];
        const Id *of = &id[a[1] < ids ? a[1] : ids];
        switch (w[at] & 0xffff) {
        case EXECUTION_MODE: if (a[1] == LOCAL_SIZE && len > 5) memcpy(r->local, &w[at + 3], sizeof r->local); break;
        case DECORATE:
            if (a[1] == LOCATION) own->place = a[2] < 32 ? (uint8_t)(a[2] + 1) : 0;
            if (a[1] == COMPONENT) own->io.packed = 1;
            break;
        case TYPE_INT: own->io.type = a[2] ? GFX_TYPE_SINT : GFX_TYPE_UINT, own->io.comps = 1; break;
        case TYPE_FLOAT: own->io.type = GFX_TYPE_FLOAT, own->io.comps = 1; break;
        case TYPE_VECTOR: own->io.type = of->io.type, own->io.comps = (uint8_t)a[2]; break;
        case TYPE_ARRAY: own->io.type = of->io.type, own->io.comps = of->io.comps; break;
        case TYPE_POINTER: own->to = a[2]; break;
        case VARIABLE:
            if ((a[2] == INPUT || a[2] == OUTPUT) && a[0] < ids && of->place) {
                const Id *type = &id[own->to < ids ? own->to : ids];
                GfxShaderIo io = {type->io.type, type->io.comps ? type->io.comps : 4, of->io.packed};
                (a[2] == INPUT ? r->in : r->out)[of->place - 1] = io;
                *(a[2] == INPUT ? &r->in_mask : &r->out_mask) |= 1u << (of->place - 1);
            }
        }
    }
    free(id);
    return 1;
}

int gfxre_read(GfxReflection *r, const uint32_t *words, uint64_t n, const char *text, uint64_t size) {
    memset(r, 0, sizeof *r);
    if (!read_text(r, text, size) || !read_module(r, words, n)) return gfxre_free(r), 0;
    if (r->stage == GFX_STAGE_VS) r->use.attrs = r->in_mask;
    if (r->stage == GFX_STAGE_FS) r->use.fouts = r->out_mask & 0xff;
    return 1;
}

void gfxre_free(GfxReflection *r) {
    for (int k = 0; k < GFX_RES_KINDS; k++) free(r->res[k]), r->res[k] = NULL, r->n[k] = 0;
}
