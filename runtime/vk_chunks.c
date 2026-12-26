// A submission recorded on several threads (TOTK_REPLAY_WORKERS, on by default; 0: vk_exec.c records it in one stream).
//
// It is cut into chunks. The submitting thread scans the ops once, in order, and keeps only what is state of the queue:
// fixed-function state, bindings, targets, the conditions of draws, whether samples are counted. It asks for no shader,
// pipeline or descriptor and calls nothing of Vulkan. Where a chunk starts it copies that state (VK_EXEC_STATE_BEGIN to
// END) and a cursor into the ops. What a chunk would otherwise have to learn from the ones before it the scan lists: uniform
// updates, results of conditions, records the effects plan (vk_fx_hooks), ops that make a copy of uniforms stale. A chunk
// takes them from there, so what it records depends on its copy and the lists alone. It ends with a full barrier and every
// image in GENERAL, as a part of a submission in one stream does.
//
// A chunk can be taken as soon as the next one is placed, or the scan is over, and prepare() is through. The threads take
// them in order, each with a context and command buffers of its own. The submitting thread hands them to the queue in order
// as they get done, between the steps of its scan, with the callbacks they collected. The first chunk is a quarter of the
// others, so that the GPU starts early. A chunk ends between two passes once it has its share of draws, and within a pass at
// half as much again: the largest passes of the game have 1,000 to 2,000 draws. In the town in 4K on an RTX 5070 the replay
// takes 4.5 ms this way and 8.2 in one stream; with more threads the frame waits for the GPU instead.
//
// Holds. Some of what a chunk does the scan cannot foresee, and the chunks after it wait until it is recorded:
// - It makes a texture the scan found without an image. A new texture takes what the live one at its storage holds, at that
//   op (vk_texfirst.c). A later chunk that got there first would follow another texture, or copy over what the earlier one
//   draws. The game makes a few a frame, small pictures and depth targets whose size follows the camera; one with wrong
//   content darkened the whole scene for some frames.
// - DLSS runs in it. Later chunks read its picture, and its own record reads what the chunks before it noted.
// - A shader not translated yet may write a storage buffer: see scan_writes.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "nvn_tex.h"
#include "platform/platform.h"
#include "tex.h"
#include "vk_exec_int.h"
#include "vk_color_grade.h"
#include "vk_dlaa.h"
#include "vk_hwrt.h"
#include "vk_msaa.h"
#include "vk_pass.h"
#include "vk_passes.h"
#include "vk_prof.h"

enum { MAX_CHUNKS = 64, MAX_THREADS = 16, MAX_PLANNED = 64 };
enum { HOLD_TEX, HOLD_DLSS, HOLD_WRITES, HOLD_COLOR, HOLDS };

// How far the scan was in the submission and in its lists.
typedef struct {
    uint32_t op, upd, cond, planned, write;
    uint32_t stale;                      // ops so far that may have written uniforms (vk_usnap_drop_at)
} Place;

typedef struct {
    OpCursor from;
    Place at;                            // its first op; the next chunk's is its end
    VkExec st;                           // the queue's state there
    int draws;                           // and dispatches
    VkCommandBuffer cb;                  // recorded and ended
    VkDeferred callbacks;
    VkExec *by;                          // the context that recorded it
    uint64_t start, ns;                  // when it began, after S.t0, and how long it took
    int32_t done;
} Chunk;

typedef struct {
    VkExec ex;
    VkCommandPool pool;
    struct { VkCommandBuffer cb; uint64_t fence; } *cbs;   // free again once the GPU is past fence
    int ncbs;
    int64_t traffic[VK_MCLS_N][VK_MUSE_N];
    PlatThread *thread;
} Recorder;

static struct {
    int workers, chunks, least, check, dense, skew_us;
} set = {.workers = -1};

static struct {
    VkExec ex;                           // the state the scan has reached
    Place now;
    Chunk *chunk;                        // set.chunks and one more, where the last one ends; they never move
    int n;
    int share, draws, open;              // draws a chunk gets; those of the last one; it may be inside a pass
    int makes;                           // a target set needs an image, and nothing was drawn into it yet
    int alias, used;                     // the colour grade's stand-in may be in use (vk_exec_alias_due); an op so far drew, cleared or copied
    // The lists. Threads read what stands in front of a chunk while the scan adds to them, so they are made large enough
    // for the submission before it starts (count).
    VkExecUpd *upd;
    uint8_t *cond;
    uint32_t *write;                     // the numbers of draws and dispatches whose shaders write storage buffers
    uint32_t upd_room, cond_room, write_room;
    VkExecJob planned[MAX_PLANNED];
    struct { uint64_t addr, size; uint32_t at; } *stale;   // for the snapshot, once it is there (publish)
    uint32_t nstale, stale_told, stale_room;
    uint64_t holds;                      // bit i: the chunks after i wait for it
    int published, submitted;
    uint64_t t0;
} S;

static Recorder *recorders;              // [0] is the submitting thread's, for a replay without other threads
static int threads;

static struct {
    PlatMutex m;
    PlatCond go, done;                   // there is more to take, or a new submission; a chunk is done
    uint32_t serial;                     // of the submission, never 0
    uint64_t take;                       // serial << 32 | all are placed << 31 | chunks that can be taken << 16 | the next
    const uint64_t *handles;
    int n, priority;
    uint64_t fence;
    int32_t prep_next, prep_left;
    uint32_t turn;                       // planned records done
} W = {.m = PLAT_MUTEX_INIT};

static _Thread_local int mine = -1;      // the chunk this thread records

// For the lines of chunks_summary, since the last one.
static struct {
    uint64_t submissions, chunks, held[HOLDS];
    uint64_t before_ns, scan_ns, first_begun_ns, first_ns, last_ns, record_ns, longest_ns, mirror_ns, usnap_ns, ready_ns;
    uint64_t settles, settle_ns;         // atomic
} T;
static uint64_t wrong_op, unrun;         // atomic: planned records that met another op, or none

#define LOAD(x) __atomic_load_n(&(x), __ATOMIC_ACQUIRE)
#define STORE(x, v) __atomic_store_n(&(x), v, __ATOMIC_RELEASE)

void gfx_replay_job_stats(uint64_t out[2]) { out[0] = LOAD(wrong_op), out[1] = LOAD(unrun); }

int vk_exec_replay_workers(void) { return set.workers; }

void chunks_contexts(void (*fn)(VkExec *ex)) {
    for (int i = 0; recorders && i <= threads; i++) fn(&recorders[i].ex);
}

static void *room(void *list, uint32_t *have, uint32_t want, size_t each) {
    if (*have >= want) return list;
    while (*have < want) *have = *have ? *have * 2 : 64;
    if (!(list = realloc(list, *have * each))) rt_fatal("vk: out of memory (replay)");
    return list;
}

static void state_to(VkExec *to, const VkExec *from) {
    memcpy((char *)to + VK_EXEC_STATE_BEGIN, (const char *)from + VK_EXEC_STATE_BEGIN, VK_EXEC_STATE_END - VK_EXEC_STATE_BEGIN);
    vk_exec_dirty_all(to);   // no memo of the last draw's state holds any more
}

// ---- taking chunks

// What every chunk needs, each apart from the other and from the scan: threads do it first, beside the scan.
static void prepare(void) {
    for (int job; (job = __atomic_fetch_add(&W.prep_next, 1, __ATOMIC_ACQ_REL)) < 2;) {
        uint64_t t = kern_now_ns(), end;
        if (job == 0) {
            vk_mem_mirror_begin();
            T.mirror_ns += (end = kern_now_ns()) - t;
        } else {
            vk_usnap_begin(W.handles, W.n, W.fence);
            T.usnap_ns += (end = kern_now_ns()) - t;
        }
        if (LOAD(W.prep_left) == 1) T.ready_ns += end - S.t0;
        __atomic_sub_fetch(&W.prep_left, 1, __ATOMIC_RELEASE);
    }
}

// Lets the threads take the chunks that are placed and not behind a hold. all: the scan is over, the last one is whole too.
static void publish(int all) {
    int can = all ? S.n : S.n - 1, held = 0;
    for (uint64_t m = S.holds; m && !held; m &= m - 1) {
        int i = __builtin_ctzll(m);
        if (i + 1 >= can) break;
        if (!LOAD(S.chunk[i].done)) can = i + 1, held = 1;
    }
    int last = all && !held;   // the threads sleep until the next submission after this word
    if ((can == S.published && !last) || LOAD(W.prep_left)) return;
    for (; S.stale_told < S.nstale; S.stale_told++)
        vk_usnap_drop_at(S.stale[S.stale_told].addr, S.stale[S.stale_told].size, S.stale[S.stale_told].at);
    S.published = can;
    plat_mutex_lock(&W.m);
    uint64_t is = LOAD(W.take), to;
    do to = (is & ~0xffff0000ull) | (uint64_t)last << 31 | (uint64_t)can << 16;
    while (!__atomic_compare_exchange_n(&W.take, &is, to, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE));
    plat_cond_broadcast(&W.go);
    plat_mutex_unlock(&W.m);
}

enum { TAKE_LATER = -1, TAKE_NONE = -2 };   // none yet; none left of this submission

static int take(uint32_t serial) {
    uint64_t w = LOAD(W.take);
    do {
        if (w >> 32 != serial) return TAKE_NONE;
        if ((w & 0xffff) >= (w >> 16 & 0x7fff)) return w >> 31 & 1 ? TAKE_NONE : TAKE_LATER;
    } while (!__atomic_compare_exchange_n(&W.take, &w, w + 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE));
    return (int)(w & 0xffff);
}

static void wait_done(int from, int to) {   // chunks [from, to)
    plat_mutex_lock(&W.m);
    for (int i = from; i < to; i++)
        while (!LOAD(S.chunk[i].done)) plat_cond_wait(&W.done, &W.m);
    plat_mutex_unlock(&W.m);
}

int vk_exec_chunk_behind(void) {
    int i = 0;
    while (i < mine && LOAD(S.chunk[i].done)) i++;
    return i < mine;
}

// Never a circle: the chunks before this one were all taken before it, and wait at most for chunks before them.
void vk_exec_chunk_settle(void) {
    if (mine <= 0) return;
    uint64_t t = kern_now_ns();
    wait_done(0, mine);
    __atomic_add_fetch(&T.settles, 1, __ATOMIC_RELAXED);
    __atomic_add_fetch(&T.settle_ns, kern_now_ns() - t, __ATOMIC_RELAXED);
}

// ---- recording a chunk

static VkCommandBuffer command_buffer(Recorder *r) {
    VkCtx *vk = vk_ctx();
    if (!r->pool) {
        VkCommandPoolCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = vk->gfx_family,
                                      .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT};
        if (vkCreateCommandPool(vk->device, &ci, NULL, &r->pool) != VK_SUCCESS) rt_fatal("vk: no command pool for the replay");
    }
    uint64_t gpu = vk_sync_fence_done();
    int i = 0;
    while (i < r->ncbs && r->cbs[i].fence > gpu) i++;
    if (i == r->ncbs) {
        VkCommandBufferAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = r->pool,
                                          .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
        if (!(r->cbs = realloc(r->cbs, sizeof *r->cbs * (size_t)(i + 1))) ||
            vkAllocateCommandBuffers(vk->device, &ai, &r->cbs[i].cb) != VK_SUCCESS)
            rt_fatal("vk: no command buffer for the replay");
        r->ncbs++;
    }
    r->cbs[i].fence = W.fence;
    vkBeginCommandBuffer(r->cbs[i].cb, &(VkCommandBufferBeginInfo){.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                                                   .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT});
    return r->cbs[i].cb;
}

static void turn_wait(uint32_t turn) {
    while (LOAD(W.turn) != turn) plat_yield();
}

// Records of one hook share its pipelines and state, so they are recorded in the scan's order. The chunk of an earlier one
// is taken already. DLSS's also needs all the chunks before its own: it reads the camera, the jitter and the moving objects
// their draws noted. So does the end of the colour grade's stand-in, which their draws may still use.
void chunks_run_planned(VkExec *ex, const op_hdr *next) {
    uint32_t turn = ex->job_i++;
    VkExecJob j = ex->jobs[turn];
    const VkFxHook *hook = &vk_fx_hooks[j.hook];
    if (j.op != next && __atomic_fetch_add(&wrong_op, 1, __ATOMIC_RELAXED) < 8)
        rt_log("vk: the record planned for op %u (kind %d) meets %s at %p, not the op at %p", j.pos, j.kind, nvn_op_name(next->op),
               (const void *)next, j.op);
    int reset = j.kind == VK_JOB_COLOR_ALIAS_RESET;   // it has no targets
    if (reset || j.kind == VK_JOB_DLSS) wait_done(0, j.chunk);
    turn_wait(turn);
    vk_exec_pass_end(ex);
    if (reset || !hook->revive || vk_fx_revive(&j)) hook->exec(ex, &j);   // its targets as they are by now, if the hook wants that
    STORE(W.turn, turn + 1);
    exec_bound_lost(ex);
}

static void record(Recorder *r, int k) {
    // A test for recordings that depend on which thread is first: half of the chunks start late, so the one after each is
    // recorded before it in every submission instead of once in a while.
    if (set.skew_us > 0 && threads && !(k & 1)) plat_sleep_ns((uint64_t)set.skew_us * 1000);
    uint64_t t = kern_now_ns();
    Chunk *c = &S.chunk[k];
    const Place *end = &c[1].at;
    VkExec *ex = &r->ex;
    c->start = t - S.t0;
    mine = k;
    exec_begin(ex, command_buffer(r), W.fence);
    vk_completion_defer(&c->callbacks);
    vk_mem_count_local(r->traffic);
    int stamps = vk_sync_ts_open(ex->cb);

    state_to(ex, &c->st);
    ex->rt_resolved = 0, ex->tex_serial++, ex->fs_tex_serial++;
    exec_bound_lost(ex);
    ex->chunked = 1;
    ex->pos = c->at.op, ex->drop_n = c->at.stale;
    ex->upd = S.upd, ex->upd_n = c->at.upd;
    ex->cond = S.cond, ex->cond_i = c->at.cond;
    ex->wpos = S.write, ex->wpos_i = c->at.write, ex->wpos_end = end->write;
    ex->jobs = S.planned, ex->job_i = c->at.planned, ex->njobs = end->planned;
    OpCursor from = c->from;
    exec_ops(ex, &from, end->op);
    vk_exec_draw_flush(ex);
    // A record left over still gets its turn, or every later one would wait for ever.
    if (ex->job_i < ex->njobs && __atomic_fetch_add(&unrun, ex->njobs - ex->job_i, __ATOMIC_RELAXED) < 8)
        rt_log("vk: chunk %d did not meet the ops of planned records %u to %u", k, ex->job_i, ex->njobs - 1);
    for (; ex->job_i < ex->njobs; ex->job_i++) {
        turn_wait(ex->job_i);
        STORE(W.turn, ex->job_i + 1);
    }
    vk_exec_barrier(ex);
    vk_exec_oq_flush(ex);
    ex->chunked = 0, ex->njobs = ex->job_i = 0;

    vk_sync_ts_close(ex->cb, stamps, W.fence);
    vk_completion_defer(NULL);
    vk_mem_count_local(NULL);
    vk_mem_count_flush(r->traffic);
    exec_here(NULL);
    mine = -1;
    vkEndCommandBuffer(ex->cb);
    c->cb = ex->cb, c->by = ex, c->ns = kern_now_ns() - t;
    plat_mutex_lock(&W.m);
    STORE(c->done, 1);
    plat_cond_broadcast(&W.done);
    plat_mutex_unlock(&W.m);
}

static void recorder_main(void *arg) {
    plat_thread_priority(W.priority);
    for (uint32_t serial = 0;;) {
        plat_mutex_lock(&W.m);
        while (W.serial == serial) plat_cond_wait(&W.go, &W.m);
        serial = W.serial;
        plat_mutex_unlock(&W.m);
        prepare();
        for (int k; (k = take(serial)) != TAKE_NONE;) {
            if (k >= 0) {
                record(arg, k);
                continue;
            }
            plat_mutex_lock(&W.m);
            // Under the lock, which publish holds as it changes the word: nothing new is missed.
            uint64_t w = LOAD(W.take);
            if (w >> 32 == serial && !(w >> 31 & 1) && (w & 0xffff) >= (w >> 16 & 0x7fff)) plat_cond_wait(&W.go, &W.m);
            plat_mutex_unlock(&W.m);
        }
    }
}

static void recorders_start(void) {
    if (recorders) return;
    threads = set.workers < 2 ? 0 : set.workers < MAX_THREADS ? set.workers : MAX_THREADS;
    if (!(recorders = calloc((size_t)threads + 1, sizeof *recorders)) ||
        !(S.chunk = calloc((size_t)set.chunks + 1, sizeof *S.chunk)))
        rt_fatal("vk: out of memory (replay)");
    W.priority = plat_thread_priority_get();
    for (int i = 0; i <= threads; i++) exec_reset(&recorders[i].ex);
    for (int i = 1; i <= threads; i++)
        if (!(recorders[i].thread = plat_thread_new(recorder_main, &recorders[i], "vk replay"))) rt_fatal("vk: no replay thread");
}

// Hands the chunks that are done to the queue, in order. all: every one, waiting for them.
static void submit(int all) {
    while (S.submitted < S.n) {
        Chunk *c = &S.chunk[S.submitted];
        if (all) publish(1);   // the one just handed over may have been a hold
        if (!LOAD(c->done)) {
            if (!all) return;
            int k = threads ? TAKE_NONE : take(W.serial);
            if (k >= 0) {
                record(&recorders[0], k);
                continue;
            }
            wait_done(S.submitted, S.submitted + 1);
        }
        vk_completion_flush(&c->callbacks);
        vk_sync_part(c->cb);
        exec_parts++;
        uint64_t at = kern_now_ns() - S.t0;
        if (!S.submitted) T.first_begun_ns += c->start, T.first_ns += at;
        if (++S.submitted == S.n && all) T.last_ns += at;
        T.record_ns += c->ns;
        if (c->ns > T.longest_ns) T.longest_ns = c->ns;
    }
}

// ---- the scan

// The chunk starts at the op the cursor stands before.
static void place(const OpCursor *from) {
    S.now.op = S.ex.pos;
    if (S.n) S.chunk[S.n - 1].draws = S.draws;
    S.draws = 0;
    Chunk *c = &S.chunk[S.n];
    c->at = S.now;                       // where the one before it ends, which can be taken from here on
    if (!from) return;                   // the end of the submission
    c->from = *from;
    c->done = 0, c->cb = VK_NULL_HANDLE, c->by = NULL;
    state_to(&c->st, &S.ex);
    if (++S.n == 2) S.share *= 4;        // the first chunk was a quarter
    if (S.n > 1) publish(0);
    submit(0);
}

static void hold(int why) {   // the chunks after the last one wait for it
    uint64_t bit = 1ull << (S.n - 1);
    if (S.holds & bit) return;
    S.holds |= bit;
    T.held[why]++;
}

// The first draw or clear into a target makes its image where it has none (used). That can be in a later chunk than the op
// that set the target, and a hold of that op's chunk would let two chunks behind it both come to make it.
static void targets(VkExec *s, int used) {
    if (!s->rt_resolved) S.makes = passes_resolve(s, 1);
    if (!used || !S.makes) return;
    S.makes = 0;
    hold(HOLD_TEX);
}

static void stale(uint64_t addr, uint64_t size) {   // the op the scan is at makes the GPU write there
    S.stale = room(S.stale, &S.stale_room, S.nstale + 1, sizeof *S.stale);
    S.stale[S.nstale].addr = addr, S.stale[S.nstale].size = size, S.stale[S.nstale++].at = S.now.stale;
}

// A draw or dispatch whose shaders write storage buffers makes the snapshot's copies of what they cover stale from its own
// op on, as in one stream (vk_exec_draw.c). Without this a chunk recorded ahead of such a write in an earlier one bound
// the copy made at the submit, and grass near the camera came out dark on an RX 7800 XT in some runs. The scan makes no
// shader: it takes those some context has translated (vk_exec_draw_writes). With one that none has, the op counts all the
// same, the chunk that records it says what it writes, and the chunks after it wait for that.
static void scan_writes(VkExec *s, int dispatch) {
    uint64_t range[16][2];
    s->chunked = 1, s->upd = S.upd, s->upd_n = S.now.upd;   // uniforms are read as they are at this op
    int n = vk_exec_draw_writes(s, dispatch, range, 16);
    s->chunked = 0;
    if (!n) return;
    S.write[S.now.write++] = s->pos;
    S.now.stale++;
    if (n < 0) hold(HOLD_WRITES);
    for (int i = 0; i < n; i++) stale(range[i][0], range[i][1]);
}

static void plan(const VkExec *s, VkExecJob *j, int hook, const op_hdr *before) {
    static int said;
    if (S.now.planned == MAX_PLANNED) {
        if (!said++) rt_log("vk: a submission plans more than %d records of effects: the others are left out", MAX_PLANNED);
    } else {
        j->op = before, j->pos = s->pos - 1, j->hook = (uint8_t)hook, j->chunk = S.n - 1;
        S.planned[S.now.planned++] = *j;
    }
    if (j->kind == VK_JOB_DLSS) hold(HOLD_DLSS);
    if (j->kind == VK_JOB_COLOR_ALIAS_RESET) hold(HOLD_COLOR);
}

// From the game's tonemap draw to the next G-buffer the scene is in the colour grade's stand-in, and one flag for all
// threads says so (vk_color_grade.c). A chunk recorded out of turn would find it in the wrong state: the tonemap's
// target, or the picture the HUD is drawn over, would be another image. So the chunks after the tonemap's wait for it,
// and those after the one with the G-buffer wait until the flag is off.
void vk_exec_alias_scanned(const VkExec *s) {
    if (s != &S.ex) return;
    S.alias = 1;
    hold(HOLD_COLOR);
}

int vk_exec_alias_due(const VkExec *ex) {
    if (ex != &S.ex) return vk_color_alias_active();
    if (!S.alias) return 0;
    S.alias = 0;
    if (S.used) return 1;
    vk_color_alias_begin_frame();   // nothing comes before, so no thread has a chunk yet: no record needed
    return 0;
}

// What vk_fx_pass_begin (pass 1) and vk_fx_flush (0) ask in one stream. Here every draw and clear is taken for the first of
// a pass: a plan looks at the targets only and moves on where the scene does, so asking again changes nothing.
static void scan_effects(const VkExec *s, int pass, const op_hdr *before) {
    for (int i = 0; i < vk_fx_nhooks; i++) {
        const VkFxHook *hook = &vk_fx_hooks[i];
        VkExecJob j;
        if (hook->plan && (pass || hook->at_flush) && hook->plan(s, pass, &j)) plan(s, &j, i, before);
    }
}

static int draws_nothing(uint32_t op, const void *payload) {   // vk_exec_draw.c leaves it out before its pass
    if (op == OP_DRAW) return ((const p_draw *)payload)->count <= 0;
    if (op == OP_DRAW_IDX) {
        const p_draw_idx *p = payload;
        return p->count <= 0 || p->itype < 0 || p->itype > 2;
    }
    int type = ((const p_draw_idx_ind *)payload)->itype;
    return type != NVN_INDEX_TYPE_UNSIGNED_SHORT && type != NVN_INDEX_TYPE_UNSIGNED_INT;
}

static void scan_draw(VkExec *s, const op_hdr *h) {
    if (s->render_disabled || draws_nothing(h->op, nvn_op_payload(h))) return;
    if (s->pass_noatt) s->rt_resolved = 0;   // a pass without targets is as large as its draws need
    targets(s, 1);
    scan_effects(s, 1, h);
    VkExecJob j;
    if (vk_dlaa_fg_on && vk_dlaa_hud_plan(s, &j)) plan(s, &j, VK_FX_HOOK_DLSS, h);   // the picture without the HUD
    vk_fx_scan_draw(s, vk_exec_draw_scan_fs(s));
}

static void scan_op(VkExec *s, const op_hdr *h) {
    const void *payload = nvn_op_payload(h);
    uint32_t op = h->op, kind = op_kinds[op];
    s->pos++;
    if (kind & OPK_WRITES) S.now.stale++;
    if (kind & OPK_DISPATCH || (kind & OPK_DRAW && !s->render_disabled)) scan_writes(s, kind & OPK_DISPATCH);
    if (kind & OPK_FLUSH) scan_effects(s, 0, h);

    if (kind & OPK_BIND) {
        vk_exec_bind(s, op, payload);
    } else if (kind & OPK_DRAW) {
        scan_draw(s, h);
    } else if (op == OP_UPDATE_UB) {
        const p_update_ub *p = payload;
        VkMemSpan span;
        if (p->size && vk_mem_resolve(p->dst, p->size, &span)) {
            S.upd[S.now.upd++] = (VkExecUpd){p->dst, p->dst + p->size, p->data};
            stale(p->dst, p->size);
        }
    } else if (op == OP_SET_RT) {
        if (passes_set(s, payload)) {
            S.open = 0;
            targets(s, 0);   // now, not at the first draw: a clear, or a chunk that starts before it, wants them live
            publish(0);
        }
    } else if (op == OP_CLEAR_COLOR || op == OP_CLEAR_DS) {
        if (!s->render_disabled) {
            S.open = 1;
            targets(s, 1);
            scan_effects(s, 1, h);
        }
    } else if (kind & OPK_XFER) {
        uint64_t addr, size;
        if (kind & OPK_WRITES && (size = vk_exec_xfer_written(s, op, payload, &addr))) stale(addr, size);
        if (kind & OPK_COPY && vk_exec_xfer_revive(op, payload, s->pos)) hold(HOLD_TEX);
        int renders = vk_exec_xfer_scan(s, op, payload);
        if (op == OP_RENDER_COND) S.cond[S.now.cond++] = (uint8_t)renders;
    } else {
        exec_state_op(s, op, payload);   // an op nobody knows stops the chunk that meets it
    }
    if (kind & (OPK_DRAW | OPK_DISPATCH)) S.draws++, S.open = (kind & OPK_DRAW) != 0;
    if (kind & OPK_ENDS) S.open = 0;
    if (kind & (OPK_DRAW | OPK_DISPATCH | OPK_XFER) || S.open) S.used = 1;
}

static void scan(OpCursor c) {
    for (;;) {
        OpCursor here;
        int due = S.draws >= S.share && S.n < set.chunks;
        if (due) here = c;
        const op_hdr *h = ops_next(&c);
        if (!h) return;
        if (due) {
            int between = !S.open || op_kinds[h->op] & OPK_ENDS ||
                          (h->op == OP_SET_RT && memcmp(&S.ex.rt, nvn_op_payload(h), sizeof S.ex.rt));
            if (between || 2 * S.draws >= 3 * S.share) place(&here);
        }
        scan_op(&S.ex, h);
    }
}

// ---- a submission

static void settings(void) {
    set.workers = cfg_int("TOTK_REPLAY_WORKERS");
    if (set.workers < 0) set.workers = 0;
    set.chunks = cfg_int("TOTK_REPLAY_CHUNKS");
    if (set.chunks <= 0) set.chunks = 2 * set.workers;   // a thread done early takes another
    if (set.chunks > MAX_CHUNKS) set.chunks = MAX_CHUNKS;
    set.least = cfg_int("TOTK_REPLAY_CHUNK_DRAWS");
    set.check = cfg_bool("TOTK_REPLAY_STATE_CHECK");
    set.dense = rt_knob("SKIP_DENSE_UB_CHUNKS", "1");
    set.skew_us = cfg_int("TOTK_REPLAY_SKEW_US");
    if (!set.workers) return;
    rt_log("vk: replay in up to %d chunks per submission of at least %d draws each, %d recording thread%s%s%s", set.chunks,
           set.least, set.workers, set.workers > 1 ? "s" : "", set.check ? ", state checked" : "",
           set.dense == 2 ? ", dense updates keep one stream in the B blocks"
           : set.dense    ? ", dense updates keep one stream"
                          : ", dense updates keep chunks");
    if (set.skew_us > 0) rt_log("vk: TOTK_REPLAY_SKEW_US: every other chunk starts %d us late", set.skew_us);
}

// The share of draws of a chunk; 0: the submission stays in one stream. Hardware ray tracing's capture, MSAA, the GPU
// profiler and a frame dump keep things from pass to pass, which chunks would tear apart.
static int share_of(const uint64_t *handles, int n) {
    if (set.workers < 0) settings();
    if (!set.workers || set.chunks < 2 || vk_dump_armed || vk_hwrt_xfb_enabled() || vk_msaa_wanted() || vk_prof_active()) return 0;
    uint32_t draws = 0, updates = 0, conditions = 0;
    OpCursor c = ops_of(handles, n);
    for (const op_hdr *h; (h = ops_next(&c));) {
        draws += (op_kinds[h->op] & (OPK_DRAW | OPK_DISPATCH)) != 0;
        updates += h->op == OP_UPDATE_UB, conditions += h->op == OP_RENDER_COND;
    }
    if (!draws || draws < 2 * (uint32_t)set.least) return 0;
    // In chunks a uniform update inside a pass ends the pass; one stream keeps it for the end (vk_ubupdate.c).
    // With many updates that is worth more than the threads.
    if (RT_KNOB_ON(set.dense) && draws < 10 * updates) return 0;
    S.upd = room(S.upd, &S.upd_room, updates, sizeof *S.upd);
    S.cond = room(S.cond, &S.cond_room, conditions, sizeof *S.cond);
    S.write = room(S.write, &S.write_room, draws, sizeof *S.write);
    uint32_t quarters = 4 * (uint32_t)set.chunks - 3;   // of a share: the first chunk has one
    int share = (int)((4 * draws + quarters - 1) / quarters);
    return share > set.least ? share : set.least;
}

// TOTK_REPLAY_STATE_CHECK: the queue's state after the last chunk is the scan's, but for what each works out on its own.
static void check_state(const VkExec *chunk, const VkExec *scanned) {
    static VkExec a, b;
    static int said;
    VkExec *both[2] = {&a, &b};
    state_to(&a, chunk), state_to(&b, scanned);
    for (int i = 0; i < 2; i++) {
        VkExec *e = both[i];
#define FORGET(field) memset(&e->field, 0, sizeof e->field)
        // The targets' images and what follows from them (target_pass),
        FORGET(rt_resolved), FORGET(color), FORGET(depth), FORGET(pass_w), FORGET(pass_h), FORGET(pass_layers), FORGET(pass_scale);
        FORGET(pass_noatt), FORGET(pass_color), FORGET(pass_depth), FORGET(pass_stencil), FORGET(pass_ncolor), FORGET(pass_samples);
        FORGET(pipe.color_fmt), FORGET(pipe.depth_fmt), FORGET(pipe.samples);
        FORGET(ans_ok), FORGET(ans_attr), FORGET(ans_frag);   // and what looking up a shader leaves.
#undef FORGET
    }
    const char *x = (const char *)&a, *y = (const char *)&b;
    size_t at = VK_EXEC_STATE_BEGIN;
    while (at < VK_EXEC_STATE_END && x[at] == y[at]) at++;
    if (at < VK_EXEC_STATE_END && said++ < 16)
        rt_log("vk: chunked replay: the state after the last chunk is not the scan's at byte %d of VkExec", (int)at);
}

int chunks_record(VkExec *ex, const uint64_t *handles, int n, uint64_t since) {
    int share = share_of(handles, n);
    if (!share) return 0;
    recorders_start();
    vk_sync_parts_untracked();   // what a chunk writes is noted by threads that do not know the part
    vk_exec_oq_flush(ex);        // samples counted in one stream come before the chunks'
    S.t0 = kern_now_ns();
    T.before_ns += S.t0 - since;
    state_to(&S.ex, ex);
    S.ex.fence = ex->fence, S.ex.rt_resolved = 0, S.ex.pos = 0;
    S.now = (Place){0};
    S.share = (share + 3) / 4, S.draws = S.open = S.makes = S.used = 0;
    S.alias = vk_color_alias_active();   // the last submission is recorded, and no chunk of this one is
    S.n = S.published = S.submitted = 0;
    S.nstale = S.stale_told = 0, S.holds = 0;

    plat_mutex_lock(&W.m);
    W.handles = handles, W.n = n, W.fence = ex->fence;
    W.turn = 0;
    STORE(W.prep_left, 2);       // before a job is to be had: a thread late from the last submission may take it at once
    STORE(W.prep_next, 0);
    if (!++W.serial) W.serial = 1;
    STORE(W.take, (uint64_t)W.serial << 32);
    plat_cond_broadcast(&W.go);
    plat_mutex_unlock(&W.m);
    if (!threads) prepare();

    OpCursor c = ops_of(handles, n);
    place(&c);
    scan(c);
    place(NULL);
    T.scan_ns += kern_now_ns() - S.t0;
    prepare();   // when no thread woke up in time
    while (LOAD(W.prep_left)) plat_yield();
    submit(1);
    T.submissions++, T.chunks += (uint64_t)S.n;

    exec_here(ex);
    for (int i = 0; i <= threads; i++) exec_counted(&recorders[i].ex);
    if (set.check) check_state(S.chunk[S.n - 1].by, &S.ex);
    state_to(ex, &S.ex);
    ex->rt_resolved = 0;         // the scan looked up no images
    vk_exec_draw_new_cb(ex);     // its last draw had other bindings
    return 1;
}

void chunks_summary(uint64_t submissions) {
    if (!T.submissions) return;
    double n = (double)T.submissions, ms = 1e6 * n;
    rt_log("perf: chunked replay: %llu of %llu submissions, %.2f chunks each; per submission %.3f ms before the scan, "
           "scan %.3f ms, first chunk begun at %.3f ms and submitted at %.3f ms, last at %.3f ms, recording %.3f ms in all, "
           "longest chunk %.3f ms; beside the scan: mirrors %.3f ms, uniform snapshot %.3f ms, both done at %.3f ms",
           (unsigned long long)T.submissions, (unsigned long long)submissions, (double)T.chunks / n, (double)T.before_ns / ms,
           (double)T.scan_ns / ms, (double)T.first_begun_ns / ms, (double)T.first_ns / ms, (double)T.last_ns / ms,
           (double)T.record_ns / ms, (double)T.longest_ns / 1e6, (double)T.mirror_ns / ms, (double)T.usnap_ns / ms,
           (double)T.ready_ns / ms);
    rt_log("perf: chunked replay: chunks held per submission: %.2f for a new texture, %.2f for DLSS, %.2f for unknown "
           "storage writes, %.2f for the colour grade", (double)T.held[HOLD_TEX] / n, (double)T.held[HOLD_DLSS] / n,
           (double)T.held[HOLD_WRITES] / n, (double)T.held[HOLD_COLOR] / n);
    rt_log("perf: chunked replay: %llu chunks waited for the chunks before them to make a texture (%.3f ms in all)",
           (unsigned long long)LOAD(T.settles), (double)LOAD(T.settle_ns) / 1e6);
    char line[1024];
    size_t at = 0;
    line[0] = 0;
    for (int i = 0; i < S.n && at < sizeof line; i++)
        at += (size_t)snprintf(line + at, sizeof line - at, " %d:%.2f@%.2f%s", S.chunk[i].draws, (double)S.chunk[i].ns / 1e6,
                               (double)S.chunk[i].start / 1e6, S.holds >> i & 1 ? "h" : "");
    rt_log("perf: chunked replay: the last submission's chunks (draws:ms@begun, h held)%s", line);
    memset(&T, 0, sizeof T);
}
