// Exit to Desktop in TotK 1.4.3's own menus (TOTK_EXIT_BUTTONS, off by default): on the System tab of the pause menu and
// at the end of the title menu.
//
// Both menus have a button this port never shows: "Nintendo Switch 2 Edition" (Pa_Button_05 of the slide list in the
// layout Pouch_00), for a Switch 2 without the upgrade pack. It asks yes or no (LayoutMsg/SystemWindow_00, question 0017
// with the buttons 1009 and 1001), and yes opens the shop. The patch set `exitbtn` (recomp/patches-v143.txt) makes it
// ours:
//  - the tab's list is built as if on a Switch 2 without the pack, and the button counts as seen, so it has no "New"
//    mark. The game's own question whether this is a Switch 2 is answered as ever, but for the two sequences of the
//    title menu (host_is_switch2).
//  - every look-up of a text comes by here, and those of the button and its windows get the port's own (host_message,
//    host_pane_text).
//  - opening the shop closes the game (upgrade_shop) as Quit game of the settings menu does: a save under way is
//    finished and the settings are written. It does not save the game, and the question says so.
// With the set off nothing here is reached but upgrade_shop, which then hands on to the game's function.
#include <stdint.h>
#include <string.h>

#include "cpu.h"
#include "dispatch.h"
#include "host.h"
#include "input.h"
#include "layout.h"
#include "platform/platform.h"
#include "ui_text.h"
#include "utf16.h"
#if __has_include("patches.h")
#include "patches.h"
#endif

void gfx_window_request_close(void);   // ui/menu.h, which needs the Vulkan headers

enum { CLOSE_WAIT_MS = 3000 };

static int closing;   // the player said yes

// nn::Result nn::ec::ShowShopApplicationInformationForUpgrade(UpgradeEdition, const UserHandle &). Nothing in the game
// calls it but the yes of the button's window.
static void upgrade_shop(Cpu *c) {
    int set = rt_patch_set("exitbtn");
    if (set < 0 || !rt_patch_enabled(set)) {
        c->x[0] = rt_original(c);
        return;
    }
    rt_log("exit buttons: Exit to Desktop confirmed in the game's menu, closing");
    __atomic_store_n(&closing, 1, __ATOMIC_RELEASE);
    gfx_window_request_close();
    // The window's thread ends the process. Until then this one stays here, or the game would open its next window; if
    // the end does not come, that window says the game is closing.
    plat_sleep_ms(CLOSE_WAIT_MS);
    rt_log("exit buttons: the game is still running 3 s after the close request");
    c->x[0] = 0;
}
HOST_OBSERVER("_ZN2nn2ec40ShowShopApplicationInformationForUpgradeENS0_14UpgradeEditionERKNS_7account10UserHandleE",
              upgrade_shop);

#ifdef RT_PATCH_PAGE
static uint64_t guest_word(uint64_t at) { return *(const uint64_t *)(uintptr_t)at; }
static const char *guest_text(uint64_t at) { return (const char *)(uintptr_t)at; }

// ---- our texts, as the game takes them: UTF-16 in its memory
typedef struct { uint64_t text; uint32_t units; } Message;

// Gives the message at `to` our text id. 0, and nothing changed, without memory for it.
static int give(uint64_t to, UiTextId id) {
    static PlatMutex lock = PLAT_MUTEX_INIT;
    static struct { const char *from; Message m; } made[UI_GAME_EXIT_CLOSING - UI_GAME_EXIT + 1];
    const char *text = ui_text(id);   // another string once the game's language changes
    size_t units = strlen(text) + 1;  // at most
    plat_mutex_lock(&lock);
    __typeof__(&made[0]) copy = &made[id - UI_GAME_EXIT];
    if (copy->from != text) {
        uint16_t *utf16 = mem_kernel_alloc(units * sizeof *utf16, 16);
        // The old copy stays: a window may still show it
        if (utf16) copy->m = (Message){(uint64_t)(uintptr_t)utf16, (uint32_t)utf8_to_utf16(text, utf16, units)}, copy->from = text;
    }
    Message m = copy->m;
    plat_mutex_unlock(&lock);
    if (!m.text) return 0;
    memcpy((void *)(uintptr_t)to, &m.text, sizeof m.text);
    memcpy((void *)(uintptr_t)(to + 8), &m.units, sizeof m.units);
    return 1;
}

#define BUTTON "Pa_SlideList_00-Pa_Button_05-T_Btn_00"

// Which of our texts stands for the game's label of an archive; -1 none
static int ours(const char *archive, const char *label) {
    static int asking;   // the last window asked our question; others share its yes button
    if (!strcmp(archive, "LayoutMsg/Pouch_00")) return strcmp(label, BUTTON) ? -1 : UI_GAME_EXIT;
    if (!strcmp(archive, "LayoutMsg/Title_00")) return strcmp(label, "0005") ? -1 : UI_GAME_EXIT;
    if (strcmp(archive, "LayoutMsg/SystemWindow_00")) return -1;
    // A window asks for its question first, 00nn, and then for its buttons, 10nn
    int question = !strncmp(label, "00", 2), exit = !strcmp(label, "0017");
    if (question) __atomic_store_n(&asking, exit, __ATOMIC_RELAXED);
    if (exit) return menu_ui_open("Title_00") ? UI_GAME_EXIT_CONFIRM_TITLE : UI_GAME_EXIT_CONFIRM;
    if (!strcmp(label, "1009") && __atomic_load_n(&asking, __ATOMIC_RELAXED)) return UI_GAME_EXIT_YES;
    if (!strcmp(label, "0018") && __atomic_load_n(&closing, __ATOMIC_ACQUIRE)) return UI_GAME_EXIT_CLOSING;
    return -1;
}

// ---- the calls that the patch set sends here
// main+0xb3e3c0 (manager, message, &archive, &label): a text by its archive and label, 0 when it is found
static void host_message(Cpu *c) {
    uint64_t archive = c->x[2] ? guest_word(c->x[2]) : 0, label = c->x[3] ? guest_word(c->x[3]) : 0;
    int id = archive && label ? ours(guest_text(archive), guest_text(label)) : -1;
    if (id >= 0 && give(c->x[1], (UiTextId)id)) c->x[0] = 0;
    else c->x[0] = rt_call(c, MOD_MAIN_BASE + 0xb3e3c0, 4, c->x[0], c->x[1], c->x[2], c->x[3]);
}

// main+0x858e44 (message file, label), its result through x8: a text of a layout, whose label names part and pane
static void host_pane_text(Cpu *c) {
    uint64_t to = c->x[8], label = c->x[1];
    c->x[0] = rt_call(c, MOD_MAIN_BASE + 0x858e44, 2, c->x[0], label);
    if (to && label && !strcmp(guest_text(label), BUTTON)) give(to, UI_GAME_EXIT);
}

// main+0xb162dc: whether this is a Switch 2, as a node of a menu's sequence asks it. Yes for the title menu's; the ones
// that load and make saves ask too, and a Switch 2 has other saves.
static void host_is_switch2(Cpu *c) {
    static const int path[] = {0x8, 0x20, 0x8};   // from the node to the name of its sequence
    uint64_t at = c->x[0];
    for (int i = 0; at && i < 3; i++) at = mem_guest_readable(at + path[i], 8) ? guest_word(at + path[i]) : 0;
    if (at && mem_guest_readable(at, 24) &&
        (!strncmp(guest_text(at), "OpenTitle.", 10) || !strncmp(guest_text(at), "NormalTitle.", 12)))
        c->x[0] = 1;
    else
        c->x[0] = rt_call(c, MOD_MAIN_BASE + 0xb162dc, 0);
}

__attribute__((constructor)) static void exit_buttons_register(void) {
    rt_register_host(RT_PATCH_PAGE + 0xe10, host_message);
    rt_register_host(RT_PATCH_PAGE + 0xe20, host_pane_text);
    rt_register_host(RT_PATCH_PAGE + 0xe30, host_is_switch2);
}
#endif
