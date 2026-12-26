// The back end without a graphics card (TOTK_GPU=null): nothing is drawn, and of the recorded commands only those are
// carried out whose result the game's code can see in memory: signals, counter reports, and copies, fills and updates of
// buffers. A submission is over when it returns. For tests of the game's side alone.
#include <string.h>

#include "gfx.h"
#include "host.h"
#include "nvn_api.h"

static uint64_t submitted;   // submissions so far, all of them done

// [addr, addr + size) of a memory pool, NULL when only a graphics card could reach it. An address outside all pools is a
// fault of the game or of our front end, and the picture would not show it here.
static void *memory(uint64_t addr, uint64_t size, const char *what) {
    if (nvn_gpu_only(addr)) return NULL;
    if (!nvn_pool_find(addr, size + !size))
        rt_fatal("gfx: null back end: %s at %#llx (%llu bytes) is in no memory pool", what, (unsigned long long)addr,
                 (unsigned long long)size);
    return (void *)(uintptr_t)addr;
}

static void signal_event(const p_signal_event *s) {
    if (s->mode == NVN_EVENT_SIGNAL_MODE_ADD) __atomic_fetch_add(s->val, s->value, __ATOMIC_RELEASE);
    else __atomic_store_n(s->val, s->value, __ATOMIC_RELEASE);
}

// Nothing was drawn, so everything counted is 0; the time is the console's, 19.2 million ticks a second.
static void report_counter(const p_report_counter *c) {
    NVNcounterData *to = memory(c->addr, sizeof *to, "counter report");
    const uint64_t zero_and_time[2] = {0, (uint64_t)((unsigned __int128)kern_now_ns() * 19200000 / 1000000000)};
    _Static_assert(sizeof *to == sizeof zero_and_time, "NVNcounterData is a counter and a time");
    if (to) memcpy(to, zero_and_time, sizeof zero_and_time);
}

static void copy_buffer(const p_copy_b2b *c) {
    const void *from = memory(c->src, c->size, "buffer copy source");
    void *to = memory(c->dst, c->size, "buffer copy target");
    if (from && to) memmove(to, from, c->size);
}

static void fill_buffer(const p_clear_buf *c) {
    uint32_t *to = memory(c->addr, c->size, "buffer fill");
    if (to)
        for (uint32_t *end = to + c->size / sizeof *to; to < end; to++) *to = c->value;
}

static void update_uniforms(const p_update_ub *u) {
    void *to = memory(u->dst, u->size, "uniform update");
    if (to) memcpy(to, u->data, u->size);
}

static void replay(uint64_t recording) {
    if (nvn_rec_checking) nvn_rec_check(recording);
    for (const op_hdr *op = nvn_op_first(recording); op->op != OP_END; op = nvn_op_next(op)) {
        const void *p = nvn_op_payload(op);
        switch (op->op) {
        case OP_CALL: replay(((const p_jump *)p)->target); break;
        case OP_SIGNAL_EVENT: signal_event(p); break;
        case OP_REPORT_COUNTER: report_counter(p); break;
        case OP_COPY_B2B: copy_buffer(p); break;
        case OP_CLEAR_BUF: fill_buffer(p); break;
        case OP_UPDATE_UB: update_uniforms(p); break;
        }
    }
}

static uint64_t submit(const uint64_t *recordings, int n) {
    nvn_pins_sweep(nvn_submit_count(), NULL, 0);   // nothing here looks at a finalized texture later
    for (const uint64_t *r = recordings; r < recordings + n; r++) replay(*r);
    return __atomic_add_fetch(&submitted, 1, __ATOMIC_ACQ_REL);
}

static uint64_t done(void) { return __atomic_load_n(&submitted, __ATOMIC_ACQUIRE); }
static int wait_for(uint64_t value, uint64_t timeout_ns) { (void)timeout_ns; return value <= done(); }

static void present(const tex_t *t, const int crop[4], uint64_t at_ns) {
    (void)t, (void)crop, (void)at_ns;
    __atomic_fetch_add(&gfx_counters.frames, 1, __ATOMIC_RELAXED);
}

// Black, slice by slice: what lies between the slices is not ours to touch.
static void read_texels(const tex_t *t, const view_t *v, const NVNcopyRegion *r, uint8_t *dst, uint64_t row, uint64_t img) {
    const uint64_t rows = r->height > 1 ? (uint64_t)r->height : 1;
    (void)t, (void)v;
    for (int slice = 0; slice == 0 || slice < r->depth; slice++) memset(dst + (uint64_t)slice * img, 0, rows * row);
}

// ---- calls with nothing to do
static int pool_init(pool_t *p) { return (void)p, 1; }
static void pool_fini(pool_t *p) { (void)p; }
static int map_virtual(pool_t *p, int n, const void *requests) { return (void)p, (void)n, (void)requests, 1; }
static void texture(int id, const tex_t *t, const view_t *v) { (void)id, (void)t, (void)v; }
static void sampler(int id, const samp_par *s) { (void)id, (void)s; }
static void texture_gone(const tex_t *t) { (void)t; }
static void program_gone(const prog_t *p) { (void)p; }
static void finish(void) {}
static void write_texels(const tex_t *t, const view_t *v, const NVNcopyRegion *r, const uint8_t *src, uint64_t row, uint64_t img) {
    (void)t, (void)v, (void)r, (void)src, (void)row, (void)img;
}
static void range(uint64_t addr, uint64_t size) { (void)addr, (void)size; }
static void synced(uint64_t value) { (void)value; }

const GfxBackend gfx_null_backend = {
    "null",
    .pool_init = pool_init, .pool_fini = pool_fini, .pool_map_virtual = map_virtual,
    .texture_register = texture, .texture_release = texture_gone, .sampler_register = sampler, .program_release = program_gone,
    .submit = submit, .fence_wait = wait_for, .fence_done = done, .cpu_synced = synced,
    .present = present, .finish = finish,
    .read_texels = read_texels, .write_texels = write_texels, .guest_written = range, .guest_read = range,
};
