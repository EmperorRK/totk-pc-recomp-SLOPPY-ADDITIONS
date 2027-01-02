// Moves and resizes panels of the game's own menus while it runs, by the preset TOTK_UI_LAYOUT names
// (<profile>/layouts/<name>.txt, format in ui_layout.h). Empty: the game's own layout.
//
// Every frame the game walks each visible layout's pane tree (nn::ui2d::Pane's Calculate, main+0xc9cb9c on 1.2.1,
// main+0x593060 on 1.4.3) and computes a pane's global matrix when the pane or one above it changed. Three sites:
//   FORCE  the test for "changed": answers yes for a pane of the preset or of the mirrored HUD (mirror_hud.c), so its matrix is computed afresh
//   AFTER  the instruction after the matrix function's call: the preset's step goes onto that fresh matrix, once
//   TREE   the matrix function's other caller, which updates a tree outside the frame's walk: call, then the same step
// The panes below take the changed matrix as their parent's, and so do the game's hit panes and menu_cursor.c. The
// pane's own values (position, scale, flags) are never written: the game's animations go on underneath, and a panel
// taken out of the preset is forced once more without the step, which leaves the game's own matrix bit for bit.
// The dialogue's size (TOTK_TEXT_SIZE, ui_dialog_panels) goes the same way, with or without a preset.
//
// The panes are found by layout and pane name on the thread that reads the pad (ui_layout_frame). Until a panel has
// been released its slot stays, and the patch set goes off only when no slot is left.
#include "ui_layout.h"

#include <stdatomic.h>

#include "cfg.h"
#include "host.h"
#include "input.h"
#include "inv_cam.h"
#include "layout.h"
#include "mirror_hud.h"
#include "mirror_world.h"
#include "platform/platform.h"
#include "ui_text.h"

#if __has_include("patches.h")
#include "patches.h"
#endif

enum { PANE_PARENT = 0x18, PANE_MTX = 0x70, PANE_NAME = 0xb0, CTX_VIEW = 8 };
enum { SLOTS = 2 * (UI_LAYOUT_MAX + UI_DIALOG_PANELS), FIND_MS = 15, VIEW_MS = 30, VIEW_MAX = 32 };

const UiPanelInfo ui_layout_panels[] = {
    {"Pouch_00", "Pa_SlideList_00", UI_MENU_LE_P_ITEMS},     {"Pouch_00", "N_Info_00", UI_MENU_LE_P_INFO},
    {"Pouch_00", "Pa_HeartGauge_00", UI_MENU_LE_P_HEARTS},   {"Pouch_00", "Pa_Stamina_00", UI_MENU_LE_P_STAMINA},
    {"Pouch_00", "N_EnergyGaugeSet_00", UI_MENU_LE_P_ENERGY}, {"Pouch_00", "N_Align_01", UI_MENU_LE_P_RUPEES},
    {"Pouch_00", "Pa_HaveNum_00", UI_MENU_LE_P_COUNT},       {"Pouch_00", "Pa_RotateGuide_00", UI_MENU_LE_P_ROTATE},
    {"Pouch_00", "Pa_SortWindow_00", UI_MENU_LE_P_SORT},     {"Pouch_00", "Pa_ActionWindow_00", UI_MENU_LE_P_ACTIONS},
};
const int ui_layout_panel_count = sizeof ui_layout_panels / sizeof *ui_layout_panels;

typedef struct {
    _Atomic uint64_t pane;   // 0: not found yet, or the slot is free
    UiPanel p;
    UiPanel applied;         // the values the pane's matrix was last computed with
    int used, release, shown;
    float vanilla[12];       // the matrix before the first step, for the log
} Slot;

static Slot slots[SLOTS];
static PlatMutex lock = PLAT_MUTEX_INIT;         // slots but for the pane pointers' reads in slot_at
static PlatMutex frame_lock = PLAT_MUTEX_INIT;   // one ui_layout_frame at a time
static atomic_int active;                        // slots in use
static atomic_int editing, reload;
static UiPreset shown_preset, dialog;            // what ui_layout_set got last and the dialogue's panels; under lock
static atomic_int grid_home;                     // the armour browser's rows are up: the item grid is in its own place
static PlatMutex view_lock = PLAT_MUTEX_INIT;    // views
static UiPanelView views[VIEW_MAX];
static int n_views;

int ui_layout_available(void) {
    return (rt_game_version == 121 || rt_game_version == 143) && rt_patch_set("ui_layout") >= 0;
}

static void switch_sites(int on) {
    static int set = -2;
    if (set == -2) set = rt_patch_set("ui_layout");
    if (set >= 0 && rt_patch_enabled(set) != on) rt_patch_switch(set, on);
}

static int same_panel(const UiPanel *a, const UiPanel *b) {
    return !strcmp(a->layout, b->layout) && !strcmp(a->pane, b->pane);
}

static void slot_free(Slot *s) {
    atomic_store(&s->pane, 0);
    s->used = 0;
    atomic_fetch_sub(&active, 1);
}

// Gives the slots to the preset's and the dialogue's panels; a pane in both follows the preset. lock held.
static void fill_slots(void) {
    const UiPanel *want[UI_LAYOUT_MAX + UI_DIALOG_PANELS];
    int n = 0;
    for (int k = 0; k < shown_preset.n + dialog.n; k++) {
        const UiPanel *p = k < shown_preset.n ? &shown_preset.panel[k] : &dialog.panel[k - shown_preset.n];
        int twice = 0;
        for (int i = 0; i < n; i++) twice |= same_panel(want[i], p);
        if (!twice && !ui_panel_is_vanilla(p) && ui_panel_ok(p)) want[n++] = p;
    }
    for (int i = 0; i < SLOTS; i++) {
        Slot *s = &slots[i];
        if (!s->used) continue;
        s->release = 1;
        for (int k = 0; k < n; k++)
            if (same_panel(&s->p, want[k])) s->release = 0;
        if (s->release && !atomic_load(&s->pane)) slot_free(s);   // never found: nothing to give back
    }
    for (int k = 0; k < n; k++) {
        const UiPanel *p = want[k];
        Slot *at = NULL;
        for (int i = 0; i < SLOTS; i++)
            if (slots[i].used && same_panel(&slots[i].p, p)) at = &slots[i];
        for (int i = 0; i < SLOTS && !at; i++)
            if (!slots[i].used) {
                at = &slots[i];
                memset(&at->applied, 0, sizeof at->applied);
                at->used = 1, at->release = 0, at->shown = 0;
                atomic_fetch_add(&active, 1);
            }
        if (at) at->p = *p;
    }
}

void ui_layout_set(const UiPreset *preset) {
    if (!ui_layout_available()) return;
    plat_mutex_lock(&lock);
    shown_preset = *preset;
    fill_slots();
    plat_mutex_unlock(&lock);
}

static void dialog_size(void) {
    static int size = 100;   // under frame_lock
    int want = cfg_int("TOTK_TEXT_SIZE");
    want = want < 85 ? 85 : want > 150 ? 150 : want;
    if (want == size) return;
    size = want;
    plat_mutex_lock(&lock);
    ui_dialog_panels(size, &dialog);
    fill_slots();
    plat_mutex_unlock(&lock);
    rt_log("ui layout: the dialogue at %d %%", size);
}

static void load_named(const char *name) {
    static UiPreset preset;   // under frame_lock
    memset(&preset, 0, sizeof preset);
    if (*name) {
        char path[1200], text[UI_LAYOUT_TEXT];
        snprintf(path, sizeof path, "%s/%s.txt", ui_layout_dir(), name);
        FILE *f = ui_preset_name_ok(name) ? fopen(path, "rb") : NULL;
        size_t n = f ? fread(text, 1, sizeof text, f) : 0;
        if (f) fclose(f);
        int bad = 0;
        if (!f) rt_log("ui layout: no preset \"%s\" in the profile's layouts folder; the game's own layout", name);
        else if (n == sizeof text) rt_log("ui layout: preset \"%s\" is too long; the game's own layout", name);
        else {
            text[n] = 0;
            bad = ui_preset_read(text, &preset);
            if (bad) rt_log("ui layout: preset \"%s\", line %d is not valid; the game's own layout", name, bad);
            else rt_log("ui layout: preset \"%s\", %d panels", name, preset.n);
        }
    } else if (atomic_load(&active)) rt_log("ui layout: the game's own layout");
    ui_layout_set(&preset);
}

void ui_layout_reload(void) { atomic_store(&reload, 1); }

void ui_layout_edit(int on) {
    if (atomic_exchange(&editing, on) == on) return;
    plat_mutex_lock(&view_lock);
    n_views = 0;
    plat_mutex_unlock(&view_lock);
}

const char *ui_layout_dir(void) {
    static char dir[1100];
    snprintf(dir, sizeof dir, "%s/layouts", rt_config()->profile);
    return dir;
}

int ui_layout_views(UiPanelView *out, int max) {
    plat_mutex_lock(&view_lock);
    if (!out) {
        int shown = n_views;
        plat_mutex_unlock(&view_lock);
        return shown;
    }
    int n = n_views < max ? n_views : max;
    memcpy(out, views, (size_t)n * sizeof *out);
    plat_mutex_unlock(&view_lock);
    return n;
}

// The values the panel's matrix holds now: its slot's, or vanilla.
static UiPanel applied_at(const UiPanelInfo *in) {
    UiPanel p = {.sx = 1, .sy = 1};
    snprintf(p.layout, sizeof p.layout, "%s", in->layout);
    snprintf(p.pane, sizeof p.pane, "%s", in->pane);
    plat_mutex_lock(&lock);
    for (int i = 0; i < SLOTS; i++)
        if (slots[i].used && slots[i].shown && same_panel(&slots[i].p, &p)) p = slots[i].applied;
    plat_mutex_unlock(&lock);
    return p;
}

static void take_views(void) {
    static UiPanelView now[VIEW_MAX];   // under frame_lock
    int n = 0;
    for (int i = 0; i < ui_layout_panel_count && n < VIEW_MAX; i++) {
        const UiPanelInfo *in = &ui_layout_panels[i];
        UiPanelView *v = &now[n];
        UiPanel before = applied_at(in);
        float box[4], unit[2], origin[2];
        if (!menu_ui_panel_place(in->layout, in->pane, box, unit, origin)) continue;
        v->at = applied_at(in);
        if (memcmp(&before, &v->at, sizeof before)) return;   // the matrix changed while it was read: next time
        v->panel = i;
        v->x0 = box[0], v->y0 = box[1], v->x1 = box[2], v->y1 = box[3];
        v->ux = unit[0], v->uy = unit[1], v->ox = origin[0], v->oy = origin[1];
        n++;
    }
    plat_mutex_lock(&view_lock);
    n_views = atomic_load(&editing) ? n : 0;
    memcpy(views, now, sizeof views);
    plat_mutex_unlock(&view_lock);
}

void ui_layout_frame(void) {
    if (!plat_mutex_trylock(&frame_lock)) return;
    static unsigned seen;
    static int read_once;
    static char name[UI_LAYOUT_NAME];
    int again = atomic_exchange(&reload, 0);
    if ((!read_once || again || cfg_set_version() != seen) && ui_layout_available()) {
        seen = cfg_set_version();
        dialog_size();
        const char *want = cfg_get("TOTK_UI_LAYOUT");
        if (!want || !cfg_bool("TOTK_INVENTORY_PLUS")) want = "";   // the page's switch turns it off with the rest
        if (again || (!read_once ? *want != 0 : strncmp(want, name, sizeof name - 1) != 0)) {
            snprintf(name, sizeof name, "%s", want);
            load_named(name);
        }
        read_once = 1;
    }
    // the rows are drawn over the grid's own place (armor_screen.cpp); the editor needs the grid where it is
    atomic_store(&grid_home, inv_armor_rows() && !atomic_load(&editing));
    static uint64_t next;
    uint64_t now = plat_now_ms();
    if (atomic_load(&active) && now >= next) {
        next = now + FIND_MS;
        menu_ui_look();
        for (int i = 0; i < SLOTS; i++) {
            plat_mutex_lock(&lock);
            int used = slots[i].used;
            UiPanel p = slots[i].p;
            plat_mutex_unlock(&lock);
            if (!used) continue;
            uint64_t pane = menu_ui_pane(p.layout, p.pane);
            plat_mutex_lock(&lock);
            Slot *s = &slots[i];
            if (s->used && same_panel(&s->p, &p) && pane != atomic_load(&s->pane)) {
                // the layout was closed or built anew: the old pane went with it
                if (s->release) slot_free(s);
                else atomic_store(&s->pane, pane), s->shown = 0;
            }
            plat_mutex_unlock(&lock);
        }
    }
    static uint64_t next_view;
    if (atomic_load(&editing) && now >= next_view) {
        next_view = now + VIEW_MS;
        menu_ui_look();
        take_views();
    }
    mirror_hud_frame();
    switch_sites(atomic_load(&active) || mirror_hud_active());   // only here, so a layout set meanwhile is never left switched off
    plat_mutex_unlock(&frame_lock);
}

#ifdef RT_PATCH_PAGE
#define HOST_FORCE (RT_PATCH_PAGE + 0xd40)
#define HOST_AFTER (RT_PATCH_PAGE + 0xd50)
#define HOST_TREE  (RT_PATCH_PAGE + 0xd60)
#define HOST_LINE  (RT_PATCH_PAGE + 0x7f0)

// The slot of a pane, or NULL. Runs for every visible pane, so it looks at the pointers without the lock.
static Slot *slot_at(uint64_t pane) {
    for (int i = 0; i < SLOTS; i++)
        if (atomic_load_explicit(&slots[i].pane, memory_order_relaxed) == pane) return &slots[i];
    return NULL;
}

static const float *parent_matrix(uint64_t pane, uint64_t ctx) {
    uint64_t up = *(uint64_t *)(uintptr_t)(pane + PANE_PARENT);
    return (const float *)(uintptr_t)(up ? up + PANE_MTX : *(uint64_t *)(uintptr_t)(ctx + CTX_VIEW));
}

static void step(uint64_t pane, uint64_t ctx) {
    if (mirror_hud_active()) mirror_hud_step(pane, parent_matrix(pane, ctx), (float *)(uintptr_t)(pane + PANE_MTX));
    Slot *s = slot_at(pane);
    if (!s) return;
    plat_mutex_lock(&lock);
    // the memory may hold another pane by now: the name says so
    if (s->used && atomic_load(&s->pane) == pane &&
        !strncmp((const char *)(uintptr_t)(pane + PANE_NAME), s->p.pane, UI_PANE_NAME - 1)) {
        float *m = (float *)(uintptr_t)(pane + PANE_MTX);
        if (s->release) {
            if (s->shown)
                rt_log("ui layout: %s %s given back, matrix %s its first one (at %.9g %.9g, scale %.9g %.9g)", s->p.layout,
                       s->p.pane, memcmp(m, s->vanilla, sizeof s->vanilla) ? "differs from" : "equals", m[3], m[7], m[0], m[5]);
            slot_free(s);
        } else if (!atomic_load(&grid_home) || strcmp(s->p.pane, "Pa_SlideList_00")) {
            if (!s->shown) memcpy(s->vanilla, m, sizeof s->vanilla);
            ui_panel_apply(&s->p, parent_matrix(pane, ctx), m);
            if (!s->shown)
                rt_log("ui layout: %s %s from %.9g %.9g to %.9g %.9g, scale %.9g %.9g to %.9g %.9g", s->p.layout, s->p.pane,
                       s->vanilla[3], s->vanilla[7], m[3], m[7], s->vanilla[0], s->vanilla[5], m[0], m[5]);
            s->shown = 1;
            s->applied = s->p;
        }
    }
    plat_mutex_unlock(&lock);
}

// orr wN, w3, wN, lsr #4 (N 9 on 1.4.3, 10 on 1.2.1): bit 0 says the matrix needs computing. x19 the pane.
static void force_hook(Cpu *c) {
    int n = rt_game_version == 143 ? 9 : 10;
    uint32_t v = (uint32_t)c->x[3] | (uint32_t)c->x[n] >> 4;
    c->x[n] = v | (slot_at(c->x[19]) != NULL || mirror_hud_has(c->x[19]));
}

// ldrb w8, [x19, #0x58] after the matrix function's call; x21 the calculation's context
static void after_hook(Cpu *c) {
    step(c->x[19], c->x[21]);
    c->x[8] = *(const uint8_t *)(uintptr_t)(c->x[19] + 0x58);
}

// bl <matrix function>(pane, context)
static void tree_hook(Cpu *c) {
    uint64_t pane = c->x[0], ctx = c->x[1];
    rt_call(c, MOD_MAIN_BASE + (rt_game_version == 143 ? 0x10d7538 : 0x4769c), 2, pane, ctx);
    step(pane, ctx);
}

// bl <add a piece>(line, corner, corner, fades, other layer, which line): the line of Hero's Path on the map is no pane. The
// game places it anew every frame, from the middle of the map's screen, and both corners are the caller's own copies.
static void line_hook(Cpu *c) {
    if (mirror_world_on()) mirror_hud_line((float *)(uintptr_t)c->x[1], (float *)(uintptr_t)c->x[2]);
    rt_call(c, MOD_MAIN_BASE + (rt_game_version == 143 ? 0x215dcc8 : 0x1afcbd4), 6, c->x[0], c->x[1], c->x[2], c->x[3], c->x[4], c->x[5]);
}

__attribute__((constructor)) static void ui_layout_register(void) {
    rt_register_host(HOST_FORCE, force_hook);
    rt_register_host(HOST_AFTER, after_hook);
    rt_register_host(HOST_TREE, tree_hook);
    rt_register_host(HOST_LINE, line_hook);
}
#endif
