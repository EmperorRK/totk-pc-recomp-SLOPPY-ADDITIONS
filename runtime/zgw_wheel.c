// ZGW's pose menu on the ability wheel: the wheel's Map slot shows "ZGW" with ZGW's logo and opens ZGW's pose menu. A
// patch listed under ZGW in the Mods tab (mods.h MOD_PATCH_POSE_WHEEL), off by default, live. The other ZGW patches are in
// zgw_play.c.
//
// ZGW opens its pose menu while the whistle button (D-pad down) is held for about 0.2 s, and picks the pose when it is
// let go; B leaves without a pose. The slot uses just that: the wheel closes without choosing a power, then this file
// holds the button until the player picks with A. So the menu, its checks (it stays shut wherever Link cannot whistle)
// and its poses stay ZGW's own code, whatever its version. The map itself still opens with Minus.
//
// The picture is made at start from the logo of the player's own ZGW files (zgw_logo.c, romfs.c zgw_logo_overlay), else it
// is ZGW's first pose picture; none ships here.
//
// Patch set zgw_wheel (recomp/patches-v121.txt, patches-v143.txt), three host calls in the wheel's screen:
// - icon: before the wheel loads a slot's picture, X8 is the path of the file.
// - text: the name under the wheel. The Map slot is the only one whose name is the message "MAP", so the call before
//   that lookup marks the text the next call replaces, just before the wheel writes it (X2: a UTF-16 pointer,
//   then a u32 length).
// - decide: the wheel closed on a slot; W8 is its index, X19 the screen. -1 is the game's own "nothing chosen".
#include <stdatomic.h>
#include <string.h>

#include "cpu.h"
#include "host.h"
#include "input.h"
#include "input_map.h"
#include "mods.h"
#include "nvn_api.h"
#include "platform/platform.h"
#include "zgw_wheel.h"

#define WHEEL_LAYOUT "ShortCutMainItem_00"   // the ability wheel's screen; ZGW shows its pose menu in the same one
#define MAP_ICON "UI/Tex/Icon/Obj_Warp.bntx"
// ZGW takes the button only about 0.25 s after another menu closed: a press before that whistles. A second try covers a
// slower close. Each wait also lasts the frames it takes at 60 fps: at 15 fps the time alone is over before the game has
// seen the button for long enough.
enum { SETTLE_MS = 350, HOLD_MS = 700, TRIES = 2 };

static int waited(uint64_t ms, uint64_t frames, uint64_t want_ms) { return ms >= want_ms && frames >= want_ms * 60 / 1000; }

enum { SCREEN_SLOTS = 0x270, SLOTS = 8, SLOT_MAP = 1 };

static const char pose_icon[] = "UI/Tex/Icon/ZGW_PoseWheel_Body_001.bntx";
static const char logo_icon[] = "UI/Tex/Icon/" ZGW_LOGO_NAME ".bntx";
static _Atomic int logo_ready;
static const uint16_t pose_name[] = {'Z', 'G', 'W', 0};
static _Atomic uint64_t asked;   // when the Map slot was chosen (ms), 0 none

static void icon_hook(Cpu *c) {
    if (c->x[8] && !strcmp((const char *)(uintptr_t)c->x[8], MAP_ICON))
        c->x[8] = (uint64_t)(uintptr_t)(atomic_load(&logo_ready) ? logo_icon : pose_icon);
}

void zgw_wheel_logo_ready(void) { atomic_store(&logo_ready, 1); }

static _Thread_local int map_name;   // the next text the wheel writes is the Map slot's

static void name_hook(Cpu *c) {
    (void)c;
    map_name = 1;
}

static void text_hook(Cpu *c) {
    if (!map_name) return;
    map_name = 0;
    uint64_t *msg = (uint64_t *)(uintptr_t)c->x[2];
    msg[0] = (uint64_t)(uintptr_t)pose_name;
    memcpy(&msg[1], &(uint32_t){3}, 4);
}

static void decide_hook(Cpu *c) {
    int32_t at = (int32_t)c->x[8];
    if (at < 0 || at >= SLOTS) return;
    int32_t slot;
    memcpy(&slot, (const void *)(uintptr_t)(c->x[19] + SCREEN_SLOTS + 4 * at), 4);
    if (slot != SLOT_MAP) return;
    c->x[8] = 0xffffffffu;
    atomic_store(&asked, plat_now_ms() | 1);
}

// The sites call these by guest address (recomp/patches.py @call): page +0x770..0x7af, on 1.2.1 main+0x472b770, on
// 1.4.3 main+0x3adf770
void f_700472b770(Cpu *c) { icon_hook(c); }
void f_700472b780(Cpu *c) { name_hook(c); }
void f_700472b790(Cpu *c) { text_hook(c); }
void f_700472b7a0(Cpu *c) { decide_hook(c); }
void f_7003adf770(Cpu *c) { icon_hook(c); }
void f_7003adf780(Cpu *c) { name_hook(c); }
void f_7003adf790(Cpu *c) { text_hook(c); }
void f_7003adf7a0(Cpu *c) { decide_hook(c); }

void zgw_wheel_input(uint64_t *b, int play) {
    static _Atomic int on = -1;
    int want = mods_code_patch_on(MOD_PATCH_POSE_WHEEL);
    if (atomic_exchange(&on, want) != want) {
        rt_patch_switch(rt_patch_set("zgw_wheel"), want);
        if (want) rt_log("zgw wheel: on");
    }
    // CLOSING: the ability wheel leaves the screen, or the button rests before the next try. HOLD: the button is down,
    // ZGW's menu not up yet. OPEN: it is up. DONE: over; A is kept from the game until it is let go, so picking a pose does nothing else.
    static enum { IDLE, CLOSING, HOLD, OPEN, DONE } step;
    static uint64_t since, asked_at, since_frame;
    static int tries;
    static int a_free;   // A was up since the menu opened: the next press picks
    uint64_t now = plat_now_ms(), frame = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED), a = 1ull << B_A;
    if (atomic_exchange(&asked, 0) && want && play && step == IDLE) step = CLOSING, since = asked_at = now, since_frame = frame, tries = 0;
    if (step == IDLE) return;
    if (!play && step != DONE) {
        step = DONE;
        return;
    }
    int up = step != DONE && menu_ui_open(WHEEL_LAYOUT);
    switch (step) {
    case CLOSING:
        if (up) {
            if (now - asked_at > 3000) step = DONE;
            since = now, since_frame = frame;
        } else if (waited(now - since, frame - since_frame, SETTLE_MS)) step = HOLD, since = now, since_frame = frame, *b |= 1ull << B_DOWN;
        break;
    case HOLD:
        if (up) {
            step = OPEN, a_free = 0;
            rt_log("zgw wheel: the pose menu opened after %llu ms, %llu frames, try %d", (unsigned long long)(now - since), (unsigned long long)(frame - since_frame), tries + 1);
        }
        else if (waited(now - since, frame - since_frame, HOLD_MS)) {
            step = ++tries < TRIES ? CLOSING : DONE;   // not at all where Link cannot whistle (swimming, ...)
            uint64_t held_ms = now - since, held_frames = frame - since_frame;
            since = now, since_frame = frame;
            if (step == DONE) rt_log("zgw wheel: the pose menu did not open, button held %llu ms, %llu frames", (unsigned long long)held_ms, (unsigned long long)held_frames);
            break;
        }
        *b |= 1ull << B_DOWN;
        break;
    case OPEN:
        if (!up) {
            step = DONE;
            break;
        }
        if (!(*b & a)) a_free = 1;
        else if (a_free) {   // letting go of the button picks the pose
            step = DONE;
            *b &= ~(1ull << B_DOWN);
            break;
        }
        *b |= 1ull << B_DOWN;
        break;
    default: break;
    }
    if (step == DONE && !(*b & a)) step = IDLE;
    *b &= ~a;
}
