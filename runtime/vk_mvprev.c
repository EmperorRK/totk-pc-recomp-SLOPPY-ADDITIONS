// Where last frame's uniform blocks of an object are, for the motion of what moves by itself (vk_exec_draw.c, "mvobj"):
// the upscalers, frame generation and the motion blur read it.
//
// A vertex shader of the scene reads an object's place from bank c7 (a 3x4 matrix at the start of a block of 256 bytes) and its bones
// from c5 (3x4 matrices in a row), both of this frame only. The game writes each such block in turn into two copies, one
// right after the other: at addr in one frame and in the next at addr + step or addr - step, step being the size rounded up
// to 256. Measured on every kind of draw; a block nobody writes again stays where it is. So, from the blocks that last
// frame's scene bound:
//   the same address was bound     self: the block did not change, or its bytes would be elsewhere
//   one neighbour was              side: that is it
//   both were                      nearer: copies of two objects side by side; the one more like this frame's
//   none                           a new object, without a motion of its own
// The bytes come from last frame's copy of the uniform blocks (vk_usnap_prev).
//
// For this every block the scene binds has to be noted, not only those of the draws that are asked about: with those
// alone, a neighbour object's copy passes for the object's own (a sixth of the "nearer" ones became "side"). Banks nobody
// asks about are left out (vk_mvprev_want).
//
// Calls that note draws or ask come one at a time (vk_exec_draw.c locks when a replay has several threads); the frame's
// end comes when no thread replays.
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "vk.h"
#include "vk_dlaa.h"
#include "vk_exec.h"
#include "vk_mblur.h"

enum { BONES = 5 - 3, PLACE = 7 - 3, WORLD = 14 - 3, BANKS = 14 };   // as NVN numbers them: bank c3 is 0
enum { PLACES = 1 << 15, FULL = PLACES / 4 * 3 };                    // a town binds some 10,000 blocks; those past FULL are not noted
enum { HEAD = 128, SUMMARY_EVERY = 600 };

typedef struct { uint64_t addr; uint32_t frame; uint16_t bank, head; } Bound;   // free unless of its table's frame; head: bytes kept of its start
typedef struct { Bound *at; uint8_t (*heads)[HEAD]; uint32_t frame, n; } Table;

static struct {
    int asked, able, on;
    Table now, before;
    uint32_t frame, banks;          // banks: which are noted, a bit each
    uint64_t latest[BANKS];         // the block the last draw bound: the next draws often keep it
    int by_address, timed;          // TOTK_MVOBJ_ADDR_SLOT, TOTK_MVOBJ_TIMES
    uint64_t ns_draws, ns_presents;
} P = {.banks = 1 << BONES | 1 << PLACE | 1 << WORLD};

static struct Seen { uint64_t blocks, how[MVPREV_NEARER + 1], compared, intact, still, little, far; } seen[BANKS];   // TOTK_MVPREV_CHECK
static uint32_t summary_in = SUMMARY_EVERY;

int vk_mv_addr_slot(void) {
    static int on = -1;
    if (on < 0) on = rt_knob("MVOBJ_ADDR_SLOT", "1") != 0;
    return on;
}

int vk_mvprev_on(void) { return P.on; }
int vk_mvprev_checking(void) { return P.on && P.now.heads; }
int vk_mvprev_kept(int bank) { return P.on && bank >= 0 && bank < BANKS && P.banks >> bank & 1; }
void vk_mvprev_want(uint32_t banks) { P.banks |= banks & ((1u << BANKS) - 1); }

static uint64_t step_of(uint64_t size) { return (size + 255) & ~255ull; }
uint64_t vk_mvprev_step(int stage, int bank, uint64_t size) {
    return stage == 0 && vk_mvprev_checking() && vk_mvprev_kept(bank) ? step_of(size) : 0;
}

// The block's place in the table, or the free one where it belongs. There always is one: FULL.
static Bound *place_of(const Table *t, uint64_t addr, int bank) {
    uint32_t i = P.by_address ? vk_mv_slot(addr) : (uint32_t)((addr ^ (uint64_t)bank << 56) * 0x9E3779B97F4A7C15ull >> 40);
    for (;; i++) {
        Bound *b = &t->at[i & (PLACES - 1)];
        if (b->frame != t->frame || (b->addr == addr && b->bank == bank)) return b;
    }
}
static int bound(const Table *t, uint64_t addr, int bank) { return place_of(t, addr, bank)->frame == t->frame; }

static int alike(const uint32_t *a, const uint32_t *b) {
    int n = 0;
    for (int i = 0; i < 16; i++) n += a[i] == b[i];
    return n;
}

int vk_mvprev_find(int bank, uint64_t addr, uint64_t size, uint64_t *prev, int *how) {
    *how = MVPREV_NONE;
    if (!P.on) return 0;
    if (bound(&P.before, addr, bank)) return *prev = addr, *how = MVPREV_SELF, 1;
    const uint64_t step = step_of(size);
    const int above = bound(&P.before, addr + step, bank), below = addr > step && bound(&P.before, addr - step, bank);
    if (!above && !below) return 0;
    uint64_t it = above ? addr + step : addr - step;
    if (above && below) {
        VkDescriptorBufferInfo unused;
        const uint8_t *a, *b, *mine = vk_usnap_bytes(addr, 64);
        if (!mine || !vk_usnap_prev(addr + step, 64, 1, &unused, &a) || !vk_usnap_prev(addr - step, 64, 1, &unused, &b)) return 0;
        if (alike((const uint32_t *)mine, (const uint32_t *)b) > alike((const uint32_t *)mine, (const uint32_t *)a)) it = addr - step;
    }
    return *prev = it, *how = above && below ? MVPREV_NEARER : MVPREV_SIDE, 1;
}

// ---- TOTK_MVPREV_CHECK=1: the game writes one copy a frame, so the other in its memory still is last frame's. The snapshot
// then takes a block's neighbours along (vk_mvprev_step), and the copy found has to begin as last frame's block did.
static float distance(const float *a, const float *b) {   // between the places in two matrices
    return sqrtf((a[3] - b[3]) * (a[3] - b[3]) + (a[7] - b[7]) * (a[7] - b[7]) + (a[11] - b[11]) * (a[11] - b[11]));
}

static void check(Bound *b, uint64_t size) {
    if (b->head) return;
    const uint32_t n = size < HEAD ? (uint32_t)size : HEAD;
    const uint8_t *mine = vk_usnap_bytes(b->addr, n);
    if (!mine) return;
    memcpy(P.now.heads[b - P.now.at], mine, n), b->head = (uint16_t)n;
    struct Seen *s = &seen[b->bank];
    uint64_t prev;
    int how;
    const int found = vk_mvprev_find(b->bank, b->addr, size, &prev, &how);
    s->blocks++, s->how[how]++;
    if (!found) return;
    const Bound *was = place_of(&P.before, prev, b->bank);
    const uint8_t *copy = vk_usnap_bytes(prev, n);
    if (!copy || was->head < n || n < 48) return;
    const float d = distance((const float *)mine, (const float *)copy);
    s->compared++, s->intact += !memcmp(copy, P.before.heads[was - P.before.at], n);
    s->still += d < 0.01f, s->little += d >= 0.01f && d < 1, s->far += !(d < 1);
}

static void summary(void) {
    if (P.timed) rt_log("mv_prev: %.3f ms a frame in the draws, %.3f ms at the present", (double)P.ns_draws / 1e6 / SUMMARY_EVERY, (double)P.ns_presents / 1e6 / SUMMARY_EVERY);
    P.ns_draws = P.ns_presents = 0;
    for (int i = 0; i < BANKS; i++) {
        const struct Seen *s = &seen[i];
        if (!s->blocks) continue;
        const double all = 100.0 / (double)s->blocks, some = 100.0 / (double)(s->compared ? s->compared : 1);
        rt_log("mv_prev: c%d: %llu blocks: self %.1f %%, side %.1f %%, nearer %.1f %%, none %.1f %%; intact %.1f %% of "
               "%llu; moved: still %.1f %%, under one unit %.1f %%, more %.1f %%",
               i + 3, (unsigned long long)s->blocks, (double)s->how[MVPREV_SELF] * all, (double)s->how[MVPREV_SIDE] * all,
               (double)s->how[MVPREV_NEARER] * all, (double)s->how[MVPREV_NONE] * all, (double)s->intact * some,
               (unsigned long long)s->compared, (double)s->still * some, (double)s->little * some, (double)s->far * some);
    }
    memset(seen, 0, sizeof seen);
}

// ---- what the scene binds
static void note(const VkExec *ex) {
    for (uint32_t left = P.banks; left; left &= left - 1) {
        const int bank = __builtin_ctz(left);
        const p_bind_buf *u = &ex->ubo[0][bank];
        if (!u->addr || !u->size || u->addr == P.latest[bank]) continue;
        P.latest[bank] = u->addr;
        Bound *b = place_of(&P.now, u->addr, bank);
        if (b->frame != P.now.frame) {
            if (P.now.n >= FULL) continue;
            *b = (Bound){u->addr, P.now.frame, (uint16_t)bank, 0}, P.now.n++;
        }
        if (P.now.heads) check(b, u->size);
    }
}

void vk_mvprev_draw(VkExec *ex) {
    if (!P.on || !ex->depth.image || ex->depth.width < DLAA_SCENE_MIN_W || ex->depth.format != VK_FORMAT_D32_SFLOAT) return;
    vk_usnap_scene();   // keeps this submission's copy of the blocks for the next frame
    const uint64_t t0 = P.timed ? kern_now_ns() : 0;   // the clock itself is 1 % of the render thread
    note(ex);
    if (P.timed) P.ns_draws += kern_now_ns() - t0;
}

// ---- the frame's end
static int able(void) {   // the settings, and memory for the tables, once somebody wants the motion
    if (P.asked) return P.able;
    P.asked = 1;
    if (!rt_knob("DLAA_OBJMV", "1")) return 0;
    P.by_address = vk_mv_addr_slot(), P.timed = rt_knob("MVOBJ_TIMES", "0");
    P.now.at = calloc(PLACES, sizeof(Bound)), P.before.at = calloc(PLACES, sizeof(Bound));
    if (rt_knob("MVPREV_CHECK", "0")) {
        P.now.heads = calloc(PLACES, HEAD), P.before.heads = calloc(PLACES, HEAD);
        if (!P.now.heads || !P.before.heads) free(P.now.heads), free(P.before.heads), P.now.heads = P.before.heads = NULL;
    }
    return P.able = P.now.at && P.before.at;
}

static void empty(Table *t) { t->frame = ++P.frame, t->n = 0; }   // what it holds is of another frame now

void vk_mvprev_frame(void) {
    // Asked at every present: without an upscaler, what wants the motion can be switched off while the game runs.
    const int on = vk_objmv_wanted() && able() && (vk_upscaler_on() || vk_fg_objects_on() || vk_mblur_objects_wanted());
    const uint64_t t0 = on && P.timed ? kern_now_ns() : 0;
    if (on) {
        const Table t = P.before;
        P.before = P.now, P.now = t;
        empty(&P.now), memset(P.latest, 0, sizeof P.latest);
    }
    if (on != P.on) {
        P.on = on;
        if (on) empty(&P.before);
        return;
    }
    if (!on) return;
    if (P.timed) P.ns_presents += kern_now_ns() - t0;
    if (!--summary_in) summary(), summary_in = SUMMARY_EVERY;
}
