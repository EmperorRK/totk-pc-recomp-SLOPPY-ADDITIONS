// Clean-room mouse pointer and Nintendo eui / nn::ui2d menu introspection for TotK (1.2.1 and 1.4.3).
//
// Reads the live eui::ScreenMgr, eui::BoxCursorMgr, eui::Screen, eui::AnimButton, and nn::ui2d::Pane objects in guest
// memory on the game thread (called from ov_input.c via input.c) without invoking guest code or rendering anything:
// - Releases mouse capture and shows the pointer while a menu with an active focus box is open and KBM was used last.
// - Hit-tests focusable buttons against the pointer (falling back to parts-layout root panes when hit panes lie
//   off-viewport) and writes the three eui focus-reservation fields so BoxCursorControl moves the highlight natively.
// - Reports open map, dialogue, ability wheel, D-pad strip, and Purah Pad camera screens for input.c, gameplay_tweaks.c,
//   quicksave.c, and m1_wear.c durability overlays.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "cfg.h"
#include "gameplay_tweaks.h"
#include "gfx.h"
#include "host.h"
#include "input.h"
#include "input_map.h"
#include "input_wsys.h"
#include "layout.h"
#include "platform/platform.h"

// Verified eui::ScreenMgr::sInstance offsets and main image spans (1.2.1 and 1.4.3).
enum {
    SCREEN_MGR_OFF_143 = 0x3acf960,
    SCREEN_MGR_OFF_121 = 0x471ae40,
    MAIN_SPAN_143      = 0x3adf000,
    MAIN_SPAN_121      = 0x472b000,
};

// Nintendo eui / nn::ui2d guest object field offsets.
enum {
    // eui::ScreenMgr
    EUI_SM_COUNT        = 0x008,
    EUI_SM_SCREENS      = 0x010,
    EUI_SM_BOX_MGR      = 0x3f8,
    // eui::BoxCursorMgr & BoxCursorControl
    EUI_BM_CONTROLS     = 0x028,
    EUI_CTL_ACTIVE      = 0x058,
    EUI_CTL_RESERVED    = 0x060,
    // eui::Screen
    EUI_SCR_LAYOUT      = 0x028,
    EUI_SCR_DRAW_INFO   = 0x060,
    EUI_SCR_NODE_LIST   = 0x080,   // sead::OffsetList (head {prev, next}, offset at +0x14)
    EUI_SCR_RESERVED    = 0x150,
    EUI_SCR_STATE       = 0x16e,
    EUI_SCR_REQ_BITS    = 0x175,
    EUI_SCR_STATE_OPEN  = 2,
    // eui::BoxCursorNode & AnimButton
    EUI_NODE_BUTTON     = 0x018,
    EUI_NODE_SCREEN     = 0x020,
    EUI_BTN_LAYOUT      = 0x020,
    EUI_BTN_FLAGS       = 0x040,
    EUI_BTN_HIT_PANE    = 0x058,
    EUI_BTN_ACTIVE_MASK = 0x20010u,
    // nn::ui2d::DrawInfo & Layout
    UI2D_DI_PROJ        = 0x010,
    UI2D_DI_VIEW        = 0x050,
    UI2D_LYT_ROOT       = 0x018,
    UI2D_LYT_SIZE       = 0x028,
    UI2D_LYT_NAME       = 0x030,
    // nn::ui2d::Pane
    UI2D_PANE_LINK      = 0x008,
    UI2D_PANE_PARENT    = 0x018,
    UI2D_PANE_CHILDREN  = 0x020,
    UI2D_PANE_SIZE      = 0x050,
    UI2D_PANE_FLAGS     = 0x058,
    UI2D_PANE_ALPHA     = 0x059,
    UI2D_PANE_ORIGIN    = 0x05b,
    UI2D_PANE_GLB_MTX   = 0x070,
    UI2D_PANE_NAME      = 0x0b0,
    UI2D_PANE_NAME_LEN  = 24,
};

#define POINTER_DEADZONE_UNITS 6.0f
#define DIALOGUE_LAYOUT        "MessageDialog_00"
#define DIALOGUE_GRACE_MS      500u
#define FOCUS_GAP_GRACE_MS     300u
#define CLICK_HOLD_MS          60u
#define CLICK_PENDING_MS       300u
#define SCREEN_SCAN_MS         100u
#define MAX_SCREEN_NODES       512

static uint64_t g_main_begin, g_main_end;

static void init_main_bounds(void) {
    if (!g_main_begin) {
        g_main_begin = MOD_MAIN_BASE;
        g_main_end = MOD_MAIN_BASE + (RT_V143 ? (uint64_t)MAIN_SPAN_143 : (uint64_t)MAIN_SPAN_121);
    }
}

static int guest_ptr_ok(uint64_t addr, uint64_t len) {
    return addr >= 0x10000ull && addr < (1ull << 47) && (addr & 7ull) == 0 && mem_guest_readable(addr, len);
}

static uint64_t guest_u64(uint64_t addr) {
    uint64_t v = 0;
    memcpy(&v, (const void *)(uintptr_t)addr, sizeof v);
    return v;
}

static uint32_t guest_u32(uint64_t addr) {
    uint32_t v = 0;
    memcpy(&v, (const void *)(uintptr_t)addr, sizeof v);
    return v;
}

static uint8_t guest_u8(uint64_t addr) {
    return *(const volatile uint8_t *)(uintptr_t)addr;
}

static float guest_f32(uint64_t addr) {
    float v = 0.0f;
    memcpy(&v, (const void *)(uintptr_t)addr, sizeof v);
    return v;
}

static int valid_eui_object(uint64_t ptr, uint64_t min_bytes) {
    if (!guest_ptr_ok(ptr, min_bytes)) return 0;
    uint64_t vtbl = guest_u64(ptr);
    return vtbl >= g_main_begin && vtbl < g_main_end;
}

// ---- nn::ui2d pane visibility, bounding box, and viewport projection ----

typedef struct {
    float cx, cy, hw, hh;
} PaneBox;

typedef struct {
    int valid;
    float view[12];
    float proj[16];
} ScreenXform;

typedef struct {
    float lx, ly;            // pointer in layout units (origin centre, +y up)
    float ndc_x, ndc_y;      // pointer in normalized device coordinates (-1..+1)
    const ScreenXform *xf;   // non-NULL only when DrawInfo departs from centred 1:1 layout space
} CursorRay;

static int pane_is_visible(uint64_t pane) {
    if (!guest_ptr_ok(pane, UI2D_PANE_GLB_MTX + 0x20)) return 0;
    if (!(guest_u8(pane + UI2D_PANE_FLAGS) & 1u) || guest_u8(pane + UI2D_PANE_ALPHA) == 0) return 0;
    uint64_t cur = guest_u64(pane + UI2D_PANE_PARENT);
    for (int depth = 0; cur != 0; depth++) {
        if (depth >= 64 || !guest_ptr_ok(cur, UI2D_PANE_GLB_MTX)) return 0;
        uint8_t flags = guest_u8(cur + UI2D_PANE_FLAGS);
        if (!(flags & 1u)) return 0;
        if (guest_u8(cur + UI2D_PANE_ALPHA) == 0 && (flags & 2u)) return 0;
        cur = guest_u64(cur + UI2D_PANE_PARENT);
    }
    return 1;
}

static PaneBox pane_get_box(uint64_t pane) {
    float w = guest_f32(pane + UI2D_PANE_SIZE);
    float h = guest_f32(pane + UI2D_PANE_SIZE + 4);
    float sx = guest_f32(pane + UI2D_PANE_GLB_MTX);
    float sy = guest_f32(pane + UI2D_PANE_GLB_MTX + 0x14);
    PaneBox b;
    b.hw = fabsf(w * sx) * 0.5f;
    b.hh = fabsf(h * sy) * 0.5f;
    b.cx = guest_f32(pane + UI2D_PANE_GLB_MTX + 0x0c);
    b.cy = guest_f32(pane + UI2D_PANE_GLB_MTX + 0x1c);
    uint8_t origin = guest_u8(pane + UI2D_PANE_ORIGIN);
    uint8_t ox = origin & 3u, oy = (origin >> 2) & 3u;
    if (ox == 1) b.cx += b.hw;
    else if (ox == 2) b.cx -= b.hw;
    if (oy == 1) b.cy -= b.hh;
    else if (oy == 2) b.cy += b.hh;
    return b;
}

static ScreenXform read_screen_xform(uint64_t scr) {
    ScreenXform xf = {0};
    uint64_t di = guest_u64(scr + EUI_SCR_DRAW_INFO);
    if (!guest_ptr_ok(di, UI2D_DI_VIEW + sizeof xf.view)) return xf;
    memcpy(xf.proj, (const void *)(uintptr_t)(di + UI2D_DI_PROJ), sizeof xf.proj);
    memcpy(xf.view, (const void *)(uintptr_t)(di + UI2D_DI_VIEW), sizeof xf.view);
    for (int i = 0; i < 16; i++)
        if (!isfinite(xf.proj[i])) return xf;
    for (int i = 0; i < 12; i++)
        if (!isfinite(xf.view[i])) return xf;
    xf.valid = xf.proj[0] != 0.0f && xf.proj[5] != 0.0f &&
               fabsf(xf.proj[1]) < 1e-5f && fabsf(xf.proj[4]) < 1e-5f &&
               fabsf(xf.view[1]) < 1e-4f && fabsf(xf.view[4]) < 1e-4f;
    return xf;
}

static int project_to_ndc(const ScreenXform *xf, float x, float y, float *nx, float *ny) {
    float vx = xf->view[0] * x + xf->view[1] * y + xf->view[3];
    float vy = xf->view[4] * x + xf->view[5] * y + xf->view[7];
    float vz = xf->view[8] * x + xf->view[9] * y + xf->view[11];
    float cx = xf->proj[0] * vx + xf->proj[1] * vy + xf->proj[2] * vz + xf->proj[3];
    float cy = xf->proj[4] * vx + xf->proj[5] * vy + xf->proj[6] * vz + xf->proj[7];
    float cw = xf->proj[12] * vx + xf->proj[13] * vy + xf->proj[14] * vz + xf->proj[15];
    if (!(fabsf(cw) > 1e-6f)) return 0;
    *nx = cx / cw;
    *ny = cy / cw;
    return 1;
}

static int xform_is_centred(const ScreenXform *xf, float lw, float lh) {
    float cx, cy, rx, ry;
    if (!project_to_ndc(xf, 0.0f, 0.0f, &cx, &cy)) return 1;
    if (!project_to_ndc(xf, lw * 0.5f, lh * 0.5f, &rx, &ry)) return 1;
    return fabsf(cx) < 0.01f && fabsf(cy) < 0.01f && fabsf(rx - 1.0f) < 0.01f && fabsf(ry - 1.0f) < 0.01f;
}

static int pane_contains_cursor(uint64_t pane, const CursorRay *ray) {
    if (!pane_is_visible(pane)) return 0;
    PaneBox b = pane_get_box(pane);
    if (!ray->xf) {
        return ray->lx >= b.cx - b.hw && ray->lx <= b.cx + b.hw &&
               ray->ly >= b.cy - b.hh && ray->ly <= b.cy + b.hh;
    }
    float x0, y0, x1, y1;
    if (!project_to_ndc(ray->xf, b.cx - b.hw, b.cy - b.hh, &x0, &y0) ||
        !project_to_ndc(ray->xf, b.cx + b.hw, b.cy + b.hh, &x1, &y1))
        return 0;
    return ray->ndc_x >= fminf(x0, x1) && ray->ndc_x <= fmaxf(x0, x1) &&
           ray->ndc_y >= fminf(y0, y1) && ray->ndc_y <= fmaxf(y0, y1);
}

// ---- eui::ScreenMgr, focus box, and button list introspection ----

typedef struct {
    uint64_t control;
    uint64_t node;
    uint64_t screen;
} ActiveFocus;

static uint64_t get_screen_mgr(void) {
    uint64_t off = RT_V143 ? (uint64_t)SCREEN_MGR_OFF_143 : (rt_game_version == 121 ? (uint64_t)SCREEN_MGR_OFF_121 : 0);
    if (!off) return 0;
    init_main_bounds();
    if (!guest_ptr_ok(MOD_MAIN_BASE + off, 8)) return 0;
    uint64_t sm = guest_u64(MOD_MAIN_BASE + off);
    return valid_eui_object(sm, EUI_SM_BOX_MGR + 8) ? sm : 0;
}

static void read_layout_name(uint64_t layout_owner, uint64_t layout_off, char *out, size_t cap) {
    snprintf(out, cap, "?");
    uint64_t lyt = guest_u64(layout_owner + layout_off);
    uint64_t str = guest_ptr_ok(lyt, UI2D_LYT_NAME + 8) ? guest_u64(lyt + UI2D_LYT_NAME) : 0;
    if (str < 0x10000ull || str >= (1ull << 47) || !mem_guest_readable(str, cap)) return;
    memcpy(out, (const void *)(uintptr_t)str, cap - 1);
    out[cap - 1] = 0;
    for (char *p = out; *p; p++) {
        if ((unsigned char)*p < 0x20 || (unsigned char)*p > 0x7e) {
            *p = 0;
            break;
        }
    }
}

static void screen_layout_name(uint64_t scr, char *out, size_t cap) {
    read_layout_name(scr, EUI_SCR_LAYOUT, out, cap);
}

static void screen_layout_dims(uint64_t scr, float *lw, float *lh) {
    *lw = 1920.0f;
    *lh = 1080.0f;
    uint64_t lyt = guest_u64(scr + EUI_SCR_LAYOUT);
    if (!guest_ptr_ok(lyt, UI2D_LYT_SIZE + 8)) return;
    float w = guest_f32(lyt + UI2D_LYT_SIZE);
    float h = guest_f32(lyt + UI2D_LYT_SIZE + 4);
    if (w >= 64.0f && w <= 8192.0f && h >= 64.0f && h <= 8192.0f) {
        *lw = w;
        *lh = h;
    }
}

static ActiveFocus read_active_focus(void) {
    ActiveFocus none = {0};
    uint64_t sm = get_screen_mgr();
    uint64_t bm = sm ? guest_u64(sm + EUI_SM_BOX_MGR) : 0;
    if (!guest_ptr_ok(bm, EUI_BM_CONTROLS + 16)) return none;
    for (int slot = 0; slot < 2; slot++) {
        uint64_t ctl = guest_u64(bm + EUI_BM_CONTROLS + 8ull * (uint64_t)slot);
        if (!guest_ptr_ok(ctl, EUI_CTL_RESERVED + 8)) continue;
        uint64_t node = guest_u64(ctl + EUI_CTL_ACTIVE);
        if (!guest_ptr_ok(node, EUI_NODE_SCREEN + 8)) continue;
        uint64_t scr = guest_u64(node + EUI_NODE_SCREEN);
        if (!valid_eui_object(scr, EUI_SCR_REQ_BITS + 1) || guest_u8(scr + EUI_SCR_STATE) != EUI_SCR_STATE_OPEN)
            continue;
        return (ActiveFocus){ctl, node, scr};
    }
    return none;
}

static int collect_screen_buttons(uint64_t scr, uint64_t *nodes, uint64_t *buttons) {
    uint64_t head = scr + EUI_SCR_NODE_LIST;
    int32_t link_off = (int32_t)guest_u32(head + 0x14);
    if (link_off < 0 || link_off > 0x40) return 0;
    int count = 0;
    for (uint64_t link = guest_u64(head + 8); link != head && count < MAX_SCREEN_NODES; link = guest_u64(link + 8)) {
        if (!guest_ptr_ok(link, 16)) break;
        uint64_t nd = link - (uint64_t)link_off;
        if (!guest_ptr_ok(nd, EUI_NODE_SCREEN + 8)) continue;
        uint64_t btn = guest_u64(nd + EUI_NODE_BUTTON);
        if (!guest_ptr_ok(btn, EUI_BTN_HIT_PANE + 8)) continue;
        nodes[count] = nd;
        buttons[count] = btn;
        count++;
    }
    return count;
}

static int button_is_enabled(uint64_t btn) {
    return (guest_u32(btn + EUI_BTN_FLAGS) & EUI_BTN_ACTIVE_MASK) == EUI_BTN_ACTIVE_MASK;
}

static uint64_t button_root_pane(uint64_t btn) {
    uint64_t lyt = guest_u64(btn + EUI_BTN_LAYOUT);
    return guest_ptr_ok(lyt, UI2D_LYT_ROOT + 8) ? guest_u64(lyt + UI2D_LYT_ROOT) : 0;
}

static int hit_panes_off_viewport(int count, const uint64_t *buttons, float lw, float lh, const ScreenXform *xf) {
    int checked = 0;
    for (int i = 0; i < count; i++) {
        if (!button_is_enabled(buttons[i])) continue;
        uint64_t hp = guest_u64(buttons[i] + EUI_BTN_HIT_PANE);
        if (!guest_ptr_ok(hp, UI2D_PANE_GLB_MTX + 0x20) || !pane_is_visible(hp)) continue;
        PaneBox b = pane_get_box(hp);
        float nx, ny;
        int inside = xf ? (project_to_ndc(xf, b.cx, b.cy, &nx, &ny) && fabsf(nx) <= 1.0f && fabsf(ny) <= 1.0f)
                        : (fabsf(b.cx) <= lw * 0.5f && fabsf(b.cy) <= lh * 0.5f);
        checked++;
        if (inside) return 0;
    }
    return checked > 0;
}

static uint64_t pick_hovered_node(int count, const uint64_t *nodes, const uint64_t *buttons,
                                  const CursorRay *ray, float lw, float lh) {
    if (!hit_panes_off_viewport(count, buttons, lw, lh, ray->xf)) {
        for (int i = 0; i < count; i++) {
            if (button_is_enabled(buttons[i]) && pane_contains_cursor(guest_u64(buttons[i] + EUI_BTN_HIT_PANE), ray))
                return nodes[i];
        }
        return 0;
    }
    uint64_t best_node = 0;
    float best_d2 = 1e30f;
    for (int i = 0; i < count; i++) {
        if (!button_is_enabled(buttons[i])) continue;
        uint64_t rp = button_root_pane(buttons[i]);
        if (!rp || !pane_contains_cursor(rp, ray)) continue;
        PaneBox b = pane_get_box(rp);
        float dx = b.cx - ray->lx, dy = b.cy - ray->ly;
        float d2 = dx * dx + dy * dy;
        if (d2 < best_d2) {
            best_d2 = d2;
            best_node = nodes[i];
        }
    }
    return best_node;
}

static void request_box_focus(const ActiveFocus *f, uint64_t target_node) {
    memcpy((void *)(uintptr_t)(f->control + EUI_CTL_RESERVED), &target_node, sizeof target_node);
    memcpy((void *)(uintptr_t)(f->screen + EUI_SCR_RESERVED), &target_node, sizeof target_node);
    __atomic_fetch_or((uint8_t *)(uintptr_t)(f->screen + EUI_SCR_REQ_BITS), (uint8_t)4u, __ATOMIC_SEQ_CST);
}

// ---- Cached config bits and open-screen census ----

enum { CFG_BIT_CURSOR = 1, CFG_BIT_DIALOGUE = 2, CFG_BIT_LOG = 4 };

static int cursor_cfg_bits(void) {
    static uint64_t cached;
    unsigned ver = cfg_version();
    uint64_t cur = __atomic_load_n(&cached, __ATOMIC_ACQUIRE);
    if ((cur >> 8) == (uint64_t)ver + 1u) return (int)(cur & 0xffu);
    const char *mc = cfg_get("TOTK_MENU_CURSOR");
    const char *inp = cfg_get("TOTK_INPUT");
    const char *lg = cfg_get("TOTK_MENU_CURSOR_LOG");
    int input_off = inp && !strcmp(inp, "none");
    int bits = 0;
    if (!input_off && !(mc && !strcmp(mc, "0"))) bits |= CFG_BIT_CURSOR;
    if (!input_off && cfg_bool("TOTK_DIALOGUE_CLICK")) bits |= CFG_BIT_DIALOGUE;
    if (lg && !strcmp(lg, "1")) bits |= CFG_BIT_LOG;
    __atomic_store_n(&cached, (((uint64_t)ver + 1u) << 8) | (uint64_t)bits, __ATOMIC_RELEASE);
    return bits;
}

static volatile uint64_t g_dialogue_scr, g_wheel_scr, g_strip_scr;

static int screen_in_mgr(uint64_t scr) {
    uint64_t sm = get_screen_mgr();
    if (!sm) return 0;
    int32_t count = (int32_t)guest_u32(sm + EUI_SM_COUNT);
    uint64_t arr = guest_u64(sm + EUI_SM_SCREENS);
    if (count <= 0 || count > 1024 || !guest_ptr_ok(arr, 8ull * (uint64_t)count)) return 0;
    for (int32_t i = 0; i < count; i++)
        if (guest_u64(arr + 8ull * (uint64_t)i) == scr) return 1;
    return 0;
}

static int cached_screen_is_open(const char *expected, volatile uint64_t *slot) {
    uint64_t scr = __atomic_load_n(slot, __ATOMIC_RELAXED);
    if (!scr) return 0;
    if (!valid_eui_object(scr, EUI_SCR_REQ_BITS + 1) || !screen_in_mgr(scr)) {
        __atomic_store_n(slot, 0, __ATOMIC_RELAXED);
        return 0;
    }
    if (guest_u8(scr + EUI_SCR_STATE) != EUI_SCR_STATE_OPEN) return 0;
    char nm[48];
    screen_layout_name(scr, nm, sizeof nm);
    if (strcmp(nm, expected) != 0) {
        __atomic_store_n(slot, 0, __ATOMIC_RELAXED);
        return 0;
    }
    return 1;
}

static int scan_open_screens(int *out_strip, int *out_camera) {
    *out_strip = 0;
    *out_camera = 0;
    uint64_t sm = get_screen_mgr();
    if (!sm) return 0;
    int32_t count = (int32_t)guest_u32(sm + EUI_SM_COUNT);
    uint64_t arr = guest_u64(sm + EUI_SM_SCREENS);
    if (count <= 0 || count > 1024 || !guest_ptr_ok(arr, 8ull * (uint64_t)count)) return 0;

    int verbose = (cursor_cfg_bits() & CFG_BIT_LOG) != 0;
    int has_pad = 0, has_map = 0, has_bg = 0, has_cam = 0;
    char names_buf[1024];
    size_t pos = 0;
    uint64_t sig = 1469598103934665603ull;

    for (int32_t i = 0; i < count; i++) {
        uint64_t scr = guest_u64(arr + 8ull * (uint64_t)i);
        if (!valid_eui_object(scr, EUI_SCR_REQ_BITS + 1) || guest_u8(scr + EUI_SCR_STATE) != EUI_SCR_STATE_OPEN)
            continue;
        char nm[48];
        screen_layout_name(scr, nm, sizeof nm);
        if (!strcmp(nm, "AppMenuOverlay_00")) has_pad = 1;
        else if (!strcmp(nm, "AppMap_00")) has_map = 1;
        else if (!strcmp(nm, "AppMenuBG_00")) has_bg = 1;
        else if (!strcmp(nm, "CameraPointer_00")) has_cam = 1;
        else if (!strcmp(nm, DIALOGUE_LAYOUT)) __atomic_store_n(&g_dialogue_scr, scr, __ATOMIC_RELAXED);
        else if (!strcmp(nm, "ShortCutMainItem_00")) __atomic_store_n(&g_wheel_scr, scr, __ATOMIC_RELAXED);
        else if (!strcmp(nm, "ShortCut_00")) {
            *out_strip = 1;
            __atomic_store_n(&g_strip_scr, scr, __ATOMIC_RELAXED);
        }
        if (verbose) {
            for (const char *c = nm; *c; c++) sig = (sig ^ (uint8_t)*c) * 1099511628211ull;
            if (pos + 64 < sizeof names_buf)
                pos += (size_t)snprintf(names_buf + pos, sizeof names_buf - pos, "%s%s", pos ? " " : "", nm);
        }
    }
    static uint64_t last_sig;
    static int log_count;
    if (verbose && sig != last_sig && log_count < 200) {
        last_sig = sig;
        log_count++;
        rt_log("menu_cursor: open screens: %s", names_buf);
    }
    *out_camera = has_pad && has_cam && !has_map && !has_bg;
    return has_pad && has_map && has_bg;
}

static int is_gameplay_overlay(const char *nm) {
    static const char *const overlays[] = {
        "ShortCutMainItem_00", "ShortCut_00", "AutoBuilder_00", "CameraPointer_00", "AppMap_00",
    };
    for (size_t i = 0; i < sizeof overlays / sizeof overlays[0]; i++)
        if (!strcmp(nm, overlays[i])) return 1;
    return 0;
}

// ---- Published cross-thread flags ----

static volatile int32_t g_pointer;
static volatile int32_t g_map;
static volatile int32_t g_dialogue;
static volatile int32_t g_menu;
static volatile int32_t g_strip;
static volatile int32_t g_camera;

int menu_cursor_pointer(void) { return __atomic_load_n(&g_pointer, __ATOMIC_RELAXED); }
int menu_cursor_map(void) { return __atomic_load_n(&g_map, __ATOMIC_RELAXED); }
int menu_cursor_dialogue(void) { return __atomic_load_n(&g_dialogue, __ATOMIC_RELAXED); }
int menu_cursor_menu(void) { return __atomic_load_n(&g_menu, __ATOMIC_RELAXED); }
int menu_cursor_strip(void) { return __atomic_load_n(&g_strip, __ATOMIC_RELAXED); }
int menu_cursor_camera(void) { return __atomic_load_n(&g_camera, __ATOMIC_RELAXED); }

static int cursor_feature_on(void) { return RT_V143 && (cursor_cfg_bits() & CFG_BIT_CURSOR) != 0; }
static int dialogue_feature_on(void) { return RT_V143 && (cursor_cfg_bits() & CFG_BIT_DIALOGUE) != 0; }

static void publish_pointer_mode(int active) {
    if (plat_xchg32(&g_pointer, active) == active) return;
    ikb_cursor_update();
    if (active) ikb_pointer_set(0.5f, 0.5f);
}

static int pointer_in_picture(float *px, float *py) {
    float wx, wy, rect[4];
    if (!ikb_pointer(&wx, &wy) || !gfx_picture_rect(rect) || rect[2] <= 0.0f || rect[3] <= 0.0f) return 0;
    *px = (wx - rect[0]) / rect[2];
    *py = (wy - rect[1]) / rect[3];
    return *px >= 0.0f && *px <= 1.0f && *py >= 0.0f && *py <= 1.0f;
}

static void log_screen_once(const ActiveFocus *f, const char *nm, int n, float lw, float lh,
                            const ScreenXform *xf, int fallback) {
    static uint64_t last_scr;
    static int emitted;
    int verbose = (cursor_cfg_bits() & CFG_BIT_LOG) != 0;
    if (f->screen == last_scr || (!verbose && emitted >= 6)) return;
    last_scr = f->screen;
    emitted++;
    rt_log("menu_cursor: screen %s (layout %gx%g, %d nodes, %s hit panes, draw transform %s)",
           nm, lw, lh, n, fallback ? "fallback" : "own", xf ? "scaled" : "plain");
}

void menu_cursor_poll(uint64_t *buttons) {
    static int started, pending_click, prev_l, prev_r, deadzone_armed;
    static uint64_t click_node, click_deadline, btn_hold_until, btn_hold_mask, last_menu_ms;
    static uint64_t last_hover_node, last_seen_focus;
    static float prev_px = -1.0f, prev_py = -1.0f, dz_px, dz_py;

    if (!started) {
        started = 1;
        init_main_bounds();
        if (RT_V143) rt_log("menu_cursor: on for 1.4.3 (TOTK_MENU_CURSOR=0 turns it off)");
    }

    int want_cursor = cursor_feature_on();
    int want_talk = dialogue_feature_on();
    int want_map_zoom = !want_cursor && RT_V143 && gameplay_tweaks_map_zoom();
    if (!want_cursor && !want_talk && !want_map_zoom) {
        publish_pointer_mode(0);
        __atomic_store_n(&g_map, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&g_dialogue, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&g_menu, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&g_strip, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&g_camera, 0, __ATOMIC_RELAXED);
        return;
    }

    uint64_t now = plat_now_ms();
    static uint64_t last_scan_ms;
    static int cached_map, map_noted, talk_noted, cached_strip, cached_cam;
    if (!last_scan_ms || now - last_scan_ms >= SCREEN_SCAN_MS) {
        last_scan_ms = now;
        cached_map = scan_open_screens(&cached_strip, &cached_cam);
    }

    static uint64_t last_talk_ms;
    int talk_open = want_talk && cached_screen_is_open(DIALOGUE_LAYOUT, &g_dialogue_scr);
    if (!want_talk) last_talk_ms = 0;
    if (talk_open) {
        static int gap_logs;
        uint64_t gap = last_talk_ms ? now - last_talk_ms : 0;
        if (gap > 30 && gap < 5000 && gap_logs < 100 && (cursor_cfg_bits() & CFG_BIT_LOG)) {
            gap_logs++;
            rt_log("menu_cursor: dialogue box reopened after %llu ms", (unsigned long long)gap);
        }
        last_talk_ms = now;
    }
    int in_dialogue = talk_open || (last_talk_ms && now - last_talk_ms < DIALOGUE_GRACE_MS);
    if (in_dialogue && !talk_noted) {
        talk_noted = 1;
        rt_log("menu_cursor: dialogue box open (" DIALOGUE_LAYOUT "): left click B, right click A (TOTK_DIALOGUE_CLICK=1)");
    }
    __atomic_store_n(&g_dialogue, in_dialogue, __ATOMIC_RELAXED);

    if (!want_cursor) {
        publish_pointer_mode(0);
        if (want_map_zoom && cached_map && !map_noted) {
            map_noted = 1;
            rt_log("menu_cursor: map open for gameplay_map_zoom (menu_cursor = 0 leaves menus alone)");
        }
        __atomic_store_n(&g_map, want_map_zoom ? cached_map : 0, __ATOMIC_RELAXED);
        __atomic_store_n(&g_menu, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&g_strip, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&g_camera, 0, __ATOMIC_RELAXED);
        return;
    }

    __atomic_store_n(&g_strip, cached_strip, __ATOMIC_RELAXED);
    __atomic_store_n(&g_camera, cached_cam, __ATOMIC_RELAXED);
    ActiveFocus focus = read_active_focus();
    char screen_name[48] = "";
    if (focus.screen) screen_layout_name(focus.screen, screen_name, sizeof screen_name);
    if (cached_map && !map_noted) {
        map_noted = 1;
        rt_log("menu_cursor: map open, pointer drives map cursor");
    }
    __atomic_store_n(&g_map, cached_map, __ATOMIC_RELAXED);
    __atomic_store_n(&g_menu, focus.screen && !is_gameplay_overlay(screen_name) && !cached_map, __ATOMIC_RELAXED);

    int kbm_active = ikb_foreground() && input_kbm_last();
    int in_menu = focus.screen && !is_gameplay_overlay(screen_name) && kbm_active;
    if (in_menu) last_menu_ms = now;
    int in_transition = !in_menu && !focus.screen && last_menu_ms &&
                        (now - last_menu_ms < FOCUS_GAP_GRACE_MS) && kbm_active;
    publish_pointer_mode(in_menu || in_transition);

    int down_l = ikb_down(KEY_MOUSE_L), down_r = ikb_down(KEY_MOUSE_R);
    int pressed_l = down_l && !prev_l, pressed_r = down_r && !prev_r;
    prev_l = down_l;
    prev_r = down_r;

    if (now < btn_hold_until) {
        *buttons |= btn_hold_mask;
        return;
    }
    if (in_transition) return;
    if (!in_menu) {
        pending_click = 0;
        deadzone_armed = 0;
        last_hover_node = 0;
        last_seen_focus = 0;
        prev_px = prev_py = -1.0f;
        return;
    }

    if (pending_click) {
        if (guest_u64(focus.control + EUI_CTL_ACTIVE) == click_node) {
            pending_click = 0;
            btn_hold_until = now + CLICK_HOLD_MS;
            btn_hold_mask = 1ull << B_A;
            *buttons |= btn_hold_mask;
            return;
        }
        if (now > click_deadline) pending_click = 0;
        else request_box_focus(&focus, click_node);
        return;
    }

    if (pressed_r) {
        btn_hold_until = now + CLICK_HOLD_MS;
        btn_hold_mask = 1ull << B_B;
        *buttons |= btn_hold_mask;
        return;
    }

    float px, py;
    if (!pointer_in_picture(&px, &py)) return;

    if (focus.node != last_seen_focus) {
        if (focus.node != last_hover_node) {
            deadzone_armed = 1;
            dz_px = px;
            dz_py = py;
        }
        last_seen_focus = focus.node;
    }

    int moved = fabsf(px - prev_px) > 0.001f || fabsf(py - prev_py) > 0.001f;
    if (!moved && !pressed_l) return;
    prev_px = px;
    prev_py = py;

    float lw, lh;
    screen_layout_dims(focus.screen, &lw, &lh);
    if (deadzone_armed && !pressed_l &&
        fabsf(px - dz_px) * lw < POINTER_DEADZONE_UNITS &&
        fabsf(py - dz_py) * lh < POINTER_DEADZONE_UNITS)
        return;
    deadzone_armed = 0;

    ScreenXform xf = read_screen_xform(focus.screen);
    CursorRay ray = {
        (px - 0.5f) * lw,
        (0.5f - py) * lh,
        px * 2.0f - 1.0f,
        1.0f - py * 2.0f,
        NULL,
    };
    if (xf.valid && !xform_is_centred(&xf, lw, lh)) ray.xf = &xf;

    static uint64_t node_buf[MAX_SCREEN_NODES], btn_buf[MAX_SCREEN_NODES];
    int n = collect_screen_buttons(focus.screen, node_buf, btn_buf);
    int fallback = n > 0 && hit_panes_off_viewport(n, btn_buf, lw, lh, ray.xf);
    log_screen_once(&focus, screen_name, n, lw, lh, ray.xf, fallback);

    uint64_t hit = n > 0 ? pick_hovered_node(n, node_buf, btn_buf, &ray, lw, lh) : 0;
    if (!hit) return;

    last_hover_node = hit;
    if (hit != focus.node) request_box_focus(&focus, hit);
    if (pressed_l) {
        if (hit == focus.node) {
            btn_hold_until = now + CLICK_HOLD_MS;
            btn_hold_mask = 1ull << B_A;
            *buttons |= btn_hold_mask;
        } else {
            pending_click = 1;
            click_node = hit;
            click_deadline = now + CLICK_PENDING_MS;
        }
    }
}

static int probe_shortcut_screens(void) {
    uint64_t sm = get_screen_mgr();
    if (!sm) return 0;
    int32_t count = (int32_t)guest_u32(sm + EUI_SM_COUNT);
    uint64_t arr = guest_u64(sm + EUI_SM_SCREENS);
    if (count <= 0 || count > 1024 || !guest_ptr_ok(arr, 8ull * (uint64_t)count)) return 0;
    int found = 0;
    for (int32_t i = 0; i < count; i++) {
        uint64_t scr = guest_u64(arr + 8ull * (uint64_t)i);
        if (!valid_eui_object(scr, EUI_SCR_REQ_BITS + 1) || guest_u8(scr + EUI_SCR_STATE) != EUI_SCR_STATE_OPEN)
            continue;
        char nm[48];
        screen_layout_name(scr, nm, sizeof nm);
        if (!strcmp(nm, "ShortCutMainItem_00")) {
            __atomic_store_n(&g_wheel_scr, scr, __ATOMIC_RELAXED);
            found = 1;
        } else if (!strcmp(nm, "ShortCut_00")) {
            __atomic_store_n(&g_strip_scr, scr, __ATOMIC_RELAXED);
            found = 1;
        }
    }
    return found;
}

int menu_cursor_shortcut(void) {
    if (!cursor_feature_on()) return -1;
    ActiveFocus f = read_active_focus();
    if (f.screen) {
        char nm[48] = "";
        screen_layout_name(f.screen, nm, sizeof nm);
        if (!strcmp(nm, "ShortCutMainItem_00") || !strcmp(nm, "ShortCut_00")) return 1;
    }
    if (cached_screen_is_open("ShortCutMainItem_00", &g_wheel_scr) ||
        cached_screen_is_open("ShortCut_00", &g_strip_scr))
        return 1;
    if (!__atomic_load_n(&g_wheel_scr, __ATOMIC_RELAXED) || !__atomic_load_n(&g_strip_scr, __ATOMIC_RELAXED)) {
        static volatile uint64_t last_probe;
        uint64_t now = plat_now_ms();
        uint64_t prev = __atomic_load_n(&last_probe, __ATOMIC_RELAXED);
        if (!prev || now - prev >= 20) {
            __atomic_store_n(&last_probe, now, __ATOMIC_RELAXED);
            if (probe_shortcut_screens()) return 1;
        }
    }
    return 0;
}

// ---- Named UI queries (used by quicksave.c and vk_dlaa.c) ----

static int pane_has_name(uint64_t pane, const char *name) {
    if (!guest_ptr_ok(pane, UI2D_PANE_NAME + UI2D_PANE_NAME_LEN)) return 0;
    char buf[UI2D_PANE_NAME_LEN + 1];
    memcpy(buf, (const void *)(uintptr_t)(pane + UI2D_PANE_NAME), UI2D_PANE_NAME_LEN);
    buf[UI2D_PANE_NAME_LEN] = 0;
    return !strcmp(buf, name);
}

static uint64_t find_pane_by_name(uint64_t pane, const char *name, int depth) {
    if (pane_has_name(pane, name)) return pane;
    if (depth >= 6 || !guest_ptr_ok(pane, UI2D_PANE_NAME + UI2D_PANE_NAME_LEN)) return 0;
    uint64_t head = pane + UI2D_PANE_CHILDREN;
    int seen = 0;
    for (uint64_t link = guest_u64(head); link != head && seen < 64; link = guest_u64(link), seen++) {
        if (!guest_ptr_ok(link, 16)) return 0;
        uint64_t child = link - UI2D_PANE_LINK;
        if (!guest_ptr_ok(child, UI2D_PANE_NAME + UI2D_PANE_NAME_LEN) ||
            guest_u64(child + UI2D_PANE_PARENT) != pane)
            return 0;
        uint64_t hit = find_pane_by_name(child, name, depth + 1);
        if (hit) return hit;
    }
    return 0;
}

// Inspect each open screen once, even when a caller needs several layout names.
// The shortcut cursor also needs the first matching screen's address.
static unsigned match_open_layouts(uint64_t sm, const char *const *names, unsigned n, uint64_t *first) {
    unsigned found = 0, all = (1u << n) - 1;
    int32_t count = (int32_t)guest_u32(sm + EUI_SM_COUNT);
    uint64_t arr = guest_u64(sm + EUI_SM_SCREENS);
    if (count <= 0 || count > 1024 || !guest_ptr_ok(arr, 8ull * (uint64_t)count)) return 0;
    for (int32_t i = 0; i < count; i++) {
        uint64_t scr = guest_u64(arr + 8ull * (uint64_t)i);
        if (!valid_eui_object(scr, EUI_SCR_REQ_BITS + 1) || guest_u8(scr + EUI_SCR_STATE) != EUI_SCR_STATE_OPEN)
            continue;
        char nm[48];
        screen_layout_name(scr, nm, sizeof nm);
        for (unsigned k = 0; k < n; k++) {
            if ((found & (1u << k)) || strcmp(nm, names[k])) continue;
            if (first && !found) *first = scr;
            found |= 1u << k;
            if (found == all) return found;
        }
    }
    return found;
}

static uint64_t find_open_screen(uint64_t sm, const char *layout) {
    uint64_t first = 0;
    match_open_layouts(sm, &layout, 1, &first);
    return first;
}

uint64_t menu_ui_open_screen(const char *layout) {
    init_main_bounds();
    uint64_t sm = get_screen_mgr();
    return sm ? find_open_screen(sm, layout) : 0;
}

// The layout names of the open screens, each after a space (for the trace of fps_scene.c)
void menu_ui_open_names(char *out, size_t cap) {
    out[0] = 0;
    init_main_bounds();
    uint64_t sm = get_screen_mgr();
    int32_t count = sm ? (int32_t)guest_u32(sm + EUI_SM_COUNT) : 0;
    uint64_t arr = sm ? guest_u64(sm + EUI_SM_SCREENS) : 0;
    if (count <= 0 || count > 1024 || !guest_ptr_ok(arr, 8ull * (uint64_t)count)) return;
    size_t at = 0;
    for (int32_t i = 0; i < count; i++) {
        uint64_t scr = guest_u64(arr + 8ull * (uint64_t)i);
        char nm[48];
        if (!valid_eui_object(scr, EUI_SCR_REQ_BITS + 1) || guest_u8(scr + EUI_SCR_STATE) != EUI_SCR_STATE_OPEN) continue;
        screen_layout_name(scr, nm, sizeof nm);
        size_t n = strlen(nm);
        if (at + n + 2 > cap) return;
        out[at++] = ' ';
        memcpy(out + at, nm, n + 1);
        at += n;
    }
}

unsigned menu_ui_open_mask(const char *const *names, unsigned n) {
    if (!n || n >= 32) return 0;
    init_main_bounds();
    uint64_t sm = get_screen_mgr();
    return sm ? match_open_layouts(sm, names, n, NULL) : 0;
}

// ---- a layout's panes by name, for a caller that asks all the time (ui_layout.c) ----
//
// Going through all screens and a pane tree checks every pointer, and the OS answers some of those checks slowly
// (mem_guest_readable): milliseconds in all. So a screen and its panes are searched once and remembered. While the
// manager's list still holds the screen, and the screen the same layout and root, their panes are alive too, and seeing
// that takes a few plain reads. A new search comes when the screen opens, when its layout is built anew, or, for a
// layout that is not there, when the list of screens changed. One caller at a time (ui_layout_frame's lock).
enum { SEEN_LAYOUTS = 40, SEEN_PANES = 96, SCREENS_MAX = 1024 };

static struct {
    char name[48];
    uint64_t scr, lyt, root;   // scr 0: not there
    int open;
    unsigned looked;           // screens_gen at the last search
} seen_layout[SEEN_LAYOUTS];
static struct {
    int layout;                // index into seen_layout, -1 free
    char name[UI2D_PANE_NAME_LEN + 1];
    uint64_t pane;             // 0: the layout has none
} seen_pane[SEEN_PANES];
static int seen_layouts, seen_panes;
static struct { uint64_t scr, lyt; int ok; } screens_was[SCREENS_MAX];   // ok: scr could be read
static uint64_t screens_sm, screens_arr;
static int32_t screens_count;
static unsigned screens_gen;   // goes up when a screen or its layout changed

// The manager and its list without asking the OS: the manager was checked when it was first seen.
static int screens_now(uint64_t *arr) {
    uint64_t off = RT_V143 ? (uint64_t)SCREEN_MGR_OFF_143 : (uint64_t)SCREEN_MGR_OFF_121;
    if (!screens_sm || guest_u64(MOD_MAIN_BASE + off) != screens_sm) return 0;
    *arr = guest_u64(screens_sm + EUI_SM_SCREENS);
    int32_t n = (int32_t)guest_u32(screens_sm + EUI_SM_COUNT);
    return *arr == screens_arr && n == screens_count ? n : 0;
}

// Starts a look: notes whether the screens or their layouts are others than at the last look.
void menu_ui_look(void) {
    init_main_bounds();
    uint64_t arr;
    int changed = 0;
    if (!screens_now(&arr)) {
        uint64_t sm = get_screen_mgr();
        int32_t n = sm ? (int32_t)guest_u32(sm + EUI_SM_COUNT) : 0;
        arr = sm ? guest_u64(sm + EUI_SM_SCREENS) : 0;
        if (n <= 0 || n > SCREENS_MAX || !guest_ptr_ok(arr, 8ull * (uint64_t)n)) n = 0, sm = 0, arr = 0;
        if (sm != screens_sm) memset(screens_was, 0, sizeof screens_was);
        changed = sm != screens_sm || n != screens_count;
        screens_sm = sm, screens_arr = arr, screens_count = n;
    }
    for (int32_t i = 0; i < screens_count; i++) {
        uint64_t scr = guest_u64(arr + 8ull * (uint64_t)i);
        if (scr != screens_was[i].scr) {
            screens_was[i].scr = scr, screens_was[i].lyt = 0;
            screens_was[i].ok = guest_ptr_ok(scr, EUI_SCR_REQ_BITS + 1);
            changed = 1;
        }
        if (!screens_was[i].ok) continue;
        uint64_t vtbl = guest_u64(scr), lyt = vtbl >= g_main_begin && vtbl < g_main_end ? guest_u64(scr + EUI_SCR_LAYOUT) : 0;
        if (lyt != screens_was[i].lyt) screens_was[i].lyt = lyt, changed = 1;
    }
    screens_gen += changed;
}

static void forget_panes(int layout) {
    for (int i = 0; i < seen_panes; i++)
        if (seen_pane[i].layout == layout) seen_pane[i].layout = -1;
}

// The first screen with that layout, open or not; its index in seen_layout.
static int seen_screen(const char *layout) {
    int k = 0;
    while (k < seen_layouts && strcmp(seen_layout[k].name, layout)) k++;
    int search = k == seen_layouts;
    if (search) {
        if (k == SEEN_LAYOUTS) seen_layouts = seen_panes = k = 0;   // names of layouts nobody asks for any more
        memset(&seen_layout[k], 0, sizeof seen_layout[k]);
        snprintf(seen_layout[k].name, sizeof seen_layout[k].name, "%s", layout);
        seen_layouts = k + 1;
    } else if (!seen_layout[k].scr) {
        search = seen_layout[k].looked != screens_gen;
    } else {
        int32_t i = 0;
        while (i < screens_count && screens_was[i].scr != seen_layout[k].scr) i++;
        search = i == screens_count || !screens_was[i].ok || screens_was[i].lyt != seen_layout[k].lyt ||
                 guest_u64(seen_layout[k].lyt + UI2D_LYT_ROOT) != seen_layout[k].root;
    }
    if (search) {
        forget_panes(k);
        seen_layout[k].looked = screens_gen;
        seen_layout[k].scr = seen_layout[k].lyt = seen_layout[k].root = 0;
        for (int32_t i = 0; i < screens_count; i++) {
            uint64_t scr = screens_was[i].scr, lyt = screens_was[i].lyt;
            if (!screens_was[i].ok || !lyt) continue;
            char nm[48];
            screen_layout_name(scr, nm, sizeof nm);
            if (strcmp(nm, layout)) continue;
            uint64_t root = guest_ptr_ok(lyt, UI2D_LYT_ROOT + 8) ? guest_u64(lyt + UI2D_LYT_ROOT) : 0;
            if (root) seen_layout[k].scr = scr, seen_layout[k].lyt = lyt, seen_layout[k].root = root;
            else seen_layout[k].looked = screens_gen - 1;   // still being built: search again at the next look
            break;
        }
    }
    int open = seen_layout[k].scr && guest_u8(seen_layout[k].scr + EUI_SCR_STATE) == EUI_SCR_STATE_OPEN;
    if (open && !seen_layout[k].open) forget_panes(k);
    seen_layout[k].open = open;
    return k;
}

uint64_t menu_ui_pane(const char *layout, const char *name) {
    int k = seen_screen(layout), at = -1;
    if (!seen_layout[k].scr) return 0;
    for (int i = 0; i < seen_panes; i++) {
        if (seen_pane[i].layout == k && !strcmp(seen_pane[i].name, name)) return seen_pane[i].pane;
        if (seen_pane[i].layout < 0) at = i;
    }
    uint64_t pane = find_pane_by_name(seen_layout[k].root, name, 0);
    if (at < 0 && seen_panes < SEEN_PANES) at = seen_panes++;
    if (at >= 0) {
        seen_pane[at].layout = k, seen_pane[at].pane = pane;
        snprintf(seen_pane[at].name, sizeof seen_pane[at].name, "%s", name);
    }
    return pane;
}

// Grows box (NDC) by every pane under this one that shows something. Only panes without children draw a panel's
// pictures and texts; N_ panes group others and their size means nothing. C_ panes are the source of a picture made
// elsewhere, placed around its own middle, and P_Deco pictures are faint patterns that reach far beyond the panel.
// *budget: panes left to look at.
static void grow_shown_box(uint64_t pane, const ScreenXform *xf, float box[4], int depth, int *budget) {
    if (depth > 16 || --*budget < 0 || !guest_ptr_ok(pane, UI2D_PANE_NAME + UI2D_PANE_NAME_LEN)) return;
    const char *name = (const char *)(uintptr_t)(pane + UI2D_PANE_NAME);
    if (!memcmp(name, "C_", 2) || !memcmp(name, "P_Deco", 6)) return;
    uint8_t flags = guest_u8(pane + UI2D_PANE_FLAGS);
    uint64_t head = pane + UI2D_PANE_CHILDREN, link = guest_u64(head);
    int alpha = guest_u8(pane + UI2D_PANE_ALPHA);
    if (!(flags & 1u) || (!alpha && (link == head || flags & 2u))) return;
    if (link == head) {
        if (!memcmp(name, "N_", 2)) return;
        PaneBox b = pane_get_box(pane);
        float x0, y0, x1, y1;
        if (!(b.hw > 0) || !(b.hh > 0) || !project_to_ndc(xf, b.cx - b.hw, b.cy - b.hh, &x0, &y0) ||
            !project_to_ndc(xf, b.cx + b.hw, b.cy + b.hh, &x1, &y1))
            return;
        if (x1 <= -1 || x0 >= 1 || y1 <= -1 || y0 >= 1) return;   // the list's other pages wait beside the picture
        box[0] = fminf(box[0], x0), box[1] = fminf(box[1], y0), box[2] = fmaxf(box[2], x1), box[3] = fmaxf(box[3], y1);
        return;
    }
    for (int seen = 0; link != head && seen < 512; link = guest_u64(link), seen++) {
        if (!guest_ptr_ok(link, 16)) return;
        grow_shown_box(link - UI2D_PANE_LINK, xf, box, depth + 1, budget);
    }
}

int menu_ui_panel_place(const char *layout, const char *name, float box[4], float unit[2], float origin[2]) {
    int k = seen_screen(layout);
    uint64_t scr = seen_layout[k].open ? seen_layout[k].scr : 0;
    uint64_t pane = scr ? menu_ui_pane(layout, name) : 0;
    if (!pane || !pane_is_visible(pane)) return 0;
    ScreenXform xf = read_screen_xform(scr);
    if (!xf.valid) {   // plain layout space, centre origin
        float lw = 1920, lh = 1080;
        screen_layout_dims(scr, &lw, &lh);
        memset(&xf, 0, sizeof xf);
        xf.view[0] = xf.view[5] = xf.view[10] = xf.proj[15] = 1;
        xf.proj[0] = 2 / lw, xf.proj[5] = 2 / lh;
    }
    float b[4] = {2, 2, -2, -2}, up[2] = {1, 1}, at[2], to[2];
    int budget = 6000;
    grow_shown_box(pane, &xf, b, 0, &budget);
    if (b[0] >= b[2] || b[1] >= b[3]) return 0;
    uint64_t parent = guest_u64(pane + UI2D_PANE_PARENT);
    if (guest_ptr_ok(parent, UI2D_PANE_GLB_MTX + 0x30))
        up[0] = guest_f32(parent + UI2D_PANE_GLB_MTX), up[1] = guest_f32(parent + UI2D_PANE_GLB_MTX + 0x14);
    float x = guest_f32(pane + UI2D_PANE_GLB_MTX + 0x0c), y = guest_f32(pane + UI2D_PANE_GLB_MTX + 0x1c);
    if (!project_to_ndc(&xf, x, y, &at[0], &at[1]) || !project_to_ndc(&xf, x + up[0], y + up[1], &to[0], &to[1])) return 0;
    box[0] = (b[0] + 1) / 2, box[1] = (1 - b[3]) / 2, box[2] = (b[2] + 1) / 2, box[3] = (1 - b[1]) / 2;
    unit[0] = (to[0] - at[0]) / 2, unit[1] = (at[1] - to[1]) / 2;
    origin[0] = (at[0] + 1) / 2, origin[1] = (1 - at[1]) / 2;
    return 1;
}

int menu_ui_map(uint64_t scr, float map[4]) {
    float lw = 1920, lh = 1080, x0, y0, x1, y1;
    screen_layout_dims(scr, &lw, &lh);
    ScreenXform xf = read_screen_xform(scr);
    if (!xf.valid || !project_to_ndc(&xf, 0, 0, &x0, &y0) || !project_to_ndc(&xf, 1, 1, &x1, &y1))
        x0 = y0 = 0, x1 = 2 / lw, y1 = 2 / lh;   // plain layout space, centre origin
    map[0] = (x1 - x0) / 2, map[1] = (x0 + 1) / 2, map[2] = (y0 - y1) / 2, map[3] = (1 - y0) / 2;
    return map[0] > 0 && map[2] < 0;
}

uint64_t menu_ui_find(uint64_t scr, const char *part, const char *name) {
    uint64_t lyt = guest_u64(scr + EUI_SCR_LAYOUT), from = guest_ptr_ok(lyt, UI2D_LYT_ROOT + 8) ? guest_u64(lyt + UI2D_LYT_ROOT) : 0;
    // Panes of a part can lie nine levels down (Pa_ActionWindow_00's background): twelve are searched here, not six.
    if (from && part) from = find_pane_by_name(from, part, -6);
    return from ? find_pane_by_name(from, name, -6) : 0;
}

int menu_ui_open(const char *layout) {
    return (int)menu_ui_open_mask(&layout, 1);
}

uint64_t menu_ui_screen(const char *layout) {
    init_main_bounds();
    uint64_t sm = get_screen_mgr();
    return sm ? find_open_screen(sm, layout) : 0;
}

// The screen of that layout while it is open, else 0 (game thread; coop_menus.c). The game keeps its screens, so the one
// found is remembered in *cache and checked by its layout name at each call; a reload that built the screens again
// forgets it. Until found, the screen list is read at most every 60 calls (a frame each: about a second), with one
// counter per caller (its cache): a shared counter with two callers alternating every frame let only one of them scan.
uint64_t menu_ui_screen_kept(const char *layout, uint64_t *cache) {
    init_main_bounds();
    uint64_t scr = *cache;
    char nm[48];
    if (scr) {
        if (valid_eui_object(scr, EUI_SCR_REQ_BITS + 1)) {
            screen_layout_name(scr, nm, sizeof nm);
            if (!strcmp(nm, layout)) return guest_u8(scr + EUI_SCR_STATE) == EUI_SCR_STATE_OPEN ? scr : 0;
        }
        *cache = scr = 0;
    }
    static struct { uint64_t *cache; unsigned n; } skips[16];
    unsigned *skip = NULL;
    for (int i = 0; i < 16 && !skip; i++)
        if (skips[i].cache == cache || !skips[i].cache) skips[i].cache = cache, skip = &skips[i].n;
    if (!skip || (*skip)++ % 60) return 0;
    uint64_t sm = get_screen_mgr();
    if (!sm) return 0;
    int32_t count = (int32_t)guest_u32(sm + EUI_SM_COUNT);
    uint64_t arr = guest_u64(sm + EUI_SM_SCREENS);
    if (count <= 0 || count > 1024 || !guest_ptr_ok(arr, 8ull * (uint64_t)count)) return 0;
    for (int32_t i = 0; i < count; i++) {
        uint64_t s = guest_u64(arr + 8ull * (uint64_t)i);
        if (!valid_eui_object(s, EUI_SCR_REQ_BITS + 1)) continue;
        screen_layout_name(s, nm, sizeof nm);
        if (strcmp(nm, layout)) continue;
        *cache = s;
        return guest_u8(s + EUI_SCR_STATE) == EUI_SCR_STATE_OPEN ? s : 0;
    }
    return 0;
}

int menu_ui_focus(char *screen, size_t n, uint64_t *node) {
    init_main_bounds();
    ActiveFocus f = read_active_focus();
    screen[0] = 0;
    *node = f.node;
    if (f.screen) screen_layout_name(f.screen, screen, n);
    return f.screen != 0;
}

// ---- the menus and dialogue boxes the game draws over the world (freecam.c freecam_hide_hud_active) ----
//
// Behind these the game may stop drawing the world's actors and grass, and cover it with a picture taken before: what
// is in front of the world then has to be drawn. A screen counts from the start of its opening to the end of its
// closing (any state but 0). ShortCutBG_00, the blurred picture behind the ability wheel and the D-pad menus, opens
// before them and closes after them; ZGW's D-pad down wheel uses it too.
static volatile int32_t g_over;
int menu_ui_over(void) { return __atomic_load_n(&g_over, __ATOMIC_ACQUIRE); }

static int over_kind(uint64_t scr) {
    char nm[48];
    screen_layout_name(scr, nm, sizeof nm);
    if (!strcmp(nm, "ShortCutBG_00") || !strcmp(nm, "ShortCutMainItem_00") || !strcmp(nm, "ShortCut_00")) return MENU_UI_OVER_MENU;
    if (!strcmp(nm, DIALOGUE_LAYOUT) || !strcmp(nm, "MessageLog_01")) return MENU_UI_OVER_DIALOGUE;
    return 0;
}

void menu_ui_over_poll(void) {
    // A screen's pointers and name are checked once, when it or its layout is new in the list (menu_ui_look says why)
    static struct { uint64_t scr, lyt; int ok, kind; } was[SCREENS_MAX];
    static uint64_t list;
    static int32_t listed;
    static volatile int32_t busy;
    if (plat_xchg32(&busy, 1)) return;
    init_main_bounds();
    int over = read_active_focus().screen ? MENU_UI_OVER_MENU : 0;
    uint64_t sm = get_screen_mgr(), arr = sm ? guest_u64(sm + EUI_SM_SCREENS) : 0;
    int32_t n = sm ? (int32_t)guest_u32(sm + EUI_SM_COUNT) : 0;
    if (n <= 0 || n > SCREENS_MAX) n = 0;
    if (n && (arr != list || n != listed) && !guest_ptr_ok(arr, 8ull * (uint64_t)n)) n = 0;
    list = n ? arr : 0, listed = n;
    for (int32_t i = 0; i < n; i++) {
        uint64_t scr = guest_u64(arr + 8ull * (uint64_t)i);
        if (scr != was[i].scr) was[i].scr = scr, was[i].lyt = 0, was[i].kind = 0, was[i].ok = valid_eui_object(scr, EUI_SCR_REQ_BITS + 1);
        if (!was[i].ok) continue;
        uint64_t lyt = guest_u64(scr + EUI_SCR_LAYOUT);
        if (lyt != was[i].lyt) was[i].lyt = lyt, was[i].kind = lyt ? over_kind(scr) : 0;
        if (was[i].kind && guest_u8(scr + EUI_SCR_STATE)) over |= was[i].kind;
    }
    __atomic_store_n(&g_over, over, __ATOMIC_RELEASE);
    __atomic_store_n(&busy, 0, __ATOMIC_RELEASE);
}

uint64_t menu_ui_button(const char *parts, const char *root, int *usable_out) {
    init_main_bounds();
    ActiveFocus f = read_active_focus();
    if (!f.screen) return 0;
    static uint64_t nodes[MAX_SCREEN_NODES], buttons[MAX_SCREEN_NODES];
    int count = collect_screen_buttons(f.screen, nodes, buttons);
    for (int i = 0; i < count; i++) {
        uint64_t rp = button_root_pane(buttons[i]);
        char nm[48];
        read_layout_name(buttons[i], EUI_BTN_LAYOUT, nm, sizeof nm);
        if (strcmp(nm, parts) != 0 || !pane_has_name(rp, root) || !pane_is_visible(rp)) continue;
        if (usable_out) *usable_out = button_is_enabled(buttons[i]);
        return nodes[i];
    }
    return 0;
}

uint64_t menu_ui_first_save(void) {
    init_main_bounds();
    ActiveFocus f = read_active_focus();
    if (!f.screen) return 0;
    static uint64_t nodes[MAX_SCREEN_NODES], buttons[MAX_SCREEN_NODES];
    int count = collect_screen_buttons(f.screen, nodes, buttons);
    for (int i = 0; i < count; i++) {
        uint64_t rp = button_root_pane(buttons[i]);
        char nm[48];
        read_layout_name(buttons[i], EUI_BTN_LAYOUT, nm, sizeof nm);
        if (strcmp(nm, "PaDataFileBtn_00") != 0 || !button_is_enabled(buttons[i]) || !pane_is_visible(rp)) continue;
        uint64_t mark = find_pane_by_name(rp, "N_Disable_00", 0);
        if (mark && guest_u8(mark + UI2D_PANE_ALPHA) >= 128) return nodes[i];
    }
    return 0;
}

int menu_ui_focus_to(uint64_t node) {
    init_main_bounds();
    ActiveFocus f = read_active_focus();
    if (!f.screen || !node) return 0;
    if (f.node == node) return 1;
    request_box_focus(&f, node);
    return 0;
}

// ---- D-pad quick-select strip hover tracking (used by ui/menu.cpp durability overlay) ----

static int m1_log_on(void) {
    static int v = -1;
    if (v < 0) {
        const char *d = cfg_get("TOTK_M1_DURABILITY_LOG");
        v = d && !strcmp(d, "1");
    }
    return v;
}

enum { STRIP_SETTLED = 3 };
#define STRIP_FIND_NS 500000000ull
#define STRIP_CENTRE  0.01f
#define STRIP_JUMP    0.2f
#define STRIP_LOCK    0.0025f
#define STRIP_LEAVE   0.0035f
#define STRIP_HOLD_NS 50000000ull
#define STRIP_PITCH   0.0885f

static int strip_kind_held(void) {
    uint64_t b = input_buttons_last();
    int aiming = !!(b & (1ull << B_ZR));
    if (b & (1ull << B_RIGHT)) return aiming ? 3 : 0;
    if ((b & (1ull << B_LEFT)) && !aiming) return 4;
    return -1;
}

int menu_cursor_strip_hover(int *kind, int *offset, float *x, float *y) {
    static struct {
        int frames, settled, dead, kind, off, locked, locked_off, holding, hold_off, log_seen, log_n, log_locked;
        uint64_t node, cand, hold_ns, open_ns;
        float x, pitch;
    } st;
    static int was_held;
    int held = !!(input_buttons_last() & (1ull << B_LEFT | 1ull << B_RIGHT));
    if (held && !was_held && !(input_buttons_last() & (1ull << B_UP | 1ull << B_DOWN))) memset(&st, 0, sizeof st);
    was_held = held;
    uint64_t now = plat_now_ns();
    init_main_bounds();
    uint64_t sm = get_screen_mgr();
    uint64_t scr = sm ? find_open_screen(sm, "ShortCut_00") : 0;
    if (!scr) {
        memset(&st, 0, sizeof st);
        return 0;
    }
    if (st.dead) return 0;
    float lw, lh;
    screen_layout_dims(scr, &lw, &lh);
    static uint64_t nodes[MAX_SCREEN_NODES], buttons[MAX_SCREEN_NODES];
    static float px[MAX_SCREEN_NODES], py[MAX_SCREEN_NODES], ph[MAX_SCREEN_NODES];
    int nn = collect_screen_buttons(scr, nodes, buttons);
    for (int j = 0; j < nn; j++) {
        uint64_t rp = button_root_pane(buttons[j]);
        px[j] = 1e9f;
        if (rp && pane_is_visible(rp)) {
            PaneBox b = pane_get_box(rp);
            px[j] = b.cx / lw;
            py[j] = b.cy;
            ph[j] = b.hh;
        }
    }
    if (!st.node) {
        if (!st.open_ns) st.open_ns = now;
        st.frames++;
        uint64_t btns = input_buttons_last();
        if (now - st.open_ns > STRIP_FIND_NS || (btns & (1ull << B_SR_LEFT | 1ull << B_SR_RIGHT)) ||
            (strip_kind_held() < 0 && (btns & (1ull << B_UP | 1ull << B_DOWN)))) {
            st.dead = 1;
            if (m1_log_on()) rt_log("m1 strip: no equipped slot this opening (after %d frames)", st.frames);
            return 0;
        }
        if (st.frames == 1 || st.kind < 0) st.kind = strip_kind_held();
        int best = -1;
        for (int j = 0; j < nn; j++)
            if (px[j] < 1e8f && (best < 0 || fabsf(px[j]) < fabsf(px[best]))) best = j;
        if (best < 0 || fabsf(px[best]) > STRIP_CENTRE) {
            st.settled = 0;
            return 0;
        }
        st.settled = nodes[best] == st.cand ? st.settled + 1 : 1;
        st.cand = nodes[best];
        if (st.settled < STRIP_SETTLED || st.kind < 0) return 0;
        st.node = st.cand;
        st.x = px[best];
        st.off = 0;
        st.pitch = 0;
        st.locked = fabsf(px[best]) <= STRIP_LOCK;
        st.locked_off = 0;
        st.holding = 0;
        st.hold_ns = 0;
        for (int j = 0; j < nn; j++) {
            float d = fabsf(px[j] - px[best]);
            if (j != best && px[j] < 1e8f && d > 0.02f && (!st.pitch || d < st.pitch)) st.pitch = d;
        }
        if (st.pitch < 0.04f || st.pitch > 0.2f) st.pitch = STRIP_PITCH;
        if (m1_log_on())
            rt_log("m1 strip: equipped slot j=%d kind=%d after %d frames, slot width %.4f",
                   best, st.kind, st.frames, st.pitch);
    }
    int j = 0;
    while (j < nn && nodes[j] != st.node) j++;
    if (j >= nn || px[j] > 1e8f || fabsf(px[j] - st.x) > STRIP_JUMP) {
        st.dead = 1;
        if (m1_log_on())
            rt_log("m1 strip: followed slot left the strip (%s); hiding until reopen",
                   j >= nn ? "gone" : px[j] > 1e8f ? "hidden" : "jumped");
        return 0;
    }
    float dx = px[j] - st.x;
    st.x = px[j];
    if (fabsf(st.x) > 1.5f * st.pitch) {
        int k = -1;
        for (int i = 0; i < nn; i++)
            if (i != j && px[i] < 1e8f && (k < 0 || fabsf(px[i]) < fabsf(px[k]))) k = i;
        float steps = k >= 0 ? (px[k] - st.x) / st.pitch : 0.0f;
        int d = (int)lroundf(steps);
        if (k >= 0 && d && fabsf(steps - (float)d) < 0.25f) {
            st.node = nodes[k];
            st.off += d;
            st.x = px[k];
            j = k;
            if (m1_log_on()) rt_log("m1 strip: follow passes to slot j=%d, offset %d", k, st.off);
        }
    }
    int n = st.off - (int)lroundf(st.x / st.pitch);
    float hx = st.x + (float)(n - st.off) * st.pitch;
    if (st.locked) {
        if (n != st.locked_off || fabsf(hx) > STRIP_LEAVE || fabsf(dx) > STRIP_LOCK) {
            st.locked = 0;
            st.holding = 0;
        }
    } else if (fabsf(hx) <= STRIP_LOCK && fabsf(dx) <= STRIP_LOCK) {
        if (!st.holding || n != st.hold_off) {
            st.holding = 1;
            st.hold_off = n;
            st.hold_ns = now;
        } else if (now - st.hold_ns >= STRIP_HOLD_NS) {
            st.locked = 1;
            st.locked_off = n;
            st.holding = 0;
        }
    } else {
        st.holding = 0;
    }
    if (m1_log_on() && (!st.log_seen || n != st.log_n || st.locked != st.log_locked)) {
        st.log_seen = 1;
        st.log_n = n;
        st.log_locked = st.locked;
        rt_log("m1 strip: cursor offset %d %s (followed x=%.4f, hovered x=%.4f, dx=%.4f)",
               n, st.locked ? "at rest" : "sliding", st.x, hx, dx);
    }
    if (!st.locked) return 0;
    float cx = hx * lw, cy = py[j], hh = ph[j];
    *kind = st.kind;
    *offset = n;
    *x = hx + 0.5f;
    float top = cy + hh * 0.5f;
    *y = 0.5f - top / lh;
    ScreenXform xf = read_screen_xform(scr);
    float nx, ny;
    if (xf.valid && !xform_is_centred(&xf, lw, lh) && project_to_ndc(&xf, cx, top, &nx, &ny)) {
        *x = (nx + 1.0f) * 0.5f;
        *y = (1.0f - ny) * 0.5f;
    }
    return 1;
}
