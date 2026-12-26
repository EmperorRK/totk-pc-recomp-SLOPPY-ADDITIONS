#include "vk_varying.h"

#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "platform/platform.h"

#define LOG_ONCE(...) do { static volatile int32_t once_; if (!plat_xchg32(&once_, 1)) rt_log(__VA_ARGS__); } while (0)

typedef struct { const GfxShader *vs; uint32_t read; GfxShaderIo io[32]; } Met;
static struct { PlatMutex lock; Met **at; uint32_t room, n; int all; } T = {.lock = PLAT_MUTEX_INIT};    // room: a power of two, never full

void vkvy_open(int all) { T.all = all; }

static Met **place(Met **at, uint32_t room, const GfxShader *vs) {
    uint32_t i = (uint32_t)(((uintptr_t)vs >> 4) * 0x9e3779b1u) >> 7;
    while (at[i &= room - 1] && at[i]->vs != vs) i++;
    return &at[i];
}

static Met *met(const GfxShader *vs, int add) {             // under the lock
    if (add && T.n + T.n / 2 >= T.room) {
        uint32_t room = T.room ? T.room * 2 : 1024;
        Met **at = calloc(room, sizeof *at);
        if (!at) rt_fatal("vk: out of memory (varyings)");
        for (uint32_t i = 0; i < T.room; i++)
            if (T.at[i]) *place(at, room, T.at[i]->vs) = T.at[i];
        free(T.at), T.at = at, T.room = room;
    }
    if (!T.room) return NULL;
    Met **m = place(T.at, T.room, vs);
    if (!*m && add) {
        if (!(*m = calloc(1, sizeof **m))) rt_fatal("vk: out of memory (varyings)");
        (*m)->vs = vs, T.n++;
    }
    return *m;
}

static uint32_t reads(const GfxShader *fs, GfxShaderIo io[32]) {
    uint32_t r = fs ? gfx_shader_inputs(fs, io) : 0;
    for (uint32_t left = r; left; left &= left - 1)
        if (io[__builtin_ctz(left)].packed) r &= ~(left & -left);       // several values share the location: the translator's own
    return r;
}

// Adds what a fragment shader reads to m. The first type seen of a location stays.
static void widen(Met *m, uint32_t read, const GfxShaderIo io[32]) {
    for (uint32_t left = read; left; left &= left - 1) {
        int i = __builtin_ctz(left);
        GfxShaderIo *o = &m->io[i];
        if (!(m->read >> i & 1)) *o = io[i];
        else if (o->type == io[i].type && o->comps < io[i].comps) o->comps = io[i].comps;
    }
    m->read |= read;
}

void vkvy_meet(const GfxShader *vs, const GfxShader *fs) {
    GfxShaderIo io[32];
    uint32_t r = reads(fs, io);
    plat_mutex_lock(&T.lock);
    widen(met(vs, 1), r, io);
    plat_mutex_unlock(&T.lock);
}

static uint32_t lacking(const GfxShader *vs, uint32_t read, GfxShaderIo io[32]) {
    uint32_t lacks = read & ~gfx_shader_outputs(vs, NULL);
    for (int i = 0; i < 32; i++)
        if (!(lacks >> i & 1)) io[i] = (GfxShaderIo){0};
    return lacks;
}

uint32_t vkvy_for_pair(const GfxShader *vs, const GfxShader *fs, GfxShaderIo io[32]) {
    GfxShaderIo out[32];
    uint32_t r = reads(fs, io), w = gfx_shader_outputs(vs, out);
    for (uint32_t both = r & w; both; both &= both - 1) {
        int i = __builtin_ctz(both);
        if (out[i].type != io[i].type) LOG_ONCE("vk_pipeline: varying %d is type %d in the vertex stage, %d in the fragment stage", i, out[i].type, io[i].type);
    }
    return lacking(vs, r, io);
}

uint32_t vkvy_for_all(const GfxShader *vs, const GfxShader *fs, GfxShaderIo io[32]) {
    GfxShaderIo own[32];
    uint32_t r = reads(fs, own), read = 0;
    plat_mutex_lock(&T.lock);
    Met *m = met(vs, fs != NULL);
    if (m) widen(m, r, own), read = m->read, memcpy(io, m->io, sizeof m->io);
    plat_mutex_unlock(&T.lock);
    for (uint32_t left = r; left; left &= left - 1) {       // another fragment shader read it as another type
        int i = __builtin_ctz(left);
        if (io[i].type == own[i].type) continue;
        LOG_ONCE("vk_pipeline: varying %d read as type %d and %d by fragment shaders of one vertex shader", i, io[i].type, own[i].type);
        io[i] = own[i];
    }
    for (int i = 0; T.all && i < 32; i++)
        if (!(read >> i & 1)) io[i] = (GfxShaderIo){GFX_TYPE_FLOAT, 4, 0};
    return lacking(vs, T.all ? ~0u : read, io);
}

void vkvy_counts(uint32_t *shaders, uint64_t *locations) {
    plat_mutex_lock(&T.lock);
    *shaders = T.n, *locations = 0;
    for (uint32_t i = 0; i < T.room; i++)
        if (T.at[i]) *locations += (uint64_t)__builtin_popcount(T.at[i]->read);
    plat_mutex_unlock(&T.lock);
}
