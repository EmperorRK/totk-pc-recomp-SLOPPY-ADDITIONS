// The table of pipelines and its builders (runtime/vk_pipes.c) on a pretend driver whose builds can be held back: who
// builds what, in which order, how long a draw waits, and that from many threads at once each is built once.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "platform/platform.h"
#include "vk_layout.h"
#include "vk_pipes.h"

static int line;
#define CHECK(x) ((x) ? (void)0 : (printf("line %d (from %d): %s\n", __LINE__, line, #x), fflush(stdout), exit(1)))
#define ALL(x) __atomic_load_n(&(x), __ATOMIC_SEQ_CST)
#define ADD(x, n) __atomic_add_fetch(&(x), n, __ATOMIC_SEQ_CST)

void rt_log(const char *f, ...) { (void)f; }
int vk_memx_mode = 1;
void vk_memx_bad(const char *f, int l, size_t n) { (void)f, (void)l, (void)n; }
uint64_t perf_begin(void) { return 1; }
void perf_end(int k, uint64_t t) { CHECK(k == PERF_PIPE && t == 1); }
static int counted[32];
void perf_count(int k) { ADD(counted[k], 1); }

// ---- shaders: a number and a stage
struct Sh { int n, stage; };
enum { MANY = 64 };
static struct Sh vs[MANY], fs[MANY], cs[MANY];
#define V(i) ((const GfxShader *)&vs[i])
#define F(i) ((const GfxShader *)&fs[i])
#define C(i) ((const GfxShader *)&cs[i])
static int no_of(const GfxShader *s) { return s ? ((const struct Sh *)s)->n : -1; }
int gfx_shader_stage(const GfxShader *s) { return ((const struct Sh *)s)->stage; }
uint32_t gfx_shader_inputs(const GfxShader *s, GfxShaderIo *io) { CHECK(!io); return 0x100u + (uint32_t)no_of(s); }

// ---- layouts: only under the lock, so never two at a time
static int in_layouts;
#define ALONE_HERE() do { CHECK(ADD(in_layouts, 1) == 1); if (!(rand() & 63)) plat_sleep_ns(1000); ADD(in_layouts, -1); } while (0)
static VklLayout one = {(VkPipelineLayout)1, 1, {{(VkDescriptorSetLayout)11, (VkDescriptorUpdateTemplate)12, 1}, {0}}},
                 two = {(VkPipelineLayout)2, 2, {{(VkDescriptorSetLayout)21, (VkDescriptorUpdateTemplate)22, 1}, {(VkDescriptorSetLayout)23, (VkDescriptorUpdateTemplate)24, 0}}},
                 com = {(VkPipelineLayout)3, 1, {{(VkDescriptorSetLayout)31, (VkDescriptorUpdateTemplate)32, 1}, {0}}};
static int no_layout = -1, no_alone;
const VklLayout *vkl_graphics(const GfxShader *v, const GfxShader *f, int apart, VklBindings *b, uint32_t *raised, char why[VKL_WHY]) {
    ALONE_HERE();
    if (v && no_of(v) == no_layout) return snprintf(why, VKL_WHY, "none"), NULL;
    b->n = 2, b->b[0] = (VkPipeBinding){.binding = 5}, b->b[1] = (VkPipeBinding){.binding = 6};
    *raised = apart ? 0 : 9;
    return (void)f, apart ? &two : &one;
}
const VklLayout *vkl_compute(const GfxShader *c, VklBindings *b, char why[VKL_WHY]) { ALONE_HERE(); (void)c, (void)why, b->n = 1, b->b[0] = (VkPipeBinding){.binding = 7}; return &com; }
VkPipelineLayout vkl_alone(const VklLayout *l, int set) { ALONE_HERE(); CHECK(l == &two); return no_alone ? VK_NULL_HANDLE : (VkPipelineLayout)(uintptr_t)(200 + set); }
void vkl_counts(uint64_t *a, uint64_t *b) { *a = 77, *b = 7; }

// ---- keys
void vkpb_key(const VkPipeState *s, int apart, VkpbKey *k) {
    *k = (VkpbKey){.vs = s->vs, .fs = s->fs, .samples = s->samples, .feedback = s->feedback, .apart = (uint8_t)apart, .part = VKPB_WHOLE};
    k->state.topology = s->prim == 14 ? VKF_PATCHES : VKF_TRIANGLES;
}
void vkpb_part(const VkpbKey *w, int part, VkpbKey *k) {
    *k = (VkpbKey){.part = (uint8_t)part, .apart = 1};
    if (part == VKPB_VERTEX) k->vs = w->vs;
    if (part == VKPB_FRAGMENT) k->fs = w->fs;
    if (part == VKPB_OUTPUT) k->samples = w->samples;
}

// ---- the driver
typedef struct { VkpbKey k; VkPipelineLayout with; uint32_t thread; int linked, gone, prio, order; } Made;
enum { MOST = 60000 };
static Made *made;
static int n_made, alive, at_once[6], peak[6], begun[6], links, order_n;
static int hold[6];                 // builds of this kind stay in the driver, but for those on the test's own thread
static int on_main;                 // how many shaders' parts were built there
static uint32_t main_thread;
static int bad[6];                  // those of shaders with number % 8 == bad - 1 fail
static int bad_link, whole_ms, spin;          // spin: microseconds a build may take
static int fails(int part, const VkpbKey *k) { int n = no_of(part == VKPB_FRAGMENT ? k->fs : k->vs); return bad[part] && (n & 7) == bad[part] - 1; }

static VkPipeline build(const VkpbKey *k, VkPipelineLayout with) {
    int part = k->part;
    ADD(begun[part], 1);
    int order = ADD(order_n, 1), now = ADD(at_once[part], 1);      // the order they are begun in
    for (int p = ALL(peak[part]); now > p && !__atomic_compare_exchange_n(&peak[part], &p, now, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);) {}
    if (spin) plat_sleep_ns((uint64_t)(rand() % spin) * 1000);
    int here = plat_thread_id() == main_thread;
    if (here && (part == VKPB_VERTEX || part == VKPB_FRAGMENT)) on_main++;
    while (!here && ALL(hold[part])) plat_sleep_ms(1);
    if (part == VKPB_WHOLE && whole_ms) plat_sleep_ms((uint32_t)whole_ms);
    int no = fails(part, k), n = no ? 0 : ADD(n_made, 1);
    CHECK(n < MOST);
    if (!no) made[n] = (Made){.k = *k, .with = with, .thread = plat_thread_id(), .prio = plat_thread_priority_get(), .order = order}, ADD(alive, 1);
    ADD(at_once[part], -1);
    return (VkPipeline)(uintptr_t)n;
}
VkPipeline vkpb_build(const VkpbKey *k, VkPipelineLayout with, uint32_t raised) {
    CHECK(k->part <= VKPB_WHOLE && raised == (k->part == VKPB_WHOLE && !k->apart ? 9u : 0));
    CHECK(with == (k->part == VKPB_VERTEX ? (VkPipelineLayout)200 : k->part == VKPB_FRAGMENT ? (VkPipelineLayout)201 : k->part != VKPB_WHOLE ? VK_NULL_HANDLE : k->apart ? two.all : one.all));
    return build(k, with);
}
VkPipeline vkpb_compute(const GfxShader *c, VkPipelineLayout with) {
    CHECK(with == com.all);
    VkpbKey k = {.vs = c, .part = VKPS_COMPUTE};
    return build(&k, with);
}
VkPipeline vkpb_link(const VkPipeline p[4], VkPipelineLayout with) {
    CHECK(with == two.all);
    VkpbKey k = {.apart = 1, .part = VKPB_WHOLE};
    for (int i = 0; i < 4; i++) {
        const Made *m = &made[(uintptr_t)p[i]];
        CHECK(p[i] && !m->gone && !m->linked && m->k.part == i);
        if (i == VKPB_VERTEX) k.vs = m->k.vs;
        if (i == VKPB_FRAGMENT) k.fs = m->k.fs;
        if (i == VKPB_OUTPUT) k.samples = m->k.samples;
    }
    ADD(links, 1);
    if (bad_link) return VK_NULL_HANDLE;
    int n = ADD(n_made, 1);
    CHECK(n < MOST), ADD(alive, 1);
    made[n] = (Made){.k = k, .with = with, .linked = 1, .thread = plat_thread_id(), .order = ADD(order_n, 1)};
    return (VkPipeline)(uintptr_t)n;
}
void vkDestroyPipeline(VkDevice d, VkPipeline p, const VkAllocationCallbacks *a) {
    (void)a;
    CHECK(d == (VkDevice)9 && p && ADD(made[(uintptr_t)p].gone, 1) == 1), ADD(alive, -1);
}

// ---- the game
static int told, told_fs;
static void built(const VkPipeState *s, const GfxShader *game) {
    VkPipeStats st;
    vkps_counts(&st);               // stops for good if it is called under the lock
    CHECK(st.layouts == 77 && s->vs), ADD(told, 1);
    if (game) CHECK(no_of(game) == no_of(s->fs) + 1), ADD(told_fs, 1);
}
static VkPipeState state(int v, int f, int samples) { return (VkPipeState){.vs = V(v), .fs = f < 0 ? NULL : F(f), .samples = (uint8_t)samples}; }

static void start(int parts, int waiting) {
    memset(made, 0, sizeof *made * (size_t)(n_made + 1)), n_made = on_main = links = order_n = told = told_fs = bad_link = whole_ms = spin = 0, no_layout = -1, no_alone = 0;
    memset(peak, 0, sizeof peak), memset(begun, 0, sizeof begun), memset(bad, 0, sizeof bad), memset(hold, 0, sizeof hold), memset(counted, 0, sizeof counted);
    CHECK(!alive);
    vkps_open(&(VkpsRules){.device = (VkDevice)9, .parts = parts, .waiting = waiting, .built = built});
}
static void stop(void) {
    vkps_rest();
    int n = ALL(n_made);
    CHECK(!vkps_ahead(1).left);
    plat_sleep_ms(3);
    CHECK(n == ALL(n_made));
    vkps_close();
    CHECK(!alive);
}
static void slow(void *a) { (void)a, plat_sleep_ms(40000), printf("hangs, from line %d\n", line), fflush(stdout), exit(3); }
#define N_BUILDERS ((int)plat_cpu_usable() / 4 < 2 ? 2 : (int)plat_cpu_usable() / 4 > 4 ? 4 : (int)plat_cpu_usable() / 4)
#define START(...) (line = __LINE__, start(__VA_ARGS__))
#define UNTIL(x) do { for (int t_ = 0; !(x); t_++) { CHECK(t_ < 5000 && "in time: " #x); plat_sleep_ms(1); } } while (0)
static const Made *at_(VkPipeline p, int from) { if (!p) printf("no pipeline, line %d\n", from); CHECK(p); return &made[(uintptr_t)p]; }
#define at(p) at_(p, __LINE__)
static double ms(uint64_t t) { return (double)(plat_now_ns() - t) / 1e6; }

static void alone(void) {           // without builders: here, once, and what the info says
    for (int apart = 0; apart < 2; apart++) {
        START(apart, VKPS_SHARE);
        VkPipeState s = state(1, 2, 4);
        const VkPipeInfo *a, *b;
        int pending = 5;
        VkPipeline p = vkps_graphics(&s, F(3), apart, 0, 0, &a, &pending);
        CHECK(!pending && at(p)->thread == plat_thread_id() && !at(p)->linked && at(p)->k.vs == V(1) && at(p)->k.fs == F(2) && at(p)->k.samples == 4 && n_made == 1);
        CHECK(vkps_graphics(&s, NULL, apart, 0, 0, &b, NULL) == p && a == b && n_made == 1 && told == 1 && told_fs == 1);
        const VklLayout *l = apart ? &two : &one;
        CHECK(a->pipeline == p && a->layout == l->all && a->n_sets == 1u + (uint32_t)apart && a->bind_point == VK_PIPELINE_BIND_POINT_GRAPHICS && a->vs_inputs == 0x101 && a->n_bindings == 2 && a->bindings[1].binding == 6);
        CHECK(a->set_layout == l->set[0].layout && a->set_layout1 == l->set[1].layout && a->push == 1 && a->push1 == 0 && a->tpl[0] == l->set[0].fill && a->tpl[1] == l->set[1].fill);
        CHECK(vkps_graphics(&s, NULL, !apart, 0, 0, &b, NULL) != p && b != a);
        VkPipeline c = vkps_compute(C(4), &b);
        CHECK(at(c)->k.vs == C(4) && b->bind_point == VK_PIPELINE_BIND_POINT_COMPUTE && b->layout == com.all && b->n_bindings == 1 && b->bindings->binding == 7 && b->n_sets == 1 && !b->vs_inputs && b->pipeline == c);
        CHECK(vkps_compute(C(4), NULL) == c && n_made == 3);
        CHECK(!vkps_compute(V(4), &b) && b && !b->pipeline && n_made == 3);
        VkPipeStats st;
        vkps_counts(&st);
        CHECK(st.graphics == 2 && st.compute == 1 && st.hits == 2 && st.failures == 1 && !st.async_built && !st.pending_skips);
        CHECK(counted[PERF_CNT_PIPE_BUILT] == 2 && !counted[PERF_CNT_PIPE_ASYNC] && !counted[PERF_CNT_PIPE_SKIP]);
        // what cannot be built: said once, tried once
        VkPipeState w[4] = {state(1, 2, 1), state(1, 2, 1), state(6, 2, 1), state(1, 2, 1)};
        w[0].vs = F(1), w[1].fs = V(2), w[3].prim = 14, no_layout = 6;
        for (int i = 0; i < 8; i++) CHECK(!vkps_graphics(&w[i & 3], NULL, apart, i >> 2 & 1, 50, &b, &pending) && !pending && b && !b->pipeline && n_made == 3);
        bad[VKPB_WHOLE] = 1 + 3;
        s = state(3, 2, 1);
        for (int i = 0; i < 2; i++) CHECK(!vkps_graphics(&s, NULL, apart, 0, 0, &b, &pending) && !pending && begun[VKPB_WHOLE] == 3 && told == 2);
        vkps_counts(&st);
        CHECK(st.failures == 6);
        vkps_report();
        stop();
    }
}

static void linked(void) {          // a draw that does not wait: linked by a builder, before any is built whole
    START(1, VKPS_SHARE);
    hold[VKPB_WHOLE] = 1;
    enum { N = 12 };
    VkPipeline first[N];
    int pending;
    for (int i = 0; i < N; i++) {
        VkPipeState s = state(i, i & 3, 1);
        const VkPipeInfo *info = (void *)1;
        CHECK(!vkps_graphics(&s, NULL, 1, 1, 0, &info, &pending) && pending && !info);
        vkps_graphics(&s, NULL, 1, 1, 0, NULL, NULL);
    }
    VkPipeStats st;
    vkps_counts(&st);
    CHECK(!st.hits && st.pending_skips >= N);
    for (int i = 0; i < N; i++) {
        VkPipeState s = state(i, i & 3, 1);
        UNTIL((first[i] = vkps_graphics(&s, NULL, 1, 1, 0, NULL, &pending)));
        CHECK(!pending && at(first[i])->linked && at(first[i])->k.vs == V(i) && at(first[i])->k.fs == F(i & 3));
    }
    CHECK(links == N && begun[VKPB_VERTEX] == N && begun[VKPB_FRAGMENT] == 4 && begun[VKPB_INPUTS] == 1 && begun[VKPB_OUTPUT] == 1 && !told);
    CHECK(counted[PERF_CNT_PIPE_SKIP] >= N);
    hold[VKPB_WHOLE] = 0;
    for (int i = 0; i < N; i++) {
        VkPipeState s = state(i, i & 3, 1);
        const VkPipeInfo *info;
        VkPipeline p;
        UNTIL(!at(p = vkps_graphics(&s, NULL, 1, 1, 0, &info, NULL))->linked);
        CHECK(!at(first[i])->gone && info->pipeline == p && at(p)->k.vs == V(i) && at(p)->k.fs == F(i & 3) && at(p)->prio == PLAT_PRIO_BELOW_NORMAL);
    }
    UNTIL(ALL(told) == N);
    CHECK(begun[VKPB_WHOLE] == N && counted[PERF_CNT_PIPE_ASYNC] == N);
    // all four parts there: linked at the first call, by the draw itself
    hold[VKPB_WHOLE] = 1;
    VkPipeState s = state(0, 1, 1);
    CHECK(at(first[0] = vkps_graphics(&s, NULL, 1, 1, 0, NULL, &pending))->linked && at(first[0])->thread == plat_thread_id());
    // parts have nothing to do with a target that is read while it is drawn, or with one set for both shaders
    s.feedback = 1;
    CHECK(!vkps_graphics(&s, NULL, 1, 1, 10, NULL, &pending) && pending);
    s.feedback = 0;
    CHECK(!vkps_graphics(&s, NULL, 0, 1, 10, NULL, &pending) && pending && links == N + 1);
    hold[VKPB_WHOLE] = 0;
    CHECK(!at(vkps_graphics(&s, NULL, 0, 1, 2000, NULL, &pending))->linked && !pending);
    stop();
}

static void waits(void) {
    int pending;
    for (int how = VKPS_LEAVE; how <= VKPS_SHARE; how++) {
        START(1, how);
        // the draw gets a linked one though no whole one comes
        hold[VKPB_WHOLE] = 1;
        VkPipeState s = state(1, 1, 1);
        VkPipeline p = vkps_graphics(&s, NULL, 1, 1, 2000, NULL, &pending);
        CHECK(!pending && at(p)->linked);
        for (int i = 1; i <= n_made; i++)
            if (made[i].k.part == VKPB_VERTEX || made[i].k.part == VKPB_FRAGMENT) CHECK(how == VKPS_SHARE || (made[i].thread == plat_thread_id()) == (how == VKPS_ALONE));
        // and one more though builders are at whole ones: one of them stays free, or the draw builds the parts
        for (int i = 2; i < 12; i++) s = state(i, i, 1), vkps_graphics(&s, NULL, 1, 1, 0, NULL, &pending);
        if (how == VKPS_SHARE) {
            uint64_t t = plat_now_ns();
            s = state(20, 20, 1);
            CHECK(at(vkps_graphics(&s, NULL, 1, 1, 2000, NULL, &pending))->linked && ms(t) < 500);
            UNTIL(ALL(at_once[VKPB_WHOLE]) >= N_BUILDERS - (N_BUILDERS > 2));
            plat_sleep_ms(10);
            CHECK(peak[VKPB_WHOLE] == (N_BUILDERS < 3 ? 2 : N_BUILDERS - 1));
        }
        hold[VKPB_WHOLE] = 0;
        // it ends in time when a part takes too long, and the next call gets it
        hold[VKPB_FRAGMENT] = hold[VKPB_WHOLE] = how != VKPS_ALONE;
        s = state(30, 30, 1);
        uint64_t t = plat_now_ns();
        p = vkps_graphics(&s, NULL, 1, 1, 40, NULL, &pending);
        if (how != VKPS_ALONE && !on_main) CHECK(!p && pending && ms(t) >= 39 && ms(t) < 400);
        hold[VKPB_FRAGMENT] = hold[VKPB_WHOLE] = 0;
        CHECK(vkps_graphics(&s, NULL, 1, 1, 2000, NULL, &pending) && !pending && begun[VKPB_FRAGMENT] <= 13);
        if (how == VKPS_SHARE) {    // nor does it wait for a part when the whole one is there
            hold[VKPB_FRAGMENT] = 1, s = state(31, 31, 1), t = plat_now_ns();
            CHECK((!at(vkps_graphics(&s, NULL, 1, 1, 2000, NULL, &pending))->linked || on_main) && ms(t) < 500);
            hold[VKPB_FRAGMENT] = 0;
        }
        stop();
    }
    // the two shaders' parts are built at the same time: each comes back only when the other has begun
    START(1, VKPS_SHARE);
    hold[VKPB_VERTEX] = hold[VKPB_FRAGMENT] = hold[VKPB_WHOLE] = 1;
    VkPipeState s = state(1, 1, 1);
    vkps_graphics(&s, NULL, 1, 1, 20, NULL, &pending);
    CHECK(on_main || pending);
    UNTIL(on_main || (ALL(at_once[VKPB_VERTEX]) == 1 && ALL(at_once[VKPB_FRAGMENT]) == 1));
    hold[VKPB_VERTEX] = hold[VKPB_FRAGMENT] = hold[VKPB_WHOLE] = 0;
    stop();
    // builders that sleep are there for the draw (one may be slow to wake); when all are taken it builds the parts itself
    START(1, VKPS_SHARE);
    for (int i = 0; i < 20; i++) s = state(i, i, 1), CHECK(vkps_graphics(&s, NULL, 1, 1, 2000, NULL, &pending));
    CHECK(on_main < 30);
    hold[VKPB_VERTEX] = 1, on_main = 0;
    for (int i = 20; i < 24; i++) s = state(i, 0, 1), vkps_graphics(&s, NULL, 1, 1, 0, NULL, &pending);
    UNTIL(ALL(at_once[VKPB_VERTEX]) == N_BUILDERS);
    s = state(30, 30, 1);
    CHECK(vkps_graphics(&s, NULL, 1, 1, 2000, NULL, &pending) && on_main == 2);
    hold[VKPB_VERTEX] = 0;
    stop();
    // two that share a part: the second waits for it too, and does not go without
    START(1, VKPS_LEAVE);
    hold[VKPB_FRAGMENT] = hold[VKPB_WHOLE] = 1;
    for (int i = 0; i < 2; i++) s = state(i, 5, 1), vkps_graphics(&s, NULL, 1, 1, 0, NULL, &pending);
    UNTIL(ALL(n_made) == 2);
    plat_sleep_ms(3), hold[VKPB_FRAGMENT] = 0;
    for (int i = 0; i < 2; i++) s = state(i, 5, 1), CHECK(at(vkps_graphics(&s, NULL, 1, 1, 2000, NULL, &pending))->linked);
    hold[VKPB_WHOLE] = 0;
    stop();
    // no parts: the whole one, waited for
    START(0, VKPS_SHARE);
    CHECK(!at(vkps_graphics(&s, NULL, 1, 1, 2000, NULL, &pending))->linked && !pending && n_made == 1 && made[1].thread != plat_thread_id() && made[1].prio == PLAT_PRIO_NORMAL);
    CHECK(counted[PERF_CNT_PIPE_WAIT] == 1);
    stop();
}

static void failing(void) {
    int pending;
    const VkPipeInfo *info;
    for (int what = 0; what < 6; what++) {
        START(1, what & 1 ? VKPS_SHARE : VKPS_LEAVE);
        VkPipeState s = state(2, 2, 1);
        if (what < 2) bad[VKPB_FRAGMENT] = 3;
        else if (what < 4) bad_link = 1;
        else no_alone = 1;
        CHECK(!at(vkps_graphics(&s, NULL, 1, 1, 2000, &info, &pending))->linked && !pending && links <= (what >> 1 == 1) && (links || what != 2));    // the whole one instead
        UNTIL(ALL(told) == 1);
        if (!(what & 1)) CHECK(at(vkps_graphics(&s, NULL, 1, 1, 0, NULL, NULL))->prio == PLAT_PRIO_NORMAL);     // it was asked for all along
        bad[VKPB_WHOLE] = 3, bad_link = no_alone = 0, bad[VKPB_FRAGMENT] = 0;
        s = state(2, 3, 1);
        if (what < 4) {             // the linked one stays when the whole one fails
            VkPipeline p = vkps_graphics(&s, NULL, 1, 1, 2000, &info, &pending);
            CHECK(at(p)->linked);
            UNTIL(ALL(begun[VKPB_WHOLE]) == 2 && !ALL(at_once[VKPB_WHOLE]));
            plat_sleep_ms(2);
            CHECK(vkps_graphics(&s, NULL, 1, 1, 0, &info, &pending) == p && !at(p)->gone && !pending && told == 1);
        }
        bad_link = 1, s = state(2, 4, 1);
        for (int i = 0; i < 3; i++) CHECK(!vkps_graphics(&s, NULL, 1, 1, 2000, &info, &pending) && !pending && info && !info->pipeline);
        stop();
    }
}

static void helper(void *low) { vkps_help(low); }
static void ahead(void) {
    int pending, low = 0;
    START(1, VKPS_SHARE);
    hold[VKPB_WHOLE] = 1, bad[VKPB_WHOLE] = 8;
    for (int i = 0; i < 20; i++) {
        VkPipeState s = state(i, 0, 1);
        VkpbKey k;
        vkpb_key(&s, 1, &k);
        CHECK(vkps_expect(&k) == 1 && vkps_expect(&k) == 0);
    }
    VkPipeState s = state(1, 1, 1);
    s.vs = F(1);
    VkpbKey k;
    vkpb_key(&s, 1, &k);
    CHECK(!vkps_expect(&k) && vkps_ahead(0).left == 20);
    // a draw that comes for one near the end of them gets it before the others
    plat_sleep_ms(5);
    s = state(18, 0, 1);
    VkPipeline p = vkps_graphics(&s, NULL, 1, 1, 2000, NULL, &pending);
    CHECK(at(p)->linked);
    // one that is being built already is built on at the usual priority: here the first
    s = state(0, 0, 1), vkps_graphics(&s, NULL, 1, 1, 0, NULL, &pending);
    s.feedback = 0;
    low = 1;
    PlatThread *t[3];
    for (int i = 0; i < 3; i++) t[i] = plat_thread_new(helper, &low, "help");
    UNTIL(ALL(at_once[VKPB_WHOLE]) >= 3 + 2);
    hold[VKPB_WHOLE] = 0;
    for (int i = 0; i < 3; i++) plat_thread_join(t[i]);
    VkpsAhead a = vkps_ahead(1);
    CHECK(!a.left && a.built == 18 && a.failed == 2 && begun[VKPB_WHOLE] == 20 && !told && n_made - links - begun[0] - begun[1] - begun[2] - begun[3] == 18);
    int usual = 0;
    for (int i = 1; i <= n_made; i++) usual += made[i].k.part == VKPB_WHOLE && !made[i].linked && made[i].prio != PLAT_PRIO_BELOW_NORMAL;
    CHECK(usual <= 1);
    stop();

    // the whole one of a pipeline that draws use comes before those that are only expected
    for (int round = 0; round < 2; round++) {
        START(1, round ? VKPS_SHARE : VKPS_LEAVE);
        for (int i = 0; i < 2; i++) CHECK(vkps_make(&(VkpbKey){.vs = i ? NULL : V(40), .fs = i ? F(40) : NULL, .part = i ? VKPB_FRAGMENT : VKPB_VERTEX, .apart = 1}, round, 0, &(double){0}) == (round ? VKPS_KEPT : VKPS_CACHED));
        hold[VKPB_WHOLE] = 1;
        s = state(41, 41, 1), whole_ms = 20;
        if (!round) vkps_graphics(&s, NULL, 1, 1, 0, NULL, &pending), plat_sleep_ms(5);
        for (int i = 0; i < 20; i++) s = state(i, 0, 1), vkpb_key(&s, 1, &k), vkps_expect(&k);
        s = state(40, 40, 1);
        UNTIL(ALL(at_once[VKPB_WHOLE]) == N_BUILDERS - (round && N_BUILDERS > 2) || at_once[VKPB_WHOLE] == N_BUILDERS);
        if (!round) vkps_graphics(&s, NULL, 1, 1, 0, NULL, &pending), hold[VKPB_WHOLE] = 0;
        else CHECK(at(vkps_graphics(&s, NULL, 1, 1, 0, NULL, &pending))->linked), hold[VKPB_WHOLE] = 0;
        vkps_ahead(1), low = 0;
        UNTIL(ALL(begun[VKPB_WHOLE]) == 21 + !round && !ALL(at_once[VKPB_WHOLE]));
        for (int i = 1; i <= n_made; i++) if (made[i].k.vs == V(40) && made[i].k.part == VKPB_WHOLE && !made[i].linked) low = made[i].order;
        int after = 0;
        for (int i = 1; i <= n_made; i++) after += made[i].k.part == VKPB_WHOLE && !made[i].linked && made[i].order > low;
        if (low <= 1 || after < 3) printf("round %d: begun at %d, %d after\n", round, low, after);
        CHECK(low > 1 && after >= 3);
        stop();
    }
    low = 0;
    START(0, VKPS_LEAVE);
    for (int i = 0; i < 20; i++) s = state(i, 0, 1), vkpb_key(&s, 1, &k), hold[VKPB_WHOLE] = 1, vkps_expect(&k);
    main_thread = 0;
    PlatThread *u = plat_thread_new(helper, &low, "help");
    UNTIL(ALL(at_once[VKPB_WHOLE]) == N_BUILDERS + 1);
    hold[VKPB_WHOLE] = 0, plat_thread_join(u), vkps_ahead(1), usual = 0;
    for (int i = 1; i <= n_made; i++) usual += made[i].prio == PLAT_PRIO_NORMAL;
    CHECK(usual);
    main_thread = plat_thread_id();
    stop();

    START(0, VKPS_LEAVE);           // raised while it is built, or taken from its place in the queue
    hold[VKPB_WHOLE] = 1;
    for (int i = 0; i < 20; i++) s = state(i, 0, 1), vkpb_key(&s, 1, &k), vkps_expect(&k);
    UNTIL(ALL(begun[VKPB_WHOLE]) == N_BUILDERS);
    s = state(0, 0, 1), vkps_graphics(&s, NULL, 1, 1, 0, NULL, &pending), CHECK(pending);
    s = state(19, 0, 1), vkps_graphics(&s, NULL, 1, 1, 0, NULL, &pending), CHECK(pending);
    hold[VKPB_WHOLE] = 0;
    vkps_ahead(1);
    int place = 0;
    for (int i = 1; i <= n_made; i++) {
        int n = no_of(made[i].k.vs);
        CHECK(made[i].prio == (n == 0 || n == 19 ? PLAT_PRIO_NORMAL : PLAT_PRIO_BELOW_NORMAL));
        if (n == 19) place = made[i].order;
    }
    CHECK(place && place <= 9);
    stop();

    START(1, VKPS_SHARE);           // what is dropped at the end is not built
    hold[VKPB_WHOLE] = 1;
    for (int i = 0; i < 20; i++) s = state(i, 0, 1), vkpb_key(&s, 1, &k), vkps_expect(&k);
    plat_sleep_ms(5);
    PlatThread *r = plat_thread_new((PlatThreadFn)(void *)vkps_rest, NULL, "rest");
    UNTIL(vkps_ahead(0).left <= 4);
    hold[VKPB_WHOLE] = 0;
    plat_thread_join(r);
    CHECK(n_made <= 4 && !vkps_ahead(1).left);
    stop();
}

static void draw_compute(void *a) { VkPipeline p = vkps_compute(C(3), NULL); CHECK(at(p)->k.vs == C(3)); *(VkPipeline *)a = p; }
static void draw_it(void *a) { const GfxShader *c = a; CHECK(vkps_compute(c, NULL)); }
static void making(void) {
    double t, slept = 0;
    const VkPipeInfo *info;
    int pending;
    START(1, VKPS_SHARE);
    VkpbKey v = {.vs = V(1), .part = VKPB_VERTEX, .apart = 1}, f = {.fs = F(1), .part = VKPB_FRAGMENT, .apart = 1}, c = {.vs = C(1), .part = VKPS_COMPUTE};
    CHECK(vkps_make(&v, 0, 0, &t) == VKPS_CACHED && at((VkPipeline)1)->gone && vkps_make(&v, 0, 0, &t) == VKPS_CACHED);
    CHECK(vkps_make(&v, 1, 0, &t) == VKPS_KEPT && t >= 0 && vkps_make(&v, 1, 0, &t) == VKPS_THERE && begun[VKPB_VERTEX] == 3);
    plat_thread_priority(PLAT_PRIO_IDLE);
    spin = 3000;
    for (int i = 40; i < 45; i++) f.fs = F(i), CHECK(vkps_make(&f, 1, 1, &t) == VKPS_KEPT), slept += t;
    CHECK(slept > 0.1), spin = 0, f.fs = F(1);
    CHECK(vkps_make(&f, 1, 1, &t) == VKPS_KEPT && plat_thread_priority_get() == PLAT_PRIO_IDLE && made[n_made].prio == PLAT_PRIO_IDLE);
    plat_thread_priority(PLAT_PRIO_NORMAL);
    CHECK(vkps_make(&c, 1, 0, &t) == VKPS_KEPT && vkps_make(&c, 1, 0, &t) == VKPS_THERE && vkps_make(&c, 0, 0, &t) == VKPS_CACHED);
    CHECK(vkps_compute(C(1), &info) == info->pipeline && at(info->pipeline)->k.vs == C(1) && info->n_bindings == 1 && info->layout == com.all && begun[VKPS_COMPUTE] == 2);
    VkPipeState s = state(1, 1, 1);
    CHECK(at(vkps_graphics(&s, NULL, 1, 1, 0, NULL, &pending))->linked && begun[VKPB_VERTEX] == 3 && begun[VKPB_FRAGMENT] == 6);  // from the kept ones
    c.vs = V(1);
    CHECK(vkps_make(&c, 1, 0, &t) == VKPS_FAILED);
    bad[VKPS_COMPUTE] = 3, c.vs = C(2);
    CHECK(vkps_make(&c, 1, 0, &t) == VKPS_FAILED && vkps_make(&c, 0, 0, &t) == VKPS_FAILED);
    bad[VKPS_COMPUTE] = 0;
    CHECK(vkps_compute(C(2), NULL));                // its failure was not entered
    VkPipeStats st;
    vkps_counts(&st);
    CHECK(st.compute == 2);
    // two draws come for one: built once
    VkPipeline p[4];
    PlatThread *th[4];
    int before = begun[VKPS_COMPUTE];
    hold[VKPS_COMPUTE] = 1;
    for (int i = 0; i < 4; i++) th[i] = plat_thread_new(draw_compute, &p[i], "draw");
    plat_sleep_ms(10), hold[VKPS_COMPUTE] = 0;
    for (int i = 0; i < 4; i++) plat_thread_join(th[i]), CHECK(p[i] == p[0]);
    CHECK(begun[VKPS_COMPUTE] == before + 1);
    // a draw overtakes one that is made ahead: it does not wait for it, and the later one is thrown away
    hold[VKPS_COMPUTE] = 1;
    PlatThread *d = plat_thread_new(draw_it, (void *)C(9), "draw");
    UNTIL(ALL(at_once[VKPS_COMPUTE]) == 1);
    c.vs = C(9), before = begun[VKPS_COMPUTE];
    CHECK(vkps_make(&c, 1, 0, &t) == VKPS_THERE && begun[VKPS_COMPUTE] == before);
    hold[VKPS_COMPUTE] = 0, plat_thread_join(d);
    stop();
}

// ---- all at once
enum { THREADS = 8, SV = 24, SF = 12 };
static int wholes_of[SV][SF], stress_on;
static void many(void *arg) {
    uint32_t x = (uint32_t)(uintptr_t)arg * 2654435761u;
#define RND(n) ((x = x * 1664525 + 1013904223) >> 8) % (n)
    while (ALL(stress_on)) {
        uint32_t v = RND(SV), f = RND(SF), what = RND(16);
        VkPipeState s = state((int)v, (int)f, 1);
        const VkPipeInfo *info;
        int pending;
        if (what < 12) {
            int later = what < 11, wait = what < 6 ? 0 : 1 + (int)(RND(4));
            VkPipeline p = vkps_graphics(&s, NULL, 1, later, (uint32_t)wait, &info, &pending);
            if (p) CHECK(!pending && info && !made[(uintptr_t)p].gone && made[(uintptr_t)p].k.vs == V(v) && made[(uintptr_t)p].k.fs == F(f));
            else CHECK(pending ? !info && later : info && (v & 7) == 4);
        } else if (what < 13) {
            VkpbKey k;
            vkpb_key(&s, 1, &k), vkps_expect(&k);
        } else if (what < 14) {
            VkpbKey w, k;
            double t;
            vkpb_key(&s, 1, &w), vkpb_part(&w, RND(2) ? VKPB_VERTEX : VKPB_FRAGMENT, &k), vkps_make(&k, 1, 0, &t);
        } else if (what < 15) {
            VkPipeline p = vkps_compute(C(v), &info);
            CHECK(p && made[(uintptr_t)p].k.vs == C(v));
        } else {
            int low = 0;
            if (RND(8) == 0) vkps_help(&low);
            else vkps_counts(&(VkPipeStats){0});
        }
    }
}
static void stress(int round) {
    START(1, round % 3);
    bad[VKPB_WHOLE] = 5, bad[VKPB_VERTEX] = 5, bad[VKPB_FRAGMENT] = round & 1 ? 2 : 0, spin = 300;
    stress_on = 1;
    PlatThread *t[THREADS];
    for (int i = 0; i < THREADS; i++) t[i] = plat_thread_new(many, (void *)(uintptr_t)(i + 1 + 100 * round), "many");
    plat_sleep_ms(120);
    UNTIL(ALL(begun[VKPB_WHOLE]) > 100);
    stress_on = 0;
    for (int i = 0; i < THREADS; i++) plat_thread_join(t[i]);
    vkps_rest();
    memset(wholes_of, 0, sizeof wholes_of);
    int n = 0, computes[MANY] = {0};
    for (int i = 1; i <= n_made; i++) {
        const VkpbKey *k = &made[i].k;
        if (k->part == VKPB_WHOLE && !made[i].linked) CHECK(++wholes_of[no_of(k->vs)][no_of(k->fs)] == 1), n++;
        if (k->part == VKPS_COMPUTE) CHECK(++computes[no_of(k->vs)] == 1);
    }
    VkPipeStats st;
    vkps_counts(&st);
    if ((int)st.graphics != n || n <= 50) printf("round %d: %d counted, %d built\n", round, (int)st.graphics, n);
    CHECK((int)st.graphics == n && n > 50);
    CHECK(!vkps_ahead(0).left && told <= n && begun[VKPB_INPUTS] == 1 && begun[VKPB_OUTPUT] == 1);
    stop();
}

int main(void) {
    made = calloc(MOST, sizeof *made), main_thread = plat_thread_id();
    plat_thread_spawn(slow, NULL, "watch", 0);
    for (int i = 0; i < MANY; i++) vs[i] = (struct Sh){i, GFX_STAGE_VS}, fs[i] = (struct Sh){i, GFX_STAGE_FS}, cs[i] = (struct Sh){i, GFX_STAGE_CS};
    void (*const PART[])(void) = {alone, linked, waits, failing, ahead, making};
    for (int i = 0; i < 6; i++) PART[i]();
    for (int i = 0; i < 12; i++) stress(i);
    printf("ok: %d built whole and %d linked in the last round\n", begun[VKPB_WHOLE], links);
    return 0;
}
