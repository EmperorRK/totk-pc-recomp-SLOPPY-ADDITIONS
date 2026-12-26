#include "vk_pipes.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "memx.h"
#include "nvn_hmap.h"
#include "platform/platform.h"
#include "vk_layout.h"

// ---- one pipeline, whole or a part

enum { NOWHERE, WAITED, ASKED, LATE, QUEUES };  // the queues in the builders' order: parts a draw waits for, what draws ask for, the rest
enum { NOT_YET, NOW, OVER };                    // the linking of a whole one

typedef struct Item {
    struct Item *same, *before, *after;         // in the table; in the queue
    uint64_t hash;
    uint8_t queue, busy, done;                  // busy: a thread builds it. done: nothing more comes
    uint8_t linking, expected, ahead, used;     // expected: by vkps_expect. ahead: a part of vkps_make's, used: and a draw met it
    int8_t hand;                                // the builder that has it, -1: none that can be raised
    uint32_t raised;
    VkPipelineLayout with;
    const VklLayout *layout;
    VkPipeline linked;                          // stays when the whole one is there, as frames under way use it
    VkPipeInfo info;                            // info.pipeline: the best so far
    VkPipeBinding *bindings;
    VkPipeState *state;                         // for built
    const GfxShader *game_fs;
    VkpbKey key;
} Item;

enum { ROWS = 8192, BUILDERS = 4 };
static PlatMutex lock = PLAT_MUTEX_INIT;        // all below
static PlatCond work = PLAT_COND_INIT, news = PLAT_COND_INIT;       // something was queued; something is done
static VkpsRules R;
static Item *table[ROWS];
static struct { Item *first, *last; } queue[QUEUES];
static struct { PlatThread *thread; int low; } builder[BUILDERS];
static int builders, asleep, late_running, running, resting;
static VkpsAhead expected;
static struct { uint64_t n; double sum, most; } linking, waiting, parts[4];
static struct { uint64_t missing, slow, no_link, no_part, replaced, shared, by_builder, by_draw, late, used[4], compute; } count;
static VkPipeStats stats;

static double since(uint64_t t) { return (double)(plat_now_ns() - t) / 1e6; }
#define TOOK(of, ms) ((of).n++, (of).sum += (ms), (of).most = (of).most > (ms) ? (of).most : (ms))

static void put(Item *i, int q, int front) {
    i->queue = (uint8_t)q, i->before = front ? NULL : queue[q].last, i->after = front ? queue[q].first : NULL;
    *(i->before ? &i->before->after : &queue[q].first) = i;
    *(i->after ? &i->after->before : &queue[q].last) = i;
    plat_cond_signal(&work);
}

static void out(Item *i) {
    if (!i->queue) return;
    *(i->before ? &i->before->after : &queue[i->queue].first) = i->after;
    *(i->after ? &i->after->before : &queue[i->queue].last) = i->before;
    i->queue = NOWHERE;
}

static Item *find(const VkpbKey *k, uint64_t hash) {
    Item *i = table[hash % ROWS];
    while (i && (i->hash != hash || !MX_EQ(&i->key, k, sizeof *k))) i = i->same;
    return i;
}

static Item *enter(const VkpbKey *k, uint64_t hash) {
    Item *i = calloc(1, sizeof *i);
    if (!i) return NULL;
    i->hash = hash, i->key = *k, i->hand = -1;
    i->same = table[hash % ROWS], table[hash % ROWS] = i;
    return i;
}
static uint64_t hash_of(const VkpbKey *k) { return nvn_hm_hash(k, sizeof *k); }

static void end(Item *i, VkPipeline p) {
    if (p && i->linked) count.replaced++;
    if (p || !i->linked) i->info.pipeline = p;
    i->done = 1;
    plat_cond_broadcast(&news);
}

// Builds i, which no other thread is at. Lets go of the lock meanwhile.
static VkPipeline make(Item *i) {
    int part = i->key.part;
    out(i), i->busy = 1;
    plat_mutex_unlock(&lock);
    uint64_t t = plat_now_ns(), wait = part >= VKPB_WHOLE ? perf_begin() : 0;
    VkPipeline p = part == VKPS_COMPUTE ? vkpb_compute(i->key.vs, i->with) : vkpb_build(&i->key, i->with, i->raised);
    double ms = since(t);
    if (part >= VKPB_WHOLE) perf_end(PERF_PIPE, wait);
    if (part == VKPB_WHOLE && p) perf_count(PERF_CNT_PIPE_BUILT);
    plat_mutex_lock(&lock);
    if (part < VKPB_WHOLE) TOOK(parts[part], ms);
    if (part < VKPB_WHOLE && !p && count.no_part++ < 8) rt_log("vk_pipes: part %d of a pipeline not built", part);
    i->busy = 0;
    end(i, p);
    return p;
}

// Comes back when i is done, by this thread or another.
static void finish(Item *i) {
    while (!i->done)
        if (i->busy) plat_cond_wait(&news, &lock);
        else make(i);
}

// ---- layouts

// The layout that k's pipeline is built with. NULL with why.
static const VklLayout *layout_for(const VkpbKey *k, VklBindings *b, uint32_t *raised, char why[VKL_WHY]) {
    int stage = k->vs ? gfx_shader_stage(k->vs) : GFX_STAGE_VS;
    if (k->part == VKPS_COMPUTE && stage == GFX_STAGE_CS) return vkl_compute(k->vs, b, why);
    if (k->part == VKPS_COMPUTE || stage != GFX_STAGE_VS || (k->fs && gfx_shader_stage(k->fs) != GFX_STAGE_FS)) snprintf(why, VKL_WHY, "a shader of another stage");
    else if (k->part == VKPB_WHOLE && k->state.topology == VKF_PATCHES) snprintf(why, VKL_WHY, "patches need tessellation shaders, which are not translated");
    else return vkl_graphics(k->vs, k->fs, k->apart, b, raised, why);
    return NULL;
}

static void describe(Item *i, const VklLayout *l, const VklBindings *b) {
    int compute = i->key.part == VKPS_COMPUTE;
    i->info = (VkPipeInfo){.bind_point = compute ? VK_PIPELINE_BIND_POINT_COMPUTE : VK_PIPELINE_BIND_POINT_GRAPHICS, .n_sets = 1,
                           .vs_inputs = compute || !i->key.vs ? 0 : gfx_shader_inputs(i->key.vs, NULL)};
    if (!l || !(i->bindings = malloc((b->n + 1) * sizeof *b->b))) return;
    memcpy(i->bindings, b->b, b->n * sizeof *b->b);
    i->layout = l, i->with = l->all;
    i->info.layout = l->all, i->info.n_sets = (uint32_t)l->sets, i->info.bindings = i->bindings, i->info.n_bindings = b->n;
    i->info.set_layout = l->set[0].layout, i->info.push = l->set[0].push, i->info.tpl[0] = l->set[0].fill;
    i->info.set_layout1 = l->set[1].layout, i->info.push1 = l->set[1].push, i->info.tpl[1] = l->set[1].fill;
}

// Enters a missing whole or compute pipeline, done if there is no building it.
static Item *begin(const VkpbKey *k, uint64_t hash) {
    char why[VKL_WHY] = "no memory";
    VklBindings b;
    Item *i = enter(k, hash);
    if (!i) return NULL;
    const VklLayout *l = layout_for(k, &b, &i->raised, why);
    describe(i, l, &b);
    if (!i->layout) {
        i->done = 1, stats.failures++;
        rt_log("vk_pipes: %s pipeline not built: %s", k->part == VKPS_COMPUTE ? "compute" : "graphics", why);
    }
    return i;
}

// ---- whole pipelines

// Builds i whole and accounts for it. here: on the thread of the draw.
static void complete(Item *i, int here) {
    VkPipeline p = make(i);
    VkPipeState *s = i->state;
    i->state = NULL;
    if (p) stats.graphics++, stats.async_built += !here;
    else stats.failures++, rt_log("vk_pipes: graphics pipeline not built");
    if (i->expected) expected.left--, *(p ? &expected.built : &expected.failed) += 1;
    if (s) {
        plat_mutex_unlock(&lock);
        if (p && R.built) R.built(s, i->game_fs);
        if (p && !here) perf_count(PERF_CNT_PIPE_ASYNC);
        free(s);
        plat_mutex_lock(&lock);
    }
}

static Item *part_of(const Item *whole, const VkpbKey *k) {
    uint64_t h = hash_of(k);
    Item *i = find(k, h);
    if (i || !(i = enter(k, h))) return i;
    if (k->part != VKPB_VERTEX && k->part != VKPB_FRAGMENT) return i;
    i->with = vkl_alone(whole->layout, k->part == VKPB_FRAGMENT);
    if (!i->with) i->done = 1;
    return i;
}

// Links i from its parts and leaves the whole one for later. build: makes the missing parts with shaders, else it is for
// another time without them.
static void link_parts(Item *i, int build) {
    static const uint8_t ORDER[] = {VKPB_VERTEX, VKPB_FRAGMENT, VKPB_INPUTS, VKPB_OUTPUT};
    Item *part[4];
    i->linking = NOW;
    for (int n = 0; n < 4; n++) {
        VkpbKey k;
        vkpb_part(&i->key, ORDER[n], &k);
        Item *p = part[ORDER[n]] = part_of(i, &k);
        if (n < 2 && !build && p && !p->done) {
            i->linking = NOT_YET, count.missing++;
            plat_cond_broadcast(&news);
            return;
        }
    }
    int all = 1;
    for (int n = 0; n < 4 && all; n++) {
        Item *p = part[ORDER[n]];
        if (p) finish(p);
        if ((all = p && p->info.pipeline) && p->ahead && !p->used) p->used = 1, count.used[ORDER[n]]++;
    }
    VkPipeline p = VK_NULL_HANDLE;
    if (all) {
        VkPipeline from[4];
        for (int n = 0; n < 4; n++) from[n] = part[n]->info.pipeline;
        plat_mutex_unlock(&lock);
        uint64_t t = plat_now_ns();
        p = vkpb_link(from, i->layout->all);
        double ms = since(t);
        plat_mutex_lock(&lock);
        TOOK(linking, ms);
    }
    if (!p && !count.no_link++) rt_log("vk_pipes: a pipeline could not be linked from parts; its draws wait for the whole one");
    i->linking = OVER;
    if (p && i->info.pipeline) vkDestroyPipeline(R.device, p, NULL);    // the whole one was faster
    else if (p) i->linked = i->info.pipeline = p;
    if (p && i->queue == ASKED) out(i), put(i, LATE, 1);
    plat_cond_broadcast(&news);
}

static int can_link(const Item *i) { return R.parts && i->layout && i->layout->sets == 2 && !i->key.feedback; }

// With three builders or more one is always free for what draws ask for.
static Item *next_for_builder(void) {
    for (int q = WAITED; q < LATE; q++)
        if (queue[q].first) return queue[q].first;
    return builders < 3 || R.waiting != VKPS_SHARE || late_running < builders - 1 ? queue[LATE].first : NULL;
}

static void build_on(void *arg) {
    int me = (int)(intptr_t)arg;
    plat_mutex_lock(&lock);
    for (;;) {
        Item *i = resting ? NULL : next_for_builder();
        if (!i) {
            asleep++, plat_cond_wait(&work, &lock), asleep--;
            continue;
        }
        int late = i->queue == LATE, whole = i->key.part == VKPB_WHOLE;
        out(i);
        i->hand = (int8_t)me, late_running += late, running++;
        if (builder[me].low != late) builder[me].low = late, plat_thread_priority(late ? PLAT_PRIO_BELOW_NORMAL : PLAT_PRIO_NORMAL);
        if (!whole) count.by_builder++, finish(i);
        else {
            // One that draws ask for is linked first. The whole one goes to the front of the late ones, so that of many
            // new pipelines each is linked before any is built whole.
            int link = !late && can_link(i) && i->linking != OVER;
            if (link && i->linking == NOT_YET) link_parts(i, 1);
            if (link && (i->linking == NOW || i->linked)) put(i, LATE, 1);
            else complete(i, 0);
        }
        i->hand = -1, late_running -= late, running--;
        plat_cond_broadcast(&news);
    }
}

static int have_builders(void) {
    if (builders) return 1;
    int n = (int)plat_cpu_usable() / 4;
    for (n = n < 2 ? 2 : n > BUILDERS ? BUILDERS : n; builders < n; builders++)
        if (!(builder[builders].thread = plat_thread_new(build_on, (void *)(intptr_t)builders, "pipe worker"))) break;
    rt_log("vk_pipes: %d threads build pipelines%s", builders, builders ? "" : "; every draw builds its own");
    return builders;
}

// ---- draws

// A draw needs i soon.
static void hurry(Item *i) {
    if (i->queue == LATE) out(i), put(i, ASKED, 0);
    else if (!i->queue && i->hand >= 0 && builder[i->hand].low) builder[i->hand].low = 0, plat_thread_set_priority(builder[i->hand].thread, PLAT_PRIO_NORMAL);
}

static void wait_news(uint64_t until) {
    uint64_t now = plat_now_ns();
    if (until > now) plat_cond_wait_ns(&news, &lock, until - now);
}

// Sees that the parts of i with shaders get built: by the builders that sleep, and by this thread when none comes for one
// within a millisecond.
static void share_parts(const Item *i, uint64_t until) {
    Item *p[2];
    for (int n = 0; n < 2; n++) {
        VkpbKey k;
        vkpb_part(&i->key, n ? VKPB_FRAGMENT : VKPB_VERTEX, &k);
        if (!(p[n] = part_of(i, &k))) return;
    }
    for (int n = 0; n < 2; n++)
        if (!p[n]->done && !p[n]->busy && !p[n]->queue) put(p[n], WAITED, 0), count.shared++;
    uint64_t patience = plat_now_ns() + 1000000;
    while (!i->info.pipeline && (!p[0]->done || !p[1]->done)) {
        uint64_t now = plat_now_ns();
        Item *mine = p[0]->queue ? p[0] : p[1]->queue ? p[1] : NULL;
        if (now >= until) {
            count.late++;
            return;
        }
        if (mine && (now >= patience || !asleep)) count.by_draw++, make(mine);
        else wait_news(mine && patience < until ? patience : until);
    }
}

// Gets a draw a pipeline for i, which has none: at once if its parts are there, else within the time.
static void obtain(Item *i, uint32_t wait_ms, uint64_t until) {
    uint64_t t = plat_now_ns();
    int act = wait_ms ? R.waiting : VKPS_LEAVE;
    if (can_link(i) && i->linking != OVER) {
        if (act == VKPS_SHARE) {
            if (i->queue == ASKED) out(i), put(i, LATE, 1);     // a builder would only wait for the same parts
            share_parts(i, until);
        }
        if (i->linking == NOT_YET && !i->info.pipeline) link_parts(i, act == VKPS_ALONE);
        if (act != VKPS_LEAVE) {
            double ms = since(t);
            TOOK(waiting, ms);
            if (ms > 5 && count.slow++ < 16) rt_log("vk_pipes: a draw waited %.1f ms for the parts of its pipeline", ms);
        }
    }
    if (i->done || i->info.pipeline) return;
    hurry(i);
    while (!i->done && !i->info.pipeline && plat_now_ns() < until) wait_news(until);
    if (i->done) perf_count(PERF_CNT_PIPE_WAIT);
}

VkPipeline vkps_graphics(const VkPipeState *s, const GfxShader *game_fs, int apart, int later, uint32_t wait_ms,
                         const VkPipeInfo **info, int *pending) {
    VkpbKey k;
    vkpb_key(s, apart, &k);
    uint64_t h = hash_of(&k);
    plat_mutex_lock(&lock);
    Item *i = find(&k, h);
    if (i) stats.hits += i->done;
    else if ((i = begin(&k, h)) && !i->done) {
        if ((i->state = malloc(sizeof *s))) *i->state = *s;
        i->game_fs = game_fs;
        if (later && have_builders()) put(i, ASKED, 0);
        else complete(i, 1);
    }
    if (i && !i->done && !i->info.pipeline) {
        uint64_t wait = perf_begin();
        if (later) obtain(i, wait_ms, plat_now_ns() + wait_ms * UINT64_C(1000000));
        else while (!i->done) hurry(i), plat_cond_wait(&news, &lock);
        perf_end(PERF_PIPE, wait);
    }
    VkPipeline p = i ? i->info.pipeline : VK_NULL_HANDLE;
    int not_yet = i && !p && !i->done;
    stats.pending_skips += (uint64_t)not_yet;
    plat_mutex_unlock(&lock);
    if (not_yet) perf_count(PERF_CNT_PIPE_SKIP);
    if (pending) *pending = not_yet;
    if (info) *info = i && !not_yet ? &i->info : NULL;
    return p;
}

VkPipeline vkps_compute(const GfxShader *cs, const VkPipeInfo **info) {
    VkpbKey k = {.vs = cs, .part = VKPS_COMPUTE};
    uint64_t h = hash_of(&k);
    plat_mutex_lock(&lock);
    Item *i = find(&k, h);
    if (i) stats.hits++;
    else if ((i = begin(&k, h)) && !i->done) {
        if (make(i)) stats.compute++, count.compute++;
        else stats.failures++, rt_log("vk_pipes: compute pipeline not built");
    }
    if (i) finish(i);
    plat_mutex_unlock(&lock);
    if (info) *info = i ? &i->info : NULL;
    return i ? i->info.pipeline : VK_NULL_HANDLE;
}

// ---- ahead of the draws

int vkps_expect(const VkpbKey *k) {
    uint64_t h = hash_of(k);
    plat_mutex_lock(&lock);
    Item *i = find(k, h);
    int new = !i && (i = begin(k, h)) && !i->done;
    if (new) {
        i->expected = 1, expected.left++;
        if (have_builders()) put(i, LATE, 0);
        else complete(i, 1);
    }
    plat_mutex_unlock(&lock);
    return new;
}

void vkps_help(const int *low) {
    int lowered = 0;
    plat_mutex_lock(&lock);
    for (Item *i; !resting && (i = queue[LATE].first);) {
        if (!lowered && __atomic_load_n(low, __ATOMIC_RELAXED)) lowered = 1, plat_thread_priority(PLAT_PRIO_BELOW_NORMAL);
        running++;
        complete(i, 0);
        running--;
        plat_cond_broadcast(&news);
    }
    plat_mutex_unlock(&lock);
}

VkpsAhead vkps_ahead(int wait) {
    plat_mutex_lock(&lock);
    while (wait && expected.left) plat_cond_wait(&news, &lock);
    VkpsAhead a = expected;
    plat_mutex_unlock(&lock);
    return a;
}

int vkps_make(const VkpbKey *k, int keep, int idle, double *ms) {
    uint64_t h = hash_of(k);
    VklBindings b;
    char why[VKL_WHY];
    uint32_t raised;
    *ms = 0;
#define LOCK()   (idle ? plat_thread_priority(PLAT_PRIO_NORMAL) : (void)0, plat_mutex_lock(&lock))
#define UNLOCK() (plat_mutex_unlock(&lock), idle ? plat_thread_priority(PLAT_PRIO_IDLE) : (void)0)
    LOCK();
    Item *i = keep ? find(k, h) : NULL;
    int there = i && (i->done || i->busy);
    const VklLayout *l = there ? NULL : layout_for(k, &b, &raised, why);
    VkPipelineLayout with = !l ? VK_NULL_HANDLE : k->part == VKPS_COMPUTE ? l->all : vkl_alone(l, k->part == VKPB_FRAGMENT);
    UNLOCK();
    if (there) return VKPS_THERE;
    if (!with) return VKPS_FAILED;
    // Only what is done gets entered, so that no draw waits for a thread as slow as this one
    uint64_t t = plat_now_ns();
    VkPipeline p = k->part == VKPS_COMPUTE ? vkpb_compute(k->vs, with) : vkpb_build(k, with, 0);
    *ms = since(t);
    if (!p) return VKPS_FAILED;
    if (keep) {
        LOCK();
        i = find(k, h);
        if (!(there = i && (i->done || i->busy)) && (i || (i = enter(k, h)))) {
            if (k->part == VKPS_COMPUTE) describe(i, l, &b), stats.compute++;
            out(i), i->ahead = 1, end(i, p);
            p = VK_NULL_HANDLE;
        }
        UNLOCK();
    }
#undef LOCK
#undef UNLOCK
    if (p) vkDestroyPipeline(R.device, p, NULL);
    return !keep ? VKPS_CACHED : there ? VKPS_THERE : p ? VKPS_FAILED : VKPS_KEPT;
}

// ---- beginning and end

void vkps_open(const VkpsRules *r) {
    plat_mutex_lock(&lock);
    R = *r, resting = 0;
    plat_mutex_unlock(&lock);
}

void vkps_rest(void) {
    plat_mutex_lock(&lock);
    resting = 1;
    for (int q = WAITED; q < QUEUES; q++)
        for (Item *i; (i = queue[q].first);) out(i), i->done = 1, expected.left -= i->expected;
    plat_cond_broadcast(&news);
    while (running) plat_cond_wait(&news, &lock);
    for (int q = WAITED; q < QUEUES; q++)       // the whole ones of those that were being linked
        for (Item *i; (i = queue[q].first);) out(i), i->done = 1, expected.left -= i->expected;
    plat_mutex_unlock(&lock);
}

void vkps_close(void) {
    plat_mutex_lock(&lock);
    for (int n = 0; n < ROWS; n++)
        for (Item *i; (i = table[n]);) {
            table[n] = i->same;
            if (i->info.pipeline) vkDestroyPipeline(R.device, i->info.pipeline, NULL);
            if (i->linked && i->linked != i->info.pipeline) vkDestroyPipeline(R.device, i->linked, NULL);
            free(i->bindings), free(i->state), free(i);
        }
    memset(&stats, 0, sizeof stats), memset(&expected, 0, sizeof expected);
    plat_mutex_unlock(&lock);
}

void vkps_counts(VkPipeStats *s) {
    plat_mutex_lock_shared(&lock);
    *s = stats;
    vkl_counts(&s->layouts, &s->push_layouts);
    plat_mutex_unlock_shared(&lock);
}

void vkps_report(void) {
    static const char *const NAME[] = {"input", "vertex", "fragment", "output"};
    char made[256];
    int n = 0;
#define N(x) ((unsigned long long)(x))
#define MEAN(t) ((t).n ? (t).sum / (double)(t).n : 0.0), (t).most
    plat_mutex_lock_shared(&lock);
    for (int i = 0; i < 4; i++) n += snprintf(made + n, sizeof made - (size_t)n, "%s%llu %s (%.2f ms, at most %.2f)", i ? ", " : "", N(parts[i].n), NAME[i], MEAN(parts[i]));
    if (R.parts) {
        rt_log("vk_pipes: %llu linked (%.2f ms, at most %.2f; %llu failed), %llu of them replaced by the whole one; %llu draws found parts missing and did not wait",
               N(linking.n), MEAN(linking), N(count.no_link), N(count.replaced), N(count.missing));
        rt_log("vk_pipes: %llu draws waited for parts (%.2f ms, at most %.2f): %llu parts queued for them, %llu built by the builders, %llu by the draws; %llu waits ran out",
               N(waiting.n), MEAN(waiting), N(count.shared), N(count.by_builder), N(count.by_draw), N(count.late));
        rt_log("vk_pipes: parts built: %s", made);
    }
    rt_log("vk_pipes: of what was built ahead draws used %llu vertex and %llu fragment parts; they built %llu compute pipelines themselves",
           N(count.used[VKPB_VERTEX]), N(count.used[VKPB_FRAGMENT]), N(count.compute));
    plat_mutex_unlock_shared(&lock);
}
