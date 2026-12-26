// Quick save's work (quicksave.c has the keys): the game makes one of its autosaves, and the slot folder it wrote is kept as
// <profile>/quicksave/slot, the folder's name in slot.txt beside it. A line at the top of the picture says "Game saved", or
// that nothing was saved.
//
// The game's events ask for an autosave with the sequence node OneShotAutoSaveMgrRequestAutoSave (its execute is 1.4.3
// main+0x24fed3c), and this does what that node does: component 10 of the game's root is the AutoSaveMgr, one function says
// whether it would save now and another leaves a request of kind 4 with it. The request is no more than a flag; the manager
// asks the first function again before it saves (main+0x50ed8c, +0x50f3e8). A trace saw at least four of the game's threads
// make such requests and two others look at them, so any of its threads may, between two of its own calls.
//
// The manager also counts down a wait of some ten minutes after each autosave. The player asked for this one, so the wait is
// set to 0, as Save in the System tab passes it by. The game's other reasons against saving stay: events, fights, Link's
// state.
#include "quicksave.h"

#include <stdio.h>
#include <string.h>

#include "fs.h"
#include "layout.h"
#include "platform/platform.h"
#include "ui/menu.h"
#include "ui_text.h"

// 1.4.3's main module
#define AT_ROOT (MOD_MAIN_BASE + 0x395dc70ull)       // pointer to the pointer to the game's root object
#define FN_COMPONENT (MOD_MAIN_BASE + 0x89f9b0ull)   // (root, index): that component, 0 when there is none
#define FN_TYPE (MOD_MAIN_BASE + 0xc1e348ull)        // (): the AutoSaveMgr's type, for the first method of its vtable, "is a"
#define FN_ALLOWED (MOD_MAIN_BASE + 0x513ab8ull)     // (manager, kind, 0): bit 0: it would save now
#define FN_REQUEST (MOD_MAIN_BASE + 0x1f8ed24ull)    // (manager, kind)
enum { COMPONENT_AUTOSAVE = 10, KIND_EVENT = 4 };

// The AutoSaveMgr
enum {
    MGR_FLAGS = 0x128,    // pointer to its request flags: bit 0 of byte 5 is a request that waits
    MGR_WAIT = 0x150,     // float, seconds until it would save on its own again
    MGR_GATED = 0x1a0,    // byte: MGR_STATE counts
    MGR_STATE = 0x1a4,    // 3: FN_REQUEST ignores every kind but 2
    MGR_SIZE = 0x1a8
};

#define COMMIT_WAIT_MS 5000   // from the request to the save on the disk; 0.5 s is usual

enum { IDLE, ASKED, COPYING };
static struct {
    int phase;              // atomic: the copy's thread sets it back
    uint32_t commits;       // fs_save_commits before the request
    uint64_t since;
    uint8_t *flag;          // the byte with our request, NULL when a request of the game's own was waiting already
    char slot[64];
} save;

static void phase_set(int p) { __atomic_store_n(&save.phase, p, __ATOMIC_RELEASE); }
static int phase(void) { return __atomic_load_n(&save.phase, __ATOMIC_ACQUIRE); }

int quicksave_save_busy(void) { return phase() != IDLE; }

static int readable(uint64_t p, uint64_t n) { return p >= 0x10000 && !(p >> 47) && mem_guest_readable(p, n); }

// Follows the pointer at p, 0 when p cannot be read
static uint64_t follow(uint64_t p) { return readable(p, 8) ? LD64(p) : 0; }

static uint64_t find_manager(Cpu *c) {
    uint64_t root = follow(follow(AT_ROOT));
    if (!readable(root, 8)) return 0;
    uint64_t mgr = rt_call(c, FN_COMPONENT, 2, root, (uint64_t)COMPONENT_AUTOSAVE);
    if (!readable(mgr, MGR_SIZE)) return 0;
    uint64_t is_a = follow(follow(mgr));
    if (!is_a) return 0;
    uint64_t type = rt_call(c, FN_TYPE, 0);
    return rt_call(c, is_a, 2, mgr, type) ? mgr : 0;
}

static int allowed(Cpu *c, uint64_t mgr) {
    if (!(rt_call(c, FN_ALLOWED, 3, mgr, (uint64_t)KIND_EVENT, 0ull) & 1)) return 0;
    return !LD8(mgr + MGR_GATED) || LD32(mgr + MGR_STATE) != 3;
}

// Leaves the request with the manager; NULL, or why there is none, and then the game's own wait goes on as it was
static const char *request(Cpu *c, uint64_t mgr, uint8_t *flag) {
    uint32_t wait = LD32(mgr + MGR_WAIT);
    float seconds;
    memcpy(&seconds, &wait, 4);
    ST32(mgr + MGR_WAIT, 0);
    const char *why = "the game would not autosave here";
    if (allowed(c, mgr)) {
        if (seconds > 0) rt_log("quicksave: the game's autosave wait (%.0f s left) skipped", seconds);
        char ignored[64];
        save.commits = fs_save_commits(ignored, sizeof ignored);
        int others = *flag & 1;
        rt_call(c, FN_REQUEST, 2, mgr, (uint64_t)KIND_EVENT);
        save.flag = others ? NULL : flag;
        if (*(volatile uint8_t *)flag & 1) return NULL;
        why = "the game dropped the request";
    }
    ST32(mgr + MGR_WAIT, wait);
    return why;
}

void quicksave_save_start(Cpu *c) {
    const char *why = quicksave_blocked();
    if (!why) {
        uint64_t mgr = find_manager(c);
        if (!mgr) { quicksave_tell(UI_QS_FAILED, "quicksave", "the game has no AutoSaveMgr"); return; }
        uint64_t flags = LD64(mgr + MGR_FLAGS);
        if (!readable(flags + 5, 1)) {
            quicksave_tell(UI_QS_FAILED, "quicksave", "the AutoSaveMgr has no request flags");
            return;
        }
        why = request(c, mgr, (uint8_t *)(uintptr_t)(flags + 5));
    }
    if (why) { quicksave_tell(UI_QS_NOT_NOW, "quicksave: not now", why); return; }
    save.since = plat_now_ms();
    phase_set(ASKED);
    rt_log("quicksave: autosave requested");
}

// On a thread of its own, as the game's must not wait for the disk
static void keep_copy(void *unused) {
    (void)unused;
    char dir[1200], slot[1200], name[1200];
    quicksave_path(dir, sizeof dir, "");
    dir[strlen(dir) - 1] = 0;
    quicksave_path(slot, sizeof slot, "slot"), quicksave_path(name, sizeof name, "slot.txt");
    plat_fs_mkdir(dir);
    if (!fs_save_copy_slot(save.slot, slot) && plat_file_write_atomic(name, save.slot, strlen(save.slot))) {
        rt_log("quicksave: saved: the game's autosave in %s (%.1f s), kept in %s", save.slot,
               (plat_now_ms() - save.since) / 1000.0, slot);
        menu_toast(UI_QS_SAVED, 2500);
    } else {
        quicksave_tell(UI_QS_FAILED, "quicksave", "the autosave could not be copied to the quick save");
    }
    phase_set(IDLE);
}

// The first commit after the request that wrote a slot folder is the autosave
void quicksave_save_step(void) {
    if (phase() != ASKED) return;
    if (fs_save_commits(save.slot, sizeof save.slot) != save.commits && save.slot[0]) {
        phase_set(COPYING);
        if (!plat_thread_spawn(keep_copy, NULL, "quicksave", 0)) keep_copy(NULL);
        return;
    }
    if (plat_now_ms() - save.since <= COMMIT_WAIT_MS) return;
    // The game took the request and then held it back, as a fight in the Depths makes it do. Left there, it would save at
    // some later moment nobody asked for. The game's threads change the byte's other bits meanwhile, hence atomic
    if (save.flag) __atomic_fetch_and(save.flag, (uint8_t)~1u, __ATOMIC_SEQ_CST);
    phase_set(IDLE);
    quicksave_tell(UI_QS_NOT_NOW, "quicksave: not now",
                   save.flag ? "the game held the autosave back; the request is withdrawn" : "the game held its autosave back");
}
