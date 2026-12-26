// Test of runtime/gfx_window_sdl.c on a pretended SDL: displays with their own density, scale and refresh rate, and a
// window that takes sizes only when it is neither fullscreen nor maximised, as SDL documents it. The window thread is
// the test itself; what other threads ask runs as an event. No window and no SDL library.
//   window_sdl_test [random <seed>] [trace]
#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "gfx.h"
#include "gfx_wsys.h"
#include "host.h"
#include "input_sdl.h"
#include "platform/platform.h"
#include "ui/menu.h"
#include "vk.h"

#define WIN ((SDL_Window *)(uintptr_t)0x77)
#define CHECK(c, ...) do { if (!(c)) { printf("step %d, line %d: ", step, __LINE__); printf(__VA_ARGS__); printf("\n"); exit(1); } } while (0)

static int step, trace, on_thread = 1;
static uint32_t seed = 1;
static uint32_t rnd(uint32_t n) { seed = seed * 1664525u + 1013904223u; return (seed >> 8) % n; }

// ---- the pretended SDL
// Wayland at 200 % (units of 2 pixels), X11 at 200 % (units are pixels, text twice as large), a plain one
static SDL_DisplayMode shown[3] = {{.displayID = 1, .w = 1920, .h = 1080, .pixel_density = 2, .refresh_rate = 60, .refresh_rate_numerator = 60000, .refresh_rate_denominator = 1001},
                                   {.displayID = 2, .w = 3840, .h = 2160, .pixel_density = 1, .refresh_rate = 143.5f},
                                   {.displayID = 3, .w = 1366, .h = 768, .pixel_density = 1, .refresh_rate = 75, .refresh_rate_numerator = 75, .refresh_rate_denominator = 1}};
static const float text_scale[3] = {2, 2, 1};
static struct { int made, w, h, full, zoomed, hidden, at; const SDL_DisplayMode *mode; } s;   // w x h: the framed window, in units
static SDL_Event queue[64];
static int queued, no_video, no_vulkan, no_exclusive, vulkan_loaded, hints, suspended;

#define MAIN() CHECK(on_thread, "SDL's video calls belong to the window thread")
static void happens(Uint32 type) { CHECK(queued < 64, "queue"); queue[queued++] = (SDL_Event){.window = {.type = type, .windowID = 4}}; }
bool SDL_Init(SDL_InitFlags f) { MAIN(); return f == SDL_INIT_VIDEO && !no_video; }
bool SDL_SetHint(const char *n, const char *v) { hints += (!strcmp(n, SDL_HINT_APP_ID) && !strcmp(v, "totk-recomp")) || (!strcmp(n, SDL_HINT_VIDEO_ALLOW_SCREENSAVER) && !strcmp(v, "0")); return true; }
const char *SDL_GetError(void) { return "a reason"; }
int SDL_GetVersion(void) { return SDL_VERSION; }
const char *SDL_GetCurrentVideoDriver(void) { return "pretended"; }
Uint32 SDL_RegisterEvents(int n) { CHECK(n >= 3, "too few event types"); return SDL_EVENT_USER + 40; }
bool SDL_PushEvent(SDL_Event *e) { CHECK(queued < 64, "queue"); queue[queued++] = *e; return true; }
SDL_Window *SDL_CreateWindow(const char *t, int w, int h, SDL_WindowFlags f) {
    MAIN();
    CHECK(vulkan_loaded && t && f == (SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY), "the window's kind");
    s.made = 1, s.w = w, s.h = h;
    return WIN;
}
SDL_WindowFlags SDL_GetWindowFlags(SDL_Window *w) { MAIN(); return w == WIN ? (s.full ? SDL_WINDOW_FULLSCREEN : 0) | (s.zoomed ? SDL_WINDOW_MAXIMIZED : 0) | (s.hidden ? SDL_WINDOW_MINIMIZED : 0) : 0; }
static void pixels(int *w, int *h) {
    const SDL_DisplayMode *m = &shown[s.at];
    const int all = s.full || s.zoomed;
    *w = (int)((float)(all ? m->w : s.w) * m->pixel_density), *h = (int)((float)(all ? m->h : s.h) * m->pixel_density);
}
bool SDL_GetWindowSizeInPixels(SDL_Window *w, int *x, int *y) { MAIN(); (void)w; pixels(x, y); return true; }
float SDL_GetWindowPixelDensity(SDL_Window *w) { MAIN(); (void)w; return shown[s.at].pixel_density; }
float SDL_GetWindowDisplayScale(SDL_Window *w) { MAIN(); (void)w; return text_scale[s.at]; }
SDL_DisplayID SDL_GetDisplayForWindow(SDL_Window *w) { MAIN(); return w == WIN ? (SDL_DisplayID)s.at + 1 : 0; }
const SDL_DisplayMode *SDL_GetCurrentDisplayMode(SDL_DisplayID d) { MAIN(); return d ? &shown[d - 1] : NULL; }
bool SDL_SetWindowSize(SDL_Window *w, int x, int y) {
    MAIN();
    CHECK(w == WIN && x > 0 && y > 0, "size");
    if (s.full || s.zoomed) return true;   // no effect, as documented
    if (s.w != x || s.h != y) happens(SDL_EVENT_WINDOW_RESIZED);
    s.w = x, s.h = y;
    return true;
}
bool SDL_RestoreWindow(SDL_Window *w) { MAIN(); (void)w; s.zoomed = s.hidden = 0; happens(SDL_EVENT_WINDOW_RESTORED); return true; }
bool SDL_SetWindowFullscreenMode(SDL_Window *w, const SDL_DisplayMode *m) { MAIN(); (void)w; if (m && no_exclusive) return false; s.mode = m; return true; }
bool SDL_SetWindowFullscreen(SDL_Window *w, bool on) {
    MAIN();
    (void)w;
    CHECK(suspended == 1, "the cursor is held through the change");
    if (s.full != on) happens(SDL_EVENT_WINDOW_RESIZED);
    s.full = on;
    return true;
}
bool SDL_SyncWindow(SDL_Window *w) { MAIN(); (void)w; return true; }
SDL_WindowID SDL_GetWindowID(SDL_Window *w) { return w == WIN ? 4 : 0; }
bool SDL_Vulkan_LoadLibrary(const char *p) { MAIN(); (void)p; vulkan_loaded = !no_vulkan; return vulkan_loaded; }
static const char *const needs[] = {"VK_KHR_surface", "VK_KHR_wayland_surface"};
char const *const *SDL_Vulkan_GetInstanceExtensions(Uint32 *n) { *n = 2; return needs; }
bool SDL_Vulkan_GetPresentationSupport(VkInstance i, VkPhysicalDevice p, Uint32 f) { (void)i, (void)p; return f == 1; }
bool SDL_Vulkan_CreateSurface(SDL_Window *w, VkInstance i, const struct VkAllocationCallbacks *a, VkSurfaceKHR *o) {
    MAIN();
    (void)a;
    *o = (VkSurfaceKHR)(uintptr_t)9;
    return w == WIN && i;
}
#undef SDL_memcpy
void *SDL_memcpy(void *d, const void *f, size_t n) { return memcpy(d, f, n); }

// ---- the runtime around it
static char size_set[32] = "1280x720", full_set[16] = "0";
static int dirty, focus = 1, closed, saves, given, mine, seen_by_input, seen_by_menu;
static double rate;
const char *cfg_value(const char *n) { return !strcmp(n, "TOTK_WINDOW_SIZE") ? size_set : full_set; }
const char *cfg_get(const char *n) { (void)n; return NULL; }
void cfg_set(const char *n, const char *v) { strcpy(!strcmp(n, "TOTK_WINDOW_SIZE") ? size_set : full_set, v); }
int cfg_save(void) { saves++; return 0; }
int gfx_cfg_fullscreen(void) { return !strcmp(full_set, "exclusive") ? 2 : atoi(full_set); }
void gfx_cfg_window_size(int *x, int *y) { sscanf(size_set, "%dx%d", x, y); }
void gfx_window_mark_dirty(void) { dirty++; }
void gfx_window_focus_changed(int in) { focus = in; }
void gfx_window_closed(void) { closed++; }
void gfx_window_set_refresh(double hz) { rate = hz; }
void input_cursor_suspend(int on) { suspended += on ? 1 : -1; }
void input_sdl_window(SDL_Window *w) { given = w == WIN; }
void input_sdl_event(const SDL_Event *e) { (void)e; seen_by_input++; }
void input_sdl_idle(void) {}
void menu_sdl_event(const SDL_Event *e) { (void)e; CHECK(seen_by_input == ++seen_by_menu, "the menu sees events before the input"); }
int swkbd_sdl_event(const SDL_Event *e) { (void)e; return mine; }
void rt_log(const char *f, ...) { (void)f; }
_Noreturn void rt_fatal(const char *f, ...) { printf("fatal: %s\n", f); exit(1); }

// The window thread runs only while another thread waits for it, or for its next event: one at a time, by turns.
static void (*thread_fn)(void *);
static void run_events(int idle);
void plat_event_init(PlatEvent *e, int m, int on) { (void)m, (void)on; memset(e, 0, sizeof *e); }
static PlatEvent *told[8];
static int tolds;
void plat_event_set(PlatEvent *e) { told[tolds++] = e; }
void plat_event_wait(PlatEvent *e) {
    if (thread_fn) { void (*f)(void *) = thread_fn; thread_fn = NULL; on_thread = 1; f(NULL); on_thread = 0; }
    else on_thread = 1, run_events(0), on_thread = 0;
    for (int i = 0; i < tolds; i++) if (told[i] == e) { tolds = 0; return; }
    CHECK(0, "a thread waits for something that never comes");
}
int plat_thread_spawn(void (*fn)(void *), void *a, const char *n, size_t z) { (void)a, (void)n, (void)z; thread_fn = fn; return 1; }
uint32_t plat_thread_id(void) { return on_thread ? 11 : 22; }
void plat_once(PlatOnce *o, void (*fn)(void *), void *a) { static int was; (void)o; if (!was) was = 1, fn(a); }

// The loop of the window thread, one round at a time: the wait for an event ends the thread's turn.
#include <setjmp.h>
static jmp_buf turn;
static int one;
bool SDL_WaitEventTimeout(SDL_Event *e, Sint32 ms) {
    CHECK(ms > 0 && ms <= 100, "a cursor change waits %d ms", ms);
    if (!one) longjmp(turn, 1);
    if (!queued) { one = 0; return false; }
    *e = queue[0];
    memmove(queue, queue + 1, sizeof *queue * (size_t)--queued);
    return true;
}

#ifndef WINDOW_SRC
#define WINDOW_SRC "../runtime/gfx_window_sdl.c"
#endif
#define while(x) while ((x) && !setjmp(turn))
#include WINDOW_SRC
#undef while

static void run_events(int idle) {
    while (queued || idle) {
        if (!queued) { input_sdl_idle(); break; }
        SDL_Event e = queue[0];
        memmove(queue, queue + 1, sizeof *queue * (size_t)--queued);
        on_event(&e);
    }
}

// ---- what the window must be
static struct { int full, w, h, last, known, off; char size[32]; } want = {.last = 1, .known = 1};   // off: made on another display, the size is not the setting's
static void check(void) {
    const SDL_DisplayMode *m = &shown[s.at];
    int w, h, x, y;
    on_thread = 0;   // another thread asks
    pixels(&x, &y);
    wsys_client_size(&w, &h);
    CHECK(w == x && h == y, "size %dx%d, really %dx%d", w, h, x, y);
    CHECK(s.full == (want.full > 0), "fullscreen %d", s.full);
    CHECK(wsys_exclusive_shown() == (want.full == 2 && !no_exclusive), "exclusive %d", wsys_exclusive_shown());
    CHECK(!s.full || (s.mode != NULL) == (want.full == 2 && !no_exclusive), "the display mode");
    if (!s.full && !s.zoomed && !want.off) CHECK(x == want.w && y == want.h, "picture %dx%d, expected %dx%d", x, y, want.w, want.h);
    CHECK(gfx_window_monitor_size(&w, &h) && w == (int)((float)m->w * m->pixel_density) && h == (int)((float)m->h * m->pixel_density), "monitor %dx%d", w, h);
    CHECK(gfx_window_sdl_density() == m->pixel_density && gfx_window_dpi() == 96 * text_scale[s.at], "density %f, DPI %u", gfx_window_sdl_density(), gfx_window_dpi());
    CHECK(rate == (m->refresh_rate_denominator ? (double)m->refresh_rate_numerator / m->refresh_rate_denominator : (double)m->refresh_rate), "rate %f", rate);
    CHECK(wsys_minimized() == s.hidden, "minimised %d", wsys_minimized());
    CHECK(!suspended, "the cursor stays let go");
    if (trace) printf("%d full %d %dx%d zoomed %d set %s %s rate %.3f\n", step, s.full, x, y, s.zoomed, size_set, full_set, rate);
}

static void events(void) { on_thread = 1, run_events(0), on_thread = 0; }
static void f11(SDL_Keymod mod, int repeat) {
    SDL_Event e = {.key = {.type = SDL_EVENT_KEY_DOWN, .scancode = SDL_SCANCODE_F11, .mod = mod, .repeat = repeat}};
    SDL_PushEvent(&e), events();
}

static void act(void) {
    static const char *const sizes[] = {"1280x720", "1600x900", "1920x1080", "800x450"}, *const fulls[] = {"0", "1", "exclusive"};
    const int was = dirty;
    int resized = 0;
    switch (rnd(9)) {
    case 0: strcpy(size_set, sizes[rnd(4)]); /* fall through */
    case 1:
        if (rnd(2)) strcpy(full_set, fulls[rnd(3)]);
        if (strcmp(size_set, want.size)) {
            strcpy(want.size, size_set), gfx_cfg_window_size(&want.w, &want.h);
            want.off = 0, resized = 1;
        }
        if (gfx_cfg_fullscreen() != want.known) want.full = want.known = gfx_cfg_fullscreen();
        if (want.known) want.last = want.known;
        gfx_window_apply_settings(), events();
        if (resized) CHECK(!s.zoomed, "still maximised");
        break;
    case 2:
        want.full = want.known = want.full ? 0 : want.last;
        f11(SDL_KMOD_NUM, 0);
        CHECK(!strcmp(full_set, fulls[want.full]) && saves, "F11 stores %s", full_set);
        break;
    case 3: f11(SDL_KMOD_LSHIFT, 0), f11(0, 1); break;
    case 4:   // onto another display: the units stay
        s.at = (int)rnd(3);
        want.off = 1;
        happens(rnd(2) ? SDL_EVENT_WINDOW_DISPLAY_CHANGED : SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED), events();
        CHECK(dirty > was, "another display and no new swapchain");
        break;
    case 5:
        s.hidden = !s.hidden, happens(s.hidden ? SDL_EVENT_WINDOW_MINIMIZED : SDL_EVENT_WINDOW_RESTORED), events();
        CHECK((dirty > was) == !s.hidden, "minimised: new swapchain");
        break;
    case 6:
        if (s.full) break;
        s.zoomed = !s.zoomed, happens(SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED), events();
        CHECK(dirty > was, "maximised and no new swapchain");
        break;
    case 7: { int in = (int)rnd(2); wsys_probe_focus(in); CHECK(focus == in, "focus"); break; }
    case 8: if (!s.full && !s.zoomed) want.off = 0, wsys_resize(want.w = 1000, want.h = 600), events(), want.size[0] = 0, strcpy(want.size, size_set); break;
    }
}

int main(int argc, char **argv) {
    const char *how = argc > 1 ? argv[1] : "";
    const int random = argc > 2 && !strcmp(how, "random");
    const char *e[4];
    int w, h;
    if (!strcmp(argv[argc - 1], "trace")) trace = 1;
    if (!strcmp(how, "no_video")) no_video = 1;
    if (!strcmp(how, "no_vulkan")) no_vulkan = 1;
    on_thread = 0;
    CHECK(gfx_window_dpi() == 96 && gfx_window_sdl_density() == 1 && !gfx_window_monitor_size(&w, &h) && !gfx_window_sdl(), "before the window");
    gfx_window_apply_settings(), gfx_window_request_close();
    CHECK(!queued, "a message to no window");
    if (no_video || no_vulkan) {
        CHECK(!gfx_window_vk_extensions(e, 4) && !gfx_window_vk_presentable(NULL, NULL, 1) && !wsys_open(), "a window without video");
        printf("ok\n");
        return 0;
    }
    if (random) {
        seed = (uint32_t)atoi(argv[2]) * 7919u;
        for (int i = 0; i < 20; i++) rnd(2);
        s.at = (int)rnd(3), strcpy(full_set, rnd(2) ? "0" : rnd(2) ? "1" : "exclusive"), no_exclusive = !rnd(3);
    }
    CHECK(gfx_window_vk_extensions(e, 4) == 2 && e[0] == needs[0] && e[1] == needs[1] && !gfx_window_vk_extensions(e, 1), "extensions");
    CHECK(hints == 2, "the hints");
    CHECK(gfx_window_vk_presentable(NULL, NULL, 1) && !gfx_window_vk_presentable(NULL, NULL, 0) && !s.made, "presentable");
    strcpy(want.size, size_set), gfx_cfg_window_size(&want.w, &want.h);
    want.full = want.known = gfx_cfg_fullscreen(), want.last = want.full ? want.full : 1;
    CHECK(wsys_open() && gfx_window_sdl() == WIN && given, "the window does not open");
    check();
    for (step = 1; random && step <= 400; step++) act(), check();
    if (!random) {
        SDL_Event u = {.type = SDL_EVENT_MOUSE_MOTION};
        CHECK(wsys_surface((VkInstance)(uintptr_t)1) == (VkSurfaceKHR)(uintptr_t)9 && !wsys_surface(NULL), "surface");
        const int k = seen_by_input;
        mine = 1, SDL_PushEvent(&u), events();
        CHECK(seen_by_input == k, "the text box's events reach the game");
        mine = 0, SDL_PushEvent(&u), events();
        CHECK(seen_by_input == k + 1, "an event is lost");
        wsys_probe_escape();
        CHECK(wsys_probe_click(0) && !wsys_probe_click(2) && seen_by_input == k + 5, "made-up events");
        gfx_window_request_close(), events();
        CHECK(closed == 1, "closing by request");
        happens(SDL_EVENT_WINDOW_CLOSE_REQUESTED), happens(SDL_EVENT_QUIT), events();
        CHECK(closed == 3, "closing");
        CHECK(wsys_swapchain_pnext(NULL, 0, (VkExtent2D){0}, &w) == &w && !wsys_fs_exclusive(NULL, 0, 1), "nothing for the swapchain");
    }
    if (!trace) printf("ok, %d steps\n", step);
    return 0;
}
