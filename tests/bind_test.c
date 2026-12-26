// Runs runtime/vk_bind.c with random bind ops, in and out of range, against a plain model that is compared whole: what is
// bound, what is marked as changed, and the counters that say so.
// Compile with a runtime file's flags: clang <flags> tests/bind_test.c runtime/vk_bind.c -o t && ./t
#include "host.h"
#include "nvn_api.h"
#include "vk_exec.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { printf("line %d, step %d, op %u: %s\n", __LINE__, step, op, #c); fflush(stdout); _Exit(1); } } while (0)
enum { STEPS = 1000000, PAGE = 4096 };
static int step, told;
static uint32_t op;
static uint64_t x = 88172645463325252ull;
static uint32_t rnd(uint32_t n) { x ^= x << 13, x ^= x >> 7, x ^= x << 17; return (uint32_t)(x >> 24) % n; }
void rt_fatal(const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); puts(" (fatal)"); fflush(stdout); _Exit(2); }
void rt_log(const char *f, ...) { (void)f, told++; }
const char *nvn_op_name(uint32_t o) { (void)o; return "?"; }

static VkExec *ex, *m;      // the context and the model
static int32_t number(void) { return rnd(30) ? (int32_t)rnd(8) : (int32_t)rnd(300) - 40; }
static int moved(void *to, const void *from, size_t n) { int d = memcmp(to, from, n) != 0; memmove(to, from, n); return d; }

// Few values, so that most binds repeat one
static void fill(void *p, size_t n) { uint8_t v = (uint8_t)rnd(3); memset(p, v, n); if (rnd(4) == 0) ((uint8_t *)p)[rnd((uint32_t)n)] = 9; }

int main(void) {
    ex = calloc(1, sizeof *ex), m = calloc(1, sizeof *m);
    uint8_t *page = malloc(PAGE + 64);
    for (step = 0; step < STEPS; step++) {
        static const uint32_t OPS[] = {OP_BIND_PROGRAM, OP_BIND_STATE, OP_BIND_VATTR, OP_BIND_VSTREAM, OP_BIND_VBUF, OP_BIND_UBO, OP_BIND_SSBO, OP_BIND_TEX, OP_BIND_SAMP, OP_BIND_IMG};
        op = OPS[rnd(10)];
        if (rnd(50) == 0) memset(&ex->dirt, 0, sizeof ex->dirt), memset(&m->dirt, 0, sizeof m->dirt);
        if (rnd(20) == 0) ex->ans_ok = m->ans_ok = (uint8_t)rnd(4);
        union { p_bind_program prog; p_bind_state st; p_bind_vattr va; p_bind_vstream vs; p_bind_vbuf vb; p_bind_buf buf; p_bind_handles h; } *b, in;
        fill(&in, sizeof in);
        size_t size = 0;
        switch (op) {
        case OP_BIND_PROGRAM:
            in.prog.prog = (const prog_t *)(uintptr_t)rnd(2), in.prog.stages = (int32_t)rnd(2), in.prog.serial = rnd(2), size = sizeof in.prog;
            if (m->prog != in.prog.prog || m->prog_stages != in.prog.stages || m->prog_serial != in.prog.serial) m->dirt.prog = 1;
            m->prog = in.prog.prog, m->prog_stages = in.prog.stages, m->prog_serial = in.prog.serial, memcpy(m->prog_st, in.prog.st, sizeof m->prog_st);
            break;
        case OP_BIND_STATE: {
            in.st.kind = (int32_t)rnd(9) - 1, size = sizeof in.st;
            blend_st s;
            int d = 0;
            switch (in.st.kind) {
            case NVN_STATE_BLEND: memcpy(&s, in.st.bytes, sizeof s), s.target = rnd(10), memcpy(in.st.bytes, &s, sizeof s); if (s.target < 8) d = moved(&m->pipe.blend[s.target], &s, sizeof s); break;
            case NVN_STATE_COLOR: d = moved(&m->pipe.color, in.st.bytes, sizeof m->pipe.color); break;
            case NVN_STATE_CHMASK: d = moved(&m->pipe.chmask, in.st.bytes, sizeof m->pipe.chmask); break;
            case NVN_STATE_MS: d = moved(&m->pipe.ms, in.st.bytes, sizeof m->pipe.ms); break;
            case NVN_STATE_POLY: d = moved(&m->pipe.poly, in.st.bytes, sizeof m->pipe.poly); break;
            case NVN_STATE_DS: d = moved(&m->pipe.ds, in.st.bytes, sizeof m->pipe.ds); break;
            case NVN_STATE_POINT_SIZE: memcpy(&m->point_size, in.st.bytes, 4); break;
            }
            m->pipe_gen += (uint64_t)d;
            break;
        }
        case OP_BIND_VATTR: case OP_BIND_VSTREAM: case OP_BIND_VBUF: {
            int32_t first = number(), n = number();
            int ok = first >= 0 && n >= 0 && first + n <= 16;
            in.va.first = first, in.va.n = n;
            size_t one = op == OP_BIND_VATTR ? sizeof in.va.st[0] : op == OP_BIND_VSTREAM ? sizeof in.vs.st[0] : sizeof in.vb.r[0], head = op == OP_BIND_VBUF ? offsetof(p_bind_vbuf, r) : op == OP_BIND_VATTR ? offsetof(p_bind_vattr, st) : offsetof(p_bind_vstream, st);
            size = head + (ok ? one * (size_t)n : 0);
            if (!ok) break;
            const uint8_t *from = (const uint8_t *)&in + head;
            if (op == OP_BIND_VBUF) {
                for (int i = 0; i < n; i++) if (moved(&m->vbuf[first + i], from + one * (size_t)i, one)) m->dirt.vbuf |= 1u << (first + i);
                break;
            }
            uint8_t next[sizeof m->pipe.vstream + sizeof m->pipe.vattr] = {0};
            memcpy(next + one * (size_t)first, from, one * (size_t)n);
            int d = op == OP_BIND_VATTR ? moved(m->pipe.vattr, next, sizeof m->pipe.vattr) : moved(m->pipe.vstream, next, sizeof m->pipe.vstream);
            m->pipe_gen += (uint64_t)d;
            if (d && op == OP_BIND_VATTR) m->ans_ok &= 2;
            break;
        }
        case OP_BIND_UBO: case OP_BIND_SSBO: {
            int32_t st = in.buf.stage = number(), i = in.buf.index = rnd(4) ? number() : (int32_t)rnd(20);
            size = sizeof in.buf;
            if (st < 0 || st > 5 || i < 0 || i >= (op == OP_BIND_UBO ? 18 : 16)) break;
            if (moved(op == OP_BIND_UBO ? &m->ubo[st][i] : &m->ssbo[st][i], &in.buf, size)) *(op == OP_BIND_UBO ? &m->dirt.ubo[st] : &m->dirt.ssbo[st]) |= 1u << i;
            break;
        }
        default: {
            int32_t st = in.h.stage = number(), first = in.h.first = rnd(2) ? number() : (int32_t)rnd(130), n = in.h.n = rnd(3) ? number() : (int32_t)rnd(34);
            int ok = st >= 0 && st < 6 && first >= 0 && n >= 0 && n <= 32 && first + n <= (op == OP_BIND_IMG ? 32 : 128), d = 0;
            size = offsetof(p_bind_handles, h) + (ok ? 8 * (size_t)n : 0);
            for (int i = 0; i < 32; i++) in.h.h[i] = rnd(3);
            for (int i = 0; ok && i < n; i++) {
                uint64_t *to = op == OP_BIND_TEX ? m->tex[st] : op == OP_BIND_IMG ? m->img[st] : m->samp[st];
                int at = first + i;
                if (to[at] == in.h.h[i]) continue;
                to[at] = in.h.h[i], d = 1;
                if (op == OP_BIND_TEX) m->dirt.tex[st][at >> 6] |= 1ull << (at & 63);
                if (op == OP_BIND_IMG) m->dirt.img[st] |= 1u << at;
            }
            if (op != OP_BIND_SAMP) m->tex_serial += (uint32_t)d;
            if (op == OP_BIND_TEX && st == 1) m->fs_tex_serial += (uint32_t)d;
            if (!ok) CHECK(told <= 1);
        }
        }
        b = (void *)(((uintptr_t)page + 7) & ~(uintptr_t)7);
        memset(b, 0xEE, sizeof *b), memcpy(b, &in, size);       // the payload ends with its last element
        vk_exec_bind(ex, op, b);
        if (step % 16 == 0 || step < 20000) CHECK(!memcmp(ex, m, sizeof *ex));
    }
    CHECK(!memcmp(ex, m, sizeof *ex) && told == 1);
    printf("ok: %d binds, %llu changes of the pipeline\n", STEPS, (unsigned long long)ex->pipe_gen);
    return 0;
}
