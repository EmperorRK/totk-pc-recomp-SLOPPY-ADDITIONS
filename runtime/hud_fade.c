// Dynamic HUD (TOTK_DYNAMIC_HUD): the parts of the HUD that are always there fade out after TOTK_DYNAMIC_HUD_DELAY seconds
// in which nothing happened, and come back at once when Link's hearts change or the player aims, guards, fights or reaches
// for an ability or a quick menu. What the game shows for a reason (button prompts, popups, the stamina wheel, bosses)
// is not touched. With few hearts left the hearts stay.
//
// A part is faded by the alpha of its pane in the live layout, multiplied by what the game has there: an alpha that is not
// the one written last is the game's own new one. A pane is searched for again when its screen or its layout is another,
// and twice a second.
#include "hud_fade.h"

#include <string.h>

#include "actors.h"
#include "cfg.h"
#include "cfg_live.h"
#include "host.h"
#include "input.h"
#include "input_map.h"
#include "platform/platform.h"

enum { IN_MS = 120, OUT_MS = 700, STEP_MS = 100, LOOK_MS = 500 };   // a longer gap (a loading screen) fades no faster than STEP_MS

static float toward(float v, int up, unsigned ms) {
    v += up ? (float)ms / IN_MS : -(float)ms / OUT_MS;
    return v < 0 ? 0 : v > 1 ? 1 : v;
}

void hud_fade_step(HudFade *f, uint64_t now, unsigned delay, int wanted, int life, int max) {
    unsigned ms = now - f->at < STEP_MS ? (unsigned)(now - f->at) : STEP_MS;
    int first = !f->at, changed = f->known && max > 0 && (life != f->life || max != f->max);
    f->at = now;
    if (max > 0) f->life = life, f->max = max, f->known = 1;
    if (first) f->shown = f->hearts = 1;
    if (first || wanted || changed) f->busy = now;
    int on = now - f->busy < delay, low = max > 0 && life * 4 <= max;
    f->shown = toward(f->shown, on, ms);
    f->hearts = toward(f->hearts, on || low, ms);
}

// ---- the game's panes

enum { SCREEN_LAYOUT = 0x28, PANE_FLAGS = 0x58, PANE_ALPHA = 0x59, FOR_CHILDREN = 2, CHANGED = 0x10 };   // FOR_CHILDREN: the alpha counts for what is in the pane too

static struct Part {
    const char *screen, *name;
    int hearts;
    uint64_t pane, layout, looked;   // looked: ms
    uint8_t own, set, flags;   // the game's alpha and flags, the alpha written last
    uint8_t faded;   // not as the game has it, also while its screen is closed
} parts[] = {
    {"PlayerStatus_00", "Pa_HeartGauge_00", 1},
    {"PlayerStatus_00", "N_CrossButton_00"}, {"PlayerStatus_00", "N_LButton_00"},
    {"EnvironmentInfo_00", "N_Time_00"}, {"EnvironmentInfo_00", "N_Weather_00"}, {"EnvironmentInfo_00", "N_Noise_00"},
    {"EnvironmentInfo_00", "N_Sensor_00"}, {"EnvironmentInfo_00", "N_Sensor_01"}, {"EnvironmentInfo_00", "N_Temp_00"},
    {"AppMap_00", "N_Cut_00"}, {"AppMap_00", "N_Cut_01"}, {"AppMap_00", "N_Cut_02"}, {"AppMap_00", "N_Cut_03"},
};
enum { PARTS = sizeof parts / sizeof *parts };

static void fade(struct Part *p, uint64_t screen, uint64_t ms, float by) {
    uint64_t layout = 0, pane = p->pane;
    if (!screen || !plat_mem_read(screen + SCREEN_LAYOUT, &layout, sizeof layout)) layout = 0;
    if (!layout) pane = 0;
    else if (layout != p->layout || ms - p->looked >= LOOK_MS) pane = menu_ui_find(screen, NULL, p->name), p->looked = ms;
    p->layout = layout;
    uint8_t now[2];
    if (!pane || !plat_mem_read(pane + PANE_FLAGS, now, sizeof now)) return;   // p->pane stays: it may come back as it was left, faded
    if (pane != p->pane || now[1] != p->set) p->own = now[1];
    if (pane != p->pane) p->flags = now[0];
    p->pane = pane;
    uint8_t alpha = (uint8_t)((float)p->own * by + .5f);
    uint8_t flags = by < 1 ? now[0] | FOR_CHILDREN : (uint8_t)((now[0] & ~FOR_CHILDREN) | (p->flags & FOR_CHILDREN));
    p->set = alpha, p->faded = by < 1;
    if (alpha == now[1] && flags == now[0]) return;
    *(volatile uint8_t *)(uintptr_t)(pane + PANE_ALPHA) = alpha;
    *(volatile uint8_t *)(uintptr_t)(pane + PANE_FLAGS) = flags | CHANGED;
}

#define BIT(b) (1ull << (b))

void hud_fade_poll(uint64_t buttons) {
    static CfgLiveBool on = {.name = "TOTK_DYNAMIC_HUD"};
    static HudFade f;
    int want = cfg_live_bool(&on) && actors_supported();
    if (!want) f = (HudFade){.shown = 1, .hearts = 1};
    else {
        ActorLink l = {0};
        actors_want(ACTORS_LINK);
        if (!actors_link(&l)) l.life_max = 0;
        // Y strikes, ZL guards and locks on, ZR draws the bow, R throws; L and the D-pad open what the corner shows
        const uint64_t calls = BIT(B_Y) | BIT(B_L) | BIT(B_R) | BIT(B_ZL) | BIT(B_ZR) | BIT(B_LEFT) | BIT(B_UP) | BIT(B_RIGHT) | BIT(B_DOWN);
        unsigned delay = (unsigned)(cfg_double("TOTK_DYNAMIC_HUD_DELAY") * 1000);
        int menu = menu_ui_over() & MENU_UI_OVER_MENU;   // the full map is the minimap's layout
        hud_fade_step(&f, plat_now_ms(), delay, menu || buttons & calls, l.life + l.life_extra, l.life_max);
        if (menu) f.shown = f.hearts = 1;
    }
    const char *of = "";
    uint64_t screen = 0, now = plat_now_ms();
    for (int i = 0; i < PARTS; i++) {
        if (!want && !parts[i].faded) continue;   // off: a part whose screen is closed is given back when it opens
        if (strcmp(of, parts[i].screen)) screen = menu_ui_open_screen(of = parts[i].screen);
        fade(&parts[i], screen, now, parts[i].hearts ? f.hearts : f.shown);
    }
}
