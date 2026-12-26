// Test of runtime/gfx_window_win.c on a pretended desktop: monitors of different size, scale and refresh rate, and a
// window that moves, resizes and tells its procedure as Windows does. No real window. The user, the settings and the
// monitors change at random; after each step the window must be what the settings and the user made of it.
//   window_win_test [random <seed>] [trace]    trace prints the state after each step, to compare two versions. With
// OLD_WINDOW the monitor never changes under a fullscreen window or while the displays are being listed: the first
// version of the window got both wrong.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <imm.h>

#include "cfg.h"
#include "gfx.h"
#include "gfx_wsys.h"
#include "host.h"
#include "input.h"
#include "input_win.h"
#include "loadwin.h"
#include "platform/platform.h"
#include "ui/menu.h"
#include "vk.h"
#include <vulkan/vulkan_win32.h>

#define HW ((HWND)(uintptr_t)0x77)
#define USERS ((HWND)(uintptr_t)0x55)   // the window the user is in
#define CHECK(c, ...) do { if (!(c)) { printf("step %d, line %d: ", step, __LINE__); printf(__VA_ARGS__); printf("\n"); exit(1); } } while (0)

static int step, trace;
static uint32_t seed = 1;
static uint32_t rnd(uint32_t n) { seed = seed * 1664525u + 1013904223u; return (seed >> 8) % n; }

// ---- the desktop
typedef struct { RECT r; UINT dpi; uint32_t num, den; } Mon;   // num 0: only whole hertz are known
static Mon mon[3] = {{{0, 0, 2560, 1440}, 96, 143998, 1000}, {{2560, 0, 6400, 2160}, 192, 60000, 1001}, {{-1920, 0, 0, 1080}, 144, 0, 0}};
static int opens_on;                                 // the monitor new windows get
static struct {
    int made, shown, zoomed, iconic, top;
    LONG style;
    RECT r, normal;
    UINT dpi;
    WNDPROC proc;
} w;
static HWND front = USERS;
static int refuse_front, attached, suspended, awake, flashes, ime_off, busy_lists, no_acquire = 0;

static int width(RECT r) { return r.right - r.left; }
static int height(RECT r) { return r.bottom - r.top; }
static LRESULT deliver(UINT m, WPARAM a, LPARAM b) { return w.proc(HW, m, a, b); }

static int mon_of(RECT r) {   // the monitor with most of the rectangle
    long best = -1; int at = 0;
    for (int i = 0; i < 3; i++) {
        RECT x;
        long area = IntersectRect(&x, &r, &mon[i].r) ? (long)width(x) * height(x) : 0;
        if (area > best) best = area, at = i;
    }
    return at;
}
static int framed(void) { return (w.style & WS_CAPTION) == WS_CAPTION; }
static RECT frame(UINT dpi) { return (RECT){(LONG)(8 * dpi / 96), (LONG)(31 * dpi / 96), (LONG)(8 * dpi / 96), (LONG)(8 * dpi / 96)}; }
static RECT client(void) {
    RECT f = framed() ? frame(w.dpi) : (RECT){0};
    return (RECT){0, 0, width(w.r) - f.left - f.right, height(w.r) - f.top - f.bottom};
}

static void place(RECT r) {   // moves and tells as Windows does
    RECT was = client();
    const int moved = w.r.left != r.left || w.r.top != r.top;
    w.r = r;
    if (w.shown && moved) deliver(WM_MOVE, 0, MAKELPARAM(r.left, r.top));
    const UINT dpi = mon[mon_of(r)].dpi;
    if (w.made && dpi != w.dpi) {
        SIZE s = {MulDiv(width(r), (int)dpi, (int)w.dpi), MulDiv(height(r), (int)dpi, (int)w.dpi)};
        deliver(WM_GETDPISCALEDSIZE, dpi, (LPARAM)&s);
        w.dpi = dpi;
        RECT p = {r.left, r.top, r.left + s.cx, r.top + s.cy};
        if (mon_of(p) != mon_of(r)) OffsetRect(&p, mon[mon_of(r)].r.left - p.left, 0);
        deliver(WM_DPICHANGED, MAKEWPARAM(dpi, dpi), (LPARAM)&p);
        return;
    }
    RECT is = client();
    if (w.shown && !EqualRect(&was, &is)) deliver(WM_SIZE, w.zoomed ? SIZE_MAXIMIZED : SIZE_RESTORED, MAKELPARAM(is.right, is.bottom));
}

// ---- Windows, as far as the file calls it
static HWND f_CreateWindowExW(DWORD ex, LPCWSTR c, LPCWSTR n, DWORD style, int x, int y, int cx, int cy, HWND p, HMENU m, HINSTANCE i, LPVOID a) {
    (void)ex, (void)c, (void)n, (void)x, (void)y, (void)p, (void)m, (void)i, (void)a;
    deliver(WM_NCCREATE, 0, 0);
    w.style = (LONG)style, w.dpi = mon[opens_on].dpi;
    w.r = (RECT){mon[opens_on].r.left + 50, 50, mon[opens_on].r.left + 50 + cx, 50 + cy};
    w.normal = w.r, w.made = 1;
    return HW;
}
static ATOM f_RegisterClassExW(const WNDCLASSEXW *c) { w.proc = c->lpfnWndProc; return 1; }
static LONG f_GetWindowLongW(HWND h, int i) { (void)h, (void)i; return w.style; }
static LONG f_SetWindowLongW(HWND h, int i, LONG v) { (void)h, (void)i; LONG o = w.style; w.style = v; return o; }
static BOOL f_SetWindowPos(HWND h, HWND after, int x, int y, int cx, int cy, UINT f) {
    CHECK(h == HW, "another window is moved");
    RECT r = w.r;
    if (!(f & SWP_NOMOVE)) r.left = x, r.top = y;
    r.right = r.left + (f & SWP_NOSIZE ? width(w.r) : cx), r.bottom = r.top + (f & SWP_NOSIZE ? height(w.r) : cy);
    if (!(f & SWP_NOZORDER)) w.top = after == HWND_TOP || after == HWND_TOPMOST || after == HWND_NOTOPMOST;
    if (f & SWP_SHOWWINDOW) w.shown = 1;
    if (!(f & SWP_NOACTIVATE) && cfg_get("TOTK_BACKGROUND_WINDOW")) CHECK(0, "a background window is activated");
    const int restyled = (f & SWP_FRAMECHANGED) != 0;
    place(r);
    if (framed() && !w.zoomed && !w.iconic) w.normal = w.r;
    if (restyled) { RECT c = client(); deliver(WM_SIZE, SIZE_RESTORED, MAKELPARAM(c.right, c.bottom)); }
    return TRUE;
}
static BOOL f_GetWindowPlacement(HWND h, WINDOWPLACEMENT *p) {
    (void)h;
    if (p->length != sizeof *p) return FALSE;
    p->showCmd = w.zoomed ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL, p->rcNormalPosition = w.zoomed ? w.normal : w.r;
    return TRUE;
}
static RECT zoomed_rect(void) { return mon[mon_of(w.normal)].r; }
static BOOL f_SetWindowPlacement(HWND h, const WINDOWPLACEMENT *p) {
    (void)h;
    w.normal = p->rcNormalPosition, w.zoomed = p->showCmd == SW_SHOWMAXIMIZED;
    if (cfg_get("TOTK_BACKGROUND_WINDOW")) CHECK(p->showCmd == SW_SHOWNOACTIVATE, "a background window is activated");
    place(w.zoomed ? zoomed_rect() : w.normal);
    if (!w.zoomed) w.normal = w.r;
    return TRUE;
}
static BOOL f_ShowWindow(HWND h, int c) {
    (void)h;
    w.shown = 1;
    if (c == SW_RESTORE && w.iconic) w.iconic = 0, deliver(WM_SIZE, SIZE_RESTORED, 0);
    else if (c == SW_RESTORE && w.zoomed) w.zoomed = 0, place(w.normal);
    return TRUE;
}
static BOOL f_IsZoomed(HWND h) { (void)h; return w.zoomed; }
static BOOL f_IsIconic(HWND h) { (void)h; return w.iconic; }
static BOOL f_GetClientRect(HWND h, RECT *r) { (void)h; *r = client(); return TRUE; }
static UINT f_GetDpiForWindow(HWND h) { (void)h; return w.dpi; }
static UINT f_GetDpiForSystem(void) { return mon[0].dpi; }
static BOOL f_AdjustWindowRectExForDpi(RECT *r, DWORD style, BOOL menu, DWORD ex, UINT dpi) {
    (void)menu, (void)ex;
    CHECK(style == WS_OVERLAPPEDWINDOW, "the frame of another style is measured");
    RECT f = frame(dpi);
    r->left -= f.left, r->top -= f.top, r->right += f.right, r->bottom += f.bottom;
    return TRUE;
}
static HMONITOR f_MonitorFromRect(const RECT *r, DWORD f) { (void)f; return (HMONITOR)(uintptr_t)(mon_of(*r) + 1); }
static HMONITOR f_MonitorFromWindow(HWND h, DWORD f) { (void)h, (void)f; return f_MonitorFromRect(&w.r, 0); }
static BOOL f_GetMonitorInfoW(HMONITOR m, MONITORINFO *mi) {
    const int i = (int)(uintptr_t)m - 1;
    mi->rcMonitor = mon[i].r;
    if (mi->cbSize == sizeof(MONITORINFOEXW)) swprintf(((MONITORINFOEXW *)mi)->szDevice, CCHDEVICENAME, L"\\\\.\\DISPLAY%d", i + 1);
    else CHECK(mi->cbSize == sizeof(MONITORINFO), "MONITORINFO without its size");
    return TRUE;
}
static LONG f_GetDisplayConfigBufferSizes(UINT32 f, UINT32 *p, UINT32 *m) { (void)f; *p = busy_lists ? 1 : 2, *m = busy_lists ? 1 : 4; return ERROR_SUCCESS; }
static LONG f_QueryDisplayConfig(UINT32 f, UINT32 *p, DISPLAYCONFIG_PATH_INFO *path, UINT32 *m, DISPLAYCONFIG_MODE_INFO *mode, void *t) {
    (void)f, (void)mode, (void)t;
    if (busy_lists) { busy_lists--; return ERROR_INSUFFICIENT_BUFFER; }
    CHECK(*p == 2 && *m == 4, "the lists' sizes");
    for (int i = 0; i < 2; i++) path[i].sourceInfo.id = (UINT32)(1 - i), path[i].targetInfo.refreshRate = (DISPLAYCONFIG_RATIONAL){mon[1 - i].num, mon[1 - i].den};
    return ERROR_SUCCESS;
}
static LONG f_DisplayConfigGetDeviceInfo(DISPLAYCONFIG_DEVICE_INFO_HEADER *h) {
    DISPLAYCONFIG_SOURCE_DEVICE_NAME *n = (void *)h;
    CHECK(h->type == DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME && h->size == sizeof *n, "another display question");
    swprintf(n->viewGdiDeviceName, CCHDEVICENAME, L"\\\\.\\DISPLAY%d", (int)h->id + 1);
    return ERROR_SUCCESS;
}
static BOOL f_EnumDisplaySettingsW(LPCWSTR d, DWORD n, DEVMODEW *dm) {
    CHECK(n == ENUM_CURRENT_SETTINGS && dm->dmSize == sizeof *dm, "another settings question");
    dm->dmDisplayFrequency = d[11] == L'3' ? 75 : 1;
    return TRUE;
}
static HWND f_GetForegroundWindow(void) { return front; }
static void to_front(void) {
    if (front == HW) return;
    front = HW;
    deliver(WM_ACTIVATEAPP, TRUE, 0);
}
static BOOL f_SetForegroundWindow(HWND h) { (void)h; if (attached && !refuse_front) to_front(); return front == HW; }
static BOOL f_AttachThreadInput(DWORD a, DWORD b, BOOL on) { CHECK(a == 7 && b == 9, "which threads"); attached = on; return TRUE; }
static DWORD f_GetWindowThreadProcessId(HWND h, DWORD *p) { (void)p; return h == HW ? 7 : 9; }
static DWORD f_GetCurrentThreadId(void) { return 7; }
static BOOL f_BringWindowToTop(HWND h) { (void)h; if (!refuse_front) w.top = 1; return TRUE; }
static HWND f_SetActiveWindow(HWND h) { return h; }
static BOOL f_FlashWindowEx(FLASHWINFO *f) { CHECK(f->cbSize == sizeof *f && f->hwnd == HW, "flash"); flashes++; return TRUE; }
static HIMC f_ImmAssociateContext(HWND h, HIMC c) { ime_off = h == HW && !c; return NULL; }
static EXECUTION_STATE f_SetThreadExecutionState(EXECUTION_STATE s) {
    CHECK(s & ES_CONTINUOUS, "a passing request");
    awake = (s & ES_DISPLAY_REQUIRED) && (s & ES_SYSTEM_REQUIRED);
    return s;
}
static SHORT held[256];
static SHORT f_GetKeyState(int k) { return held[k]; }
static HANDLE f_LoadImageW(HINSTANCE i, LPCWSTR n, UINT t, int x, int y, UINT f) { (void)i, (void)n, (void)t, (void)x, (void)y, (void)f; return NULL; }
static LRESULT f_DefWindowProcW(HWND h, UINT m, WPARAM a, LPARAM b) { (void)h, (void)m, (void)a, (void)b; return 0; }
static struct { UINT m; WPARAM a; LPARAM b; } post[64];
static int posts;
static BOOL f_PostMessageW(HWND h, UINT m, WPARAM a, LPARAM b) { CHECK(h == HW && posts < 64, "post"); post[posts].m = m, post[posts].a = a, post[posts++].b = b; return TRUE; }
static LRESULT f_SendMessageW(HWND h, UINT m, WPARAM a, LPARAM b) { (void)h; return deliver(m, a, b); }
static BOOL next_message(MSG *m);
static BOOL f_GetMessageW(MSG *m, HWND h, UINT a, UINT b) { (void)h, (void)a, (void)b; return next_message(m); }
static LRESULT f_DispatchMessageW(const MSG *m) { return deliver(m->message, m->wParam, m->lParam); }

#define CreateWindowExW f_CreateWindowExW
#define RegisterClassExW f_RegisterClassExW
#define GetWindowLongW f_GetWindowLongW
#define SetWindowLongW f_SetWindowLongW
#define SetWindowPos f_SetWindowPos
#define GetWindowPlacement f_GetWindowPlacement
#define SetWindowPlacement f_SetWindowPlacement
#define ShowWindow f_ShowWindow
#define IsZoomed f_IsZoomed
#define IsIconic f_IsIconic
#define GetClientRect f_GetClientRect
#define GetDpiForWindow f_GetDpiForWindow
#define GetDpiForSystem f_GetDpiForSystem
#define AdjustWindowRectExForDpi f_AdjustWindowRectExForDpi
#define MonitorFromRect f_MonitorFromRect
#define MonitorFromWindow f_MonitorFromWindow
#define GetMonitorInfoW f_GetMonitorInfoW
#define GetDisplayConfigBufferSizes f_GetDisplayConfigBufferSizes
#define QueryDisplayConfig f_QueryDisplayConfig
#define DisplayConfigGetDeviceInfo f_DisplayConfigGetDeviceInfo
#define EnumDisplaySettingsW f_EnumDisplaySettingsW
#define GetForegroundWindow f_GetForegroundWindow
#define SetForegroundWindow f_SetForegroundWindow
#define AttachThreadInput f_AttachThreadInput
#define GetWindowThreadProcessId f_GetWindowThreadProcessId
#define GetCurrentThreadId f_GetCurrentThreadId
#define BringWindowToTop f_BringWindowToTop
#define SetActiveWindow f_SetActiveWindow
#define FlashWindowEx f_FlashWindowEx
#define ImmAssociateContext f_ImmAssociateContext
#define SetThreadExecutionState f_SetThreadExecutionState
#define GetKeyState f_GetKeyState
#define LoadImageW f_LoadImageW
#define DefWindowProcW f_DefWindowProcW
#define PostMessageW f_PostMessageW
#define SendMessageW f_SendMessageW
#define GetMessageW f_GetMessageW
#define DispatchMessageW f_DispatchMessageW
#define TranslateMessage(m) ((void)(m))
#define vkGetDeviceProcAddr f_vkGetDeviceProcAddr
#define vkCreateWin32SurfaceKHR f_vkCreateWin32SurfaceKHR
#define vkGetPhysicalDeviceWin32PresentationSupportKHR f_present_support

static int took, gave;
static VKAPI_ATTR VkResult VKAPI_CALL f_take(VkDevice d, VkSwapchainKHR s) { (void)d, (void)s; took++; return VK_ERROR_INITIALIZATION_FAILED * (took > 1); }
static VKAPI_ATTR VkResult VKAPI_CALL f_give(VkDevice d, VkSwapchainKHR s) { (void)d, (void)s; gave++; return VK_SUCCESS; }
static PFN_vkVoidFunction f_vkGetDeviceProcAddr(VkDevice d, const char *n) {
    (void)d;
    if (no_acquire) return NULL;
    return !strcmp(n, "vkAcquireFullScreenExclusiveModeEXT") ? (PFN_vkVoidFunction)f_take : !strcmp(n, "vkReleaseFullScreenExclusiveModeEXT") ? (PFN_vkVoidFunction)f_give : NULL;
}
static VkResult f_vkCreateWin32SurfaceKHR(VkInstance i, const VkWin32SurfaceCreateInfoKHR *c, const VkAllocationCallbacks *a, VkSurfaceKHR *s) {
    (void)a;
    *s = (VkSurfaceKHR)(uintptr_t)5;
    return i && c->hwnd == HW ? VK_SUCCESS : VK_ERROR_NATIVE_WINDOW_IN_USE_KHR;
}
static VkBool32 f_present_support(VkPhysicalDevice p, uint32_t f) { (void)p; return f == 2; }

// ---- the runtime around it
static char size_set[32] = "1280x720", full_set[16] = "0", *background;
static const char *env_full;   // an environment variable outranks the setting
static int saves, dirty, focus = 1, closed, loading_gone;
static double rate = -1;
static VkCtx vkc = {.has_fs_exclusive = 1};

const char *cfg_value(const char *n) { return !strcmp(n, "TOTK_WINDOW_SIZE") ? size_set : env_full ? env_full : full_set; }
const char *cfg_get(const char *n) { return !strcmp(n, "TOTK_BACKGROUND_WINDOW") ? background : NULL; }
void cfg_set(const char *n, const char *v) { strcpy(!strcmp(n, "TOTK_WINDOW_SIZE") ? size_set : full_set, v); }
int cfg_save(void) { saves++; return 0; }
int gfx_cfg_fullscreen(void) { const char *v = cfg_value("TOTK_FULLSCREEN"); return !strcmp(v, "exclusive") ? 2 : atoi(v); }
void gfx_cfg_window_size(int *x, int *y) { sscanf(size_set, "%dx%d", x, y); }
void gfx_window_mark_dirty(void) { dirty++; }
void gfx_window_focus_changed(int in) { focus = in; }
void gfx_window_closed(void) { closed++; }
void gfx_window_set_refresh(double hz) { rate = hz; }
void lw_game_window(void) { loading_gone = w.shown; }
void input_cursor_suspend(int on) { suspended += on ? 1 : -1; }
int input_window_msg(HWND h, UINT m, WPARAM a, LPARAM b, LRESULT *r) { (void)h, (void)a, (void)b; *r = 0; return m == WM_CHAR; }
int menu_window_msg(HWND h, UINT m, WPARAM a, LPARAM b, LRESULT *r) { (void)h, (void)a, (void)b, (void)r; return m == WM_KEYUP; }
VkCtx *vk_ctx(void) { return &vkc; }
void rt_log(const char *f, ...) { (void)f; }
_Noreturn void rt_fatal(const char *f, ...) { printf("fatal: %s\n", f); exit(1); }
void plat_event_init(PlatEvent *e, int m, int s) { (void)e, (void)m, (void)s; }
void plat_event_set(PlatEvent *e) { (void)e; }
void plat_event_wait(PlatEvent *e) { (void)e; }
int plat_thread_spawn(void (*fn)(void *), void *a, const char *n, size_t s) { (void)n, (void)s; fn(a); return 1; }

#ifndef WINDOW_SRC
#define WINDOW_SRC "../runtime/gfx_window_win.c"
#endif
#include WINDOW_SRC

// ---- what the window must be
static struct { int full, cw, ch, zoomed, last; char size[32]; int set; } want;   // last: the fullscreen mode F11 returns to

static void check(void) {
    const Mon *m = &mon[mon_of(w.r)];
    const RECT c = client();
    int cw, ch, mw, mh;
    CHECK(!suspended, "the cursor stays let go");
    CHECK(framed() == !want.full, "fullscreen %d, expected %d", !framed(), want.full);
    if (want.full) CHECK(EqualRect(&w.r, &m->r), "fullscreen covers %ld %ld %ld %ld", w.r.left, w.r.top, w.r.right, w.r.bottom);
    else if (!w.zoomed) CHECK(c.right == want.cw && c.bottom == want.ch, "picture %ldx%ld, expected %dx%d", c.right, c.bottom, want.cw, want.ch);
    if (!want.full) CHECK(w.zoomed == want.zoomed, "maximised %d", w.zoomed);
    CHECK(gfx_window_dpi() == m->dpi, "DPI %u, the monitor's is %u", gfx_window_dpi(), m->dpi);
    const double hz = m == &mon[2] ? 75 : (double)m->num / m->den;
    CHECK(rate == hz, "rate %f, expected %f", rate, hz);
    CHECK(gfx_window_monitor_size(&mw, &mh) && mw == width(m->r) && mh == height(m->r), "monitor size %dx%d", mw, mh);
    CHECK(awake == !w.iconic, "display kept on %d", awake);
    CHECK(wsys_minimized() == w.iconic, "minimized");
    wsys_client_size(&cw, &ch);
    CHECK(cw == c.right && ch == c.bottom, "client size %dx%d", cw, ch);
    char buf[256];
    int next = 0;
    VkExtent2D e = {(uint32_t)width(m->r), (uint32_t)height(m->r)};
    void *p = wsys_swapchain_pnext(buf, sizeof buf, e, &next);
    CHECK((p != &next) == (want.full && !background), "exclusive swapchain %d", p != &next);
    if (p != &next) {
        VkSurfaceFullScreenExclusiveInfoEXT *a = p;
        VkSurfaceFullScreenExclusiveWin32InfoEXT *b = a->pNext;
        CHECK(a->sType == VK_STRUCTURE_TYPE_SURFACE_FULL_SCREEN_EXCLUSIVE_INFO_EXT && a->fullScreenExclusive == VK_FULL_SCREEN_EXCLUSIVE_APPLICATION_CONTROLLED_EXT &&
              b->sType == VK_STRUCTURE_TYPE_SURFACE_FULL_SCREEN_EXCLUSIVE_WIN32_INFO_EXT && b->pNext == &next && b->hmonitor == f_MonitorFromWindow(HW, 0), "the chain");
        e.width--;
        CHECK(wsys_swapchain_pnext(buf, sizeof buf, e, &next) == &next && wsys_swapchain_pnext(buf, 8, e, &next) == &next, "a chain that does not fit");
    }
    if (trace) printf("%d full %d rect %ld %ld %ld %ld zoomed %d set %s %s rate %.3f dpi %u dirty %d focus %d\n", step, !framed(), w.r.left, w.r.top, w.r.right, w.r.bottom,
                      w.zoomed, size_set, full_set, rate, gfx_window_dpi(), dirty > 0, focus);
}

static void settings(void) {   // what the present thread does after a change in the menu
    if (strcmp(size_set, want.size)) {
        strcpy(want.size, size_set);
        gfx_cfg_window_size(&want.cw, &want.ch);
        if (!want.full) want.zoomed = 0;
    }
    if (gfx_cfg_fullscreen() != want.set) want.set = gfx_cfg_fullscreen(), want.full = want.set != 0;
    if (want.set) want.last = want.set;
    gfx_window_apply_settings();
}

static void key(int k, int repeat) { deliver(WM_KEYDOWN, (WPARAM)k, repeat ? 1 << 30 : 0); }

static int saved;
static void f11(void) {
    want.full = !want.full;
    key(VK_F11, 0);
    CHECK(saves == ++saved, "the setting is saved %d times", saves);
    if (!env_full) CHECK(!strcmp(full_set, !want.full ? "0" : want.last == 2 ? "exclusive" : "1"), "F11 stores %s", full_set);
    want.set = gfx_cfg_fullscreen();
    if (want.set) want.last = want.set;
}

static int steps = 400;
static void act(void) {
    static const char *const sizes[] = {"1280x720", "1600x900", "1920x1080", "800x450"}, *const fulls[] = {"0", "1", "exclusive"};
    dirty = 0;
    switch (w.iconic ? 7 + rnd(3) : rnd(14)) {
    case 0: strcpy(size_set, sizes[rnd(4)]); settings(); break;
    case 1: strcpy(full_set, fulls[rnd(3)]); settings(); break;
    case 2: f11(); break;
    case 3: key(VK_F11, 1); held[VK_SHIFT] = -128; key(VK_F11, 0); held[VK_SHIFT] = 0; key('A', 0); break;
    case 4:   // dragged to another place
        if (!want.full && !w.zoomed) {
            int i = (int)rnd(3);
            RECT r = w.r;
            OffsetRect(&r, mon[i].r.left + (int)rnd(60) - r.left, (int)rnd(60) - r.top);
            place(r), w.normal = w.r, deliver(WM_EXITSIZEMOVE, 0, 0);
        }
        break;
    case 5:   // the edge dragged
        if (!want.full && !w.zoomed) {
            RECT r = w.r, c;
            r.right = r.left + 700 + (int)rnd(400), r.bottom = r.top + 500 + (int)rnd(300);
            place(r), w.normal = w.r, c = client(), want.cw = c.right, want.ch = c.bottom;
            CHECK(dirty, "a new size and no new swapchain");
        }
        break;
    case 6: if (!want.full) { want.zoomed = w.zoomed = !w.zoomed; place(w.zoomed ? zoomed_rect() : w.normal); } break;
    case 7: w.iconic = !w.iconic; dirty = 0; deliver(WM_SIZE, w.iconic ? SIZE_MINIMIZED : SIZE_RESTORED, 0); CHECK(dirty == !w.iconic, "minimised: new swapchain %d", dirty); break;
    case 8: { int in = (int)rnd(2); wsys_probe_focus(in); CHECK(focus == in, "focus"); break; }
    case 9: {   // another rate
        Mon *m = &mon[rnd(2)];
        m->num = m->num == 60000 ? 143998 : 60000, m->den = m->num == 60000 ? 1001 : 1000;
#ifndef OLD_WINDOW
        busy_lists = (int)rnd(3);
#endif
        deliver(WM_DISPLAYCHANGE, 32, 0);
        break;
    }
    case 10:   // another size of the main monitor
#ifndef OLD_WINDOW
        if (!w.zoomed) {
            mon[0].r.right = mon[0].r.left + 2560, mon[0].r.top = 0, mon[0].r.bottom = rnd(2) ? 1440 : 1080;
            deliver(WM_DISPLAYCHANGE, 32, 0);
        }
#endif
        break;
    case 12:   // Windows' keys move it to the same place of another monitor
#ifndef OLD_WINDOW
        if (!want.full && !w.zoomed) {
            RECT r = w.r;
            OffsetRect(&r, mon[rnd(3)].r.left + 40 - r.left, 0);
            place(r), w.normal = w.r;
        }
#endif
        break;
    case 13:   // another display scale
        if (w.zoomed) break;
        mon[0].dpi = mon[0].dpi == 96 ? 120 : 96;
        place(w.r);
        if (!want.full && !w.zoomed) w.normal = w.r;
        break;
    case 11:
        if (!want.full && !w.zoomed) wsys_resize(want.cw = 1000, want.ch = 600);
        break;
    }
}

static BOOL next_message(MSG *m) {
    if (posts) {
        m->message = post[0].m, m->wParam = post[0].a, m->lParam = post[0].b;
        memmove(post, post + 1, sizeof *post * (size_t)--posts);
        return TRUE;
    }
    check();
    if (step == 0) {   // just opened
        CHECK(loading_gone && ime_off, "opened: loading window %d, input method off %d", loading_gone, ime_off);
        CHECK(flashes == !background, "taskbar flashes %d", flashes);
        CHECK(background ? !w.top : w.top, "the window's place among the others");
        CHECK(!attached, "the input state stays shared");
    }
    if (++step > steps) return FALSE;
    act();
    return next_message(m);
}

static void later(MSG *m) { while (posts) next_message(m), f_DispatchMessageW(m); }

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[argc - 1], "trace")) trace = 1;
    const int random = argc > 2 && !strcmp(argv[1], "random");
    MSG m;
    if (random) {
        seed = (uint32_t)atoi(argv[2]) * 7919u;
        for (int i = 0; i < 20; i++) rnd(2);
        opens_on = (int)rnd(3);
        strcpy(full_set, rnd(2) ? "0" : rnd(2) ? "1" : "exclusive");
        if (!rnd(4)) env_full = "1";
    } else {
        steps = 0, refuse_front = 1, strcpy(full_set, "1");
    }
    CHECK(!gfx_window_monitor_size(&(int){0}, &(int){0}), "a monitor before the window");
    gfx_window_apply_settings(), gfx_window_request_close();
    CHECK(!posts, "a message to no window");
    strcpy(want.size, size_set), gfx_cfg_window_size(&want.cw, &want.ch), want.set = gfx_cfg_fullscreen();
    want.last = want.set ? want.set : 1, want.full = random && want.set;
    CHECK(wsys_open() && gfx_window_handle() == HW, "the window does not open");
    if (!random) {
        // Windows refused the foreground: a window, until the user comes to it
        CHECK(framed() && w.top, "fullscreen over the user's window");
        to_front(), want.full = 1, later(&m), check();
        front = USERS, deliver(WM_ACTIVATEAPP, FALSE, 0), f11(), later(&m), to_front(), later(&m), check();
        CHECK(!want.full && focus, "the second activation");
        // a background window stays behind through it all
        background = "1", w = (typeof(w)){0}, front = USERS, flashes = 0, step = 0, focus = 1, attached = 0, strcpy(full_set, "1");
        gfx_cfg_window_size(&want.cw, &want.ch), want.set = 1, want.full = 0, want.zoomed = 0;
#ifndef OLD_WINDOW
        memset(&win.h, 0, sizeof win.h);
#endif
        CHECK(wsys_open(), "the window does not open again");
        f11(), later(&m), check();
        CHECK(!w.top, "a background window comes to the top");
        f11(), later(&m), check();
        CHECK(!w.top && front == USERS, "a background window comes to the top");
        // the rest of gfx_wsys.h
        const char *e[3];
        CHECK(gfx_window_vk_extensions(e, 1) == 0 && gfx_window_vk_extensions(e, 3) == 2 && !strcmp(e[0], "VK_KHR_surface") && !strcmp(e[1], "VK_KHR_win32_surface"), "extensions");
        CHECK(gfx_window_vk_presentable(NULL, NULL, 2) && !gfx_window_vk_presentable(NULL, NULL, 1), "presentable");
        CHECK(wsys_surface((VkInstance)(uintptr_t)1) == (VkSurfaceKHR)(uintptr_t)5 && !wsys_surface(NULL), "surface");
        CHECK(wsys_fs_exclusive(NULL, 0, 1) == 1 && took == 1 && wsys_fs_exclusive(NULL, 0, 0) == 0 && gave == 1, "exclusive");
        CHECK(wsys_fs_exclusive(NULL, 0, 1) == 0 && took == 2, "exclusive refused");
        no_acquire = 1;
        CHECK(wsys_fs_exclusive(NULL, 0, 1) == 0 && wsys_fs_exclusive(NULL, 0, 0) == 0, "exclusive without the functions");
        gfx_window_request_close(), later(&m);
        CHECK(closed == 1 && w.made, "closing");
        CHECK(deliver(WM_ERASEBKGND, 0, 0) == 1, "the background is painted");
    }
    if (!trace) printf("ok, %d steps, %d saves\n", step, saves);
    return 0;
}
