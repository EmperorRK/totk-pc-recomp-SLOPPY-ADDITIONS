// The game's window with SDL3, on hosts without Win32 (the back end gfx_wsys.h describes). SDL allows its video calls on
// one thread only. That thread starts with the first question about Vulkan's extensions, before there is a window, and
// runs the event loop from then on. What other threads ask often (sizes, density, whether there is anything to see) is
// kept in `seen`, read again after every event of the window; the rest is done on the thread itself (on_window).
//
// Sizes in gfx_wsys.h are pixels. SDL's window sizes and mouse positions are in units that hold more than one pixel on
// some displays; input_sdl.c and ui/menu_sdl.cpp convert with gfx_window_sdl_density.
#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>

#include "cfg.h"
#include "gfx.h"
#include "gfx_wsys.h"
#include "host.h"
#include "input.h"
#include "input_sdl.h"
#include "platform/platform.h"
#include "ui/menu.h"
#include "vk.h"
#include "window_ask.h"

int swkbd_sdl_event(const SDL_Event *e);   // textentry_sdl.c: 1 when the event was for the text box's own window

static SDL_Window *window;                 // any thread, once it is made
static struct { int w, h, density_milli, dpi, monitor_w, monitor_h, unseen, exclusive; } seen = {.density_milli = 1000, .dpi = 96};
#define SEEN(f) __atomic_load_n(&seen.f, __ATOMIC_ACQUIRE)
#define SEE(f, v) __atomic_store_n(&seen.f, (v), __ATOMIC_RELEASE)

SDL_Window *gfx_window_sdl(void) { return __atomic_load_n(&window, __ATOMIC_ACQUIRE); }
double gfx_window_sdl_density(void) { return SEEN(density_milli) / 1000.0; }
unsigned gfx_window_dpi(void) { return (unsigned)SEEN(dpi); }
int wsys_minimized(void) { return SEEN(unseen); }
int wsys_exclusive_shown(void) { return SEEN(exclusive); }

void wsys_client_size(int *w, int *h) { *w = SEEN(w), *h = SEEN(h); }

int gfx_window_monitor_size(int *w, int *h) {
    *w = SEEN(monitor_w), *h = SEEN(monitor_h);
    return *w > 0;
}

// ---- the thread's state
static struct {
    PlatOnce once;
    PlatEvent up;          // video runs, or does not (works)
    int works;
    uint32_t thread, task, settings, close;   // its id, and the types of the events other threads post
} video = {.once = PLAT_ONCE_INIT};

static int nearest(float v) { return (int)(v + 0.5f); }
static float positive(float v) { return v > 0 ? v : 1; }   // SDL answers 0 when it cannot tell

static const SDL_DisplayMode *monitor_mode(void) { return SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window)); }

static void look(void) {
    int w = 0, h = 0;
    const SDL_DisplayMode *m = monitor_mode();
    SDL_GetWindowSizeInPixels(window, &w, &h);
    SEE(w, w), SEE(h, h);
    SEE(density_milli, nearest(positive(SDL_GetWindowPixelDensity(window)) * 1000));
    SEE(dpi, nearest(positive(SDL_GetWindowDisplayScale(window)) * 96));
    SEE(unseen, (SDL_GetWindowFlags(window) & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN)) != 0);
    SEE(monitor_h, m ? nearest((float)m->h * m->pixel_density) : 0), SEE(monitor_w, m ? nearest((float)m->w * m->pixel_density) : 0);
    gfx_window_set_refresh(!m ? 0 : m->refresh_rate_denominator ? (double)m->refresh_rate_numerator / m->refresh_rate_denominator
                                                                 : m->refresh_rate);
}

static int is_full(void) { return (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) != 0; }

// As many units as hold w x h pixels. Not by the display scale: that says how large text should be, and on X11 it is 2 on
// a display whose units are still single pixels.
static void picture_size(int w, int h) {
    const float density = positive(SDL_GetWindowPixelDensity(window));
    SDL_SetWindowSize(window, nearest((float)w / density), nearest((float)h / density));
}

// SDL's fullscreen is borderless unless a display mode is named; the exclusive one names the mode the display is in, so
// that the picture still has the monitor's pixels.
static void set_full(int mode) {
    const SDL_DisplayMode *own = mode == GFX_FS_EXCLUSIVE ? monitor_mode() : NULL;
    input_cursor_suspend(1);
    const int exclusive = own && SDL_SetWindowFullscreenMode(window, own);
    if (!exclusive) SDL_SetWindowFullscreenMode(window, NULL);
    SDL_SetWindowFullscreen(window, mode != GFX_FS_WINDOWED);
    SDL_SyncWindow(window);
    input_cursor_suspend(0);
    SEE(exclusive, exclusive);
    look();
}

static void follow_settings(void) {
    const WindowAsk ask = window_ask_changes();
    const int mode = ask.mode ? ask.full : !is_full() ? GFX_FS_WINDOWED : SEEN(exclusive) ? GFX_FS_EXCLUSIVE : GFX_FS_BORDERLESS;
    if (ask.size) {   // SDL sizes only a window that is neither fullscreen nor maximised
        if (is_full()) set_full(GFX_FS_WINDOWED);
        if (SDL_GetWindowFlags(window) & SDL_WINDOW_MAXIMIZED) SDL_RestoreWindow(window), SDL_SyncWindow(window);
        picture_size(ask.w, ask.h);
        SDL_SyncWindow(window);
    }
    if (ask.mode || (mode != GFX_FS_WINDOWED && !is_full())) set_full(mode);
}

// ---- events
typedef struct {
    void (*fn)(void *arg);
    void *arg;
    PlatEvent done;
} Task;

static void window_event(const SDL_Event *e) {
    const SDL_Keymod with = SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_SHIFT;
    switch (e->type) {
    case SDL_EVENT_KEY_DOWN:
        if (e->key.scancode == SDL_SCANCODE_F11 && !e->key.repeat && !(e->key.mod & with)) set_full(window_ask_key(is_full()));
        return;
    case SDL_EVENT_WINDOW_FOCUS_GAINED: gfx_window_focus_changed(1); return;
    case SDL_EVENT_WINDOW_FOCUS_LOST: gfx_window_focus_changed(0); return;
    case SDL_EVENT_QUIT:
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED: gfx_window_closed(); return;
    case SDL_EVENT_WINDOW_RESIZED:
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
    case SDL_EVENT_WINDOW_RESTORED:
    case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
    case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
    case SDL_EVENT_DISPLAY_CURRENT_MODE_CHANGED:
        look();
        gfx_window_mark_dirty();
        return;
    case SDL_EVENT_WINDOW_MINIMIZED:
    case SDL_EVENT_WINDOW_HIDDEN:
    case SDL_EVENT_WINDOW_SHOWN:
    case SDL_EVENT_WINDOW_MAXIMIZED: look(); return;
    }
}

static void on_event(const SDL_Event *e) {
    if (e->type == video.task) {
        Task *t = e->user.data1;
        t->fn(t->arg);
        plat_event_set(&t->done);
    } else if (e->type == video.close) {
        gfx_window_closed();
    } else if (!window) {
        return;
    } else if (e->type == video.settings) {
        follow_settings();
    } else if (!swkbd_sdl_event(e)) {
        input_sdl_event(e);
        menu_sdl_event(e);
        window_event(e);
    }
}

static int start_video(void) {
    SDL_SetHint(SDL_HINT_APP_ID, "totk-recomp");              // the name of the desktop file, for the taskbar's icon
    SDL_SetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, "0");       // a gamepad does not keep the screen on
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        rt_log("gfx: SDL video init failed (%s)", SDL_GetError());
        return 0;
    }
    if (!SDL_Vulkan_LoadLibrary(NULL)) {   // creating a window would do it, but the instance and the device come first
        rt_log("gfx: SDL cannot load Vulkan (%s)", SDL_GetError());
        return 0;
    }
    const uint32_t own = SDL_RegisterEvents(3);
    const int v = SDL_GetVersion();
    video.task = own, video.settings = own + 1, video.close = own + 2;
    rt_log("gfx: SDL %d.%d.%d, video driver %s", SDL_VERSIONNUM_MAJOR(v), SDL_VERSIONNUM_MINOR(v), SDL_VERSIONNUM_MICRO(v),
           SDL_GetCurrentVideoDriver());
    return 1;
}

static void video_thread(void *arg) {
    SDL_Event e;
    (void)arg;
    video.thread = plat_thread_id();
    video.works = start_video();
    plat_event_set(&video.up);
    while (video.works)
        if (SDL_WaitEventTimeout(&e, 100)) on_event(&e);
        else input_sdl_idle();
}

static void begin(void *arg) {
    (void)arg;
    plat_event_init(&video.up, 1, 0);
    if (!plat_thread_spawn(video_thread, NULL, "window", 0)) rt_fatal("gfx: cannot start the window thread");
    plat_event_wait(&video.up);
}

static int video_works(void) {
    plat_once(&video.once, begin, NULL);
    return video.works;
}

// ---- from other threads
static int push(uint32_t type, void *data) {
    SDL_Event e = {.user = {.type = type, .data1 = data}};
    return SDL_PushEvent(&e);
}

static void on_window(void (*fn)(void *arg), void *arg) {
    Task t = {.fn = fn, .arg = arg};
    if (plat_thread_id() == video.thread) {
        fn(arg);
        return;
    }
    plat_event_init(&t.done, 1, 0);
    if (!push(video.task, &t)) rt_fatal("gfx: cannot reach the window thread (%s)", SDL_GetError());
    plat_event_wait(&t.done);
}

void gfx_window_sdl_run(void (*fn)(void *arg), void *arg) { on_window(fn, arg); }
void gfx_window_apply_settings(void) { if (gfx_window_sdl()) push(video.settings, NULL); }
void gfx_window_request_close(void) { if (gfx_window_sdl()) push(video.close, NULL); }

// ---- opening
static void open_window(void *arg) {
    int w, h;
    (void)arg;
    gfx_cfg_window_size(&w, &h);
    SDL_Window *made = SDL_CreateWindow("TotK Recomp", w, h, SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!made) {
        rt_log("gfx: SDL_CreateWindow failed (%s)", SDL_GetError());
        return;
    }
    __atomic_store_n(&window, made, __ATOMIC_RELEASE);
    if (cfg_get("TOTK_BACKGROUND_WINDOW")) rt_log("gfx: TOTK_BACKGROUND_WINDOW has no effect with SDL windows");
    window_ask_given();
    picture_size(w, h);   // the display's scale is known only now
    if (gfx_cfg_fullscreen() != GFX_FS_WINDOWED) set_full(gfx_cfg_fullscreen());
    SDL_SyncWindow(made);
    look();
    input_sdl_window(made);
}

int wsys_open(void) {
    if (!video_works()) return 0;
    if (!gfx_window_sdl()) on_window(open_window, NULL);
    return gfx_window_sdl() != NULL;
}

static void resize(void *arg) {
    const int *size = arg;
    picture_size(size[0], size[1]);
    SDL_SyncWindow(window);
    look();
}
void wsys_resize(int w, int h) { on_window(resize, (int[]){w, h}); }

// ---- Vulkan
int gfx_window_vk_extensions(const char **out, int max) {
    Uint32 n = 0;
    if (!video_works()) return 0;
    const char *const *need = SDL_Vulkan_GetInstanceExtensions(&n);
    if (!need || n > (Uint32)max) {
        rt_log("gfx: SDL names no usable Vulkan extensions (%u; %s)", n, SDL_GetError());
        return 0;
    }
    SDL_memcpy(out, need, n * sizeof *need);
    return (int)n;
}

int gfx_window_vk_presentable(VkInstance inst, VkPhysicalDevice pd, uint32_t family) {
    return video_works() && SDL_Vulkan_GetPresentationSupport(inst, pd, family);
}

typedef struct { VkInstance inst; VkSurfaceKHR made; } Surface;
static void make_surface(void *arg) {
    Surface *s = arg;
    if (SDL_Vulkan_CreateSurface(window, s->inst, NULL, &s->made)) return;
    rt_log("gfx: SDL_Vulkan_CreateSurface failed (%s)", SDL_GetError());
    s->made = VK_NULL_HANDLE;
}
VkSurfaceKHR wsys_surface(VkInstance inst) {
    Surface s = {.inst = inst};
    on_window(make_surface, &s);
    return s.made;
}

// The window has the exclusive mode, not the swapchain (set_full)
void *wsys_swapchain_pnext(void *buf, size_t cap, VkExtent2D ext, void *next) { return (void)buf, (void)cap, (void)ext, next; }
int wsys_fs_exclusive(VkDevice dev, VkSwapchainKHR sc, int take) { return (void)dev, (void)sc, (void)take, 0; }

// ---- made-up events for --probe-window
static void deliver(void *e) { on_event(e); }

void wsys_probe_focus(int in) {
    SDL_Event e = {.window = {.windowID = SDL_GetWindowID(window), .type = in ? SDL_EVENT_WINDOW_FOCUS_GAINED : SDL_EVENT_WINDOW_FOCUS_LOST}};
    on_window(deliver, &e);
}

void wsys_probe_escape(void) {
    for (int down = 1; down >= 0; down--) {
        SDL_Event e = {.key = {.windowID = SDL_GetWindowID(window), .type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP, .down = down,
                               .key = SDLK_ESCAPE, .scancode = SDL_SCANCODE_ESCAPE}};
        on_window(deliver, &e);
    }
}

int wsys_probe_click(int where) {
    if (where == 2) return 0;   // SDL does not tell of a click on the title bar
    for (int down = 1; down >= 0; down--) {
        SDL_Event e = {.button = {.windowID = SDL_GetWindowID(window), .type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP,
                                  .down = down, .button = SDL_BUTTON_LEFT}};
        on_window(deliver, &e);
    }
    return 1;
}
