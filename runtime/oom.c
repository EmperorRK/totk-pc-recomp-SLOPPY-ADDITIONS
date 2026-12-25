// A failed allocation waits for memory instead of ending the game.
//
// Memory can run out for a moment only: Windows refuses to commit more while it enlarges its page file, and some drivers
// count device memory against the process (vk_memory.c vk_mem_host_probe). So the places that cannot go on without their
// memory (memory.c, vk_memory.c, vk_texture.c, vk_exec_draw.c, nvn_blocks.c) come here: the Vulkan back end is asked to
// free what it can spare (rt_oom_req, taken at its next submit, where no lock is in the way), and the allocation is
// tried again every 10 ms for up to 30 s.
//
// TOTK_TEST_OOM=<site>:<n>,... makes the first n allocations of a site fail (commit, staging, image, chunk), to test the
// wait on a PC with memory to spare; the probes do the same with rt_oom_force.
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "platform/platform.h"

enum { GIVE_UP_MS = 30000, STEP_MS = 10, ASK_EVERY_MS = 1000, REPORTS = 8 };

volatile int32_t rt_oom_req;

void rt_oom_request(void) { __atomic_store_n(&rt_oom_req, 1, __ATOMIC_RELEASE); }

// ---- the wait
// "<what> of <bytes> bytes <how it went> (<the PC's memory>)<more>"
static void report(const char *what, uint64_t bytes, const char *how, const char *more) {
    double process, used, limit;
    plat_commit_info(&process, &used, &limit);
    rt_log("%s of %llu bytes %s (memory commit: this process %.0f MB, the system %.0f of %.0f MB)%s", what,
           (unsigned long long)bytes, how, process, used, limit, more);
}

int rt_oom_wait(const char *what, uint64_t bytes, int (*retry)(void *arg), void *arg) {
    static int32_t waits;
    int told = __atomic_fetch_add(&waits, 1, __ATOMIC_RELAXED) < REPORTS;   // a long shortage would fill the log
    if (told) report(what, bytes, "failed", "; waiting up to 30 s for memory");
    uint64_t begun = plat_now_ms(), waited = 0, asked = 0;
    rt_oom_request();
    while (waited < GIVE_UP_MS) {
        plat_sleep_ms(STEP_MS);
        int got = retry(arg);
        waited = plat_now_ms() - begun;
        if (got) {
            if (told)
                rt_log("%s of %llu bytes succeeded after %llu ms", what, (unsigned long long)bytes, (unsigned long long)waited);
            return 1;
        }
        // Only what has been unused for a while can be freed, so asking again helps after a second, not at each try
        if (waited - asked >= ASK_EVERY_MS) asked = waited, rt_oom_request();
    }
    report(what, bytes, "still failed after 30 s", "");
    return 0;
}

struct resize { void *block; size_t size; };

static int resize_again(void *arg) {
    struct resize *r = arg;
    void *moved = realloc(r->block, r->size);
    if (moved) r->block = moved;
    return moved != NULL;
}

void *rt_realloc_wait(void *old, size_t n, const char *what) {
    struct resize r = {old, n};
    if (resize_again(&r)) return r.block;
    return n && rt_oom_wait(what, n, resize_again, &r) ? r.block : NULL;
}

// ---- failures on order
static const char *const sites[RT_OOM_SITES] = {
    [RT_OOM_COMMIT] = "commit", [RT_OOM_STAGING] = "staging", [RT_OOM_IMAGE] = "image", [RT_OOM_CHUNK] = "chunk"};
static int32_t to_fail[RT_OOM_SITES];
static PlatOnce setting_read = PLAT_ONCE_INIT;

static void read_setting(void *arg) {
    (void)arg;
    const char *at = cfg_get("TOTK_TEST_OOM");
    for (size_t len; at && *at; at += len + (at[len] == ',')) {
        len = strcspn(at, ",");
        size_t name = strcspn(at, ":,");
        for (int s = 0; s < RT_OOM_SITES && name < len; s++) {
            if (strlen(sites[s]) != name || memcmp(at, sites[s], name)) continue;
            int n = atoi(at + name + 1);
            __atomic_store_n(&to_fail[s], n, __ATOMIC_RELAXED);
            rt_log("oom: TOTK_TEST_OOM fails the first %d %s attempts", n, sites[s]);
        }
    }
}

int rt_oom_forced_left(int site) {
    int left = __atomic_load_n(&to_fail[site], __ATOMIC_RELAXED);
    return left > 0 ? left : 0;
}

void rt_oom_force(int site, int n) {
    plat_once(&setting_read, read_setting, NULL);   // or a later first attempt would read the setting over n
    __atomic_store_n(&to_fail[site], n, __ATOMIC_RELAXED);
}

int rt_oom_forced(int site) {
    plat_once(&setting_read, read_setting, NULL);
    return rt_oom_forced_left(site) && __atomic_sub_fetch(&to_fail[site], 1, __ATOMIC_RELAXED) >= 0;
}
