// How often and how long our threads wait for each other, by the kinds of vk.h (VKW_*): a line for every 1,800 frames, and
// one for the run.
#include <stdio.h>

#include "host.h"
#include "platform/platform.h"
#include "vk.h"

typedef struct { int64_t n, ns, most; } Wait;
static struct { _Alignas(64) Wait lately, all; } waits[VKW_N];

static const char *const names[VKW_N] = {
    [VKW_PUBLISH] = "GPU done until told", [VKW_LATE] = "fence waits (time after the GPU)", [VKW_FINI] = "pool finalized: GPU drain", [VKW_QL] = "queue lock",
    [VKW_QL_FINI] = "queue lock held by a pool finalize", [VKW_TEX] = "texture lock", [VKW_PCOPY] = "pipeline cache copy", [VKW_PBUILD] = "pipeline builds behind the copy",
    [VKW_CB] = "completion callbacks", [VKW_COLLECT] = "completion frees", [VKW_UPLOCK] = "upload lock", [VKW_GENLOCK] = "written pages lock",
    [VKW_OQ_READ] = "samples passed: read", [VKW_OQ_WRITE] = "samples passed: write"};

static void count(Wait *w, int64_t ns) {
    int64_t most = __atomic_load_n(&w->most, __ATOMIC_RELAXED);
    __atomic_fetch_add(&w->n, 1, __ATOMIC_RELAXED);
    __atomic_fetch_add(&w->ns, ns, __ATOMIC_RELAXED);
    while (ns > most && !__atomic_compare_exchange_n(&w->most, &most, ns, 1, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {}
}

void vk_wait_note(int kind, uint64_t ns) { count(&waits[kind].lately, (int64_t)ns), count(&waits[kind].all, (int64_t)ns); }

void vk_waits_log(uint64_t frame, int final) {
    static int told;
    char text[1600] = "";
    size_t at = 0;
    if (final && __atomic_exchange_n(&told, 1, __ATOMIC_ACQ_REL)) return;
    for (int i = 0; i < VKW_N && at < sizeof text; i++) {
        Wait w = waits[i].all;
        if (!final) {
            w.n = __atomic_exchange_n(&waits[i].lately.n, 0, __ATOMIC_RELAXED), w.ns = __atomic_exchange_n(&waits[i].lately.ns, 0, __ATOMIC_RELAXED);
            w.most = __atomic_exchange_n(&waits[i].lately.most, 0, __ATOMIC_RELAXED);
        }
        if (w.n) at += (size_t)snprintf(text + at, sizeof text - at, "%s%s %lld / %.1f / %.2f", at ? "; " : "", names[i], (long long)w.n, (double)w.ns / 1e6, (double)w.most / 1e6);
    }
    rt_log("waits: %s frame %llu (number / ms in all / longest ms): %s", final ? "the run up to" : "the time before", (unsigned long long)frame, text[0] ? text : "none");
}
