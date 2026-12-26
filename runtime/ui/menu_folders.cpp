// The files the next start needs (menu_folders.h).
#include "ui/menu_folders.h"

#include <stdint.h>
#include <stdio.h>

#include <string>

#include "ui/option_rows.h"

extern "C" {
#include "cfg.h"
#include "fs.h"
#include "input.h"
#include "input_map.h"
#include "platform/platform.h"
#include "ui_text.h"
#include "ui/own_cfg.h"   // from here on cfg_value and its kin are the player's own values
void rt_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));   // host.h, which is C only
}

// Stepping through the sizes passes many the player does not want. What the settings ask for has to stand this long
// before the generator starts for it.
enum { SETTLE_NS = 1500000000, LOOK_AGAIN_NS = 1000000000 };

// One persistent worker sleeps when idle. It never holds its lock across file checks; menu frames only try the
// cached result once a second. A new request cancels the old result even if its file check was already in flight.
static struct {
    PlatMutex lock;
    PlatCond wake;
    bool started, active;
    unsigned serial, result_serial, w, h;
    const char *want;
    int missing;
} g_folder_check = {PLAT_MUTEX_INIT, PLAT_COND_INIT, false, false, 0, 0, 0, 0, nullptr, 0};

static void folders_check_worker(void *) {
    plat_mutex_lock(&g_folder_check.lock);
    for (;;) {
        while (!g_folder_check.active) plat_cond_wait(&g_folder_check.wake, &g_folder_check.lock);
        unsigned serial = g_folder_check.serial, w = g_folder_check.w, h = g_folder_check.h;
        const char *want = g_folder_check.want;
        plat_mutex_unlock(&g_folder_check.lock);
        int missing = romfs_folders_missing(w, h, want);
        plat_mutex_lock(&g_folder_check.lock);
        if (serial != g_folder_check.serial) continue;
        g_folder_check.missing = missing;
        g_folder_check.result_serial = serial;
        if (!missing) g_folder_check.active = false;
        uint64_t next = plat_now_ns() + 1000000000ull;
        while (g_folder_check.active && serial == g_folder_check.serial) {
            uint64_t at = plat_now_ns();
            if (at >= next) break;
            plat_cond_wait_ns(&g_folder_check.wake, &g_folder_check.lock, next - at);
        }
    }
}

static void folders_check_cancel(void) {
    plat_mutex_lock(&g_folder_check.lock);
    g_folder_check.serial++;
    g_folder_check.active = false;
    plat_cond_signal(&g_folder_check.wake);
    plat_mutex_unlock(&g_folder_check.lock);
}

static bool folders_check_begin(unsigned w, unsigned h, const char *want) {
    plat_mutex_lock(&g_folder_check.lock);
    if (!g_folder_check.started) {
        if (!plat_thread_spawn(folders_check_worker, nullptr, "folder-check", 0)) {
            plat_mutex_unlock(&g_folder_check.lock);
            rt_log("menu: could not start the folder completion worker");
            return false;
        }
        g_folder_check.started = true;
    }
    g_folder_check.serial++;
    g_folder_check.w = w, g_folder_check.h = h, g_folder_check.want = want;
    g_folder_check.active = true;
    plat_cond_signal(&g_folder_check.wake);
    plat_mutex_unlock(&g_folder_check.lock);
    return true;
}

// What has to be there for the next start. prompts is a folder name of input_prompts_folder, null for the Switch's own.
struct FolderRequest {
    unsigned w = 0, h = 0;   // the game resolution; 0x0 unknown: nothing to look for
    std::string hud_width;
    const char *prompts = nullptr;

    bool operator==(const FolderRequest &o) const {
        return w == o.w && h == o.h && hud_width == o.hud_width && std::string(prompts ? prompts : "") == (o.prompts ? o.prompts : "");
    }
};

// Two requests matter: the one the settings make and the one the generator ran for last. While they are the same, how
// that run went is the state of the settings' own request.
static struct Folders {
    unsigned settings_seen = ~0u;   // cfg_set_version at the last look at the settings
    bool looked = false;
    FolderRequest wanted;
    int missing = 0;                // ROMFS_NEED_* of wanted
    uint64_t start_at = 0;          // the generator starts for wanted then; 0: it does not have to
    enum Run { NEVER, UNDER_WAY, DID_NOT_START } run = NEVER;
    FolderRequest ran_for;
    uint64_t look_at = 0;           // when to take over what the worker found

    bool ran() const { return run != NEVER && ran_for == wanted; }
    void watch() {
        if (!folders_check_begin(wanted.w, wanted.h, wanted.prompts)) run = DID_NOT_START;
    }
} g_folders;

static FolderRequest folders_asked_for(void) {
    FolderRequest r;
    const char *layout = cfg_value("TOTK_PAD_LAYOUT");
    r.prompts = input_prompts_folder(input_prompts_pick(cfg_get("TOTK_PROMPTS"), layout), layout);
    r.hud_width = cfg_value("TOTK_HUD_WIDTH");
    // With no resolution set the game takes the display's shape, once that shape's files are there. cfg_value would name
    // the 1920x1080 used until then, and the files would never be made.
    unsigned size[2];
    if (cfg_screen_size(size) || sscanf(cfg_value("TOTK_OUTPUT_RES"), "%ux%u", &size[0], &size[1]) == 2)
        r.w = size[0], r.h = size[1];
    return r;
}

static void folders_start(void) {
    g_folders.start_at = 0;
    g_folders.ran_for = g_folders.wanted;
    g_folders.run = Folders::DID_NOT_START;
    if (romfs_folders_prepare(g_folders.wanted.w, g_folders.wanted.h, g_folders.wanted.prompts)) {
        g_folders.run = Folders::UNDER_WAY;
        g_folders.watch();
    }
    g_folders.look_at = plat_now_ns() + LOOK_AGAIN_NS;
}

static void folders_follow_settings(void) {
    const unsigned version = cfg_set_version();
    if (version == g_folders.settings_seen) return;
    g_folders.settings_seen = version;
    FolderRequest asked = folders_asked_for();
    if (g_folders.looked && asked == g_folders.wanted) return;   // another setting changed
    folders_check_cancel();
    g_folders.looked = true;
    g_folders.wanted = asked;
    g_folders.missing = asked.w && asked.h ? romfs_folders_missing(asked.w, asked.h, asked.prompts) : 0;
    g_folders.start_at = 0;
    if (!g_folders.missing) return;
    if (!g_folders.ran()) {
        if (romfs_folders_can_prepare()) g_folders.start_at = plat_now_ns() + SETTLE_NS;
    } else if (g_folders.run == Folders::UNDER_WAY) {
        g_folders.watch();   // back to the request the generator is already busy with
    }
}

// A finished run shows in the menu within a second. The present path never looks at the disk for it and never waits for
// the worker.
static void folders_take_result(void) {
    if (!g_folders.missing || g_folders.run != Folders::UNDER_WAY || !g_folders.ran() || plat_now_ns() < g_folders.look_at) return;
    if (!plat_mutex_trylock(&g_folder_check.lock)) return;   // the next picture tries again
    if (g_folder_check.result_serial == g_folder_check.serial) g_folders.missing = g_folder_check.missing;
    plat_mutex_unlock(&g_folder_check.lock);
    g_folders.look_at = plat_now_ns() + LOOK_AGAIN_NS;
}

bool folders_tick(bool now) {
    folders_follow_settings();
    if (!now) folders_take_result();   // nobody sees the notes of a closed menu
    if (!g_folders.start_at) return false;
    if (!now && plat_now_ns() < g_folders.start_at) return true;
    folders_start();
    return false;
}

int folders_missing(int need) { return g_folders.missing & need; }

int folders_state(int need) {
    if (!folders_missing(need)) return 0;
    if (g_folders.start_at) return 1;
    if (!g_folders.ran()) return 0;
    return g_folders.run == Folders::UNDER_WAY ? 1 : -1;
}

// The game reads its button pictures once, at its start (rom_patches.c rom_patches_load), so a changed choice is not in the
// picture yet, and may need files that are not there. What stands in the way is said in the order it has to be solved:
// files on their way, files that are missing, a reason the last start gave, and only then "after a restart".
const char *prompts_note(bool *restart) {
    *restart = false;
    const char *const wanted = folders_asked_for().prompts, *const in_use = romfs_prompts();
    if (std::string(wanted ? wanted : "") == (in_use ? in_use : "")) return nullptr;

    const int need = ROMFS_NEED_PROMPTS | ROMFS_NEED_SHAPED_PROMPTS;
    if (const int state = folders_state(need))
        return menu_text(state > 0 ? UI_MENU_PROMPTS_PREPARING : UI_MENU_SHAPE_PREPARE_FAILED);
    // Only the files for this shape of picture are missing: the install is fine, the setup did not know the shape.
    if (const int gone = folders_missing(need))
        return menu_text(gone & ROMFS_NEED_PROMPTS ? UI_MENU_PROMPTS_MISSING : UI_MENU_PROMPTS_OFF_SHAPE);

    const int off = romfs_prompts_off(wanted);
    if (off == ROMFS_PROMPTS_FAILED) return menu_text(UI_MENU_PROMPTS_FAILED);
    if (off == ROMFS_PROMPTS_MODS) return menu_text(UI_MENU_PROMPTS_OFF_MODS);
    if (off == ROMFS_PROMPTS_PATCHES) return menu_text(UI_MENU_PROMPTS_OFF_PATCHES);
    *restart = true;   // also when they were missing at the last start: by now they are there
    return menu_text(off == ROMFS_PROMPTS_MODS_MAKING ? UI_MENU_PROMPTS_MODS_MAKING : UI_MENU_PROMPTS_RESTART);
}

// The retry under a row whose files could not be made.
void folders_retry(const char *id, int need) {
    if (folders_state(need) < 0 && opt_button(id, UI_MENU_PREPARE_RETRY, UI_MENU_PREPARE_RETRY_DESC)) folders_start();
}
