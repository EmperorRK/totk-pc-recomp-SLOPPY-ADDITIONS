// Runs runtime/vk_varying.c against a plain model: a table of what every fragment shader read, looked through anew for
// each question.
// Compile with a runtime file's flags: clang <flags> tests/varying_test.c runtime/vk_varying.c <platform files> -o t && ./t
#include "vk_varying.h"
#include "host.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { printf("line %d, step %d: %s\n", __LINE__, step, #c); fflush(stdout); _Exit(1); } } while (0)
enum { VS = 5000, FS = 60, STEPS = 200000 };
static int step;
static uint64_t x = 88172645463325252ull;
static uint32_t rnd(uint32_t n) { x ^= x << 13, x ^= x >> 7, x ^= x << 17; return (uint32_t)(x >> 24) % n; }
void rt_log(const char *f, ...) { (void)f; }
void rt_fatal(const char *f, ...) { puts(f); fflush(stdout); _Exit(2); }

typedef struct { _Alignas(16) uint32_t in, out; GfxShaderIo io[32]; } Sh;
static Sh vs[VS], fs[FS];
uint32_t gfx_shader_inputs(const GfxShader *s, GfxShaderIo io[32]) { if (io) memcpy(io, ((const Sh *)s)->io, sizeof fs[0].io); return ((const Sh *)s)->in; }
uint32_t gfx_shader_outputs(const GfxShader *s, GfxShaderIo io[32]) { if (io) memcpy(io, ((const Sh *)s)->io, sizeof fs[0].io); return ((const Sh *)s)->out; }

static struct { uint32_t read; GfxShaderIo io[32]; int met; } model[VS];
static void meet(int v, int f) {
    model[v].met = 1;
    for (int i = 0; i < 32; i++) {
        if (!(fs[f].in >> i & 1) || fs[f].io[i].packed) continue;
        if (!(model[v].read >> i & 1)) model[v].read |= 1u << i, model[v].io[i] = fs[f].io[i];
        else if (model[v].io[i].type == fs[f].io[i].type && fs[f].io[i].comps > model[v].io[i].comps) model[v].io[i].comps = fs[f].io[i].comps;
    }
}

int main(void) {
    for (int i = 0; i < VS; i++) {
        vs[i].out = rnd(1u << 24) & rnd(1u << 24) << 8;
        for (int k = 0; k < 32; k++) vs[i].io[k] = (GfxShaderIo){(uint8_t)rnd(3), (uint8_t)(1 + rnd(4)), 0};
    }
    for (int i = 0; i < FS; i++) {
        fs[i].in = rnd(1u << 24) << rnd(9) & (rnd(1u << 24) << 8 | rnd(256));
        for (int k = 0; k < 32; k++) fs[i].io[k] = (GfxShaderIo){(uint8_t)(rnd(9) ? 0 : rnd(3)), (uint8_t)(1 + rnd(4)), rnd(12) == 0};
    }
    int all = 0;
    uint64_t added = 0;
    for (; step < STEPS; step++) {
        if (step == STEPS / 2) vkvy_open(all = 1);
        int v = (int)rnd(rnd(3) ? 40 : 1 + (uint32_t)step * (uint64_t)VS / STEPS), f = (int)rnd(FS);
        const GfxShader *V = (const GfxShader *)&vs[v], *F = (const GfxShader *)&fs[f];
        GfxShaderIo io[32], want[32] = {0};
        memset(io, 0xaa, sizeof io);
        uint32_t lacks = 0, got;
        switch (rnd(4)) {
        case 0: vkvy_meet(V, F), meet(v, f); continue;
        case 1:
            got = vkvy_for_pair(V, rnd(9) ? F : (F = NULL), io);
            for (int i = 0; F && i < 32; i++)
                if (fs[f].in >> i & 1 && !fs[f].io[i].packed && !(vs[v].out >> i & 1)) lacks |= 1u << i, want[i] = fs[f].io[i];
            break;
        default:
            got = vkvy_for_all(V, rnd(3) ? F : (F = NULL), io);
            if (F) meet(v, f);
            for (int i = 0; i < 32; i++) {
                if (vs[v].out >> i & 1 || !(all || model[v].read >> i & 1)) continue;
                lacks |= 1u << i;
                want[i] = model[v].read >> i & 1 ? model[v].io[i] : (GfxShaderIo){GFX_TYPE_FLOAT, 4, 0};
                if (F && fs[f].in >> i & 1 && !fs[f].io[i].packed && want[i].type != fs[f].io[i].type) want[i] = fs[f].io[i];
            }
        }
        CHECK(got == lacks && !memcmp(io, want, sizeof io));
        added += (uint64_t)__builtin_popcount(got);
    }
    uint32_t n, m = 0;
    uint64_t locations, l = 0;
    vkvy_counts(&n, &locations);
    for (int i = 0; i < VS; i++) m += (uint32_t)model[i].met, l += (uint64_t)__builtin_popcount(model[i].read);
    CHECK(n == m && locations == l && n > 3000);
    printf("ok: %d steps, %u vertex shaders, %.1f outputs added a time\n", STEPS, n, (double)added / STEPS);
    return 0;
}
