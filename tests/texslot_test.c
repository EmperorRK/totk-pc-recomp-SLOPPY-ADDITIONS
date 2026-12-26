// What threads are told about a slot of the game's texture pool, from runtime/vk_texture.c with models around it.
// The rule: who kept an answer with the token it had before may go on using it for as long as the token is the same, unless the
// slot changes hands within the submission. Random calls are made, and after each one every kept answer is compared with a new
// search. Then threads read tokens while slots move about: a token never goes back.
//     texslot_test [trace]    trace: every answer is printed, to compare two versions of the file
#include "vk_texture.c"

#include <stdarg.h>

static int step;
static void fail(int line, const char *what) { printf("step %d line %d: %s\n", step, line, what); fflush(stdout); _Exit(1); }
#define CHECK(c) ((c) ? (void)0 : fail(__LINE__, #c))
static uint64_t x = 88172645463325252ull;
static uint32_t rnd(uint32_t n) { x ^= x << 13, x ^= x >> 7, x ^= x << 17; return (uint32_t)(x >> 24) % n; }

// ---- the runtime around it
GfxStats gfx_counters;
unsigned rt_trace;
volatile int32_t rt_oom_req;
VkBindEpoch vk_bind_epoch;
static VkCtx ctx;
static uint32_t pos = NOW;
void rt_log(const char *f, ...) { (void)f; }
void rt_fatal(const char *f, ...) { printf("%s\n", f); _Exit(2); }
int rt_knob(const char *n, const char *d) { (void)n; return atoi(d); }
int cfg_bool(const char *n) { (void)n; return 1; }
void perf_count(int k) { (void)k; }
uint64_t perf_begin(void) { return 0; }
void perf_end(int k, uint64_t t) { (void)k, (void)t; }
VkCtx *vk_ctx(void) { return &ctx; }
uint32_t vk_exec_replay_pos(void) { return pos; }
int vk_exec_chunk_behind(void) { return 0; }
void vk_exec_chunk_settle(void) {}
uint64_t vk_exec_recording_fence(void) { return 0; }
int vk_exec_part_mark(void) { return 0; }
void vk_exec_frame_written(const tex_t *t) { (void)t; }
void vk_exec_image_gone(VkImage i) { (void)i; }
void vk_defer_image(VkImage i, VmaAllocation a) { (void)i, (void)a; }
void vk_defer_free(void *p) { (void)p; }   // kept, so that a stale answer is one that differs and not a crash
int vk_present_reads(VkImage i, uint64_t *f) { (void)i, (void)f; return 0; }
void vk_wait_note(int w, uint64_t ns) { (void)w, (void)ns; }
void vk_headroom_release(void) {}
void vks_new_submit(void) {}
int vk_matlayer_on(void) { return 0; }
int nvn_fmt_bpb(int f, int *w, int *h) { (void)f; if (w) *w = 1; if (h) *h = 1; return 4; }
int vk_mem_changed(uint64_t a, uint64_t n, uint32_t since, uint32_t *now) { (void)a, (void)n, (void)since; *now = 1; return 0; }
int vk_mem_changed_snap(uint64_t a, uint64_t n, uint32_t since, uint32_t e, uint32_t *now) { (void)e; return vk_mem_changed(a, n, since, now); }
int tex_vk_format(int f, TexVkFormat *o) { *o = (TexVkFormat){.vk = (VkFormat)f}; return 1; }
int tex_vk_format_supported(const TexVkFormat *f) { (void)f; return 1; }
int vkx_mirrored(const tex_t *t) { return t->d.width & 1; }
void vkx_log(volatile int32_t *n, const char *f, ...) { (void)n, (void)f; }
int vkx_create(const tex_t *t, const TexVkFormat *f, VkxSpec *s, VkxImage *o) {
    static uint64_t made;
    *s = (VkxSpec){.ci = {.format = f->vk, .extent = {t->d.width, t->d.height, 1}, .mipLevels = 1, .arrayLayers = 1}, .scale = 1};
    *o = (VkxImage){.image = (VkImage)(uintptr_t)++made};
    return 1;
}
void vkt_fill(const VktTex *t, int again) { (void)t, (void)again; }
int vkf_alike(const VktTex *a, const VktTex *b) { (void)a, (void)b; return 0; }
int vkf_take(const VktTex *a, const VktTex *b) { (void)a, (void)b; return 0; }
int vkf_start(const VktTex *a, const VktTex *b, int n) { (void)a, (void)b, (void)n; return 0; }
void vkb_drawn(VkbItem *i, int m) { (void)m; i->ahead = 1; }
int vkb_holds_newest(const VkbItem *i) { return i->ahead; }
void vkb_gone(VkbItem *i) { (void)i; }
// which released ones go: at times the oldest does, from within the release as in vk_texage.c
static void (*drop_it)(VkaItem *);
static VkaItem *out[64];
static int nout;
void vka_init(void (*f)(VkaItem *)) { drop_it = f; }
void vka_made(VkaItem *i) { (void)i; }
void vka_gone(VkaItem *i) { for (int k = 0; k < nout; k++) if (out[k] == i) { memmove(out + k, out + k + 1, sizeof *out * (size_t)(--nout - k)); break; } i->released = 0; }
void vka_back(VkaItem *i) { vka_gone(i); }
void vka_release(VkaItem *i, uint64_t b, int r) { (void)b, (void)r; i->released = 1; out[nout++] = i; while (nout > 12) drop_it(out[0]); }
void vka_submit(uint32_t s, uint64_t ms) { (void)ms; if (s % 16 == 0 && nout) drop_it(out[0]); }
void vka_out_of_memory(void) {}
// what these calls do not get to
#define NOT(f) __asm__(".globl " #f "\n" #f ":\n ud2\n");
NOT(nvn_tex_level_offset) NOT(vk_defer_buffer) NOT(vk_guest_written) NOT(vk_itemtype_gen) NOT(vk_itemtype_of_id) NOT(vk_matlayer_map)
NOT(vk_matlayer_mark) NOT(vk_mem_snap_stats) NOT(vk_memx_bad) NOT(vk_memx_mode) NOT(vk_upload_flush) NOT(vka_log)
NOT(vkb_ahead) NOT(vkb_edited) NOT(vkb_log) NOT(vkb_oneshot) NOT(vkb_record) NOT(vkb_return) NOT(vkb_return_done) NOT(vkb_stored) NOT(vkb_value)
NOT(vkb_waiting) NOT(vkc_box) NOT(vkc_box_store) NOT(vkc_box_zero) NOT(vks_shutdown) NOT(vkt_fill_log) NOT(vkt_read_free)
NOT(vkt_read_record) NOT(vkt_read_rows) NOT(vkt_write_plan) NOT(vkt_write_record) NOT(vkt_write_stage) NOT(vmaDestroyBuffer)
NOT(vmaGetAllocationInfo)

// ---- the calls
enum { IDS = 48, ADDRS = 6 };
static uint8_t storage[ADDRS][64];
static tex_t some_tex(void) {
    static const int formats[] = {NVN_FORMAT_RGBA8, NVN_FORMAT_RGBA8_SRGB, NVN_FORMAT_BGRA8};
    tex_t t = {.mem = storage[rnd(ADDRS)]};
    t.d.target = NVN_TEXTURE_TARGET_2D, t.d.format = formats[rnd(3)], t.d.width = 64 + (int)rnd(3), t.d.height = 64, t.d.levels = 1;
    if (!rnd(4)) t.d.swizzle_r = t.d.swizzle_g = t.d.swizzle_b = t.d.swizzle_a = NVN_TEXTURE_SWIZZLE_A;
    t.L.size = 64;
    return t;
}

typedef struct { uint64_t token; const VkTexImage *img; view_t v; int has; } Kept;
static Kept kept[IDS];
static uint64_t seen[IDS], loose[IDS];   // loose: a draw came after the change that made this token
static uint32_t gen[IDS], checks, held_n, moved_n;
static uint64_t said = 0xcbf29ce484222325ull;
static int trace;
static void say(const char *what, uint64_t v) {
    said = (said ^ v) * 0x100000001b3ull;
    if (trace) printf("%d %s %llu\n", step, what, (unsigned long long)v);
}

static void ask(int id) {
    Kept k = {.token = vk_texture_slot_token(id)};
    k.img = vk_texture_by_id(id, &k.v, &k.has);
    say("image", k.img ? (uint64_t)(uintptr_t)k.img->image : 0);
    say("view", (uint64_t)k.has << 8 | (k.has ? k.v.set_swizzle : 0));
    if (k.img) CHECK(vk_texture_slot_checked(id) || vk_texture_slot_moves(id));
    if (!vk_texture_slot_moves(id)) kept[id] = k;
}

static void compare(void) {
    for (int id = 0; id < IDS; id++) {
        uint64_t t = vk_texture_slot_token(id);
        uint32_t g = vk_texture_slots_gen();
        CHECK(t >= seen[id]);
        CHECK(t == seen[id] || g != gen[id]);   // the generation says when to look
        say("moved", t != seen[id]);
        say("flags", (uint64_t)vk_texture_slot_checked(id) << 1 | (uint64_t)vk_texture_slot_moves(id));
        moved_n += t != seen[id];
        seen[id] = t, gen[id] = g;
        const Slot *s = slot_at(id);
        CHECK(!t == !s);
        if (!s || !kept[id].token || kept[id].token != t || loose[id] == t || vk_texture_slot_moves(id)) continue;
        checks++;
        const Tex *e = shown_at(s->place, &s->t, NOW);
        CHECK((e ? &e->pub : NULL) == kept[id].img);
        CHECK(!e || !e->pub.gone);
        held_n++;
    }
}

static void calls(int n) {
    tex_t live[24];
    for (int i = 0; i < 24; i++) live[i] = some_tex();
    for (step = 1; step <= n; step++) {
        int i = (int)rnd(24);
        switch (rnd(12)) {
        case 0: live[i] = some_tex(); break;
        case 1: case 2: {
            view_t v = {.set_swizzle = 1, .swz = {1, 1, 1, 1}};
            vk_texture_register((int)rnd(IDS), &live[i], rnd(3) ? NULL : &v);
            break;
        }
        case 3: say("got", (uint64_t)(uintptr_t)vk_texture_get(&live[i])->image); break;
        case 4:   // may make another image the newest there, which the token does not tell: the next change at the place does
            vk_texture_gpu_written(&live[i]);
            for (int id = 0; id < IDS; id++) if (slot_at(id) && slot_at(id)->t.mem == live[i].mem) loose[id] = vk_texture_slot_token(id);
            break;
        case 5: case 6:
            vk_texture_release(&live[i]);
            for (int id = 0; id < IDS; id++) CHECK(vk_texture_slot_token(id) == seen[id] || !vk_texture_slot_checked(id));
            break;
        case 7: {   // the scan is ahead of the chunks
            uint32_t op = 1 + rnd(20);
            const Tex *e = tex_find(&live[i]);
            int back = e && e->age.released;
            vk_texture_revive(&live[i], op);
            for (int id = 0; back && id < IDS; id++) CHECK(!slot_at(id) || slot_at(id)->t.mem != live[i].mem || vk_texture_slot_moves(id));
            for (int k = 0; k < 6; k++) pos = 1 + rnd(22), ask((int)rnd(IDS));
            pos = NOW;
            break;
        }
        case 8: if (!rnd(3)) vk_texture_new_submit(); break;
        case 9: if (!rnd(12)) vk_texture_range_gone((uintptr_t)live[i].mem, 64, NULL); break;
        default: for (int k = 0; k < 4; k++) ask((int)rnd(IDS));
        }
        compare();
    }
}

// ---- threads
static volatile int32_t stop, wrong;
static void reader(void *p) {
    uint64_t last[IDS] = {0};
    (void)p;
    while (!__atomic_load_n(&stop, __ATOMIC_ACQUIRE))
        for (int id = 0; id < IDS; id++) {
            uint64_t t = vk_texture_slot_token(id);
            if (t < last[id]) __atomic_store_n(&wrong, 1, __ATOMIC_RELEASE);
            last[id] = t;
        }
}

int main(int argc, char **argv) {
    trace = argc > 1 && !strcmp(argv[1], "trace");
    calls(60000);
    printf("%u kept answers of %u right, %u times a token moved, answers %016llx\n", held_n, checks, moved_n, (unsigned long long)said);
    if (trace) return 0;
    CHECK(held_n > 100000 && moved_n > 10000);
    PlatThread *th[3];
    for (int i = 0; i < 3; i++) CHECK((th[i] = plat_thread_new(reader, NULL, "reader")));
    uint64_t end = plat_now_ns() + 1500000000ull;
    for (step = 0; plat_now_ns() < end; step++) {
        tex_t t = some_tex();
        vk_texture_register((int)rnd(IDS), &t, NULL);
        vk_texture_get(&t);
        if (rnd(2)) vk_texture_release(&t);
    }
    __atomic_store_n(&stop, 1, __ATOMIC_RELEASE);
    for (int i = 0; i < 3; i++) plat_thread_join(th[i]);
    CHECK(!wrong);
    printf("threads: %d changes, no token went back\n", step);
    return 0;
}
