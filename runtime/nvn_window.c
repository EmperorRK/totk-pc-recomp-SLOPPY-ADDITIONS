// The window: which image the game draws the next frame into, and when each frame is shown.
//
// The console's display takes a new image every 60th of a second, and the game counts on being slowed down by that.
// Here every present gets a display time, one frame period after the one before; the back end's present thread shows the
// image at that time. The game itself is held in AcquireTexture, where it has no locks, until its image is free again.
#include <string.h>

#include "cfg.h"
#include "char_model.h"
#include "nvn_call.h"
#include "platform/platform.h"

enum { IMAGES = 4 };

// ---- builder and window
NVN_PROC(nvnWindowBuilderSetDefaults) {
    win_builder_t *b = ARG_OBJ(win_builder_t);
    NVNdevice *device = b->dev;
    memset(b, 0, sizeof *b);
    b->dev = device;
    b->interval = 1;
}
NVN_SETP(nvnWindowBuilderSetDevice, win_builder_t, dev)
NVN_SETP(nvnWindowBuilderSetNativeWindow, win_builder_t, native)
NVN_SET(nvnWindowBuilderSetPresentInterval, win_builder_t, interval)
// void nvnWindowBuilderSetTextures(NVNwindowBuilder *builder, int count, NVNtexture *const *textures)
NVN_PROC(nvnWindowBuilderSetTextures) {
    win_builder_t *b = ARG_OBJ(win_builder_t);
    int n = ARG_I(1);
    NVNtexture *const *from = arg_p(c, 2);
    if (n < 0 || n > IMAGES || (n && !from)) rt_fatal("nvn: WindowBuilderSetTextures with %d textures at %p", n, (const void *)from);
    b->ntex = n;
    memcpy(b->tex, from, sizeof *from * (size_t)n);
}
// The game gives three images and uses two of them in turn: "active" ones.
static int active_count(Cpu *c, int most) {
    int n = ARG_I(1);
    if (n < 2 || n > most) rt_fatal("nvn: %d active window textures, of %d", n, most);
    return n;
}
NVN_PROC(nvnWindowBuilderSetNumActiveTextures) { ARG_OBJ(win_builder_t)->active = active_count(c, IMAGES); }
NVN_PROC(nvnWindowSetNumActiveTextures) { ARG_OBJ(win_t)->active = active_count(c, ARG_OBJ(win_t)->ntex); }
#define ACTIVE(T) (uint32_t)(ARG_OBJ(T)->active ? ARG_OBJ(T)->active : ARG_OBJ(T)->ntex)
NVN_PROC(nvnWindowBuilderGetNumActiveTextures) { ret_x(c, ACTIVE(win_builder_t)); }
NVN_PROC(nvnWindowGetNumActiveTextures) { ret_x(c, ACTIVE(win_t)); }
NVN_GETP(nvnWindowBuilderGetDevice, win_builder_t, dev)
NVN_GETP(nvnWindowBuilderGetNativeWindow, win_builder_t, native)
NVN_GET(nvnWindowBuilderGetPresentInterval, win_builder_t, interval)
NVN_GET(nvnWindowBuilderGetNumTextures, win_builder_t, ntex)
NVN_PROC(nvnWindowBuilderGetTexture) {
    const win_builder_t *b = ARG_OBJ(win_builder_t);
    uint32_t i = ARG_U(1);
    ret_x(c, i < IMAGES && (int)i < b->ntex ? (uintptr_t)b->tex[i] : 0);
}

NVN_PROC(nvnWindowInitialize) {
    win_t *w = ARG_OBJ(win_t);
    const win_builder_t *b = arg_p(c, 1);
    int n = b->ntex, active = b->active ? b->active : n;
    int ok = n >= 2 && n <= IMAGES && active >= 2 && active <= n;
    memset(w, 0, sizeof *w);
    w->magic = NVN_WIN_MAGIC;
    w->native = b->native;
    w->interval = b->interval;
    w->ntex = n;
    w->active = active;
    if (ok) memcpy(w->tex, b->tex, sizeof w->tex);
    else rt_log("nvn: WindowInitialize with %d textures, %d active", n, active);
    const tex_t *first = (const tex_t *)w->tex[0];
    if (first)
        NVN_LOG("WindowInitialize %d textures, interval %d, first %ux%u format %#x", n, w->interval, first->d.width,
                first->d.height, first->d.format);
    ret_x(c, ok);
}
NVN_NOP(nvnWindowFinalize)
NVN_PROC(nvnWindowSetPresentInterval) {
    win_t *w = ARG_OBJ(win_t);
    if (w->interval != ARG_I(1)) NVN_LOG("present interval %d -> %d", w->interval, ARG_I(1));
    w->interval = ARG_I(1);
}
NVN_GETP(nvnWindowGetNativeWindow, win_t, native)
NVN_GET(nvnWindowGetPresentInterval, win_t, interval)
NVN_GET(nvnWindowGetNumTextures, win_t, ntex)

// The crop is the part of the image that fills the screen. None set: all of it.
NVN_PROC(nvnWindowSetCrop) {
    win_t *w = ARG_OBJ(win_t);
    int changed = 0;
    for (int i = 0; i < 4; i++) {
        changed |= w->crop[i] != ARG_I(1 + i);
        w->crop[i] = ARG_I(1 + i);
    }
    if (changed) NVN_LOG("window crop %d,%d %dx%d", w->crop[0], w->crop[1], w->crop[2], w->crop[3]);
}
NVN_PROC(nvnWindowGetCrop) {
    const win_t *w = ARG_OBJ(win_t);
    NVNrectangle r = {w->crop[0], w->crop[1], w->crop[2], w->crop[3]};
    if (!r.width && !r.height && w->ntex) {
        const tex_t *t = (const tex_t *)w->tex[0];
        r = (NVNrectangle){0, 0, (int)t->d.width, (int)t->d.height};
    }
    *(NVNrectangle *)arg_p(c, 1) = r;
}

// ---- when
// How long a frame stays at least. With the real-time step (frame_rate.c) the game's speed does not depend on it, and
// the player's frame limit alone counts; else it is the game's own interval, in ticks of a 60 Hz display. A window in
// the background may be slower still.
static uint64_t frame_period(const win_t *w) {
    uint64_t period = frame_step_cap_ns(), background = frame_bg_period_ns();
    if (!frame_step_realtime()) period = (w->interval > 0 ? (uint64_t)w->interval : 1) * 1000000000 / 60;
    return period > background ? period : background;
}
// The display time of a frame that is ready now. A frame ahead of its time waits for it. One that is late by less than a
// period is shown at once and does not move the ones after it; later than that, the count starts again from now, as
// catching up would show a burst of short frames.
static uint64_t display_time(win_t *w, uint64_t now, uint64_t period) {
    uint64_t due = w->pace + period;
    if (!period || !w->pace || (now > due && now - due >= period)) due = now;
    w->pace = due;
    return due > now ? due : now;
}

static void wait_for(uint64_t time) {
    for (uint64_t now; (now = kern_now_ns()) < time;) {
        uint64_t ms = (time - now) / 1000000;
        if (ms >= 2) plat_sleep_ms((uint32_t)ms - 1);   // a sleep may last a millisecond longer than asked
        else plat_yield();
    }
}

// NVNwindowAcquireTextureResult nvnWindowAcquireTexture(NVNwindow *window, NVNsync *sync, int *index)
NVN_PROC(nvnWindowAcquireTexture) {
    win_t *w = ARG_OBJ(win_t);
    sync_t *s = arg_p(c, 1);
    int i = w->active ? w->next++ % w->active : 0;
    OUT_I(2, i);
    NVN_BLOCKING();
    if (i < IMAGES && w->avail[i]) {
        uint64_t since = perf_begin();
        wait_for(w->avail[i]);
        perf_end(PERF_PACE, since);
    }
    // A new frame begins here: its input and simulation follow.
    vk_reflex_sleep();
    uint64_t frame = vk_reflex_frame_begin();
    vk_reflex_marker(0, frame);
    vk_antilag_input(frame);
    // The sync tells when the display is done with the image. It shows a copy, so that is now.
    if (s) {
        __atomic_store_n(&s->fence, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&s->fenced, 3, __ATOMIC_RELEASE);
    }
    ret_x(c, NVN_WINDOW_ACQUIRE_TEXTURE_RESULT_SUCCESS);
}

// void nvnQueuePresentTexture(NVNqueue *queue, NVNwindow *window, int index): the end of a frame. Hands the image over
// with its display time and returns at once, as the game may hold a lock here.
NVN_PROC(nvnQueuePresentTexture) {
    win_t *w = arg_p(c, 1);
    uint32_t i = ARG_U(2);
    // Work of the port that needs the game's thread between two frames, and its core.
    coop_tick(c);
    char_model_tick(c);
    movie_tick(c);
    res_present(c);
    NVN_BLOCKING();
    if (w->magic != NVN_WIN_MAGIC || i >= IMAGES || (int)i >= w->ntex || !w->tex[i])
        rt_fatal("nvn: QueuePresentTexture of image %d on window %p", (int)i, (void *)w);
    const tex_t *image = (const tex_t *)w->tex[i];
    w->ticket[i] = ++w->presents;
    vk_reflex_marker(1, vk_reflex_frame());      // the frame's simulation ends
    uint64_t period = frame_period(w), at = display_time(w, kern_now_ns(), period);
    nvn_sync_ahead_present();
    nvn_inject_present();
    gfx_backend()->present(image, w->crop, at);
    // The game may draw into the image again one period after it was shown, so a frame has one period from acquire to
    // present. With the frame queue (TOTK_FRAME_QUEUE) it may as soon as it is shown: a frame that takes longer still
    // comes in time, and what the player does shows up to one frame later. In a town at 4K, 1 to 8 frames in 30 s took
    // longer than 17.5 ms with the queue and 25 to 33 without (RTX 5070, DLAA, limit 60).
    w->avail[i] = cfg_bool("TOTK_FRAME_QUEUE") ? at : at + period;
    frame_step_present(at, w->interval);
    rt_frame_presented(image, w->presents);
}
