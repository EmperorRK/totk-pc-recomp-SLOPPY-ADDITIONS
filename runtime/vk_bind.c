// The bind ops: what the game binds goes into the context, and what that changed is noted. Nothing else is touched, so
// the state scan of a chunked replay runs them as well (vk_chunks.c).
#include <stddef.h>
#include <string.h>

#include "host.h"
#include "nvn_api.h"
#include "vk_exec.h"
#include "vk_shader_sel.h"

enum { STAGES = 6, TEXTURES = 128, IMAGES = 32, STREAMS = 16 };

static int within(int32_t first, int32_t n, int32_t most) { return first >= 0 && n >= 0 && n <= most && first <= most - n; }

// Copies n bytes and answers whether they were others. The draws after a rebind of the same thing look for nothing new.
static int put(void *to, const void *from, size_t n) { return memcmp(to, from, n) ? memcpy(to, from, n), 1 : 0; }

static void program(VkExec *ex, const p_bind_program *b) {
    if (b->prog != ex->prog || b->serial != ex->prog_serial || b->stages != ex->prog_stages) ex->dirt.prog = 1;
    ex->prog = b->prog, ex->prog_serial = b->serial, ex->prog_stages = b->stages;
    memcpy(ex->prog_st, b->st, sizeof ex->prog_st);
}

static void state(VkExec *ex, const p_bind_state *b) {
#define PART(m) {offsetof(VkExec, pipe.m), sizeof ex->pipe.m}
    static const struct { uint32_t at, n; } PARTS[] = {
        [NVN_STATE_COLOR] = PART(color), [NVN_STATE_CHMASK] = PART(chmask), [NVN_STATE_MS] = PART(ms),
        [NVN_STATE_POLY] = PART(poly), [NVN_STATE_DS] = PART(ds),
    };
#undef PART
    if (b->kind == NVN_STATE_BLEND) {       // names its target itself
        blend_st s;
        memcpy(&s, b->bytes, sizeof s);
        if (s.target < 8) ex->pipe_gen += (uint64_t)put(&ex->pipe.blend[s.target], &s, sizeof s);
    } else if (b->kind == NVN_STATE_POINT_SIZE) {
        memcpy(&ex->point_size, b->bytes, sizeof ex->point_size);       // no part of a pipeline
    } else if (b->kind > 0 && b->kind < (int)(sizeof PARTS / sizeof *PARTS)) {
        ex->pipe_gen += (uint64_t)put((uint8_t *)ex + PARTS[b->kind].at, b->bytes, PARTS[b->kind].n);
    }
}

// NVN takes a list of vertex attributes or streams whole: what it does not name is gone.
static int list(void *to, size_t all, const void *st, int32_t first, int32_t n) {
    _Alignas(8) uint8_t next[sizeof(vs_st) * STREAMS] = {0};
    size_t one = all / STREAMS;
    memcpy(next + one * (size_t)first, st, one * (size_t)n);
    return put(to, next, all);
}

static void buffer(p_bind_buf *slots, int32_t count, uint32_t *dirt, const p_bind_buf *b) {
    if (within(b->index, 1, count) && put(&slots[b->index], b, sizeof *b)) *dirt |= 1u << b->index;
}

// The handles go to slots; dirt, if there is any, has 64 of them per word. Answers whether one is another now.
static int handles(uint64_t *slots, uint64_t *dirt, const p_bind_handles *b) {
    int any = 0;
    for (int32_t i = 0, s = b->first; i < b->n; i++, s++) {
        if (slots[s] == b->h[i]) continue;
        slots[s] = b->h[i], any = 1;
        if (dirt) dirt[s / 64] |= 1ull << (s % 64);
    }
    return any;
}

static int sane(const p_bind_handles *b, int32_t count) {
    if (within(b->stage, 1, STAGES) && b->n <= 32 && within(b->first, b->n, count)) return 1;
    static int told;
    if (!__atomic_exchange_n(&told, 1, __ATOMIC_RELAXED))
        rt_log("vk: a bind of %d handles at %d of stage %d is out of range: ignored (logged once)", b->n, b->first, b->stage);
    return 0;
}

void vk_exec_bind(VkExec *ex, uint32_t op, const void *payload) {
    switch (op) {
    case OP_BIND_PROGRAM: program(ex, payload); return;
    case OP_BIND_STATE: state(ex, payload); return;
    case OP_BIND_VATTR: {
        const p_bind_vattr *b = payload;
        if (within(b->first, b->n, STREAMS) && list(ex->pipe.vattr, sizeof ex->pipe.vattr, b->st, b->first, b->n))
            ex->pipe_gen++, ex->ans_ok &= (uint8_t)~1u;     // the shader's input types come from it
        return;
    }
    case OP_BIND_VSTREAM: {
        const p_bind_vstream *b = payload;
        if (within(b->first, b->n, STREAMS)) ex->pipe_gen += (uint64_t)list(ex->pipe.vstream, sizeof ex->pipe.vstream, b->st, b->first, b->n);
        return;
    }
    case OP_BIND_VBUF: {
        const p_bind_vbuf *b = payload;
        if (!within(b->first, b->n, STREAMS)) return;
        for (int32_t i = 0; i < b->n; i++)
            if (put(&ex->vbuf[b->first + i], &b->r[i], sizeof b->r[i])) ex->dirt.vbuf |= 1u << (b->first + i);
        return;
    }
    case OP_BIND_UBO: case OP_BIND_SSBO: {
        const p_bind_buf *b = payload;
        int st = b->stage;
        if (!within(st, 1, STAGES)) return;
        if (op == OP_BIND_UBO) buffer(ex->ubo[st], sizeof ex->ubo[st] / sizeof *b, &ex->dirt.ubo[st], b);
        else buffer(ex->ssbo[st], sizeof ex->ssbo[st] / sizeof *b, &ex->dirt.ssbo[st], b);
        return;
    }
    case OP_BIND_TEX: {
        const p_bind_handles *b = payload;
        if (!sane(b, TEXTURES) || !handles(ex->tex[b->stage], ex->dirt.tex[b->stage], b)) return;
        ex->tex_serial++, ex->fs_tex_serial += b->stage == NVN_STAGE_FS;
        return;
    }
    case OP_BIND_IMG: {
        const p_bind_handles *b = payload;
        uint64_t dirt = 0;
        if (!sane(b, IMAGES) || !handles(ex->img[b->stage], &dirt, b)) return;
        ex->tex_serial++, ex->dirt.img[b->stage] |= (uint32_t)dirt;
        return;
    }
    case OP_BIND_SAMP: {        // a texture's handle has its sampler in it: no draw reads these
        const p_bind_handles *b = payload;
        if (sane(b, TEXTURES)) handles(ex->samp[b->stage], NULL, b);
        return;
    }
    }
    rt_fatal("vk: op %s is not a bind op", nvn_op_name(op));
}
