// runtime/quicksave.c, quicksave_save.c and quickload.c without the game, against a small model of the parts of it they work:
// the AutoSaveMgr's memory and functions, and the menus from the pause menu to the loading fade, with a clock of the test's.
// clang -std=gnu11 -Iruntime tests/quicksave_test.c runtime/quicksave.c runtime/quicksave_save.c runtime/quickload.c
// With "trace <seed> <count>": that many random games instead, a number for everything each one saw (two versions of the code
// that do the same print the same); "trace <seed> 1 all" prints the events.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "cfg.h"
#include "fs.h"
#include "gfx.h"
#include "host.h"
#include "input.h"
#include "input_map.h"
#include "layout.h"
#include "platform/platform.h"
#include "true_pause.h"
#include "ui_text.h"
#ifdef _WIN32
#include <windows.h>
#define MAP(at, n) VirtualAlloc((void *)(uintptr_t)(at), n, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE)
#else
#include <sys/mman.h>
#define MAP(at, n) mmap((void *)(uintptr_t)(at), n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0)
#endif

static int failed, bad_lines;
#define CHECK(c) ((c) ? (void)0 : (void)(failed = 1, bad_lines++, printf("line %d: %s\n", __LINE__, #c)))

// ---- what happened, as text and as a number
static char seen[1 << 16];
static size_t seen_n;
static uint64_t hash;
static uint64_t now = 1000000;
static void saw(const char *f, ...) {
    char s[600];
    va_list a;
    va_start(a, f), vsnprintf(s, sizeof s, f, a), va_end(a);
    for (char *p = s; *p; p++) hash = (hash ^ (uint8_t)*p) * 0x100000001b3ull;
    hash = (hash ^ now) * 0x100000001b3ull;
    if (seen_n + 700 < sizeof seen) seen_n += snprintf(seen + seen_n, sizeof seen - seen_n, "%7llu %s\n", (unsigned long long)(now % 10000000), s);
}
static int has(const char *s) { return strstr(seen, s) != NULL; }
static int count(const char *s) { int n = 0; for (const char *p = seen; (p = strstr(p, s)); p++) n++; return n; }

// ---- the game
enum { NONE, POUCH, LIST, CONFIRM, LOADING, OTHER };
static const char *const layouts[] = {"", "Pouch_00", "SystemLoadList_00", "SystemSaveLoad_00", "", "PauseOther_00"};
static struct {
    // what kind of game it is
    int opening, tab_time, tabs, first_tab, grey, no_button, no_save, no_yes, focus_calls, fade_time, load_time, dead_plus, dead_a;
    uint64_t other_at;   // another menu opens then
    int b_dead, no_hits;
    int no_world, event, dialogue, no_hud, menu;
    int old_slot, recover_fails;
    // the AutoSaveMgr
    int forbidden, drops, holds_back, others, no_mgr, not_a, unreadable, saves_after, empty_slot_first, copy_fails, note_fails, no_thread, copy_time;
    // where it is
    int screen, tab, calls;
    uint64_t focus_at, fade_at, hud_at, save_at, copy_at, held;
    int redirected, hits, hold;
    uint32_t commits;
    char slot[64];
    int locked;
} g;
static uint8_t mgr[0x200] __attribute__((aligned(16))), flags_mem[16];
static uint64_t root_obj[2], root_holder[1], vtable[2];
static void (*thread_fn)(void *);

static void open_screen(int s, int ms) { g.screen = s, g.focus_at = now + ms, g.calls = 0; }
static void game_time(uint64_t to) {
    now = to;
    if (g.other_at && now >= g.other_at) g.other_at = 0, open_screen(OTHER, 0);
    if (g.screen == LOADING && g.fade_at && now >= g.fade_at) {
        g.hud_at = now + g.load_time, g.fade_at = 0;
        if (g.redirected && !g.no_hits) g.hits = 3;
    }
    if (g.screen == LOADING && g.hud_at && now >= g.hud_at) g.screen = NONE, g.hud_at = 0;
    if (g.save_at && now >= g.save_at) {
        flags_mem[5] &= ~1, g.save_at = 0;
        if (g.empty_slot_first) g.empty_slot_first = 0, g.commits++, g.slot[0] = 0, g.save_at = now + 100;
        else g.commits++, strcpy(g.slot, "slot_03");
    }
    if (g.copy_at && now >= g.copy_at) g.copy_at = 0, thread_fn(NULL);
}
static void game_press(uint64_t b) {
    uint64_t edge = b & ~g.held;
    g.held = b;
    int there = now >= g.focus_at;
    if (edge) saw("press %llx on %d", (unsigned long long)edge, g.screen);
    if (edge & 1ull << B_PLUS && g.screen == NONE && !g.dead_plus) open_screen(POUCH, g.opening), g.tab = g.first_tab;
    else if (edge & 1ull << B_R && g.screen == POUCH && there) { if (g.tab < g.tabs) g.tab++, g.focus_at = now + g.tab_time; }
    else if (edge & 1ull << B_A && there && g.calls >= g.focus_calls && !g.dead_a) {
        if (g.screen == POUCH) open_screen(LIST, g.opening);
        else if (g.screen == LIST) open_screen(CONFIRM, g.opening);
        else if (g.screen == CONFIRM) { g.screen = LOADING, g.fade_at = now + g.fade_time, g.hud_at = 0; }
    } else if (edge & 1ull << B_B && !g.b_dead) {
        if (g.screen == POUCH || g.screen == OTHER) g.screen = NONE;
        else if (g.screen == LIST) open_screen(POUCH, g.opening);
        else if (g.screen == CONFIRM) open_screen(LIST, g.opening);
    }
}

int menu_ui_focus(char *s, size_t n, uint64_t *node) {
    if (g.menu) return snprintf(s, n, "Menu"), *node = 1, 1;
    if (g.screen == NONE || g.screen == LOADING || now < g.focus_at) return 0;
    return snprintf(s, n, "%s", layouts[g.screen]), *node = 1, 1;
}
static int open_now(const char *l) {
    if (!strcmp(l, "LoadingFade_00")) return g.screen == LOADING && !g.fade_at;
    if (!strcmp(l, "EventFade_00")) return g.event;
    if (!strcmp(l, "MessageDialog_00")) return g.dialogue;
    if (!strcmp(l, "PlayerStatus_00")) return g.screen == NONE && !g.no_hud && !g.event;
    return printf("no screen %s\n", l), exit(1), 0;
}
int menu_ui_open(const char *l) { return open_now(l); }
unsigned menu_ui_open_mask(const char *const *l, unsigned n) { unsigned m = 0; for (unsigned i = 0; i < n; i++) m |= (unsigned)open_now(l[i]) << i; return m; }
uint64_t menu_ui_button(const char *parts, const char *root, int *ok) {
    if (strcmp(parts, "PaCommonBtnThin_00")) return 0;
    if (!strcmp(root, "Pa_Button_01") && g.screen == POUCH && g.tab == g.tabs && !(g.no_button && g.no_button-- == 1)) return *ok = !g.grey, 11;
    if (!strcmp(root, "Pa_CheckButton_00") && g.screen == CONFIRM && !g.no_yes) return 13;
    return 0;
}
uint64_t menu_ui_first_save(void) { return g.screen == LIST && !g.no_save ? 12 : 0; }
int menu_ui_focus_to(uint64_t node) {
    CHECK(node == (g.screen == POUCH ? 11 : g.screen == LIST ? 12 : 13) || g.screen == OTHER || g.screen == LOADING || !g.screen);
    return ++g.calls >= g.focus_calls;
}
int64_t frame_step_world_us(void) { return g.no_world ? -1 : 5; }

enum { FN_COMPONENT = 0x89f9b0, FN_TYPE = 0xc1e348, FN_CAN = 0x513ab8, FN_REQ = 0x1f8ed24, AT_ROOT = 0x395dc70, IS_A = 0x1234 };
uint64_t rt_call(Cpu *c, uint64_t fn, int n, ...) {
    uint64_t x[3] = {0};
    va_list a;
    va_start(a, n);
    for (int i = 0; i < n && i < 3; i++) x[i] = va_arg(a, uint64_t);
    va_end(a);
    CHECK(c == (Cpu *)0x55);
    if (fn == IS_A) return CHECK(n == 2 && x[0] == (uintptr_t)mgr && x[1] == 0x77), g.not_a ? 0 : (uintptr_t)mgr;
    switch (fn - MOD_MAIN_BASE) {
    case FN_COMPONENT: return CHECK(n == 2 && x[0] == (uintptr_t)root_obj && x[1] == 10), g.no_mgr ? 0 : (uintptr_t)mgr;
    case FN_TYPE: return CHECK(n == 0), 0x77;
    case FN_CAN: {
        CHECK(n == 3 && x[0] == (uintptr_t)mgr && x[1] == 4 && x[2] == 0);
        float wait; memcpy(&wait, mgr + 0x150, 4);
        return 0xf0 | (wait <= 0 && !g.forbidden);
    }
    case FN_REQ:
        CHECK(n == 2 && x[0] == (uintptr_t)mgr && x[1] == 4);
        saw("request");
        if (!g.drops) { flags_mem[5] |= 1; if (!g.holds_back) g.save_at = now + g.saves_after; }
        return 0;
    }
    return printf("call of %llx\n", (unsigned long long)(fn - MOD_MAIN_BASE)), exit(1), 0;
}
int mem_guest_readable(uint64_t a, uint64_t n) {
    const uint64_t parts[] = {MOD_MAIN_BASE + AT_ROOT, (uintptr_t)root_holder, (uintptr_t)root_obj, (uintptr_t)mgr, (uintptr_t)vtable, (uintptr_t)flags_mem + 5};
    const uint64_t sizes[] = {8, 8, 8, 0x1a8, 8, 1};
    for (int i = 0; i < 6; i++) if (parts[i] == a) return CHECK(n <= sizes[i]), g.unreadable != i + 1;
    return 0;
}

// ---- the rest of the program
int version_ __asm__("rt_game_version") = 143;
static const char *set_on = "1", *set_save = "f6", *set_load = "f7";
static unsigned set_version = 1;
static int online, paused;
const char *cfg_value(const char *n) { return !strcmp(n, "TOTK_QUICKSAVE") ? set_on : !strcmp(n, "TOTK_QUICKSAVE_KEY") ? set_save : set_load; }
int cfg_bool(const char *n) { return atoi(cfg_value(n)); }
const CfgMeta *cfg_meta(const char *n) { static CfgMeta m; m.def = strstr(n, "SAVE_KEY") ? "f6" : "f7"; return &m; }
unsigned cfg_version(void) { return set_version; }
int coop_quicksave_want(int want) { return want && !online; }
const char *input_key_name(int k) { return k == KEY_F6 ? "f6" : k == KEY_F7 ? "f7" : k == KEY_A ? "a" : k == KEY_COUNT - 1 ? "last" : NULL; }
static RtConfig config;
const RtConfig *rt_config(void) { return config.profile = "prof", &config; }
void rt_log(const char *f, ...) { char s[500]; va_list a; va_start(a, f), vsnprintf(s, sizeof s, f, a), va_end(a); saw("log %s", s); }
void menu_toast(int text, int ms) { saw("toast %d %d", text, ms); }
void true_pause_end(void) { paused = 0; }
void gfx_present_hold(int on) { g.hold = on, saw("hold %d", on); }
uint64_t plat_now_ns(void) { return now * 1000000; }
int plat_mutex_trylock(PlatMutex *m) { (void)m; return !g.locked; }
void plat_mutex_lock(PlatMutex *m) { (void)m; CHECK(!"waits for the lock on the game's thread"); }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }
int plat_thread_spawn(PlatThreadFn fn, void *arg, const char *name, size_t stack) {
    (void)arg, (void)name, (void)stack;
    if (g.no_thread) return 0;
    thread_fn = (void (*)(void *))fn, g.copy_at = now + g.copy_time;
    return 1;
}
int plat_fs_mkdir(const char *p) { return saw("mkdir %s", p), 1; }
int plat_fs_kind(const char *p) { return CHECK(!strcmp(p, "prof/quicksave/slot")), g.old_slot ? PLAT_FS_DIR : PLAT_FS_MISSING; }
int plat_file_write_atomic(const char *p, const void *d, size_t n) { return saw("write %s %.*s", p, (int)n, (const char *)d), !g.note_fails; }
uint32_t fs_save_commits(char *slot, size_t cap) { return snprintf(slot, cap, "%s", g.slot), g.commits; }
int fs_save_copy_slot(const char *slot, const char *dst) { return saw("copy %s %s", slot, dst), g.old_slot |= !g.copy_fails, g.copy_fails ? -1 : 0; }
int fs_save_recover_slot(const char *dst) { return CHECK(!strcmp(dst, "prof/quicksave/slot")), g.recover_fails ? -1 : 0; }
void fs_save_read_from(const char *d) { saw("reads %s", d ? d : "-"), g.redirected = d != NULL; if (d) g.hits = 0; }
int fs_save_read_from_hits(void) { return g.hits; }

// ---- playing
static void fresh(void) {
    memset(&g, 0, sizeof g), memset(mgr, 0, sizeof mgr), memset(flags_mem, 0, sizeof flags_mem);
    g.opening = 300, g.tab_time = 50, g.tabs = 4, g.first_tab = 1, g.focus_calls = 2, g.fade_time = 700, g.load_time = 6000;
    g.saves_after = 500, g.copy_time = 200, g.old_slot = 1, strcpy(g.slot, "slot_01"), g.commits = 7;
    *(uint64_t *)(uintptr_t)(MOD_MAIN_BASE + AT_ROOT) = (uintptr_t)root_holder;
    root_holder[0] = (uintptr_t)root_obj, *(uint64_t *)mgr = (uintptr_t)vtable, vtable[0] = IS_A;
    *(uint64_t *)(mgr + 0x128) = (uintptr_t)flags_mem;
    seen[0] = 0, seen_n = 0, hash = 0xcbf29ce484222325ull, now += 200000;
}
static uint64_t last_buttons;
static int pad_read(void) {
    uint64_t b = 0x5000;
    int32_t s[4] = {7, 8, 9, 10};
    int r = quicksave_poll(&b, &s[0], &s[1], &s[2], &s[3]);
    CHECK(r ? !s[0] && !s[1] && !s[2] && !s[3] : b == 0x5000 && s[0] == 7 && s[1] == 8 && s[2] == 9 && s[3] == 10);
    CHECK(r || !quicksave_busy() || g.locked);
    return last_buttons = r ? b : 0, r;
}
static void play(int ms, int step) {
    for (uint64_t end = now + ms; now < end;) {
        game_time(now + step);
        quicksave_guest((Cpu *)0x55);
        pad_read();
        game_press(last_buttons);
    }
}
static void press_key(int key, int act) {
    uint8_t down[KEY_COUNT] = {0};
    if (!quicksave_on()) return;
    quicksave_keys(down, act);
    down[key] = 1, quicksave_keys(down, act);
    CHECK(down[KEY_A] == (key == KEY_A));
}
static void settings(const char *on, const char *save, const char *load) { set_on = on, set_save = save, set_load = load, set_version++; }
static float wait_left(void) { float f; memcpy(&f, mgr + 0x150, 4); return f; }
static void wait_set(float f) { memcpy(mgr + 0x150, &f, 4); }

// ---- the cases
static void loads(void) {
    fresh(), press_key(KEY_F7, 1), play(1200, 10);
    CHECK(g.hold && g.screen == POUCH);
    play(20000, 10);
    char want[] = "through the game's load menu";
    CHECK(has(want) && has("loading the quick save") && has("the load is over, 3 files") && !g.hold && !quicksave_busy() && !g.redirected);
    CHECK(count("press") == 7 && count("press 400") == 1 && count("press 80") == 3 && count("press 1 ") == 3);
    const char *r = strstr(seen, "reads prof/quicksave/slot"), *a = r ? strstr(r, "press") : NULL;
    CHECK(a && !strncmp(a, "press 1 on 3", 12) && !strstr(a + 5, "press"));   // the reads turn just before the last press
    CHECK(strstr(seen, "toast") < strstr(seen, "hold 1") && strstr(seen, "hold 1") < strstr(seen, "press 400"));
    int slow = 16;   // a slow frame rate and a menu that takes its time
    fresh(), g.opening = 1500, g.focus_calls = 5, quicksave_request(1), play(30000, slow * 4);
    CHECK(has("the load is over"));
    fresh(), g.first_tab = 4, quicksave_request(1), play(20000, 7);
    CHECK(has("the load is over") && !has("press 80"));
}

static void load_refused(void) {
    struct { int *what; const char *why; int text; } t[] = {
        {&g.no_world, "quickload: not now: no save is loaded", UI_QS_NOT_NOW}, {&g.menu, "quickload: not now: a menu is open", UI_QS_NOT_NOW},
        {&g.event, "quickload: not now: the game is loading", UI_QS_NOT_NOW}, {&g.dialogue, "quickload: not now: a dialogue box is open", UI_QS_NOT_NOW},
        {&g.no_hud, "quickload: not now: the HUD is hidden (a cutscene or an event)", UI_QS_NOT_NOW},
        {&g.recover_fails, "quickload: the previous quick save could not be recovered", UI_QS_LOAD_FAILED}};
    for (int i = 0; i < 7; i++) {
        fresh();
        if (i < 6) *t[i].what = 1; else g.old_slot = 0;
        press_key(KEY_F7, 1), play(1000, 10);
        char toast[40];
        snprintf(toast, sizeof toast, "toast %d 2500", i < 6 ? t[i].text : UI_QS_NONE);
        CHECK(has(i < 6 ? t[i].why : "quickload: there is no quick save") && has(toast) && count(" log ") == 1 && !has("hold") && !has("press"));
    }
}

// Every way a load can break off: the line, and that the menus are closed, the picture is back and the reads are the save's
static void load_breaks(void) {
    static const char *const why[] = {"the pause menu did not open", "the System tab was not found", "the System tab closed",
        "the game does not allow loading now", "the focus did not move to Load", "the list holds no save", "the confirmation has no first button",
        "the list of saves did not open", "took too long", "another menu opened", "the load did not start", "another menu opened instead of loading",
        "the pause menu lost the focus", "a menu stays open after 10 presses of B"};
    for (int i = 0; i < 14; i++) {
        fresh();
        if (i == 0) g.dead_plus = 1;
        if (i == 1) g.tabs = 30;
        if (i == 2) g.no_button = 1 + 1;
        if (i == 3) g.grey = 1;
        if (i == 4) g.focus_calls = 1 << 20;
        if (i == 5) g.no_save = 1;
        if (i == 6) g.no_yes = 1;
        if (i == 7) g.dead_a = 1;
        if (i == 8) g.opening = 2700, g.tab_time = 400, g.tabs = 12;
        if (i == 9) g.other_at = now + 700;
        if (i == 10) g.fade_time = 20000;
        if (i == 11) g.fade_time = 5000, g.other_at = now + 5500;
        if (i == 12) g.tab_time = 5000;
        if (i == 13) g.no_save = 1, g.b_dead = 1;
        quicksave_request(1), play(i == 10 ? 14500 : 30000, 10);
        char toast[40];
        snprintf(toast, sizeof toast, "toast %d 2500", UI_QS_LOAD_FAILED);
        CHECK(has(why[i]) && has("; leaving the menus") && has(toast) && !quicksave_busy() && !g.hold && !g.redirected);
        CHECK(g.screen == NONE || i == 13 || i == 10 || i == 8 || i == 12);   // 8, 10 and 12: it had not opened yet
        if (failed) { printf("  break %d:\n%s", i, seen); return; }
    }
    CHECK(count("press 2 ") == 10);
}

static void reads_end(void) {
    fresh(), quicksave_request(1), play(4000, 10);
    CHECK(!quicksave_busy() && g.redirected);
    g.no_hits = 1, g.hits = 0, play(100000, 50);
    CHECK(g.redirected);   // the HUD is back but nothing was read: perhaps the load is yet to come
    play(40000, 50);
    CHECK(has("the load did not end in time, 0 files") && !g.redirected);
    fresh(), quicksave_request(1), play(4000, 10), g.menu = 1, play(100, 10);
    CHECK(has("a menu opened, 3 files") && !g.redirected);
    g.menu = 0, play(20000, 10);
    fresh(), quicksave_request(1), play(4000, 10);
    while (g.screen) play(10, 10);
    play(200, 10), g.event = 1, play(400, 10), g.event = 0, play(400, 10);
    CHECK(g.redirected);   // the HUD went away again: its half second starts anew
    quicksave_request(1), play(20, 10);
    CHECK(quicksave_busy() && !g.redirected && has("the next quick load starts"));
    play(20000, 10);
    CHECK(count("the load is over") == 1);
}

static void saves(void) {
    fresh(), wait_set(321), press_key(KEY_F6, 1), play(10, 10);
    CHECK(has("autosave wait (321 s left) skipped") && has("autosave requested") && wait_left() == 0 && (flags_mem[5] & 1));
    play(3000, 10);
    CHECK(has("mkdir prof/quicksave\n") && has("copy slot_03 prof/quicksave/slot") && has("write prof/quicksave/slot.txt slot_03") &&
          has("saved: the game's autosave in slot_03 (0.7 s), kept in prof/quicksave/slot") && count("toast") == 1);
    fresh(), g.no_thread = 1, g.empty_slot_first = 1, quicksave_request(0), play(3000, 10);
    CHECK(has("saved: the game's autosave in slot_03 (0.6 s)") && !has("skipped") && count("copy") == 1);
    for (int i = 0; i < 2; i++) {
        fresh(), i ? (g.copy_fails = 1) : (g.note_fails = 1), quicksave_request(0), play(3000, 10);
        CHECK(has("quicksave: the autosave could not be copied to the quick save") && !has("saved: "));
    }
}

static void save_refused(void) {
    char toast[40];
    for (int i = 0; i < 12; i++) {
        fresh(), wait_set(50);
        const char *why = "the game has no AutoSaveMgr";
        int text = UI_QS_FAILED;
        if (i < 5) g.unreadable = i + 1;
        else if (i == 5) g.no_mgr = 1;
        else if (i == 6) g.not_a = 1;
        else if (i == 7) g.unreadable = 6, why = "the AutoSaveMgr has no request flags";
        else {
            text = UI_QS_NOT_NOW, why = "quicksave: not now: the game would not autosave here";
            if (i == 8) g.forbidden = 1;
            if (i == 9) mgr[0x1a0] = 1, mgr[0x1a4] = 3;
            if (i == 10) g.drops = 1, why = "quicksave: not now: the game dropped the request";
            if (i == 11) g.dialogue = 1, why = "quicksave: not now: a dialogue box is open";
        }
        press_key(KEY_F6, 1), play(6000, 10);
        snprintf(toast, sizeof toast, "toast %d 2500", text);
        CHECK(has(why) && has(toast) && count("toast") == 1 && !has("requested") && !has("copy") && wait_left() == 50);
        if (failed) { printf("  refusal %d:\n%s", i, seen); return; }
    }
    fresh(), mgr[0x1a0] = 1, mgr[0x1a4] = 2, quicksave_request(0), play(20, 10);
    CHECK(has("requested")), play(3000, 10);
    fresh(), mgr[0x1a4] = 3, quicksave_request(0), play(20, 10);
    CHECK(has("requested")), play(3000, 10);
}

static void held_back(void) {
    fresh(), g.holds_back = 1, flags_mem[5] = 0xf0, quicksave_request(0), play(4900, 10);
    CHECK(flags_mem[5] == 0xf1 && !has("toast"));
    play(300, 10);
    CHECK(flags_mem[5] == 0xf0 && has("held the autosave back; the request is withdrawn"));
    fresh(), g.holds_back = 1, flags_mem[5] = 1, quicksave_request(0), play(5200, 10);
    CHECK(flags_mem[5] == 1 && has("the game held its autosave back"));   // the game's own request stays
}

static void one_at_a_time(void) {
    fresh(), quicksave_request(0), play(100, 10), quicksave_request(0), play(100, 10), quicksave_request(0), play(5000, 10);
    CHECK(count("requested") == 1);
    fresh(), quicksave_request(1), play(900, 10), quicksave_request(1), quicksave_request(0), play(20000, 10);
    CHECK(count("through the game's") == 1 && !has("requested") && has("the load is over"));
    quicksave_request(0), quicksave_request(1), play(20, 10);   // the first of two counts
    CHECK(count("requested") == 1 && count("through the game's") == 1), play(3000, 10);
    // another thread at the pad while one works on the load: the same buttons, and no second look at the menus
    fresh(), quicksave_request(1);
    int same = 0;
    while (now += 0, !has("the load is over") && seen_n < sizeof seen / 2) {
        play(10, 10);
        uint64_t mine = last_buttons;
        int on = quicksave_busy();
        g.locked = 1;
        CHECK(pad_read() == on && last_buttons == mine), same += mine != 0;
        quicksave_guest((Cpu *)0x55);
        g.locked = 0;
        if (failed) return;
    }
    CHECK(same > 50);
    fresh(), g.locked = 1, quicksave_request(1), play(100, 10);
    CHECK(!has(" log ")), g.locked = 0, play(20, 10);
    CHECK(has("through the game's")), play(20000, 10);
}

static void keys(void) {
    fresh(), press_key(KEY_A, 1), press_key(KEY_F6, 0), press_key(KEY_F7, 0), play(100, 10);
    CHECK(!seen_n);
    uint8_t down[KEY_COUNT] = {0};
    for (int i = 0; i < 5; i++) down[KEY_F6] = down[KEY_A] = 1, quicksave_keys(down, 1), CHECK(!down[KEY_F6] && down[KEY_A]), play(2000, 10);
    CHECK(count("requested") == 1);   // held, not pressed five times
    memset(down, 0, sizeof down), quicksave_keys(down, 1);
    fresh(), settings("1", "LAST", "none");
    CHECK(quicksave_on() && has("quicksave: last saves, no key loads"));
    down[0] = down[KEY_COUNT - 1] = down[KEY_F6] = down[KEY_F7] = 1, quicksave_keys(down, 1);
    CHECK(!down[KEY_COUNT - 1] && down[KEY_F6] && down[KEY_F7]), play(3000, 10);
    CHECK(count("requested") == 1 && !has("quickload"));
    fresh(), settings("1", "nonsense", "f6");
    CHECK(quicksave_on() && has("quicksave: quicksave_key: unknown key 'nonsense', f6 is used") && has("quickload_key is the quick save key f6: it saves, no key loads"));
    CHECK(has("quicksave: f6 saves, no key loads"));
    fresh(), settings("1", "none", "None");
    CHECK(quicksave_on() && has("no key saves, no key loads") && !has("is the quick save key"));
    fresh(), set_version++;
    CHECK(quicksave_on() && !seen_n);
    fresh(), settings("0", "none", "junk");
    CHECK(!quicksave_on() && !seen_n), paused = 1, quicksave_request(1), CHECK(paused);
    fresh(), settings("1", "f6", "f7"), online = 1;
    CHECK(!quicksave_on() && !seen_n), online = 0, set_version++;
    CHECK(quicksave_on() && has("f6 saves, f7 loads")), quicksave_request(1), CHECK(!paused);
    settings("0", "f6", "f7"), play(1000, 10);   // switched off before the game looked
    CHECK(!has("through"));
    fresh(), version_ = 121, settings("1", "f6", "f7");
    CHECK(!quicksave_on()), set_version++, CHECK(!quicksave_on() && count("game 1.4.3 only") == 1 && count(" log ") == 1);
    version_ = 143, set_version++, quicksave_on();
}

// ---- random games
static uint64_t rng;
static int rnd(int n) { rng ^= rng << 13, rng ^= rng >> 7, rng ^= rng << 17; return (int)((rng >> 20) % (unsigned)n); }
static int rare(int n) { return !rnd(n); }
static void trace(uint64_t seed, int games, int all) {
    for (int i = 0; i < games; i++) {
        rng = (seed + i) * 0x9e3779b97f4a7c15ull | 1;
        for (int k = 0; k < 5; k++) rnd(2);
        fresh();
        g.opening = rnd(rare(8) ? 4000 : 600), g.tab_time = rnd(rare(12) ? 4000 : 300), g.tabs = 1 + rnd(rare(8) ? 20 : 8), g.first_tab = 1 + rnd(g.tabs);
        g.grey = rare(15), g.no_button = rare(15) ? 1 + rnd(4) : 0, g.no_save = rare(20), g.no_yes = rare(20), g.focus_calls = rnd(rare(10) ? 400 : 6);
        g.fade_time = rnd(rare(10) ? 14000 : 1500), g.load_time = rnd(rare(10) ? 150000 : 9000), g.dead_plus = rare(20), g.dead_a = rare(20);
        g.other_at = rare(5) ? now + rnd(9000) : 0, g.b_dead = rare(20), g.no_hits = rare(20);
        g.no_world = rare(60), g.event = rare(60), g.dialogue = rare(60), g.no_hud = rare(60), g.old_slot = !rare(30), g.recover_fails = rare(60);
        g.forbidden = rare(8), g.drops = rare(12), g.holds_back = rare(6), g.no_mgr = rare(40), g.not_a = rare(40), g.unreadable = rare(20) ? 1 + rnd(5) : 0;
        g.saves_after = rnd(rare(5) ? 7000 : 900), g.empty_slot_first = rare(5), g.copy_fails = rare(12), g.note_fails = rare(12), g.no_thread = rare(8), g.copy_time = rnd(900);
        flags_mem[5] = rnd(256) & (rare(5) ? 255 : 254), mgr[0x1a0] = rare(4), mgr[0x1a4] = rnd(5), wait_set(rare(2) ? 0 : (float)rnd(700));
        settings(rare(30) ? "0" : "1", rare(10) ? "a" : rare(20) ? "none" : rare(20) ? "x" : "f6", rare(10) ? "f6" : rare(20) ? "y" : "f7"), online = rare(40), version_ = rare(40) ? 121 : 143;
        int step = 1 + rnd(40);
        for (int k = 0, n = 60 + rnd(400); k < n; k++) {
            if (rare(k ? 60 : 2)) press_key(rare(3) ? KEY_F6 : rare(9) ? KEY_A : KEY_F7, !rare(10));
            if (rare(400)) quicksave_request(rnd(2));
            if (rare(500)) settings(rare(3) ? "0" : "1", "f6", "f7");
            if (rare(300)) g.menu ^= 1; else if (g.menu && rare(20)) g.menu = 0;
            play(1 + rnd(120), step);
            if (rare(6)) g.locked = 1, saw("other %d %llx", pad_read(), (unsigned long long)last_buttons), quicksave_guest((Cpu *)0x55), g.locked = 0;
            saw("mgr %02x %g %d", flags_mem[5], wait_left(), quicksave_busy());
        }
        g.menu = 0, version_ = 143, online = 0, play(200000, 60), saw("end %d %d %d", g.hold, g.redirected, quicksave_busy());
        printf("%llu %016llx\n", (unsigned long long)(seed + i), (unsigned long long)hash);
        if (all) fputs(seen, stdout);
    }
}

int main(int argc, char **argv) {
    if (!MAP((MOD_MAIN_BASE + AT_ROOT) & ~0xffffull, 0x10000)) return printf("no memory at the main module's place\n"), 2;
    if (argc > 3) return trace(strtoull(argv[2], NULL, 0), atoi(argv[3]), argc > 4), bad_lines != 0;
    static const struct { const char *name; void (*run)(void); } cases[] = {
#define CASE(f) {#f, f}
        CASE(loads), CASE(load_refused), CASE(load_breaks), CASE(reads_end), CASE(saves), CASE(save_refused), CASE(held_back), CASE(one_at_a_time), CASE(keys)};
    int bad = 0, n = sizeof cases / sizeof *cases;
    for (int i = 0; i < n; i++) if (failed = 0, cases[i].run(), failed) bad++, printf("%s: failed; what it saw:\n%.3000s", cases[i].name, seen);
    return printf("quick save: %d of %d cases passed\n", n - bad, n), bad != 0;
}
