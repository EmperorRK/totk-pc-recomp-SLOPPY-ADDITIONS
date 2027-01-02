// Menu cursor speed (TOTK_MENU_CURSOR_SPEED). While a direction is held the game's menus move their focus box again and
// again at a pace of their own. Above 1 the held direction is let go for one frame before each faster step, which the game
// takes for a new press. Only where a menu has its box: the map's cursor, the ability wheel and the quick strips, where a
// held button means something else, get the direction as it is.
#include "menu_repeat.h"

#include <math.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "input.h"
#include "input_map.h"
#include "nvn_api.h"
#include "platform/platform.h"

enum { WAIT_MS = 333, EVERY_MS = 67 };   // the game's own pace, measured: a second step after 333 ms, then one each 67 ms

int menu_repeat_step(MenuRepeat *r, uint64_t now, uint64_t frame, int direction, double speed) {
    if (direction != r->held || !direction) {
        *r = (MenuRepeat){.held = direction, .next = (double)now + WAIT_MS / speed};
        return 0;
    }
    if (r->gap && frame == r->gap) return 1;
    // Let go for one frame and held for one at least, or the game would not see a press: 30 steps a second at 60 fps
    if ((double)now < r->next || frame < r->gap + 2) return 0;
    r->gap = frame;
    r->next = fmax(r->next + EVERY_MS / speed, (double)now);   // a late frame is made up for by no burst
    return 1;
}

enum { PUSHED = 16384 };
#define BIT(b) (1ull << (b))

static int direction_of(uint64_t b, const int32_t s[2]) {
    int x = (b >> B_RIGHT & 1 || s[0] > PUSHED) - (b >> B_LEFT & 1 || s[0] < -PUSHED);
    int y = (b >> B_UP & 1 || s[1] > PUSHED) - (b >> B_DOWN & 1 || s[1] < -PUSHED);
    return x && y ? 0 : x < 0 ? 1 : x > 0 ? 2 : y > 0 ? 3 : y < 0 ? 4 : 0;   // a slanted stick stays the game's
}

void menu_repeat_poll(uint64_t *buttons, int32_t left[2]) {
    static MenuRepeat r;
    static int logging = -1;
    if (logging < 0) { const char *e = cfg_get("TOTK_MENU_REPEAT_LOG"); logging = e && !strcmp(e, "1"); }   // environment only
    double speed = cfg_double("TOTK_MENU_CURSOR_SPEED");
    int direction = direction_of(*buttons, left);
    if (!(speed > 1) && !logging) return;
    if (!direction) {
        r.held = 0;
        return;
    }
    char screen[48];
    uint64_t node;
    if (!menu_ui_focus(screen, sizeof screen, &node) || !strncmp(screen, "ShortCut", 8)) direction = 0;
    static uint64_t last;
    if (logging && direction && node != last) rt_log("menu repeat: %llu ms, box of %s at %llx", (unsigned long long)plat_now_ms(), screen, (unsigned long long)node);
    last = node;
    if (!(speed > 1) || !menu_repeat_step(&r, plat_now_ms(), __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED), direction, speed)) return;
    *buttons &= ~(BIT(B_LEFT) | BIT(B_UP) | BIT(B_RIGHT) | BIT(B_DOWN) | BIT(B_SL_LEFT) | BIT(B_SL_LEFT + 1) | BIT(B_SL_LEFT + 2) | BIT(B_SL_LEFT + 3));
    left[0] = left[1] = 0;
}
