// Moved and resized panels of the game's own menus (runtime/ui_layout.c), and the preset files that say where they go.
//
// The game's UI is a tree of nn::ui2d panes per layout ("Pouch_00" is the inventory). Every pane has a position,
// rotation, scale and size, and a global matrix computed from them and its parent's matrix. A preset never changes the
// pane's own values: it changes the matrix right after the game has computed it, and the panes below inherit that.
// Without the preset the game's next computation gives its own matrix again, so there is nothing to put back.
//
// This header holds what needs no game: the preset's text format and the matrix step (tests/ui_layout.c).
#pragma once
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { UI_LAYOUT_MAX = 32, UI_LAYOUT_NAME = 48, UI_PANE_NAME = 25, UI_LAYOUT_TEXT = 8192 };

// One panel: moved by x, y (units of a 1920x1080 screen, y up, in the parent pane's space) and scaled by sx, sy about
// the pane's own origin.
typedef struct {
    char layout[UI_LAYOUT_NAME], pane[UI_PANE_NAME];
    float x, y, sx, sy;
} UiPanel;

typedef struct {
    int n;
    UiPanel panel[UI_LAYOUT_MAX];
} UiPreset;

#define UI_LAYOUT_HEAD "totk-ui-layout 1"
#define UI_MOVE_MAX 4000.0f
#define UI_SCALE_MIN 0.1f
#define UI_SCALE_MAX 8.0f

static inline int ui_name_ok(const char *s, size_t cap) {
    size_t n = strlen(s);
    if (!n || n >= cap) return 0;
    for (; *s; s++)
        if (!((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= '0' && *s <= '9') || *s == '_')) return 0;
    return 1;
}

static inline int ui_panel_ok(const UiPanel *p) {
    return ui_name_ok(p->layout, sizeof p->layout) && ui_name_ok(p->pane, sizeof p->pane) &&
           fabsf(p->x) <= UI_MOVE_MAX && fabsf(p->y) <= UI_MOVE_MAX && p->sx >= UI_SCALE_MIN && p->sx <= UI_SCALE_MAX &&
           p->sy >= UI_SCALE_MIN && p->sy <= UI_SCALE_MAX;
}

static inline int ui_panel_is_vanilla(const UiPanel *p) {
    return p->x == 0 && p->y == 0 && p->sx == 1 && p->sy == 1;
}

// A preset's file name without ".txt": letters, digits, space, - and _, so it never names another folder.
static inline int ui_preset_name_ok(const char *s) {
    size_t n = strlen(s);
    if (!n || n >= UI_LAYOUT_NAME || s[0] == ' ' || s[n - 1] == ' ') return 0;
    for (; *s; s++)
        if (!((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= '0' && *s <= '9') || *s == '_' ||
              *s == '-' || *s == ' '))
            return 0;
    return 1;
}

// Reads a preset:
//   totk-ui-layout 1
//   # a comment
//   [Pouch_00]
//   Pa_SlideList_00 = 40 -20 1.1 1.1
// 0 when all of it was read, else the number of the first bad line; *out is then empty, so a damaged file is vanilla
// rather than half a layout.
static inline int ui_preset_read(const char *text, UiPreset *out) {
    char layout[UI_LAYOUT_NAME] = "", line[256];
    int head = 0, no = 0;
    memset(out, 0, sizeof *out);
    while (*text) {
        size_t n = strcspn(text, "\n"), len = n;
        const char *at = text;
        text += n + (text[n] == '\n');
        no++;
        while (len && (at[len - 1] == '\r' || at[len - 1] == ' ' || at[len - 1] == '\t')) len--;
        while (len && (*at == ' ' || *at == '\t')) at++, len--;
        if (len >= sizeof line) goto bad;
        memcpy(line, at, len);
        line[len] = 0;
        if (!len || line[0] == '#') continue;
        if (!head) {
            if (strcmp(line, UI_LAYOUT_HEAD)) goto bad;
            head = 1;
            continue;
        }
        if (line[0] == '[') {
            if (line[len - 1] != ']') goto bad;
            line[len - 1] = 0;
            if (!ui_name_ok(line + 1, sizeof layout)) goto bad;
            strcpy(layout, line + 1);
            continue;
        }
        char *eq = strchr(line, '=');
        if (!eq || !layout[0] || out->n == UI_LAYOUT_MAX) goto bad;
        UiPanel *p = &out->panel[out->n];
        size_t k = (size_t)(eq - line);
        while (k && (line[k - 1] == ' ' || line[k - 1] == '\t')) k--;
        if (!k || k >= sizeof p->pane) goto bad;
        memcpy(p->pane, line, k);
        p->pane[k] = 0;
        strcpy(p->layout, layout);
        float v[4];
        char *s = eq + 1;
        for (int i = 0; i < 4; i++) {
            char *end;
            v[i] = strtof(s, &end);
            if (end == s) goto bad;
            s = end;
        }
        while (*s == ' ' || *s == '\t') s++;
        p->x = v[0], p->y = v[1], p->sx = v[2], p->sy = v[3];
        if (*s || !ui_panel_ok(p)) goto bad;
        for (int i = 0; i < out->n; i++)
            if (!strcmp(out->panel[i].layout, p->layout) && !strcmp(out->panel[i].pane, p->pane)) goto bad;
        out->n++;
    }
    if (head) return 0;
bad:
    memset(out, 0, sizeof *out);
    return no ? no : 1;
}

// Writes the same format, panels at their vanilla place left out. The length, or -1 when it does not fit.
static inline int ui_preset_write(const UiPreset *in, char *out, size_t cap) {
    int n = snprintf(out, cap, "%s\n", UI_LAYOUT_HEAD);
    char done[UI_LAYOUT_MAX] = {0};
    for (int i = 0; i < in->n; i++) {
        if (done[i] || ui_panel_is_vanilla(&in->panel[i])) continue;
        if (n < 0 || (size_t)n >= cap) return -1;
        n += snprintf(out + n, cap - (size_t)n, "[%s]\n", in->panel[i].layout);
        for (int j = i; j < in->n; j++) {
            const UiPanel *p = &in->panel[j];
            if (done[j] || ui_panel_is_vanilla(p) || strcmp(p->layout, in->panel[i].layout)) continue;
            if ((size_t)n >= cap) return -1;
            // %.9g gives a float back bit for bit
            n += snprintf(out + n, cap - (size_t)n, "%s = %.9g %.9g %.9g %.9g\n", p->pane, p->x, p->y, p->sx, p->sy);
            done[j] = 1;
        }
    }
    return n < 0 || (size_t)n >= cap ? -1 : n;
}

// The matrix step: m is the pane's global matrix as the game just computed it (3 rows of 4), parent its parent's (NULL:
// none). The result is the matrix the game would have computed with the pane's position moved by x, y and its scale
// multiplied by sx, sy.
static inline void ui_panel_apply(const UiPanel *p, const float *parent, float m[12]) {
    for (int r = 0; r < 3; r++) {
        float px = parent ? parent[4 * r] : r == 0, py = parent ? parent[4 * r + 1] : r == 1;
        m[4 * r] *= p->sx;
        m[4 * r + 1] *= p->sy;
        m[4 * r + 3] += px * p->x + py * p->y;
    }
}

// The dialogue at percent of the game's size (TOTK_TEXT_SIZE, 85 to 150): the text box under a talk with its text, and the
// subtitles of a cutscene. The box is scaled as a whole, so lines break where the game breaks them, and keeps its place at
// the bottom of the screen. The replies to choose from stand right of the box; once it has grown to where they are, they
// move above it, and they grow less, so that six of them fit there. 100: no panels.
#define UI_DIALOG_PANELS 10
static inline void ui_dialog_panels(int percent, UiPreset *out) {
    // units of a 1920x1080 screen from its middle, y up (the layouts MessageDialog_00 and MessageDemo_00)
    const float bottom = -474, name_top = -238, right = 459;                 // the box with the button mark under it
    const float reply_y = 70, reply_x = 30, reply_w = 186, reply_low = 544;  // the replies' pane: its height, their middle and half width in it, the sixth's lower edge
    const float caption_low = -462;                                          // the subtitles' lower edge in their pane
    static const char *const box[] = {"N_NameBase_00", "N_SystemBase_00", "N_PadBase_00", "N_NameS_00", "N_Type_00", "N_Type_01", "N_Type_02", "N_Type_03"};
    float s = (float)percent / 100.0f;
    memset(out, 0, sizeof *out);
    if (percent == 100) return;
    for (int i = 0; i < 8; i++) {
        UiPanel *p = &out->panel[out->n++];
        strcpy(p->layout, "MessageDialog_00"), strcpy(p->pane, box[i]);
        p->y = bottom - bottom * s, p->sx = p->sy = s;
    }
    UiPanel *p = &out->panel[out->n++];
    strcpy(p->layout, "MessageDialog_00"), strcpy(p->pane, "N_BtnNum_00");
    p->sx = p->sy = s > 1.2f ? 1.2f : s;
    p->x = (reply_x + reply_w) * (1 - p->sx);   // the right edge stays
    if (right * s > 660 + p->x + (reply_x - reply_w) * p->sx)
        p->y = bottom + (name_top - bottom) * s - reply_y + reply_low * p->sy;
    p = &out->panel[out->n++];
    strcpy(p->layout, "MessageDemo_00"), strcpy(p->pane, "N_Pos_00");
    p->y = caption_low - caption_low * s, p->sx = p->sy = s;
}

// ---- the editor's arithmetic. Places are fractions of the game's picture, 0..1 from the top left.
// One panel as it is on the screen: at the preset's values its place was computed with, x0..y1 the box around what it
// shows, ux and uy how far one unit of at.x and at.y moves it (uy is negative: the game's y goes up), ox and oy its
// origin, which scaling leaves in place.
typedef struct {
    int panel;   // index in ui_layout_panels
    UiPanel at;
    float x0, y0, x1, y1, ux, uy, ox, oy;
} UiPanelView;

enum { UI_EDGE_L = 1, UI_EDGE_R = 2, UI_EDGE_T = 4, UI_EDGE_B = 8 };
#define UI_EDIT_SCALE_MIN 0.25f
#define UI_EDIT_SCALE_MAX 4.0f

static inline float ui_clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

// The panel after the mouse went dx, dy since it took v: edges 0 moves it, else those edges follow the mouse and the
// opposite ones stay. keep: the same factor both ways. The middle of the box stays on the picture, so a panel cannot be
// lost. *out: the preset's values, box: where the panel will be.
static inline void ui_panel_drag(const UiPanelView *v, int edges, float dx, float dy, int keep, UiPanel *out, float box[4]) {
    float w = v->x1 - v->x0, h = v->y1 - v->y0, rx = 1, ry = 1;
    *out = v->at;
    box[0] = v->x0, box[1] = v->y0, box[2] = v->x1, box[3] = v->y1;
    if (!(w > 0) || !(h > 0) || v->ux == 0 || v->uy == 0) return;
    if (edges & (UI_EDGE_L | UI_EDGE_R)) rx = (w + (edges & UI_EDGE_L ? -dx : dx)) / w;
    if (edges & (UI_EDGE_T | UI_EDGE_B)) ry = (h + (edges & UI_EDGE_T ? -dy : dy)) / h;
    if (keep && edges) rx = ry = fabsf(rx - 1) > fabsf(ry - 1) ? rx : ry;
    // a preset written by hand may start outside the editor's range: it is not pulled in by a move
    if (rx != 1) rx = ui_clampf(v->at.sx * rx, UI_EDIT_SCALE_MIN, UI_EDIT_SCALE_MAX) / v->at.sx;
    if (ry != 1) ry = ui_clampf(v->at.sy * ry, UI_EDIT_SCALE_MIN, UI_EDIT_SCALE_MAX) / v->at.sy;
    if (keep && edges) rx = ry = rx < 1 ? fmaxf(rx, ry) : fminf(rx, ry);
    float fx = edges & UI_EDGE_L ? v->x1 : v->x0, fy = edges & UI_EDGE_T ? v->y1 : v->y0;   // what stays
    float mx = (fx - v->ox) * (1 - rx), my = (fy - v->oy) * (1 - ry);                       // the origin's way there
    if (!edges) mx = dx, my = dy;
    float x0 = v->ox + (v->x0 - v->ox) * rx + mx, y0 = v->oy + (v->y0 - v->oy) * ry + my;
    float cx = x0 + w * rx / 2, cy = y0 + h * ry / 2;
    float bx = ui_clampf(cx, 0, 1) - cx, by = ui_clampf(cy, 0, 1) - cy;
    out->x = ui_clampf(v->at.x + (mx + bx) / v->ux, -UI_MOVE_MAX, UI_MOVE_MAX);
    out->y = ui_clampf(v->at.y + (my + by) / v->uy, -UI_MOVE_MAX, UI_MOVE_MAX);
    out->sx = v->at.sx * rx;
    out->sy = v->at.sy * ry;
    box[0] = x0 + bx, box[1] = y0 + by, box[2] = x0 + bx + w * rx, box[3] = y0 + by + h * ry;
}

// Puts one panel's values into a preset (at their vanilla values: takes it out). 0 when the preset is full.
static inline int ui_preset_put(UiPreset *s, const UiPanel *p) {
    int i = 0;
    while (i < s->n && (strcmp(s->panel[i].layout, p->layout) || strcmp(s->panel[i].pane, p->pane))) i++;
    if (ui_panel_is_vanilla(p)) {
        if (i < s->n) memmove(&s->panel[i], &s->panel[i + 1], (size_t)(--s->n - i) * sizeof *p);
        return 1;
    }
    if (i == UI_LAYOUT_MAX) return 0;
    s->panel[i] = *p;
    if (i == s->n) s->n++;
    return 1;
}

// ---- the running game (ui_layout.c)
// The panels the editor offers. Another menu joins by adding its rows here.
typedef struct { const char *layout, *pane; int text; } UiPanelInfo;   // text: its name, a UiTextId
extern const UiPanelInfo ui_layout_panels[];
extern const int ui_layout_panel_count;
int ui_layout_available(void);       // this build has the hook sites (game 1.2.1 and 1.4.3)
void ui_layout_frame(void);          // once per pad read on the game thread: finds the preset's panes
void ui_layout_set(const UiPreset *preset);   // shows a preset that is not saved (the editor); any thread. The dialogue's size stays
void ui_layout_reload(void);         // reads the chosen preset's file again, dropping what ui_layout_set showed
void ui_layout_edit(int on);         // the editor is open: ui_layout_views is kept up to date
int ui_layout_views(UiPanelView *out, int max);   // the offered panels on the screen now; out NULL: how many
const char *ui_layout_dir(void);     // the folder of the preset files, in UTF-8

#ifdef __cplusplus
}
#endif
