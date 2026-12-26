// The game's window on Windows (the back end gfx_wsys.h describes). One thread makes the window and runs its messages;
// everything that changes the window happens there, others post a message or only read. The keyboard and the mouse belong
// to input_win.c and the menu to ui/menu_win.cpp, which see each message first; the swapchain is swapchain.c's.
//
// Sizes are pixels of the screen, never scaled ones: totk.manifest declares the process aware of each monitor's DPI. A
// framed window therefore keeps its picture's size when it is moved to a monitor with another display scale.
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
#include "window_ask.h"
#include <vulkan/vulkan_win32.h>

enum { MSG_SETTINGS = WM_APP + 1, MSG_FIRST_FULL };

static struct {
    HWND h;                     // set once, before opened
    PlatEvent opened;           // the window is there, or could not be made
    int dpi, full;              // read by any thread: the monitor's DPI; the window covers its monitor
    // the window thread's own
    int behind;                 // TOTK_BACKGROUND_WINDOW: for test runs, never in front of the user's windows
    int full_later;             // the setting asks for fullscreen, the window has not been in front yet
    int awake;                  // the display is kept on
    HMONITOR rated;             // the monitor whose refresh rate was told last
    WINDOWPLACEMENT framed;     // where the window goes back to from fullscreen
} win = {.dpi = USER_DEFAULT_SCREEN_DPI, .framed = {.length = sizeof(WINDOWPLACEMENT)}};

static int is_full(void) { return __atomic_load_n(&win.full, __ATOMIC_ACQUIRE); }

HWND gfx_window_handle(void) { return __atomic_load_n(&win.h, __ATOMIC_ACQUIRE); }
unsigned gfx_window_dpi(void) { return (unsigned)__atomic_load_n(&win.dpi, __ATOMIC_ACQUIRE); }

// ---- monitors
static int monitor_rect(HMONITOR m, RECT *r) {
    MONITORINFO mi = {.cbSize = sizeof mi};
    if (!GetMonitorInfoW(m, &mi)) return 0;
    *r = mi.rcMonitor;
    return 1;
}

static HMONITOR own_monitor(void) { return MonitorFromWindow(win.h, MONITOR_DEFAULTTOPRIMARY); }

int gfx_window_monitor_size(int *w, int *h) {
    RECT r;
    if (!gfx_window_handle() || !monitor_rect(own_monitor(), &r)) return 0;
    *w = r.right - r.left, *h = r.bottom - r.top;
    return 1;
}

// The exact rate of the display that shows the desktop device of this name (59.94 rather than 59), 0 when not found.
static double exact_rate(const WCHAR *device) {
    DISPLAYCONFIG_PATH_INFO *path = NULL;
    DISPLAYCONFIG_MODE_INFO *mode = NULL;
    UINT32 paths = 0, modes = 0;
    LONG r = ERROR_INSUFFICIENT_BUFFER;
    double hz = 0;
    // A display may come between asking for the counts and for the lists: then the counts are asked again
    for (int tries = 0; tries < 4 && r == ERROR_INSUFFICIENT_BUFFER; tries++) {
        free(path), free(mode);
        path = NULL, mode = NULL;
        if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &paths, &modes) != ERROR_SUCCESS || !paths || !modes) break;
        path = calloc(paths, sizeof *path), mode = calloc(modes, sizeof *mode);
        if (!path || !mode) break;
        r = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &paths, path, &modes, mode, NULL);
    }
    for (UINT32 i = 0; r == ERROR_SUCCESS && i < paths && !hz; i++) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME name = {.header = {DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof name,
                                                            path[i].sourceInfo.adapterId, path[i].sourceInfo.id}};
        const DISPLAYCONFIG_RATIONAL rate = path[i].targetInfo.refreshRate;
        if (rate.Denominator && DisplayConfigGetDeviceInfo(&name.header) == ERROR_SUCCESS &&
            wcscmp(name.viewGdiDeviceName, device) == 0)
            hz = (double)rate.Numerator / rate.Denominator;
    }
    free(path), free(mode);
    return hz;
}

static void tell_rate(int mode_changed) {
    HMONITOR m = own_monitor();
    if (m == win.rated && !mode_changed) return;
    win.rated = m;
    MONITORINFOEXW mi = {.cbSize = sizeof mi};
    double hz = 0;
    if (GetMonitorInfoW(m, (MONITORINFO *)&mi) && !(hz = exact_rate(mi.szDevice))) {
        DEVMODEW dm = {.dmSize = sizeof dm};
        // whole hertz; 0 and 1 stand for "whatever the display does"
        if (EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1) hz = dm.dmDisplayFrequency;
    }
    gfx_window_set_refresh(hz);
}

// ---- size and fullscreen
// The window around a w x h picture on a monitor of this DPI. AdjustWindowRect without a DPI measures at the main
// monitor's.
static SIZE framed_size(int w, int h, UINT dpi) {
    RECT r = {0, 0, w, h};
    if (!AdjustWindowRectExForDpi(&r, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi)) return (SIZE){w, h};
    return (SIZE){r.right - r.left, r.bottom - r.top};
}

static void picture_size(int w, int h) {
    const SIZE s = framed_size(w, h, GetDpiForWindow(win.h));
    SetWindowPos(win.h, NULL, 0, 0, s.cx, s.cy, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

static void cover(HMONITOR m, HWND after, UINT flags) {
    RECT r;
    if (monitor_rect(m, &r)) SetWindowPos(win.h, after, r.left, r.top, r.right - r.left, r.bottom - r.top, flags);
}

// Fullscreen is a window without a frame over the whole monitor; what the exclusive mode adds is the swapchain's
// (wsys_swapchain_pnext). The cursor is let go meanwhile: it is held inside the window's old rectangle.
static void set_full(int full) {
    const UINT quiet = win.behind ? SWP_NOZORDER | SWP_NOACTIVATE : 0, changed = SWP_FRAMECHANGED | SWP_NOOWNERZORDER;
    const LONG other = GetWindowLongW(win.h, GWL_STYLE) & ~(LONG)(WS_OVERLAPPEDWINDOW | WS_POPUP);
    RECT r;
    if (full == is_full()) return;
    if (full && (!GetWindowPlacement(win.h, &win.framed) || !monitor_rect(own_monitor(), &r))) return;
    input_cursor_suspend(1);
    __atomic_store_n(&win.full, full, __ATOMIC_RELEASE);   // the size messages below come with the new state
    SetWindowLongW(win.h, GWL_STYLE, other | (full ? (LONG)WS_POPUP : WS_OVERLAPPEDWINDOW));
    if (full) {
        cover(own_monitor(), HWND_TOP, changed | quiet);
    } else {
        if (win.behind) win.framed.showCmd = SW_SHOWNOACTIVATE;
        SetWindowPlacement(win.h, &win.framed);
        SetWindowPos(win.h, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | changed | quiet);
    }
    input_cursor_suspend(0);
}

static void follow_settings(void) {
    const WindowAsk ask = window_ask_changes();
    RECT now;
    if (ask.size && is_full()) {   // for when it is framed again
        const SIZE s = framed_size(ask.w, ask.h, GetDpiForWindow(win.h));
        win.framed.rcNormalPosition.right = win.framed.rcNormalPosition.left + s.cx;
        win.framed.rcNormalPosition.bottom = win.framed.rcNormalPosition.top + s.cy;
    } else if (ask.size && GetClientRect(win.h, &now) && (now.right != ask.w || now.bottom != ask.h)) {
        if (IsZoomed(win.h)) ShowWindow(win.h, SW_RESTORE);
        picture_size(ask.w, ask.h);
    }
    if (ask.mode) set_full(ask.full != GFX_FS_WINDOWED);
}

// ---- messages
// A player with a gamepad gives Windows no sign of life: without this the screen goes dark in the middle of a game. The
// request belongs to this thread and ends with it.
static void keep_awake(int on) {
    if (on == win.awake) return;
    win.awake = on;
    SetThreadExecutionState(ES_CONTINUOUS | (on ? ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED : 0));
}

static int plain_f11(WPARAM key, LPARAM l) {
    const int repeated = (l >> 30) & 1;
    return key == VK_F11 && !repeated && GetKeyState(VK_CONTROL) >= 0 && GetKeyState(VK_MENU) >= 0 && GetKeyState(VK_SHIFT) >= 0;
}

static void dpi_changed(UINT dpi, const RECT *proposed) {
    const SIZE was = framed_size(0, 0, gfx_window_dpi()), is = framed_size(0, 0, dpi);
    __atomic_store_n(&win.dpi, (int)dpi, __ATOMIC_RELEASE);
    rt_log("gfx: window DPI %u (%u%%)", dpi, dpi * 100 / USER_DEFAULT_SCREEN_DPI);
    if (is_full()) {
        // the window to go back to gets the new frame around the same picture
        win.framed.rcNormalPosition.right += is.cx - was.cx, win.framed.rcNormalPosition.bottom += is.cy - was.cy;
        cover(MonitorFromRect(proposed, MONITOR_DEFAULTTONEAREST), NULL, SWP_NOZORDER | SWP_NOACTIVATE);
    } else {
        SetWindowPos(win.h, NULL, proposed->left, proposed->top, proposed->right - proposed->left,
                     proposed->bottom - proposed->top, SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

// 1 when the message is dealt with, its answer in *res.
static int on_message(HWND h, UINT m, WPARAM w, LPARAM l, LRESULT *res) {
    RECT r;
    *res = 0;
    if (h != win.h) return 0;   // the messages of its making, before CreateWindowEx returns
    switch (m) {
    case MSG_SETTINGS: follow_settings(); return 1;
    case MSG_FIRST_FULL:
        if (gfx_cfg_fullscreen() != GFX_FS_WINDOWED) set_full(1);
        return 1;
    case WM_KEYDOWN:
        if (plain_f11(w, l)) set_full(window_ask_key(is_full()) != GFX_FS_WINDOWED);
        return 0;
    case WM_SIZE:
        keep_awake(w != SIZE_MINIMIZED);
        if (w != SIZE_MINIMIZED) gfx_window_mark_dirty();
        tell_rate(0);
        return 1;
    case WM_MOVE: tell_rate(0); return 0;   // by hand, or by Windows' keys, onto another monitor perhaps
    case WM_DISPLAYCHANGE:
        if (is_full()) cover(own_monitor(), NULL, SWP_NOZORDER | SWP_NOACTIVATE);   // the monitor has another size now
        tell_rate(1);
        return 0;
    case WM_GETDPISCALEDSIZE:   // the size to have at DPI w; without an answer the picture is scaled with it
        if (is_full() || IsZoomed(h) || !GetClientRect(h, &r)) return 0;
        *(SIZE *)l = framed_size(r.right, r.bottom, (UINT)w);
        *res = TRUE;
        return 1;
    case WM_DPICHANGED: dpi_changed(LOWORD(w), (const RECT *)l); return 1;
    case WM_ACTIVATEAPP:
        gfx_window_focus_changed(w != 0);
        if (w && win.full_later) win.full_later = 0, PostMessageW(h, MSG_FIRST_FULL, 0, 0);
        return 1;
    case WM_CLOSE: gfx_window_closed(); return 1;
    case WM_ERASEBKGND: *res = 1; return 1;   // the swapchain paints all of it
    }
    return 0;
}

static LRESULT CALLBACK window_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    LRESULT res;
    if (input_window_msg(h, m, w, l, &res) || menu_window_msg(h, m, w, l, &res) || on_message(h, m, w, l, &res)) return res;
    return DefWindowProcW(h, m, w, l);
}

void gfx_window_apply_settings(void) {
    if (gfx_window_handle()) PostMessageW(win.h, MSG_SETTINGS, 0, 0);
}
void gfx_window_request_close(void) {
    if (gfx_window_handle()) PostMessageW(win.h, WM_CLOSE, 0, 0);
}

// ---- opening
// Windows lets only the program that had the last input put a window in front. A game started from a frontend is not that
// program, and a player with only a gamepad could not reach the window. Sharing the input state of the window in front
// for a moment gives this thread its right.
static void come_forward(void) {
    const DWORD me = GetCurrentThreadId();
    HWND front = GetForegroundWindow();
    const DWORD its = front ? GetWindowThreadProcessId(front, NULL) : 0;
    const BOOL shared = its && its != me && AttachThreadInput(me, its, TRUE);
    ShowWindow(win.h, IsIconic(win.h) ? SW_RESTORE : SW_SHOW);
    BringWindowToTop(win.h);
    SetForegroundWindow(win.h);
    SetActiveWindow(win.h);
    if (shared) AttachThreadInput(me, its, FALSE);
    if (GetForegroundWindow() == win.h) return;
    // Refused all the same: visible above the others at least, by being topmost for a moment
    SetWindowPos(win.h, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    SetWindowPos(win.h, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
}

static HICON own_icon(int width, int height) {   // resource 1 of totk.rc
    return LoadImageW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(width), GetSystemMetrics(height),
                      LR_SHARED);
}

static int open_window(void) {
    const char *behind = cfg_get("TOTK_BACKGROUND_WINDOW");
    const WNDCLASSEXW wc = {.cbSize = sizeof wc, .lpfnWndProc = window_proc, .hInstance = GetModuleHandleW(NULL),
                            .hIcon = own_icon(SM_CXICON, SM_CYICON), .hIconSm = own_icon(SM_CXSMICON, SM_CYSMICON),
                            .hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW), .lpszClassName = L"TotKRecompWindow"};
    int w, h;
    win.behind = behind && atoi(behind);
    gfx_cfg_window_size(&w, &h);
    SIZE s = framed_size(w, h, GetDpiForSystem());
    RegisterClassExW(&wc);
    HWND made = CreateWindowExW(0, wc.lpszClassName, L"TotK Recomp", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, s.cx, s.cy,
                                NULL, NULL, wc.hInstance, NULL);
    if (!made) {
        rt_log("gfx: CreateWindowEx failed (%lu)", GetLastError());
        return 0;
    }
    // Nothing is typed into the picture, yet an input method would take the game's keys and show its candidates over it.
    // The text box of textentry_win.c is a window of its own and keeps its input method.
    ImmAssociateContext(made, NULL);
    const UINT dpi = GetDpiForWindow(made);
    __atomic_store_n(&win.dpi, (int)dpi, __ATOMIC_RELEASE);
    __atomic_store_n(&win.h, made, __ATOMIC_RELEASE);
    window_ask_given();
    s = framed_size(w, h, dpi);   // Windows chose the monitor, whose frame may be thicker than the main one's
    SetWindowPos(made, HWND_BOTTOM, 0, 0, s.cx, s.cy, SWP_NOMOVE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    if (!win.behind) {
        // Fullscreen covers whatever the user is doing, so it waits until the window is in front: at once when coming
        // forward works, whose activation message must find full_later set, else when the user turns to the game
        win.full_later = gfx_cfg_fullscreen() != GFX_FS_WINDOWED;
        come_forward();
        FlashWindowEx(&(FLASHWINFO){.cbSize = sizeof(FLASHWINFO), .hwnd = made, .dwFlags = FLASHW_TRAY | FLASHW_TIMERNOFG});
    }
    lw_game_window();   // the loading window may go
    tell_rate(1);
    keep_awake(1);
    return 1;
}

static void window_thread(void *arg) {
    MSG m;
    (void)arg;
    const int there = open_window();
    plat_event_set(&win.opened);
    while (there && GetMessageW(&m, NULL, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
}

int wsys_open(void) {
    plat_event_init(&win.opened, 1, 0);
    if (!plat_thread_spawn(window_thread, NULL, "window", 0)) rt_fatal("gfx: cannot start the window thread");
    plat_event_wait(&win.opened);
    return gfx_window_handle() != NULL;
}

// ---- what the swapchain and the present ask
void wsys_client_size(int *w, int *h) {
    RECT r = {0};
    GetClientRect(win.h, &r);
    *w = r.right, *h = r.bottom;
}
int wsys_minimized(void) { return IsIconic(win.h) != 0; }
void wsys_resize(int w, int h) { picture_size(w, h); }

// ---- Vulkan
int gfx_window_vk_extensions(const char **out, int max) {
    static const char *const need[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME};
    if (max < 2) return 0;
    memcpy(out, need, sizeof need);
    return 2;
}

int gfx_window_vk_presentable(VkInstance inst, VkPhysicalDevice pd, uint32_t family) {
    (void)inst;
    return vkGetPhysicalDeviceWin32PresentationSupportKHR(pd, family) == VK_TRUE;
}

VkSurfaceKHR wsys_surface(VkInstance inst) {
    const VkWin32SurfaceCreateInfoKHR ci = {.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR,
                                            .hinstance = GetModuleHandleW(NULL), .hwnd = win.h};
    VkSurfaceKHR made = VK_NULL_HANDLE;
    const VkResult r = vkCreateWin32SurfaceKHR(inst, &ci, NULL, &made);
    if (r == VK_SUCCESS) return made;
    rt_log("gfx: vkCreateWin32SurfaceKHR failed (%d)", (int)r);
    return VK_NULL_HANDLE;
}

void *wsys_swapchain_pnext(void *buf, size_t cap, VkExtent2D ext, void *next) {
    typedef struct { VkSurfaceFullScreenExclusiveInfoEXT mode; VkSurfaceFullScreenExclusiveWin32InfoEXT where; } Chain;
    const VkCtx *c = vk_ctx();
    HMONITOR m = own_monitor();
    RECT r;
    if (!c || !c->has_fs_exclusive || cap < sizeof(Chain) || !is_full() || win.behind || !monitor_rect(m, &r)) return next;
    if (ext.width != (uint32_t)(r.right - r.left) || ext.height != (uint32_t)(r.bottom - r.top)) return next;
    Chain *chain = buf;
    *chain = (Chain){
        {VK_STRUCTURE_TYPE_SURFACE_FULL_SCREEN_EXCLUSIVE_INFO_EXT, &chain->where, VK_FULL_SCREEN_EXCLUSIVE_APPLICATION_CONTROLLED_EXT},
        {VK_STRUCTURE_TYPE_SURFACE_FULL_SCREEN_EXCLUSIVE_WIN32_INFO_EXT, next, m}};
    return chain;
}

int wsys_fs_exclusive(VkDevice dev, VkSwapchainKHR sc, int take) {
    // both have the same type: VkResult (VkDevice, VkSwapchainKHR)
    PFN_vkAcquireFullScreenExclusiveModeEXT f = (PFN_vkAcquireFullScreenExclusiveModeEXT)vkGetDeviceProcAddr(
        dev, take ? "vkAcquireFullScreenExclusiveModeEXT" : "vkReleaseFullScreenExclusiveModeEXT");
    const VkResult r = f ? f(dev, sc) : VK_ERROR_EXTENSION_NOT_PRESENT;
    if (!take) rt_log("gfx: exclusive fullscreen given back");
    else if (r == VK_SUCCESS) rt_log("gfx: exclusive fullscreen on");
    else rt_log("gfx: exclusive fullscreen refused (%d), the window stays borderless", (int)r);
    return take && r == VK_SUCCESS;
}

int wsys_exclusive_shown(void) { return 0; }   // with Win32 the swapchain has it, never the window

// ---- made-up events for --probe-window; SendMessage returns when the window thread has dealt with them
void wsys_probe_focus(int in) { SendMessageW(win.h, WM_ACTIVATEAPP, in != 0, 0); }
void wsys_probe_escape(void) { SendMessageW(win.h, WM_KEYDOWN, VK_ESCAPE, 0); }
int wsys_probe_click(int where) {
    if (where) SendMessageW(win.h, WM_MOUSEACTIVATE, (WPARAM)win.h, MAKELPARAM(where == 1 ? HTCLIENT : HTCAPTION, WM_LBUTTONDOWN));
    else SendMessageW(win.h, WM_LBUTTONDOWN, MK_LBUTTON, 0);
    return 1;
}
