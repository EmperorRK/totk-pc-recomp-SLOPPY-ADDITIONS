// HDR: the game's own shaders that would cut the picture off at white, changed in memory on their way to the driver; the
// shader cache keeps the game's. They are known by what is in them (their constants and the names of their textures), not
// by a hash, so another version of the game or of the translator is still found.
//
// The tonemap is replaced by ours (shaders/hdr_tonemap.frag), which rolls off at the display's peak instead of at white. The
// game's FSR 1 pass, which comes after it in some frames, stays, but its last step no longer clamps to 0..1.
#include <stdlib.h>
#include <string.h>

#include "gfx.h"
#include "hdr_tonemap_spv.h"
#include "host.h"
#include "platform/platform.h"
#include "vk.h"

enum { HEADER = 5, ID_BOUND = 3 };   // words before the first instruction, and which of them is above every id
enum { OP_NAME = 5, OP_EXT_IMPORT = 11, OP_EXT = 12, OP_TYPE_FLOAT = 22, OP_CONSTANT = 43, OP_VARIABLE = 59, OP_STORE = 62,
       OP_ACCESS_CHAIN = 65, OP_DECORATE = 71 };
enum { BINDING = 33, SET = 34, OUTPUT = 3, GLSL_FMAX = 40, GLSL_FCLAMP = 43 };
#define EACH(i, w, n) for (uint64_t i = HEADER; i < (n); i += (w)[i] >> 16)
static uint32_t op_of(uint32_t first) { return first & 0xffff; }

static int whole(const uint32_t *w, uint64_t n) {   // the instructions fill the module: what follows relies on it
    uint64_t i = HEADER;
    while (i < n && w[i] >> 16) i += w[i] >> 16;
    return i == n;
}

// The textures and blocks the tonemap reads. Binding k of ours stands for resource[k].
enum { RESOURCES = 5, SCENE = 1 };
static const char *const resource[RESOURCES] = {"support_buffer", "fp_t_tcb_8", "fp_t_tcb_A", "fp_c1", "fp_c3"};
static const float tonemap_has[4] = {0.298900008f, -1.44269502f, 0.666666687f, 10000.0f};   // red in BT.601's grey, -1/ln 2, 2/3, the bloom's limit
static const uint32_t fsr_has[2] = {0x7ef07ebb, 0x7ef19fff};                                // FSR's fast reciprocals

typedef struct {
    uint32_t id[RESOURCES], binding[RESOURCES], set[RESOURCES];
    unsigned bound, placed;                  // a bit for each resource: has a binding, has a set
    unsigned tonemap, fsr;                   // a bit for each constant above
    uint32_t f32, zero, one, glsl;           // ids of the float type, of 0.0 and 1.0, and of the GLSL instructions
} Found;

static int called(const uint32_t *text, uint32_t words, const char *name) {
    const size_t n = strlen(name) + 1;
    return n <= words * 4 && !memcmp(text, name, n);
}

static Found look(const uint32_t *w, uint64_t n) {   // in one go: a module has its names first, then bindings, then constants
    Found f = {0};
    EACH(i, w, n) {
        const uint32_t *a = w + i + 1, args = (w[i] >> 16) - 1;
        switch (op_of(w[i])) {
        case OP_EXT_IMPORT: if (args >= 2 && called(a + 1, args - 1, "GLSL.std.450")) f.glsl = a[0]; break;
        case OP_NAME:
            for (int k = 0; k < RESOURCES; k++)
                if (args >= 2 && called(a + 1, args - 1, resource[k])) f.id[k] = a[0];
            break;
        case OP_DECORATE:
            for (int k = 0; k < RESOURCES; k++) {
                if (args != 3 || a[0] != f.id[k]) continue;
                if (a[1] == BINDING) f.binding[k] = a[2], f.bound |= 1u << k;
                if (a[1] == SET) f.set[k] = a[2], f.placed |= 1u << k;
            }
            break;
        case OP_TYPE_FLOAT: if (args == 2 && a[1] == 32) f.f32 = a[0]; break;
        case OP_CONSTANT:
            if (args != 3) break;
            for (int k = 0; k < 2; k++) f.fsr |= (unsigned)(a[2] == fsr_has[k]) << k;
            if (a[0] != f.f32) break;
            for (int k = 0; k < 4; k++) f.tonemap |= (unsigned)!memcmp(&a[2], &tonemap_has[k], 4) << k;
            if (a[2] == 0) f.zero = a[1];
            if (a[2] == 0x3f800000) f.one = a[1];
        }
    }
    return f;
}

// clamp(x, 0, 1) becomes max(x, 0) where its result goes to the shader's output; FSR's other clamps are weights and stay.
// max is a word shorter, so the rest moves down. Gives how many changed.
static int unclamp(uint32_t *w, uint64_t *words, const Found *f) {
    enum { POINTER = 1, SHOWN = 2 };
    const uint64_t n = *words;
    const uint32_t ids = w[ID_BOUND];
    uint8_t *is = f->glsl && f->zero && f->one ? calloc(ids, 1) : NULL;   // by id: points into an output, or is stored to one
    if (!is) return 0;
    EACH(i, w, n) {
        const uint32_t *a = w + i + 1, op = op_of(w[i]), args = (w[i] >> 16) - 1;
        if (args < 2 || a[1] >= ids) continue;
        if (op == OP_VARIABLE && args >= 3 && a[2] == OUTPUT) is[a[1]] = POINTER;
        if (op == OP_ACCESS_CHAIN && args >= 3 && a[2] < ids && is[a[2]] == POINTER) is[a[1]] = POINTER;
        if (op == OP_STORE && a[0] < ids && is[a[0]] == POINTER) is[a[1]] = SHOWN;
    }
    int changed = 0;
    uint64_t to = HEADER, len;
    for (uint64_t i = HEADER; i < n; i += len, to += w[to] >> 16) {
        len = w[i] >> 16;
        const uint32_t *a = w + i + 1;   // type, result, instruction set, instruction, x, least, most
        const int clamp = op_of(w[i]) == OP_EXT && len == 8 && a[2] == f->glsl && a[3] == GLSL_FCLAMP && a[5] == f->zero &&
                          a[6] == f->one && a[1] < ids && is[a[1]] == SHOWN;
        memmove(w + to, w + i, (len - (uint64_t)clamp) * 4);
        if (clamp) w[to] = 7u << 16 | OP_EXT, w[to + 4] = GLSL_FMAX, changed++;
    }
    free(is);
    *words = to;
    return changed;
}

// Our tonemap, with its resources where the game's shader has them: null without memory.
static uint32_t *our_tonemap(const Found *f) {
    const uint64_t n = sizeof hdr_tonemap_spv / 4;
    uint32_t *w = malloc(sizeof hdr_tonemap_spv), id[RESOURCES] = {0};
    if (!w) return NULL;
    memcpy(w, hdr_tonemap_spv, sizeof hdr_tonemap_spv);
    for (int step = 0; step < 2; step++)   // first which of our ids is which resource
        EACH(i, w, n) {
            uint32_t *a = w + i + 1;
            if (op_of(w[i]) != OP_DECORATE || (a[1] != BINDING && a[1] != SET)) continue;
            if (!step && a[1] == BINDING && a[2] < RESOURCES) id[a[2]] = a[0];
            for (int k = 0; step && k < RESOURCES; k++)
                if (a[0] == id[k]) {
                    a[2] = a[1] == BINDING ? f->binding[k] : f->set[k];
                    break;
                }
        }
    return w;
}

void vk_hdr_shader_swap(uint32_t **spirv, uint64_t *words) {
    if (!vk_hdr_wanted() || !*spirv || *words < HEADER || !whole(*spirv, *words)) return;
    const Found f = look(*spirv, *words);
    static volatile int32_t fsrs, missed, tonemaps;
    if (f.fsr == 3 && f.id[SCENE]) {
        const int n = unclamp(*spirv, words, &f);
        if (n) rt_log("hdr: the game's FSR pass keeps values above 1 (%d output clamps; %d so far)", n, plat_inc32(&fsrs));
        else if (plat_inc32(&missed) == 1)
            rt_log("hdr: the game's FSR pass was found but no clamp of its output; it still clips HDR highlights");
        return;
    }
    const unsigned all = (1u << RESOURCES) - 1;
    if (f.tonemap != 15 || f.bound != all || f.placed != all) return;
    uint32_t *ours = our_tonemap(&f);
    if (!ours) return;
    free(*spirv);
    *spirv = ours, *words = sizeof hdr_tonemap_spv / 4;
    rt_log("hdr: the game's tonemap shader runs as shaders/hdr_tonemap.frag (%d so far)", plat_inc32(&tonemaps));
}
