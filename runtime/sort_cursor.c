// Sorting in the quick menu keeps the cursor on its item (TOTK_SORT_KEEPS_ITEM, patch set sort_cursor).
//
// Y sorts the weapons, bows or shields while their quick menu is open, and the game then puts the cursor on the first one.
// Here it goes with the item it was on. The sort hands its result to the code that stores it as a list of the places the
// items had before, so this follows the one item itself, also among others that are exactly like it:
//   host_sort    the quick menu's call of the sort, which notes the order it came to
//   host_order   where the sort stores its result
//   host_cursor  where the quick menu reads the place its cursor goes to, twice
// The menu starts with the entry for empty hands, where there is one, and leaves out the Master Sword while it recovers.
#include "sort_cursor.h"

#include <stdint.h>
#include <string.h>

#include "host.h"

#if __has_include("patches.h")
#include "layout.h"
#include "patches.h"
#endif

int sort_cursor_after(int cursor, int first, const int *was, int n, int hidden) {
    int place = cursor - first, now = -1, hidden_now = -1;
    if (place < 0) return cursor;   // empty hands
    if (hidden >= 0 && place >= hidden) place++;
    for (int i = 0; i < n; i++) {
        if (was[i] == place) now = i;
        if (was[i] == hidden) hidden_now = i;
    }
    if (now < 0) return first;
    return first + now - (hidden_now >= 0 && hidden_now < now);
}

#ifdef RT_PATCH_PAGE

enum { MOST = 128 };
enum { MENU_LIST = 0x50, MENU_FIRST = 0x9a, LIST_ENTRIES = 0x88 };   // the quick menu, and its strip of entries
enum { ITEMS = 8, ITEM_NAME = 8 };                                   // the sort's list of items: how many, +8 pointers to them

static __thread struct { int on, n, was[MOST], sword, next, reads; } sort;

// As the sort starts to store its result: x3 is the list, a ring through +8 of its links with the old place in front of each
static void host_order(Cpu *c) {
    c->x[24] = (uint32_t)c->x[1];   // mov w24, w1
    if (!sort.on) return;
    uint64_t list = c->x[3];
    sort.n = 0, sort.sword = -1;
    for (uint64_t link = LD64(list + 8); link != list && sort.n < MOST; link = LD64(link + 8)) sort.was[sort.n++] = (int)LD32(link - 8);
    if ((uint32_t)c->x[2]) return;   // bows and shields
    uint64_t items = c->sp + (RT_V143 ? 0x110 + 0x36c8 : 0x100 + 0x36b8), item = LD64(items + ITEMS);   // in the frame of the sort
    for (uint32_t i = 0, n = LD32(items); i < n && i < MOST; i++) {
        uint64_t at = LD64(item + 8 * (uint64_t)i);
        if (!strcmp((const char *)(uintptr_t)LD64(at + ITEM_NAME), "Weapon_Sword_070")) sort.sword = (int)LD32(at);
    }
}

// sort(pouches, how, kind, kind); x19 is the menu and w20 its cursor
static void host_sort(Cpu *c) {
    uint64_t menu = c->x[19];
    int cursor = (int)(uint32_t)c->x[20], first = LD8(menu + MENU_FIRST);
    sort.on = 1, sort.n = 0, sort.reads = 0;
    rt_call(c, MOD_MAIN_BASE + (RT_V143 ? 0x20b7b20 : 0x1a718a4), 4, c->x[0], c->x[1], c->x[2], c->x[3]);
    sort.on = 0;
    int missing = sort.n + first - (int)LD32(LD64(menu + MENU_LIST) + LIST_ENTRIES);
    if (!sort.n || missing < 0 || missing > 1 || (missing && sort.sword < 0)) {
        rt_log("quick menu sort: %d items in %d entries, the cursor goes to the first", sort.n, sort.n + first - missing);
        return;
    }
    sort.next = sort_cursor_after(cursor, first, sort.was, sort.n, missing ? sort.sword : -1), sort.reads = 2;
    rt_log("quick menu sort: %d items, cursor %d -> %d", sort.n, cursor, sort.next);
}

// ldrb w9, [x19, #0x9a], and a little later ldrb w2 from there. The other register is not in use at either place.
static void host_cursor(Cpu *c) { c->x[2] = c->x[9] = sort.reads ? sort.reads--, (uint64_t)sort.next : LD8(c->x[19] + MENU_FIRST); }

__attribute__((constructor)) static void sort_cursor_register(void) {
    rt_register_host(RT_PATCH_PAGE + 0x6d0, host_sort);
    rt_register_host(RT_PATCH_PAGE + 0x6e0, host_order);
    rt_register_host(RT_PATCH_PAGE + 0x6f0, host_cursor);
}

#endif
