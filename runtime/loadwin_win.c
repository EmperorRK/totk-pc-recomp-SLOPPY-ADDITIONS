// The loading window on Windows (loadwin.h): one borderless window on a thread of its own, so it moves while the start's
// threads work. The panel is painted into a bitmap 30 times a second, with GDI for the text and hearts.c for the hearts;
// the buttons and the log are child windows. Any free spot drags it, and closing it ends the game.
//
// Sizes are in 96-DPI units; px() makes them pixels of the monitor the window is on.
#include <io.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <dwmapi.h>

#include "hearts.h"
#include "host.h"
#include "loadwin_panel.h"
#include "platform/platform.h"
#include "ui_text.h"

// ---- the look
enum { WIDTH = 600, HEIGHT = 376, MARGIN = 28, ICON = 72, HEARTS_AT = 222 };
enum { BUTTON_W = 150, BUTTON_H = 32, BUTTON_TOP = 324 };
enum { LOG_H = 300, LOG_GAP = 12, LOG_FOOT = 20 };   // under the panel once Details is open, with the copy button below it
enum { COPIED_MS = 2000, TICK_MS = 33 };

#define INK RGB(243, 234, 216)
#define INK_SOFT RGB(168, 159, 142)
#define INK_FAILED RGB(222, 128, 100)
#define INK_LOG RGB(214, 206, 190)
#define PAPER RGB(16, 13, 10)
#define PAPER_LOG RGB(10, 8, 6)
#define LINE RGB(92, 74, 51)
#define BORDER RGB(74, 60, 40)
#define GOLD RGB(190, 152, 92)
#define BUTTON_UP RGB(36, 29, 22)
#define BUTTON_DOWN RGB(56, 45, 33)

enum { F_NAME, F_VERSION, F_HEADING, F_TEXT, F_SMALL, F_BUTTON, F_LOG, FONTS };
static const struct { int height, weight; const wchar_t *face; } font_table[FONTS] = {
    [F_NAME] = {30, FW_BOLD, L"Georgia"},        [F_VERSION] = {13, FW_NORMAL, L"Segoe UI"},
    [F_HEADING] = {21, FW_SEMIBOLD, L"Segoe UI"}, [F_TEXT] = {15, FW_NORMAL, L"Segoe UI"},
    [F_SMALL] = {13, FW_NORMAL, L"Segoe UI"},    [F_BUTTON] = {14, FW_NORMAL, L"Segoe UI"},
    [F_LOG] = {13, FW_NORMAL, L"Consolas"},
};

enum { SAY_LEAVE = WM_APP + 1, SAY_FAIL };
enum { B_DETAILS = 1, B_COPY, B_CLOSE, LOG_VIEW };

// The window's thread owns all of it; other threads use hwnd, thread and the events
static struct {
    HWND volatile hwnd;
    HWND close, details, copy, log;
    DWORD thread;
    PlatEvent ready, gone;
    int background, expanded, by_player;
    UINT dpi;
    HFONT font[FONTS];
    HICON icon;
    HBRUSH log_paper;
    WNDPROC edit_proc;
    HDC canvas;              // the panel's picture, and its pixels
    uint32_t *pixels;
    SIZE canvas_size;
    LARGE_INTEGER ticked;    // when the last tick was
    unsigned ticks, copied_until;
    HeartRow hearts;
    LwView view;
} g;

static int px(int units) { return MulDiv(units, (int)g.dpi, 96); }

static void look_free(void) {
    for (int i = 0; i < FONTS; i++)
        if (g.font[i]) DeleteObject(g.font[i]);
    if (g.icon) DestroyIcon(g.icon);
    memset(g.font, 0, sizeof g.font);
    g.icon = NULL;
}

// Everything that depends on the monitor's scale. Windows takes Chinese, Japanese and Korean letters from its own fonts.
static void look_make(void) {
    look_free();
    for (int i = 0; i < FONTS; i++)
        g.font[i] = CreateFontW(-px(font_table[i].height), 0, 0, 0, font_table[i].weight, 0, 0, 0, DEFAULT_CHARSET,
                                OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, font_table[i].face);
    g.icon = LoadImageW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(1), IMAGE_ICON, px(ICON), px(ICON), 0);
    if (g.log) SendMessageW(g.log, WM_SETFONT, (WPARAM)g.font[F_LOG], TRUE);
}

// ---- what it says
typedef struct { char s[768]; size_t n; } Text;

static void add(Text *t, const char *format, ...) {
    va_list a;
    va_start(a, format);
    int n = vsnprintf(t->s + t->n, sizeof t->s - t->n, format, a);
    va_end(a);
    if (n > 0) t->n = t->n + (size_t)n < sizeof t->s ? t->n + (size_t)n : sizeof t->s - 1;
}

static void add_dot(Text *t) { add(t, "  \xc2\xb7  "); }

// A number with the language's sign between the thousands
static const char *number(uint64_t v, char out[64]) {
    char digits[24];
    int n = snprintf(digits, sizeof digits, "%llu", (unsigned long long)v);
    const char *sign = menu_text(UI_LW_THOUSANDS);
    Text t = {.n = 0};
    for (int i = 0; i < n; i++) add(&t, "%s%c", i && (n - i) % 3 == 0 ? sign : "", digits[i]);
    snprintf(out, 64, "%.63s", t.s);
    return out;
}

static void add_count(Text *t, uint64_t done, uint64_t total) {
    char a[64], b[64];
    add(t, menu_text(UI_LW_COUNT), number(done, a), number(total, b));
}

// "about 25 s", in steps of five seconds and then in minutes; `soon` for the last few seconds
static void add_wait(Text *t, double s, double few, UiTextId soon, UiTextId seconds, UiTextId minutes) {
    if (s < few) add(t, "%s", menu_text(soon));
    else if (s < 57.5) add(t, menu_text(seconds), (int)((s + 4.999) / 5) * 5);
    else add(t, menu_text(minutes), s < 90 ? 1 : (int)(s / 60 + 0.5));
}

static const char *stage_name(int s) {
    static const UiTextId name[LW_STAGES] = {
        [LW_START] = UI_LW_STAGE_START,     [LW_GPU] = UI_LW_STAGE_GPU,             [LW_FILES] = UI_LW_STAGE_FILES,
        [LW_SHADERS] = UI_LW_STAGE_SHADERS, [LW_PIPELINES] = UI_LW_STAGE_PIPELINES, [LW_GAME] = UI_LW_STAGE_GAME};
    return menu_text(name[s]);
}

static void say_version(Text *t) {
    char game[16];
    snprintf(game, sizeof game, "%d.%d.%d", rt_game_version / 100, rt_game_version / 10 % 10, rt_game_version % 10);
    add(t, menu_text(UI_LW_VERSION), rt_port_label, game);
}

static void say_stage(Text *t, const StartView *v) {
    char left[64];
    add(t, "%s", stage_name(v->stage));
    if (!v->total) return;
    add_dot(t), add_count(t, v->done, v->total);
    add_dot(t), add(t, menu_text(UI_LW_LEFT_ITEMS), number(v->total - v->done, left));
    if (v->task_left_s < 0 || v->done >= v->total) return;
    add_dot(t), add_wait(t, v->task_left_s, 10, UI_LW_LEFT_FEW, UI_LW_LEFT_SEC, UI_LW_LEFT_MIN);
}

static void say_beside(Text *t, const StartView *v) {
    Text what = {.n = 0};
    add(&what, "%s", stage_name(v->other));
    if (v->other_total) add_dot(&what), add_count(&what, v->other_done, v->other_total);
    add(t, menu_text(UI_LW_ALSO), what.s);
}

static void say_time(Text *t, const LwView *v) {
    int s = (int)v->elapsed_s;
    add(t, menu_text(UI_LW_ELAPSED), s / 60, s % 60);
    if (v->failed || v->at.game_left_s < 0) return;
    add_dot(t), add_wait(t, v->at.game_left_s, 3, UI_LW_GAME_SOON, UI_LW_GAME_SEC, UI_LW_GAME_MIN);
}

// ---- painting
enum { ONE_LINE = DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS, WRAPPED = DT_LEFT | DT_WORDBREAK };

static void write_in(HDC dc, RECT r, int font, COLORREF ink, UINT how, const char *text) {
    wchar_t w[1024];
    if (!MultiByteToWideChar(CP_UTF8, 0, text, -1, w, (int)(sizeof w / sizeof *w))) return;
    SelectObject(dc, g.font[font]);
    SetTextColor(dc, ink);
    DrawTextW(dc, w, -1, &r, how | DT_NOPREFIX);
}

// A rectangle in one colour: the DC's own brush and pen take any, so there is nothing to make and free
static void fill(HDC dc, const RECT *r, COLORREF c) {
    SetDCBrushColor(dc, c);
    FillRect(dc, r, GetStockObject(DC_BRUSH));
}

static void pens(HDC dc, COLORREF line, COLORREF inside) {
    SelectObject(dc, GetStockObject(DC_PEN)), SetDCPenColor(dc, line);
    SelectObject(dc, GetStockObject(DC_BRUSH)), SetDCBrushColor(dc, inside);
}

// The name, its letters set apart. Centred by hand: DrawText would count the space behind the last letter.
static void paint_name(HDC dc, int middle) {
    static const wchar_t name[] = L"TOTK RECOMP";
    int letters = (int)(sizeof name / sizeof *name) - 1, apart = px(4);
    SIZE size;
    SelectObject(dc, g.font[F_NAME]);
    SetTextColor(dc, INK);
    SetTextCharacterExtra(dc, apart);
    GetTextExtentPoint32W(dc, name, letters, &size);
    TextOutW(dc, middle - (size.cx - apart) / 2, px(120) - size.cy / 2, name, letters);
    SetTextCharacterExtra(dc, 0);
}

static void paint_rule(HDC dc, int middle) {
    int y = px(150), outer = px(150), inner = px(12), d = px(4);
    pens(dc, LINE, LINE);
    MoveToEx(dc, middle - outer, y, NULL), LineTo(dc, middle - inner, y);
    MoveToEx(dc, middle + inner, y, NULL), LineTo(dc, middle + outer, y);
    pens(dc, GOLD, GOLD);
    Polygon(dc, (POINT[]){{middle, y - d}, {middle + d, y}, {middle, y + d}, {middle - d, y}}, 4);
}

static void paint(HDC dc, uint32_t *pixels, int w, int h) {
    const LwView *v = &g.view;
    RECT all = {0, 0, w, h};
    int left = px(MARGIN), right = w - left, middle = w / 2;
#define ROW(top, bottom) ((RECT){left, px(top), right, px(bottom)})
    fill(dc, &all, PAPER);
    SetBkMode(dc, TRANSPARENT);
    if (!v->failed) {
        GdiFlush();   // GDI is done with the pixels
        hearts_draw(&g.hearts, pixels, w, h, middle, HEARTS_AT * g.dpi / 96.0, g.dpi / 96.0);
    }
    if (g.icon) DrawIconEx(dc, middle - px(ICON / 2), px(22), g.icon, px(ICON), px(ICON), 0, NULL, DI_NORMAL);
    paint_name(dc, middle);
    paint_rule(dc, middle);
    Text version = {.n = 0}, time = {.n = 0};
    say_version(&version);
    write_in(dc, (RECT){0, px(157), w, px(177)}, F_VERSION, INK_SOFT, DT_CENTER | DT_SINGLELINE | DT_VCENTER, version.s);

    if (v->failed) {   // the reason in the hearts' place; the hint alone when there is none
        const char *hint = menu_text(UI_LW_FAILED_HINT);
        write_in(dc, ROW(188, 220), F_HEADING, INK_FAILED, DT_CENTER | ONE_LINE, menu_text(UI_LW_FAILED));
        write_in(dc, ROW(226, 282), F_TEXT, INK, WRAPPED | DT_END_ELLIPSIS, v->why[0] ? v->why : hint);
        if (v->why[0]) write_in(dc, ROW(284, 316), F_SMALL, INK_SOFT, WRAPPED, hint);
    } else {
        Text stage = {.n = 0}, beside = {.n = 0};
        say_stage(&stage, &v->at);
        write_in(dc, ROW(254, 276), F_TEXT, INK, DT_CENTER | ONE_LINE, stage.s);
        if (v->at.other >= 0) {
            say_beside(&beside, &v->at);
            write_in(dc, ROW(277, 297), F_SMALL, INK_SOFT, DT_CENTER | ONE_LINE, beside.s);
        }
    }
    say_time(&time, v);
    RECT foot = ROW(BUTTON_TOP, BUTTON_TOP + BUTTON_H);
    foot.right -= px(BUTTON_W) + px(12);
    write_in(dc, foot, F_SMALL, INK_SOFT, DT_LEFT | ONE_LINE, time.s);
    SetDCBrushColor(dc, BORDER);
    FrameRect(dc, &all, GetStockObject(DC_BRUSH));
#undef ROW
}

static void canvas_free(void) {
    if (!g.canvas) return;
    HGDIOBJ bitmap = GetCurrentObject(g.canvas, OBJ_BITMAP);
    DeleteDC(g.canvas);
    DeleteObject(bitmap);
    g.canvas = NULL, g.pixels = NULL;
}

// The picture as large as the window: 32 bits a pixel, the first row on top
static int canvas_ready(HDC like, SIZE size) {
    if (g.canvas && size.cx == g.canvas_size.cx && size.cy == g.canvas_size.cy) return 1;
    canvas_free();
    BITMAPINFO info = {.bmiHeader = {.biSize = sizeof info.bmiHeader, .biWidth = size.cx, .biHeight = -size.cy,
                                     .biPlanes = 1, .biBitCount = 32, .biCompression = BI_RGB}};
    void *pixels = NULL;
    HBITMAP bitmap = CreateDIBSection(like, &info, DIB_RGB_COLORS, &pixels, NULL, 0);
    HDC canvas = bitmap ? CreateCompatibleDC(like) : NULL;
    if (!canvas) {
        if (bitmap) DeleteObject(bitmap);
        return 0;
    }
    SelectObject(canvas, bitmap);
    g.canvas = canvas, g.pixels = pixels, g.canvas_size = size;
    return 1;
}

static void paint_window(HWND h) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(h, &ps);
    RECT r;
    GetClientRect(h, &r);
    if (r.right > 0 && r.bottom > 0 && canvas_ready(dc, (SIZE){r.right, r.bottom})) {
        paint(g.canvas, g.pixels, r.right, r.bottom);
        BitBlt(dc, 0, 0, r.right, r.bottom, g.canvas, 0, 0, SRCCOPY);
    }
    EndPaint(h, &ps);
}

static void paint_button(const DRAWITEMSTRUCT *b) {
    HDC dc = b->hDC;
    int down = b->itemState & ODS_SELECTED;
    SetBkMode(dc, TRANSPARENT);
    if (b->CtlID == B_CLOSE) {
        fill(dc, &b->rcItem, down ? BUTTON_DOWN : PAPER);
        write_in(dc, b->rcItem, F_HEADING, INK_SOFT, DT_CENTER | DT_SINGLELINE | DT_VCENTER, "\xc3\x97");   // U+00D7
        return;
    }
    fill(dc, &b->rcItem, PAPER);
    pens(dc, LINE, down ? BUTTON_DOWN : BUTTON_UP);
    RoundRect(dc, b->rcItem.left, b->rcItem.top, b->rcItem.right, b->rcItem.bottom, px(8), px(8));
    Text t = {.n = 0};
    if (b->CtlID == B_COPY) add(&t, "%s", menu_text(g.copied_until ? UI_LW_COPIED : UI_LW_COPY));
    else if (g.expanded) add(&t, "%s \xe2\x96\xb4", menu_text(UI_LW_HIDE));   // U+25B4, U+25BE: up, down
    else add(&t, "%s \xe2\x96\xbe", menu_text(UI_LW_DETAILS));
    write_in(dc, b->rcItem, F_BUTTON, INK, DT_CENTER | ONE_LINE, t.s);
}

// ---- where things are
static int height_now(void) { return px(HEIGHT) + (g.expanded ? px(LOG_H) + px(LOG_GAP) + px(BUTTON_H) + px(LOG_FOOT) : 0); }

static void place(HWND h, int x, int y, int w, int tall, int seen) {
    SetWindowPos(h, NULL, x, y, w, tall, SWP_NOZORDER | SWP_NOACTIVATE | (seen ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
}

// Sizes the window and puts everything in its place. It grows downward, and moves up only when it would leave the screen.
static void arrange(void) {
    RECT at;
    MONITORINFO screen = {.cbSize = sizeof screen};
    GetWindowRect(g.hwnd, &at);
    GetMonitorInfoW(MonitorFromWindow(g.hwnd, MONITOR_DEFAULTTOPRIMARY), &screen);
    int w = px(WIDTH), h = height_now(), top = at.top;
    if (top > screen.rcWork.bottom - h) top = screen.rcWork.bottom - h;
    if (top < screen.rcWork.top) top = screen.rcWork.top;
    SetWindowPos(g.hwnd, NULL, at.left, top, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
    int margin = px(MARGIN), button = px(BUTTON_W), buttons = w - margin - button;
    place(g.close, w - px(40), px(8), px(32), px(32), 1);
    place(g.details, buttons, px(BUTTON_TOP), button, px(BUTTON_H), 1);
    place(g.log, margin, px(HEIGHT), w - 2 * margin, px(LOG_H), g.expanded);
    place(g.copy, buttons, px(HEIGHT) + px(LOG_H) + px(LOG_GAP), button, px(BUTTON_H), g.expanded);
    InvalidateRect(g.hwnd, NULL, FALSE);
    InvalidateRect(g.details, NULL, FALSE);
}

static void expand(int on) {
    if (g.expanded == on) return;
    g.expanded = on;
    arrange();
    if (on) SendMessageW(g.log, WM_VSCROLL, SB_BOTTOM, 0);
}

// ---- the log view, a read-only edit control
enum { LOG_MOST = 2000000, LOG_SPARE = 500000 };   // characters: past the one, the oldest of the other go

static LRESULT tell_log(UINT message, WPARAM w, LPARAM l) { return SendMessageW(g.log, message, w, l); }

// The text as the control wants it: UTF-16, lines ending in CR LF, no zeros. The caller frees it.
static wchar_t *for_edit(const char *text, size_t n) {
    char *lines = malloc(2 * n + 1);   // at worst every byte is a line end
    if (!lines) return NULL;
    size_t m = 0;
    for (size_t i = 0; i < n; i++) {
        if (text[i] == '\n' && !(i && text[i - 1] == '\r')) lines[m++] = '\r';
        lines[m++] = text[i] ? text[i] : ' ';
    }
    wchar_t *wide = malloc((m + 1) * sizeof *wide);   // never more units than bytes
    if (wide) wide[MultiByteToWideChar(CP_UTF8, 0, lines, (int)m, wide, (int)m)] = 0;
    free(lines);
    return wide;
}

// Adds text at the end. Who reads further up keeps the lines and the selection they have; who is at the end stays there.
static void log_add(const char *text, size_t n) {
    wchar_t *wide = for_edit(text, n);
    if (!wide) return;
    SCROLLINFO bar = {.cbSize = sizeof bar, .fMask = SIF_ALL};
    GetScrollInfo(g.log, SB_VERT, &bar);
    int at_end = !g.expanded || bar.nPos + (int)bar.nPage > bar.nMax || (int)bar.nPage >= bar.nMax;
    int first_line = (int)tell_log(EM_GETFIRSTVISIBLELINE, 0, 0);
    DWORD from = 0, to = 0;
    tell_log(EM_GETSEL, (WPARAM)&from, (LPARAM)&to);
    if (g.expanded) tell_log(WM_SETREDRAW, FALSE, 0);   // turning it on again would show a hidden view
    if (GetWindowTextLengthW(g.log) > LOG_MOST) {
        int lines = (int)tell_log(EM_LINEFROMCHAR, LOG_SPARE, 0) + 1;
        int chars = (int)tell_log(EM_LINEINDEX, lines, 0);
        if (chars > 0) {
            tell_log(EM_SETSEL, 0, chars);
            tell_log(EM_REPLACESEL, FALSE, (LPARAM)L"");
            first_line = max(first_line - lines, 0);
            from -= min(from, (DWORD)chars), to -= min(to, (DWORD)chars);
        }
    }
    int end = GetWindowTextLengthW(g.log);
    tell_log(EM_SETSEL, end, end);
    tell_log(EM_REPLACESEL, FALSE, (LPARAM)wide);
    free(wide);
    if (from != to || !at_end) tell_log(EM_SETSEL, from, to);
    if (at_end) tell_log(WM_VSCROLL, SB_BOTTOM, 0);
    else tell_log(EM_LINESCROLL, 0, first_line - (int)tell_log(EM_GETFIRSTVISIBLELINE, 0, 0));
    if (g.expanded) tell_log(WM_SETREDRAW, TRUE, 0), InvalidateRect(g.log, NULL, TRUE);
}

static void log_copy(void) {
    int n = GetWindowTextLengthW(g.log);
    wchar_t *wide = malloc(((size_t)n + 1) * sizeof *wide);
    char *text = malloc(3 * (size_t)n + 1);   // three bytes at most for one unit
    if (wide && text) {
        n = GetWindowTextW(g.log, wide, n + 1);
        text[n ? WideCharToMultiByte(CP_UTF8, 0, wide, n, text, 3 * n, NULL, NULL) : 0] = 0;
        if (plat_clipboard_set(text)) g.copied_until = g.ticks + COPIED_MS / TICK_MS;
    }
    free(wide);
    free(text);
    InvalidateRect(g.copy, NULL, FALSE);
}

// Ctrl+A selects all, which a read-only edit control does not do by itself
static LRESULT CALLBACK log_proc(HWND h, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_KEYDOWN && w == 'A' && GetKeyState(VK_CONTROL) < 0) return SendMessageW(h, EM_SETSEL, 0, -1), 0;
    if (message == WM_CHAR && w == 'A' - '@') return 0;   // its character would beep
    return CallWindowProcW(g.edit_proc, h, message, w, l);
}

// ---- the window
static void opacity(double share) { SetLayeredWindowAttributes(g.hwnd, 0, (BYTE)(255 * share), LWA_ALPHA); }

static void put_at(HWND place_in_order) {
    SetWindowPos(g.hwnd, place_in_order, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

static double seconds_since_tick(void) {
    LARGE_INTEGER now, per_s;
    QueryPerformanceCounter(&now), QueryPerformanceFrequency(&per_s);
    double s = g.ticked.QuadPart ? (double)(now.QuadPart - g.ticked.QuadPart) / (double)per_s.QuadPart : 0;
    g.ticked = now;
    return s < 0.25 ? s : 0.25;   // a stall does not make the hearts jump
}

static void tick(void) {
    double dt = seconds_since_tick();
    int ask = g.ticks++ % 2 == 0;   // the state and the log move slower than the picture
    if (g.copied_until && g.ticks >= g.copied_until) g.copied_until = 0, InvalidateRect(g.copy, NULL, FALSE);
    if (ask && g.hearts.leaving < 0) lw_view(&g.view);
    hearts_share(&g.hearts, g.view.at.share, dt);
    if (g.hearts.leaving >= 0) {
        double left = hearts_opacity(&g.hearts);
        if (left <= 0) {
            DestroyWindow(g.hwnd);
            return;
        }
        if (left < 1) opacity(left);
    }
    size_t n;
    char *text = ask ? lw_log_take(&n) : NULL;
    if (text) log_add(text, n);
    free(text);
    InvalidateRect(g.hwnd, &(RECT){0, 0, px(WIDTH), px(HEIGHT)}, FALSE);
}

// The game window is there: the panel stays on top of it for the flash and the fade. Nobody watches a test run's panel or
// a minimized one, so those go at once.
static void leave(void) {
    g.by_player = 0;
    if (g.background || IsIconic(g.hwnd) || g.hearts.leaving >= 0) {
        DestroyWindow(g.hwnd);
        return;
    }
    hearts_leave(&g.hearts);
    SetWindowLongPtrW(g.hwnd, GWL_EXSTYLE, GetWindowLongPtrW(g.hwnd, GWL_EXSTYLE) | WS_EX_LAYERED);
    opacity(1);
    put_at(HWND_TOPMOST);
    InvalidateRect(g.hwnd, NULL, FALSE);
}

static void fail(void) {
    if (g.hearts.leaving >= 0) {   // it was on its way out
        hearts_stay(&g.hearts);
        opacity(1);
        put_at(HWND_NOTOPMOST);
    }
    g.ticks = 0;   // the next tick asks for the failure and the last log lines
    if (g.copied_until) g.copied_until = 1;
    tick();
    expand(1);
    ShowWindow(g.hwnd, IsIconic(g.hwnd) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(g.hwnd);
    InvalidateRect(g.hwnd, NULL, FALSE);
}

static LRESULT CALLBACK panel_proc(HWND h, UINT message, WPARAM w, LPARAM l) {
    switch (message) {
    case WM_NCHITTEST: {   // what is not a button or the log drags the window, like a title bar
        LRESULT hit = DefWindowProcW(h, message, w, l);
        return hit == HTCLIENT ? HTCAPTION : hit;
    }
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: return paint_window(h), 0;
    case WM_DRAWITEM: return paint_button((const DRAWITEMSTRUCT *)l), TRUE;
    case WM_CTLCOLORSTATIC:   // what a read-only edit control asks with
        if ((HWND)l != g.log) break;
        SetTextColor((HDC)w, INK_LOG);
        SetBkColor((HDC)w, PAPER_LOG);
        return (LRESULT)g.log_paper;
    case WM_TIMER: return tick(), 0;
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case B_DETAILS: expand(!g.expanded); break;
        case B_COPY: log_copy(); break;
        case B_CLOSE: PostMessageW(h, WM_CLOSE, 0, 0); break;
        }
        return 0;
    case WM_DPICHANGED: {
        const RECT *at = (const RECT *)l;
        g.dpi = HIWORD(w);
        look_make();
        SetWindowPos(h, NULL, at->left, at->top, 0, 0, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOSIZE);
        arrange();
        return 0;
    }
    case SAY_LEAVE: return leave(), 0;
    case SAY_FAIL: return fail(), 0;
    case WM_CLOSE:   // the player: the close button, Alt+F4, the taskbar
        g.by_player = 1;
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        g.hwnd = NULL;
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, message, w, l);
}

static HWND child(const wchar_t *kind, DWORD style, int id) {
    return CreateWindowExW(0, kind, L"", WS_CHILD | style, 0, 0, 10, 10, g.hwnd, (HMENU)(INT_PTR)id, GetModuleHandleW(NULL),
                           NULL);
}

static void make_children(void) {
    g.close = child(L"BUTTON", BS_OWNERDRAW, B_CLOSE);
    g.details = child(L"BUTTON", BS_OWNERDRAW, B_DETAILS);
    g.copy = child(L"BUTTON", BS_OWNERDRAW, B_COPY);
    g.log = child(L"EDIT", WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_NOHIDESEL, LOG_VIEW);
    g.log_paper = CreateSolidBrush(PAPER_LOG);
    g.edit_proc = (WNDPROC)SetWindowLongPtrW(g.log, GWLP_WNDPROC, (LONG_PTR)log_proc);
    tell_log(EM_SETLIMITTEXT, 0, 0);   // as much as it can hold
    tell_log(EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(px(6), px(6)));
    // Dark scroll bars, where Windows has them. uxtheme.dll is not linked, so it is asked for here.
    HRESULT(WINAPI * set_theme)(HWND, const wchar_t *, const wchar_t *) = NULL;
    HMODULE uxtheme = LoadLibraryW(L"uxtheme.dll");
    if (uxtheme) set_theme = (void *)GetProcAddress(uxtheme, "SetWindowTheme");
    if (set_theme) set_theme(g.log, L"DarkMode_Explorer", NULL);
}

static HICON class_icon(int across, int down) {
    return LoadImageW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(across), GetSystemMetrics(down),
                      LR_SHARED);
}

static int make_window(void) {
    WNDCLASSEXW kind = {.cbSize = sizeof kind, .lpfnWndProc = panel_proc, .hInstance = GetModuleHandleW(NULL),
                        .hIcon = class_icon(SM_CXICON, SM_CYICON), .hIconSm = class_icon(SM_CXSMICON, SM_CYSMICON),
                        .hCursor = LoadCursorW(NULL, (const wchar_t *)IDC_ARROW), .lpszClassName = L"TotKRecompLoading"};
    RegisterClassExW(&kind);
    MONITORINFO screen = {.cbSize = sizeof screen};
    GetMonitorInfoW(MonitorFromPoint((POINT){0, 0}, MONITOR_DEFAULTTOPRIMARY), &screen);
    const RECT *room = &screen.rcWork;
    g.dpi = GetDpiForSystem();
    int w = px(WIDTH), h = height_now();
    g.hwnd = CreateWindowExW(WS_EX_APPWINDOW | (g.background ? WS_EX_NOACTIVATE : 0), kind.lpszClassName, L"TotK Recomp",
                             WS_POPUP | WS_CLIPCHILDREN | WS_SYSMENU | WS_MINIMIZEBOX, (room->left + room->right - w) / 2,
                             (room->top + room->bottom - h) / 2, w, h, NULL, NULL, kind.hInstance, NULL);
    if (!g.hwnd) {
        rt_log("loadwin: CreateWindowEx failed (%lu)", GetLastError());
        return 0;
    }
    UINT dpi = GetDpiForWindow(g.hwnd);
    if (dpi) g.dpi = dpi;
    // Windows 11 rounds the corners and colours the border; older versions refuse both, which is fine
    enum { CORNERS = 33, BORDER_COLOUR = 34 };   // DWMWA_WINDOW_CORNER_PREFERENCE, DWMWA_BORDER_COLOR
    int round = 2;                               // DWMWCP_ROUND
    COLORREF border = BORDER;
    DwmSetWindowAttribute(g.hwnd, CORNERS, &round, sizeof round);
    DwmSetWindowAttribute(g.hwnd, BORDER_COLOUR, &border, sizeof border);
    make_children();
    look_make();
    lw_view(&g.view);
    arrange();
    return 1;
}

static void panel_main(void *unused) {
    (void)unused;
    g.thread = GetCurrentThreadId();
    hearts_init(&g.hearts);
    int made = make_window();
    if (made && g.background) {
        SetWindowPos(g.hwnd, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    } else if (made) {
        ShowWindow(g.hwnd, SW_SHOW);
        SetForegroundWindow(g.hwnd);
    }
    if (made) SetTimer(g.hwnd, 1, TICK_MS, NULL);
    plat_event_set(&g.ready);
    if (made) {
        for (MSG m; GetMessageW(&m, NULL, 0, 0) > 0; DispatchMessageW(&m)) TranslateMessage(&m);
        look_free();
        canvas_free();
        DeleteObject(g.log_paper);
        lw_closed(g.by_player);
    }
    plat_event_set(&g.gone);
}

int lw_panel_open(int background) {
    g.background = background;
    plat_event_init(&g.ready, 1, 0);
    plat_event_init(&g.gone, 1, 0);
    if (!plat_thread_spawn(panel_main, NULL, "loading window", 0)) return 0;
    plat_event_wait(&g.ready);
    return g.log != NULL;   // made last: a player can have closed the window by now
}

static void say(UINT message) {
    HWND h = g.hwnd;
    if (h) PostMessageW(h, message, 0, 0);
}

void lw_panel_leave(void) { say(SAY_LEAVE); }
void lw_panel_fail(void) { say(SAY_FAIL); }
void lw_panel_wait(void) { plat_event_wait(&g.gone); }
int lw_panel_is_me(void) { return GetCurrentThreadId() == g.thread; }

// ---- the console
// Points the C streams and the process's standard handles at files, for a console that came or went: the old handles are
// closed, and the next file opened can get the same value and would then receive what goes to stderr.
static void streams_to(const char *in, const char *out) {
    const struct { FILE *stream; const char *name, *mode; DWORD which; } all[] = {
        {stdin, in, "r", STD_INPUT_HANDLE}, {stdout, out, "w", STD_OUTPUT_HANDLE}, {stderr, out, "w", STD_ERROR_HANDLE}};
    for (int i = 0; i < 3; i++)
        if (freopen(all[i].name, all[i].mode, all[i].stream))
            SetStdHandle(all[i].which, (HANDLE)_get_osfhandle(_fileno(all[i].stream)));
}

int lw_console_make(void) {
    HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
    int goes_somewhere = err && err != INVALID_HANDLE_VALUE && GetFileType(err) != FILE_TYPE_UNKNOWN;
    if (GetConsoleWindow() || goes_somewhere || !AllocConsole()) return 0;
    streams_to("CONIN$", "CONOUT$");
    setvbuf(stderr, NULL, _IONBF, 0);
    return 1;
}

int lw_console_leave(void) {
    DWORD user[2];
    if (!GetConsoleWindow() || GetConsoleProcessList(user, 2) != 1) return 0;   // a shell uses it too
    fflush(stdout);
    fflush(stderr);
    if (!FreeConsole()) return 0;
    streams_to("NUL", "NUL");
    return 1;
}
