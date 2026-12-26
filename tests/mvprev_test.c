// Test of runtime/vk_mvprev.c against a model: objects whose blocks take turns between two copies, some at rest, some new,
// some side by side. Lists of what each frame bound say what vk_mvprev_find has to answer; pretended memory holds the bytes.
//   mvprev_test [check | hash | off] [random <seed>] [trace | time]
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifndef MVPREV_SRC
#define MVPREV_SRC "vk_mvprev.c"
#endif
#include MVPREV_SRC

#define CHECK_(c, ...) ((c) ? (void)0 : wrong(__LINE__, __VA_ARGS__))
static _Noreturn void wrong(int line, const char *f, ...) { va_list a; va_start(a, f); printf("line %d: ", line), vprintf(f, a), printf("\n"); va_end(a); exit(1); }
static uint32_t seed = 1;
static uint32_t rnd(uint32_t n) { seed = seed * 1664525u + 1013904223u; return (seed >> 8) % n; }
static int trace, wanted = 1, upscaler = 1, objects, blur, checked, hashed, off, timed, scenes;
static char said[4096];
void rt_log(const char *f, ...) { va_list a; va_start(a, f); vsnprintf(said, sizeof said, f, a); va_end(a); if (trace) printf("%s\n", said); }
int(rt_knob)(const char *n, const char *def) {
    return !strcmp(n, "MVPREV_CHECK") ? checked : !strcmp(n, "MVOBJ_ADDR_SLOT") ? !hashed : !strcmp(n, "DLAA_OBJMV") ? !off : !strcmp(n, "MVOBJ_TIMES") ? timed : atoi(def);
}
int vk_objmv_wanted(void) { return wanted; }
int vk_upscaler_on(void) { return upscaler; }
int vk_fg_objects_on(void) { return objects; }
int vk_mblur_objects_wanted(void) { return blur; }
static uint64_t clock_ns;
uint64_t kern_now_ns(void) { return clock_ns += 1000000; }
void vk_usnap_scene(void) { scenes++; }

// The game's memory as of this frame's snapshot and the last one's
enum { MEM = 1 << 20 };
#define BASE 0x2100000000ull
static _Alignas(16) uint8_t mem[MEM], old[MEM];
static uint64_t hole;   // an address the snapshots lack
static int in(uint64_t a, uint64_t n) { return a >= BASE && a + n <= BASE + MEM && !(hole >= a && hole < a + n); }
const uint8_t *vk_usnap_bytes(uint64_t a, uint64_t n) { return in(a, n) ? mem + (a - BASE) : NULL; }
int vk_usnap_prev(uint64_t a, uint64_t n, uint64_t align, VkDescriptorBufferInfo *o, const uint8_t **b) { (void)align, (void)o; return in(a, n) ? *b = old + (a - BASE), 1 : 0; }

// What was bound: a byte per 256 bytes of memory and bank
static uint8_t is[BANKS][MEM / 256], was[BANKS][MEM / 256];
static VkExec ex;
static void present(void) { vk_mvprev_frame(); memcpy(was, is, sizeof is), memset(is, 0, sizeof is), memcpy(old, mem, MEM); }
static void draw(int bank, uint64_t a, uint64_t size) {
    ex.ubo[0][bank].addr = a, ex.ubo[0][bank].size = size;
    vk_mvprev_draw(&ex);
    for (int i = 0; i < BANKS; i++) if (vk_mvprev_kept(i) && ex.ubo[0][i].addr && ex.ubo[0][i].size) is[i][(ex.ubo[0][i].addr - BASE) / 256] = 1;   // what stays bound counts
}
static int then(int bank, uint64_t a) { return a >= BASE && a < BASE + MEM && was[bank][(a - BASE) / 256]; }
static int same(uint64_t a, uint64_t b) { int n = 0; for (int i = 0; i < 64; i += 4) n += !memcmp(mem + (a - BASE) + i, old + (b - BASE) + i, 4); return n; }
static void ask(int bank, uint64_t a, uint64_t size) {   // against the model
    uint64_t prev = 5, step = (size + 255) / 256 * 256, want = 0;
    int how = 9, k = MVPREV_NONE, r = vk_mvprev_find(bank, a, size, &prev, &how);
    const int hi = then(bank, a + step), lo = then(bank, a - step);
    if (then(bank, a)) k = MVPREV_SELF, want = a;
    else if (hi && lo) { if (in(a, 64) && in(a + step, 64) && in(a - step, 64)) k = MVPREV_NEARER, want = same(a, a - step) > same(a, a + step) ? a - step : a + step; }
    else if (hi || lo) k = MVPREV_SIDE, want = hi ? a + step : a - step;
    if (trace) printf("%d %llx: %d %d %llx\n", bank, (unsigned long long)a, r, how, r ? (unsigned long long)prev : 0ull);
    CHECK_(r == (k != MVPREV_NONE) && how == k && (!r || prev == want), "c%d %#llx: %d, %#llx; expected %d, %#llx", bank + 3, (unsigned long long)a, how, (unsigned long long)prev, k, (unsigned long long)want);
}
static void clear_draw(void) { memset(ex.ubo, 0, sizeof ex.ubo); }

static void cases(void) {
    uint64_t p;
    int how = 7;
    CHECK_(!vk_mvprev_on() && !vk_mvprev_find(4, BASE, 256, &p, &how) && how == MVPREV_NONE && !vk_mvprev_kept(4), "before the first present");
    draw(4, BASE + 0x400, 256);
    CHECK_(!scenes, "a draw before it");
    wanted = 0, vk_mvprev_frame(), CHECK_(!vk_mvprev_on(), "nobody wants it"), wanted = 1;
    upscaler = 0, vk_mvprev_frame(), CHECK_(!vk_mvprev_on(), "the upscaler is off"), upscaler = 1;
    present();
    CHECK_(vk_mvprev_on() == !off, "on");
    if (off) return;
    // which draws, which banks
    ex.depth.width = 319, draw(4, BASE + 0x400, 256), ex.depth.width = 1280;
    ex.depth.format = VK_FORMAT_D24_UNORM_S8_UINT, draw(4, BASE + 0x400, 256), ex.depth.format = VK_FORMAT_D32_SFLOAT;
    ex.depth.image = VK_NULL_HANDLE, draw(4, BASE + 0x400, 256), ex.depth.image = (VkImage)(uintptr_t)1;
    CHECK_(!scenes, "a draw outside the scene"), memset(is, 0, sizeof is);
    draw(4, 0, 256), draw(4, BASE + 0x400, 0), draw(9, BASE + 0x800, 256);
    CHECK_(scenes == 3, "draws of the scene"), present(), ask(4, BASE + 0x400, 256), ask(9, BASE + 0x800, 256);
    CHECK_(vk_mvprev_kept(2) && vk_mvprev_kept(4) && vk_mvprev_kept(11) && !vk_mvprev_kept(9) && !vk_mvprev_kept(-1) && !vk_mvprev_kept(14), "the banks at first");
    vk_mvprev_want(1u << 9 | 1u << 14 | 1u << 31);
    CHECK_(vk_mvprev_kept(9) && !vk_mvprev_kept(14) && !vk_mvprev_kept(31), "one more");
    CHECK_(vk_mvprev_checking() == checked && vk_mvprev_step(0, 4, 0x101) == (checked ? 0x200u : 0) && vk_mvprev_step(0, 4, 0x100) == (checked ? 0x100u : 0) && !vk_mvprev_step(1, 4, 256) && !vk_mvprev_step(0, 8, 256), "the step");
    // a block that is bound on goes on into the next frame; banks are apart
    for (int i = 0; i < 3; i++) clear_draw(), draw(4, BASE + 0x1000, 256), draw(4, BASE + 0x1000, 256), present(), ask(4, BASE + 0x1000, 256), ask(2, BASE + 0x1000, 256), ask(4, BASE + 0x1100, 256), ask(4, BASE + 0xf00, 256), ask(4, BASE + 0xf00, 0x101), ask(4, BASE + 0x1200, 0x101);
    present(), ask(4, BASE + 0x1000, 256);
    // side by side, and bytes that are missing
    clear_draw(), draw(4, BASE + 0x2000, 256), draw(4, BASE + 0x2200, 256), present();
    mem[0x2101] = 1, old[0x2001] = 1, ask(4, BASE + 0x2100, 256), old[0x2201] = 1, ask(4, BASE + 0x2100, 256), old[0x2001] = 2, ask(4, BASE + 0x2100, 256);
    hole = BASE + 0x2110, ask(4, BASE + 0x2100, 256), hole = BASE + 0x2010, ask(4, BASE + 0x2100, 256), hole = BASE + 0x2210, ask(4, BASE + 0x2100, 256), hole = 0;
    // switched off and on: nothing from before counts, and the block bound last is noted again
    for (int k = 0; k < 4; k++) {
        clear_draw(), draw(4, BASE + 0x3000, 256);
        int *who = k == 0 ? &wanted : &upscaler;
        *who = 0, present();
        CHECK_(!vk_mvprev_on(), "still on after it was switched off");
        scenes = 0, draw(4, BASE + 0x3000, 256), present(), CHECK_(!scenes, "notes while off");
        *who = 1, objects = k == 2, blur = k == 3, upscaler = k < 2, memset(is, 0, sizeof is), present(), CHECK_(vk_mvprev_on(), "on again");
        memset(was, 0, sizeof was), ask(4, BASE + 0x3000, 256), draw(4, BASE + 0x3000, 256), present(), ask(4, BASE + 0x3000, 256);
        objects = blur = 0, upscaler = 1;
    }
    // the summary: two blocks a frame, each bound twice, over 600 frames, and over the next 600 the same
    for (int k = 0; k < 2400 && checked; k++) {
        clear_draw();
        for (int i = 0; i < 4; i++) draw(4, BASE + 0x4000 + 0x1000 * (i & 1), 256);
        if (k == 1200) said[0] = 0;   // the first summary has frames of before in it
        present();
    }
    CHECK_(!checked || strstr(said, "c7: 1200 blocks: self 100.0 %, side 0.0 %, nearer 0.0 %, none 0.0 %; intact 100.0 % of 1200; moved: still 100.0 %"), "%s", said);
    // more blocks than fit
    clear_draw();
    for (int i = 0; i < 60000; i++) ex.ubo[0][4].addr = BASE + 256ull * (uint32_t)i, ex.ubo[0][4].size = 256, vk_mvprev_draw(&ex);
    vk_mvprev_frame();
    int found = 0;
    for (int i = 0; i < 60000; i += 7) found += vk_mvprev_find(4, BASE + 256ull * (uint32_t)i, 256, &p, &how) && how == MVPREV_SELF;
    CHECK_(found > 16384 / 7 && found < 60000 / 7, "too many blocks: %d found", found);
    memset(is, 0, sizeof is), present(), present();
}

// Objects that move, rest, come and go
enum { OBJECTS = 700 };
static struct { int bank, there, rests, copy; uint64_t at, size; } o[OBJECTS];
static void frame(int n) {
    for (int i = 0; i < n; i++) {
        if (!o[i].there && rnd(4)) continue;
        o[i].there = rnd(30) != 0, o[i].rests = rnd(20) ? o[i].rests : !o[i].rests;
        if (!o[i].rests) o[i].copy ^= 1;
        const uint64_t step = (o[i].size + 255) / 256 * 256, a = o[i].at + (o[i].copy ? step : 0);
        if (!o[i].rests) {
            float *f = (float *)(mem + (a - BASE));
            const float *g = (const float *)(mem + (a - BASE) + (o[i].copy ? -(int64_t)step : (int64_t)step));
            memcpy(f, g, o[i].size);
            for (int k = 0; k < 3; k++) if (rnd(3)) f[k * 4 + 3] += (float)rnd(100) / 60;
        }
        if (rnd(4) == 0) clear_draw();
        for (int k = 1 + (int)rnd(3); k; k--) draw(o[i].bank, a, o[i].size);
    }
}

static void random_run(void) {
    static const int banks[] = {4, 4, 4, 2, 2, 11, 6, 9};
    uint64_t at = BASE + 0x400;
    for (int i = 0; i < OBJECTS; i++) {
        o[i].bank = banks[rnd(8)], o[i].size = o[i].bank == 4 ? 256 : 40 + rnd(100) * 4, o[i].at = at, o[i].there = rnd(2), o[i].rests = rnd(3) == 0;
        at += 2 * ((o[i].size + 255) / 256 * 256);
        for (uint64_t k = o[i].at - BASE; k < at - BASE; k += 4) *(float *)(mem + k) = (float)rnd(9);
        CHECK_(at < BASE + MEM - 0x1000, "too many objects");
    }
    present();
    for (int f = 0; f < 1300; f++) {
        if (f == 20) vk_mvprev_want(1u << 6);
        if (f == 50) vk_mvprev_want(1u << 9);
        frame(OBJECTS);
        if (f % 40 == 0) for (int i = 0; i < 300; i++) ask(banks[rnd(8)], BASE + 0x400 + 256ull * rnd(MEM / 256 - 32), 1 + rnd(0x700));
        if (!trace && rnd(90) == 0) { upscaler = 0, present(), upscaler = 1, present(), memset(was, 0, sizeof was); continue; }
        present();
    }
    CHECK_(!checked || strstr(said, "intact 100.0 %") || strstr(said, "intact 99."), "the summary: %s", said);   // a neighbour taken for the object may have been written already
}

static double now_ms(void) { struct timespec t; timespec_get(&t, TIME_UTC); return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6; }
static void time_run(void) {   // 3000 draws a frame that bind a block or two of the banks each, and two lookups
    enum { N = 3000 };
    clear_draw(), present(), vk_mvprev_want(0x3f4);
    uint64_t p, t = 0;
    int how;
    double best = 1e9;
    for (int f = 0; f < 3000; f++) {
        const double t0 = now_ms();
        for (int i = 0; i < N; i++) {
            const uint64_t a = BASE + 0x100000ull * (uint32_t)(i / 400) + 512ull * (uint32_t)(i % 400) + 256 * (f & 1);
            ex.ubo[0][4].addr = a, ex.ubo[0][4].size = 256;
            if (i % 4 == 0) ex.ubo[0][2].addr = a + 0x8000000, ex.ubo[0][2].size = 256;
            vk_mvprev_draw(&ex), t += (uint64_t)vk_mvprev_find(4, a, 256, &p, &how), t += (uint64_t)vk_mvprev_find(2, a + 0x8000000, 256, &p, &how);
        }
        vk_mvprev_frame();
        if (now_ms() - t0 < best) best = now_ms() - t0;
    }
    printf("%.4f ms a frame of 3000 draws (%llu found)\n", best, (unsigned long long)t);
    wanted = upscaler = 0;   // switched off while playing, then blocks at new addresses
    for (int f = 0; f < 40; f++) {
        const double t0 = now_ms();
        for (int i = 0; i < N; i++) ex.ubo[0][4].addr = BASE + 256ull * (uint32_t)(f * N + i), vk_mvprev_draw(&ex);
        vk_mvprev_frame();
        if (f % 13 == 0) printf("off for %d frames: %.4f ms a frame\n", f, now_ms() - t0);
    }
}

int main(int n, char **v) {
    int cases_too = 1;
    ex.depth.image = (VkImage)(uintptr_t)1, ex.depth.width = 1280, ex.depth.format = VK_FORMAT_D32_SFLOAT;
    for (int i = 1; i < n; i++) {
        checked |= !strcmp(v[i], "check"), hashed |= !strcmp(v[i], "hash"), off |= !strcmp(v[i], "off"), trace |= !strcmp(v[i], "trace");
        if (!strcmp(v[i], "random")) seed = (uint32_t)atoi(v[++i]) * 2654435761u, cases_too = 0;
        else if (!strcmp(v[i], "time")) return vk_mvprev_frame(), time_run(), 0;
    }
    if (!cases_too) checked |= seed >> 20 & 1, hashed |= seed >> 21 & 1;
    if (cases_too) cases();
    else random_run();
    return 0;
}
