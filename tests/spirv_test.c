// Runs runtime/vk_spirv.c on small modules put together here and reads the result back. With a folder as argument it
// writes the changed modules there, for spirv-val --target-env vulkan1.3.
// Compile with a runtime file's flags: clang <flags> tests/spirv_test.c runtime/vk_spirv.c -o t && ./t
#include "vk_spirv.h"
#include "host.h"
#include "vk_hwrt.h"
#include "vk_rt_shader.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { printf("line %d: %s\n", __LINE__, #c); fflush(stdout); _Exit(1); } } while (0)
void rt_fatal(const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); puts(" (fatal)"); fflush(stdout); _Exit(2); }
int vk_hwrt_xfb_enabled(void) { return 0; }
uint32_t vk_rt_shader_vs_uv_output(const uint32_t *w, uint64_t n, int l) { (void)w, (void)n, (void)l; return 0; }

static uint32_t m[4096];
static uint64_t n;
static const char *folder;
static void begin(uint32_t ids) { m[0] = 0x07230203, m[1] = 0x10600, m[2] = 0, m[3] = ids, m[4] = 0, n = 5; }
static void put(uint32_t op, int k, const uint32_t *w) { m[n++] = (uint32_t)(k + 1) << 16 | op; for (int i = 0; i < k; i++) m[n++] = w[i]; }
#define I(op, ...) put(op, (int)(sizeof (uint32_t[]){__VA_ARGS__} / 4), (uint32_t[]){__VA_ARGS__})
static void text(uint32_t op, int k, const uint32_t *before, const char *s) {
    uint32_t w[24] = {0};
    if (k) memcpy(w, before, (size_t)k * 4);
    strcpy((char *)(w + k), s);
    put(op, k + (int)strlen(s) / 4 + 1, w);
}

static uint32_t *out;
static uint64_t len;
static int told;
static void change(const VkspAsk *a) {
    static int nth;
    free(out), out = vksp_module(m, n, a, &len, &told);
    uint64_t i = 5;
    while (i < len && out[i] >> 16) i += out[i] >> 16;
    CHECK(i == len);
    if (!folder) return;
    char p[600];
    snprintf(p, sizeof p, "%s/%d.spv", folder, nth++);
    FILE *f = fopen(p, "wb");
    CHECK(f);
    fwrite(out, 4, len, f), fclose(f);
}
#define ANY 0xfffffff0u
static int count(uint32_t op, int k, const uint32_t *w, uint64_t *where) {      // the instructions that begin like this
    int c = 0;
    for (uint64_t i = 5; i < len; i += out[i] >> 16) {
        int same = (out[i] & 0xffff) == op && (int)(out[i] >> 16) > k;
        for (int j = 0; same && j < k; j++) same = w[j] == ANY || w[j] == out[i + 1 + (uint64_t)j];
        if (same && !c++ && where) *where = i;
    }
    return c;
}
#define COUNT(op, ...) count(op, (int)(sizeof (uint32_t[]){__VA_ARGS__} / 4), (uint32_t[]){__VA_ARGS__}, NULL)
#define AT(op, ...) ({ uint64_t at_ = 0; count(op, (int)(sizeof (uint32_t[]){__VA_ARGS__} / 4), (uint32_t[]){__VA_ARGS__}, &at_); at_; })

// A vertex shader with a block of position, clip and cull distances; `reads`: the member an access chain gets at
static void vertex(uint32_t reads) {
    begin(30);
    I(17, 1), I(17, 32), I(17, 33);
    I(14, 0, 1);
    text(15, 2, (uint32_t[]){0, 1}, "main");
    m[n - 5] += 1u << 16, m[n++] = 20;                          // the interface follows the name
    I(6, 16, 0, 0x736f70), I(6, 16, 2, 0x6c7563);               // names: pos, cul
    I(72, 16, 0, 11, 0), I(72, 16, 1, 11, 3), I(72, 16, 2, 11, 4), I(71, 16, 2);
    I(19, 2), I(33, 3, 2), I(22, 4, 32), I(23, 5, 4, 4), I(21, 6, 32, 0), I(21, 7, 32, 1);
    I(43, 6, 8, 8), I(43, 6, 9, 1), I(43, 7, 10, 0), I(43, 7, 11, 1), I(43, 7, 12, 2), I(43, 4, 13, 0);
    I(28, 14, 4, 8), I(28, 15, 4, 9), I(30, 16, 5, 14, 15), I(32, 17, 3, 16), I(32, 18, 3, 4), I(59, 17, 20, 3);
    I(54, 2, 1, 0, 3), I(248, 21);
    I(65, 18, 22, 20, 10 + reads, 10), I(62, 22, 13);
    put(253, 0, NULL), put(56, 0, NULL);
}

static void outputs(void) {
    GfxShaderIo io[32];
    memset(io, 0, sizeof io);
    io[0] = (GfxShaderIo){GFX_TYPE_FLOAT, 4, 0}, io[1] = (GfxShaderIo){GFX_TYPE_FLOAT, 2, 0}, io[5] = (GfxShaderIo){GFX_TYPE_UINT, 4, 0};
    io[6] = (GfxShaderIo){GFX_TYPE_SINT, 1, 0}, io[31] = (GfxShaderIo){GFX_TYPE_FLOAT, 0, 0};
    vertex(1);
    VkspAsk a = {.outputs = 1u << 0 | 1u << 1 | 1u << 5 | 1u << 6 | 1u << 31, .io = io, .uv = -1};
    change(&a);
    CHECK(!told && COUNT(59, ANY, ANY, 3) == 6 && out[AT(15, 0)] >> 16 == 6 + 5);
    CHECK(COUNT(22, ANY, 32) == 1 && COUNT(23, ANY, 4, 4) == 1 && COUNT(21, ANY, 32, 0) == 1 && COUNT(21, ANY, 32, 1) == 1);   // no type twice
    CHECK(COUNT(23, ANY, 4, 2) == 1 && COUNT(23, ANY, 6, 4) == 1 && COUNT(32, ANY, 3, 5) == 1);
    for (uint32_t l = 0; l < 32; l++) {
        if (!(a.outputs >> l & 1)) { CHECK(!COUNT(71, ANY, 30, l)); continue; }
        CHECK(COUNT(71, ANY, 30, l) == 1);
        uint32_t var = out[AT(71, ANY, 30, l) + 1], start = out[AT(59, ANY, var, 3) + 4], type = out[AT(32, out[AT(59, ANY, var, 3) + 1], 3) + 3];
        CHECK(var < out[3] && start < out[3]);
        int listed = 0;
        for (uint64_t e = AT(15, 0), k = e + 5; k < e + (out[e] >> 16); k++) listed += out[k] == var;
        CHECK(listed == 1);
        if (l == 1 || l == 6) { CHECK(COUNT(46, type, start) == 1); continue; }
        const uint32_t *c = out + AT(44, type, start);
        CHECK(c[0] == (7u << 16 | 44) && c[3] == c[4] && c[4] == c[5] && out[AT(43, ANY, c[3]) + 3] == 0 && out[AT(43, ANY, c[6]) + 3] == 0x3f800000);
        CHECK(AT(44, type, start) < AT(59, ANY, var, 3) && AT(59, ANY, var, 3) < AT(54, 2));
    }
    // without annotations there is no place for theirs
    begin(5), I(17, 1), I(19, 2), I(33, 3, 2), I(54, 2, 1, 0, 3), I(248, 4), put(253, 0, NULL), put(56, 0, NULL);
    const char *was = folder;
    folder = NULL, change(&a), folder = was;
    CHECK(told == VKSP_NO_OUTPUTS && len == n && !memcmp(out, m, n * 4));
}

static void cull_distance(void) {
    VkspAsk a = {.uv = -1, .distances = 8};
    vertex(1), change(&a);
    CHECK(out[AT(30, 16)] == (4u << 16 | 30) && COUNT(72, 16) == 2 && COUNT(6, 16) == 1 && !COUNT(72, 16, 2) && len == n - 1 - 5 - 4);
    a.distances = 9, change(&a);
    CHECK(len == n && !memcmp(out, m, n * 4));
    a.distances = 0, change(&a);
    CHECK(len == n);
    vertex(2), a.distances = 8;                                 // the shader writes it
    const char *was = folder;
    folder = NULL, change(&a), folder = was;
    CHECK(len == n && !memcmp(out, m, n * 4));
}

// A fragment shader of two outputs with a discard in an arm of a selection, one in a loose end and derivatives between
enum { BEFORE = 1, AFTER = 2, CALL = 4 };
static void fragment(int derivative, int locks) {
    begin(40);
    I(17, 1), I(17, 5378);
    text(10, 0, NULL, "SPV_EXT_fragment_shader_interlock");
    I(14, 0, 1);
    text(15, 2, (uint32_t[]){4, 1}, "main"), m[n - 5] += 2u << 16, m[n++] = 10, m[n++] = 11;
    I(16, 1, 7);
    if (locks) I(16, 1, 5366);
    I(71, 10, 30, 0), I(71, 11, 30, 1), I(71, 12, 34, 0), I(71, 12, 33, 3), I(71, 13, 34, 0), I(71, 13, 33, 0);
    I(71, 14, 2), I(72, 14, 0, 35, 0);
    I(19, 2), I(33, 3, 2), I(22, 4, 32), I(20, 5), I(41, 5, 6), I(43, 4, 7, 0), I(32, 8, 3, 4), I(30, 14, 4), I(32, 15, 2, 14);
    I(59, 8, 10, 3), I(59, 8, 11, 3), I(59, 15, 12, 2), I(59, 15, 13, 2);
    I(54, 2, 1, 0, 3), I(248, 20);
    if (derivative & BEFORE) I(207, 4, 30, 7);
    I(247, 22, 0), I(250, 6, 21, 22);
    I(248, 21), put(252, 0, NULL);
    I(248, 22);
    if (derivative & AFTER) I(207, 4, 31, 7);
    if (derivative & CALL) I(57, 2, 32, 33);
    I(247, 24, 0), I(250, 6, 23, 24);
    I(248, 23), put(252, 0, NULL);
    I(248, 24), I(62, 10, 7), put(253, 0, NULL), put(56, 0, NULL);
    I(54, 2, 33, 0, 3), I(248, 34), I(207, 4, 35, 7), put(253, 0, NULL), put(56, 0, NULL);       // another function's is not after
}

static void discards(void) {
    VkspAsk a = {.uv = -1, .demote = 1};
    fragment(BEFORE, 0), change(&a);
    CHECK(told == VKSP_DISCARDS && count(252, 0, NULL, NULL) == 2 && !count(5380, 0, NULL, NULL) && !COUNT(17, 5379));
    for (int k = AFTER; k <= CALL; k *= 2) {                    // the first of the two has one after it
        fragment(k, 0), change(&a);
        CHECK(told == (VKSP_DISCARDS | VKSP_DEMOTED) && count(252, 0, NULL, NULL) == 1 && count(5380, 0, NULL, NULL) == 1 && COUNT(17, 5379) == 1);
        uint64_t at = 0;
        count(5380, 0, NULL, &at);
        CHECK(out[at - 1] == 21 && out[at + 1] == (2u << 16 | 249) && out[at + 2] == 22);
        CHECK(!strcmp((const char *)(out + AT(10, ANY) + 1), "SPV_EXT_demote_to_helper_invocation") && AT(10, ANY) == AT(17, 5379) + 2);
    }
    a.demote = 0, change(&a);
    CHECK(!told && count(252, 0, NULL, NULL) == 2);
}

// Blocks where a discard has to stay: an arm of two selections, and a branch that no selection begins
static void kept_discards(void) {
    begin(40);
    I(17, 1), I(14, 0, 1), I(71, 10, 30, 0), I(19, 2), I(33, 3, 2), I(22, 4, 32), I(20, 5), I(41, 5, 6), I(43, 4, 7, 0);
    I(54, 2, 1, 0, 3), I(248, 20), I(247, 22, 0), I(250, 6, 21, 22), I(248, 22), I(247, 26, 0), I(250, 6, 21, 26);
    I(248, 21), put(252, 0, NULL);
    I(248, 26), I(247, 30, 0), I(251, 7, 27), I(248, 27), I(250, 6, 28, 30), I(248, 28), put(252, 0, NULL);
    I(248, 30), I(207, 4, 31, 7), put(253, 0, NULL), put(56, 0, NULL);
    change(&(VkspAsk){.uv = -1, .demote = 1});
    CHECK(told == VKSP_DISCARDS && len == n && !memcmp(out, m, n * 4));
    // The mark takes a 32-bit type; an input block of vertices whose cull distance is read
    begin(30), I(17, 1), I(14, 0, 1), I(72, 16, 0, 11, 3), I(72, 16, 1, 11, 4), I(19, 2), I(33, 3, 2), I(22, 5, 16), I(22, 4, 32), I(21, 6, 32, 0);
    I(43, 6, 8, 8), I(43, 6, 9, 1), I(28, 14, 4, 8), I(28, 15, 4, 9), I(30, 16, 14, 15), I(28, 19, 16, 9), I(32, 17, 1, 19), I(32, 18, 1, 4), I(59, 17, 20, 1);
    I(54, 2, 1, 0, 3), I(248, 21), I(65, 18, 22, 20, 8, 9, 8), put(253, 0, NULL), put(56, 0, NULL);
    change(&(VkspAsk){.uv = -1, .distances = 8});
    CHECK(len == n && !memcmp(out, m, n * 4));
    m[n - 4] = 8, change(&(VkspAsk){.uv = -1, .distances = 8, .mark = 77});             // the clip distance instead
    CHECK(len == n - 1 - 5 + 4 && COUNT(43, 4, 30, 77) == 1);
    for (uint64_t i = 5; i < n; i += m[i] >> 16)                                        // the cull distance is not the last member
        if ((m[i] & 0xffff) == 72) m[i + 2] ^= 1;
    change(&(VkspAsk){.uv = -1, .distances = 8});
    CHECK(len == n);
}

static void resources(void) {
    VkspAsk a = {.uv = -1, .bindings = 7};
    fragment(0, 0), change(&a);
    CHECK(COUNT(71, 12, 33, 10) == 1 && COUNT(71, 13, 33, 0) == 1 && COUNT(71, 12, 34, 0) == 1);      // 0 is of both stages
    CHECK(!COUNT(17, 5378) && !count(10, 0, NULL, NULL));       // the interlock nobody uses
    a.set = 1, change(&a);
    CHECK(COUNT(71, 12, 34, 1) == 1 && COUNT(71, 13, 34, 1) == 1 && COUNT(71, 12, 33, 3) == 1);
    a = (VkspAsk){.uv = -1, .second_source = 1}, change(&a);
    CHECK(!told && COUNT(71, 11, 30, 0) == 1 && COUNT(71, 11, 32, 1) == 1 && COUNT(71, 10, 30, 0) == 1 && !COUNT(71, 10, 32) && !COUNT(71, ANY, 30, 1));
    const char *was = folder;
    folder = NULL;                                              // two outputs at a location: half a change
    change(&a), memcpy(m, out, len * 4), n = len, change(&a), folder = was;
    CHECK(told == VKSP_NO_SECOND_SOURCE && len == n);
    fragment(0, 1), folder = NULL, a = (VkspAsk){.uv = -1}, change(&a), folder = was;
    CHECK(len == n && !memcmp(out, m, n * 4));
}

int main(int argc, char **argv) {
    folder = argc > 1 && strlen(argv[1]) > 1 ? argv[1] : NULL;
    outputs(), cull_distance(), discards(), resources();
    const char *was = folder;
    folder = NULL, kept_discards(), folder = was;      // not whole modules
    vertex(1);
    change(&(VkspAsk){.uv = -1, .mark = 0x544b0001});
    CHECK(len == n + 4 && COUNT(43, 4, 30, 0x544b0001) == 1 && out[3] == 31 && AT(43, 4, 30) + 4 == AT(54, 2));
    CHECK(!vksp_uses_subgroups(m, n));
    begin(9), I(17, 1), I(17, 64), I(14, 0, 1);
    CHECK(vksp_uses_subgroups(m, n));
    m[n - 1] = 0, m[6] = 1, m[5] = 9u << 16 | 17;               // a length that leads past the end: as it was
    m[8] = 0, folder = NULL;
    told = 9, free(out), out = vksp_module(m, n, &(VkspAsk){.uv = -1, .mark = 3, .demote = 1, .distances = 8, .outputs = 0}, &len, &told);
    CHECK(len == n && !told && !memcmp(out, m, n * 4));
    puts("ok");
    return 0;
}
