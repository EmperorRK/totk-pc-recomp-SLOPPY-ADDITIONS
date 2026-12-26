// The save while the game runs (save_live.h).
#include "save_live.h"

#include <stdio.h>
#include <string.h>

#include "fs.h"
#include "host.h"
#include "platform/platform.h"
#include "save_store.h"

static SaveStore store;
static PlatMutex store_turn = PLAT_MUTEX_INIT;   // one user of the store at a time; held for a whole commit
static int mounted;                              // under store_turn

// The state the game's threads see. `turn` is held for a moment only and is taken after store_turn, if both are.
static struct {
    PlatMutex turn;
    PlatCond moved;
    int changing;            // changes under way
    int copying;             // a commit reads the working copy, or waits for those changes to end
    int committing;          // a commit is not done
    int unsaved;             // something changed since the last commit
    int writing;             // files of the working copy open for writing
    uint64_t changed_at;     // ns
    uint32_t commits, loads, saves;
    char slot[64];           // the folder the last commit that saved something wrote first
} live;

void save_live_open(const char *profile, const char *user) {
    plat_mutex_lock(&store_turn);
    save_store_open(&store, profile, user, save_backup_game(rt_game_version));
    plat_mutex_unlock(&store_turn);
}

const char *save_live_committed(void) { return save_store_committed(&store); }

// ---- changes
void save_live_change(SaveChange *change) {
    if (change->on) return;
    plat_mutex_lock(&live.turn);
    while (live.copying) plat_cond_wait(&live.moved, &live.turn);
    live.changing++, live.unsaved = 1;
    live.changed_at = plat_now_ns();
    plat_mutex_unlock(&live.turn);
    change->on = 1;
}

void save_live_change_end(SaveChange *change) {
    if (!change->on) return;
    plat_mutex_lock(&live.turn);
    int last = !--live.changing;
    plat_mutex_unlock(&live.turn);
    if (last) plat_cond_broadcast(&live.moved);
    change->on = 0;
}

void save_live_writing(int files) {
    plat_mutex_lock(&live.turn);
    live.writing += files;
    plat_mutex_unlock(&live.turn);
}

void save_live_read(void) {
    plat_mutex_lock(&live.turn);
    live.loads++;
    plat_mutex_unlock(&live.turn);
}

// ---- commits
static void may_change(int saved, const SaveCommit *c) {
    plat_mutex_lock(&live.turn);
    live.copying = 0;
    if (saved) live.unsaved = 0;
    if (c->result == SAVE_NEW) live.saves++, memcpy(live.slot, c->changed, sizeof live.slot);
    plat_mutex_unlock(&live.turn);
    plat_cond_broadcast(&live.moved);
}

static void commit_thread(void *unused) {
    (void)unused;
    uint64_t from = plat_now_ns();
    plat_mutex_lock(&store_turn);
    SaveCommit c = save_store_commit(&store);
    may_change(c.result != SAVE_FAILED, &c);
    if (c.result != SAVE_FAILED) {
        int in_place = save_store_settle(&store);
        rt_log("fs commit save: %d files, %d changed (%.1f MiB written), in %.0f ms%s", c.files, c.files - c.equal, c.written / 1048576.0,
               (plat_now_ns() - from) / 1e6, in_place ? "" : "; waits in save-tx");
    }
    plat_mutex_unlock(&store_turn);
    plat_mutex_lock(&live.turn);
    live.committing = 0;
    plat_mutex_unlock(&live.turn);
    plat_cond_broadcast(&live.moved);
}

void save_live_commit(void) {
    static int told;
    plat_mutex_lock(&live.turn);
    while (live.committing) plat_cond_wait(&live.moved, &live.turn);
    int unsaved = live.unsaved;
    if (unsaved) {
        live.committing = live.copying = 1, live.commits++;
        while (live.changing) plat_cond_wait(&live.moved, &live.turn);
    }
    int first = !unsaved && !told++;
    plat_mutex_unlock(&live.turn);
    if (first) rt_log("fs commit save: nothing changed (logged once)");
    if (!unsaved || plat_thread_spawn(commit_thread, NULL, "save commit", 0)) return;
    rt_log("fs: no thread for the save commit; the game waits for it");
    commit_thread(NULL);
}

void fs_save_flush(void) {
    plat_mutex_lock(&live.turn);
    while (live.committing) plat_cond_wait(&live.moved, &live.turn);
    plat_mutex_unlock(&live.turn);
}

// ---- mounts
const char *save_live_mount(void) {
    plat_mutex_lock(&store_turn);
    if (!mounted++) save_store_make_work(&store);
    plat_mutex_unlock(&store_turn);
    return save_store_work(&store);
}

void save_live_unmount(void) {
    fs_save_flush();   // a commit asked for just now still copies from it
    plat_mutex_lock(&store_turn);
    if (!--mounted) {
        plat_mutex_lock(&live.turn);
        int lost = live.unsaved;
        live.unsaved = 0;
        plat_mutex_unlock(&live.turn);
        if (lost) rt_log("fs: save unmounted without a commit; its changes are dropped");
        save_store_drop_work(&store);
    }
    plat_mutex_unlock(&store_turn);
}

// ---- for the rest of the port (fs.h, host.h)
// The game writes a slot's files one after the other and then commits: between two files nothing is open for a moment.
int fs_save_busy(void) {
    plat_mutex_lock(&live.turn);
    int busy = live.writing > 0 || live.committing || (live.unsaved && plat_now_ns() - live.changed_at < 3000000000u);
    plat_mutex_unlock(&live.turn);
    return busy;
}

static uint32_t count(const uint32_t *of) {
    plat_mutex_lock(&live.turn);
    uint32_t n = *of;
    plat_mutex_unlock(&live.turn);
    return n;
}

uint32_t fs_save_commit_count(void) { return count(&live.commits); }
uint32_t fs_save_load_count(void) { return count(&live.loads); }

uint32_t fs_save_commits(char *slot, size_t cap) {
    plat_mutex_lock(&live.turn);
    uint32_t n = live.saves;
    snprintf(slot, cap, "%s", live.slot);
    plat_mutex_unlock(&live.turn);
    return n;
}

int fs_save_recover_slot(const char *dst) {
    plat_mutex_lock(&store_turn);
    int ok = save_store_restore_copy(dst);
    plat_mutex_unlock(&store_turn);
    return ok ? 0 : -1;
}

int fs_save_copy_slot(const char *slot, const char *dst) {
    fs_save_flush();
    plat_mutex_lock(&store_turn);
    int ok = store.backups.folder && save_store_copy_out(&store, slot, dst);   // no folder: no storage was used yet
    plat_mutex_unlock(&store_turn);
    return ok ? 0 : -1;
}
