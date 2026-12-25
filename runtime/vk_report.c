// Events, counter reports, conditions and late times: see vk_report.h.
#include "vk_report.h"

#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "nvn_api.h"
#include "vk.h"

// ---- written behind the fence
static uint64_t newest_time;      // of the reports written so far

// Reports carry the time in the ticks of the console's clock, 12 for each 625 ns, as nvn_device.c converts them back.
void vkr_write(uint64_t addr, uint64_t count) {
    uint64_t ns = kern_now_ns();
    NVNcounterData d = {.counter = count, .timestamp = ns / 625 * 12 + ns % 625 * 12 / 625};
    memcpy((void *)(uintptr_t)addr, &d, sizeof d);
    __atomic_store_n(&newest_time, d.timestamp, __ATOMIC_RELEASE);
}

static void write_time(void *addr) { vkr_write((uintptr_t)addr, 0); }
// Count 0 for all: the game leaves out clears by comparing two such counts, which must be equal.
void vkr_time(uint64_t fence, uint64_t addr) { vk_completion_add(fence, write_time, (void *)(uintptr_t)addr); }

static void write_event(void *arg) {
    p_signal_event *e = arg;
    if (e->mode == NVN_EVENT_SIGNAL_MODE_ADD) __atomic_fetch_add(e->val, e->value, __ATOMIC_RELEASE);
    else __atomic_store_n(e->val, e->value, __ATOMIC_RELEASE);
    free(e);
}

void vkr_event(uint64_t fence, const p_signal_event *p) {
    p_signal_event *e = malloc(sizeof *e);
    if (!e) rt_fatal("vk: out of memory");
    *e = *p;
    vk_completion_add(fence, write_event, e);
}

// ---- which reports are still to come
//
// A small table by address. The game reports into the same few places over and over, so an entry mostly serves its address again; one
// whose submission is done is free for another. Written by one thread; vk_counter_timestamp reads on the game's threads
// without a lock: the submission is stored before the address, so whoever finds the address finds its submission or a newer
// one, and a newer one only makes the report look unfinished, which is the safe answer.
enum { SETS = 64, WAYS = 8 };
typedef struct { uint64_t addr, fence; int samples; } Coming;
static Coming coming[SETS][WAYS];

static Coming *set_of(uint64_t addr) { return coming[(addr >> 4 ^ addr >> 10 ^ addr >> 16) % SETS]; }

static const Coming *find(uint64_t addr) {
    const Coming *s = set_of(addr);
    for (int i = 0; i < WAYS; i++)
        if (__atomic_load_n(&s[i].addr, __ATOMIC_ACQUIRE) == addr) return &s[i];
    return NULL;
}

// 1: the newest report asked for at addr has not been written yet.
static int to_come(const Coming *c) { return c && __atomic_load_n(&c->fence, __ATOMIC_ACQUIRE) > vk_sync_fence_done(); }

void vkr_expect(uint64_t addr, uint64_t fence, int samples) {
    Coming *s = set_of(addr), *at = &s[0];
    for (int i = 0; i < WAYS; i++) {
        if (s[i].addr == addr) { at = &s[i]; break; }
        if (s[i].fence < at->fence) at = &s[i];
    }
    __atomic_store_n(&at->fence, fence, __ATOMIC_RELEASE);
    at->samples = samples;
    __atomic_store_n(&at->addr, addr, __ATOMIC_RELEASE);
}

// ---- conditions
//
// Decided when the op is replayed, not by the GPU: VK_EXT_conditional_rendering compares one 32-bit word with zero, NVN two
// counts with each other.
enum { KNOWN, NOT_YET, NOT_THERE };
static int count_at(uint64_t addr, uint64_t *v) {
    const Coming *c = find(addr);
    if (to_come(c)) {
        *v = 0;   // what a report of a time will hold
        return c->samples ? NOT_YET : KNOWN;
    }
    VkMemSpan m;
    if (nvn_gpu_only(addr) || !vk_mem_resolve(addr, sizeof *v, &m)) return NOT_THERE;
    memcpy(v, (const void *)(uintptr_t)addr, sizeof *v);
    vk_mem_count(m.cls, VK_MUSE_CPU_READ, sizeof *v);
    return KNOWN;
}

// In doubt the draws are drawn. A count still to come often belongs to the very submission being recorded, so there is no
// waiting for it, and the memory holds the count of an older test.
int vkr_condition(const p_render_cond *c) {
    uint64_t a, b;
    int ka = count_at(c->addr, &a), kb = count_at(c->addr + sizeof(NVNcounterData), &b);
    if (ka == NOT_THERE || kb == NOT_THERE) {
        static int told;
        if (!told++) rt_log("vk: a render condition at %#llx is in no readable memory: drawing (logged once)", (unsigned long long)c->addr);
    }
    if (ka != KNOWN || kb != KNOWN) return 1;
    return c->mode ? a != b : a == b;   // 0: NVN_CONDITIONAL_RENDER_MODE_RENDER_IF_EQUAL
}

// ---- times read while the frame wait runs a frame late
//
// The game's resolution control takes the GPU time of a frame from two reports it asked for two updates ago, end minus
// begin without a sign, and zeroes both. With the late wait the end may not be written yet, or be written after the zeroing and
// be found by the next read. Either way the difference wraps to about 2^64, the frame counts as far too slow, and two of those
// drop the picture to the lowest quality for a second (#1123; 12 to 20 such pairs in 40 s on the islands of 1.4.3).
//
// So a time that is not to be trusted reads as the newest time written when the frame wait returned (bound): one that is 0,
// one after the bound, and one whose report is still to come. Reports done by then are written and not after the bound,
// so of two in order the first never reads later than the second, and their difference is between 0 and the true one.
// Only the time nvnDeviceGetTimestampInNanoseconds converts is replaced; the memory and the counts stay.
static uint64_t bound;            // 0: the wait has never been late
static struct { uint64_t reads, zero, after, unfinished; } told;   // about right: several threads count

void vk_counter_frame(void) { __atomic_store_n(&bound, __atomic_load_n(&newest_time, __ATOMIC_ACQUIRE), __ATOMIC_RELEASE); }

uint64_t vk_counter_timestamp(uint64_t addr, uint64_t t) {
    uint64_t b = __atomic_load_n(&bound, __ATOMIC_ACQUIRE);
    if (!b) return t;
    told.reads++;
    if (to_come(find(addr))) {
        told.unfinished++;
        return b;
    }
    // Read again: the report may have been written between the caller's read and the look at its submission, and t be the
    // time of the report before it.
    t = __atomic_load_n(&((const NVNcounterData *)(uintptr_t)addr)->timestamp, __ATOMIC_ACQUIRE);
    if (t && t <= b) return t;
    if (t) told.after++; else told.zero++;
    return b;
}

void vk_counter_log(void) {
    if (told.reads)
        rt_log("sync-ahead: of %llu GPU times the game read, %llu were empty, %llu too new and %llu still to come; it got the newest at its frame wait",
               (unsigned long long)told.reads, (unsigned long long)told.zero, (unsigned long long)told.after, (unsigned long long)told.unfinished);
}
