// The half of the mouse that is the same for every window system (input_wsys.h): who wants it held, and what it did since
// somebody last asked.
#include <math.h>

#include "gameplay_tweaks.h"
#include "input.h"
#include "input_wsys.h"
#include "platform/platform.h"

// Escape is remembered apart: it opens the menu, and closing the menu undoes it. A mouse the player let go of on
// purpose stays free until a click in the window or the cursor key.
enum { HOLD, FREE_FOR_MENU, FREE_BY_CHOICE };
static volatile int32_t wish, held;
static volatile uint32_t times_held;

static volatile int32_t moved_x, moved_y, travel, wheel;   // whole counts; the wheel in 1/120 notch
static double part_x, part_y, part_travel, part_wheel;     // what is left over: the window's thread only

void mouse_wish_escape(void) { plat_cas32(&wish, FREE_FOR_MENU, HOLD); }
void mouse_wish_key(void) { plat_xchg32(&wish, wish == HOLD ? FREE_BY_CHOICE : HOLD); }
void mouse_wish_outside(void) { plat_xchg32(&wish, FREE_BY_CHOICE); }
void mouse_wish_inside(void) { plat_xchg32(&wish, HOLD); }
void ikb_menu_closed(void) { plat_cas32(&wish, HOLD, FREE_FOR_MENU); }
int mouse_wished_free(void) { return wish != HOLD; }
int input_cursor_released(void) { return mouse_wished_free(); }

void mouse_is_held(int now) {
    if (now && !held) {
        plat_xchg32(&moved_x, 0);
        plat_xchg32(&moved_y, 0);
        part_x = part_y = 0;
        __atomic_add_fetch(&times_held, 1, __ATOMIC_RELEASE);
    }
    plat_xchg32(&held, now);
    if (!now) gameplay_tweaks_reset();
}

int ikb_captured(void) { return __atomic_load_n(&held, __ATOMIC_ACQUIRE); }
unsigned ikb_capture_generation(void) { return __atomic_load_n(&times_held, __ATOMIC_ACQUIRE); }

// Adds amount to *total in whole counts and keeps the rest in *part. A hair below a whole one is one: three thirds of a
// notch must not come out as less.
static void count_up(volatile int32_t *total, double *part, double amount) {
    *part += amount;
    double whole = trunc(*part + copysign(1e-3, *part));
    *part -= whole;
    if (whole != 0) plat_add32(total, (int32_t)whole);
}

void mouse_moved(double dx, double dy) {
    count_up(&travel, &part_travel, fabs(dx) + fabs(dy));
    if (!held) return;
    count_up(&moved_x, &part_x, dx);
    count_up(&moved_y, &part_y, dy);
}

void mouse_wheeled(double turned) { count_up(&wheel, &part_wheel, turned); }

void ikb_mouse_take(int32_t *dx, int32_t *dy) {
    *dx = plat_xchg32(&moved_x, 0);
    *dy = plat_xchg32(&moved_y, 0);
}

uint32_t ikb_mouse_travel(void) { return (uint32_t)travel; }

int32_t ikb_wheel_take(void) {
    int32_t notches = plat_cas32(&wheel, 0, 0) / 120;
    if (notches) plat_add32(&wheel, -notches * 120);   // what turned meanwhile and the started notch stay
    return notches;
}

int cursor_art_size(double scale) { return (int)lrint(fmin(fmax(32 * scale, 32), 128)); }
