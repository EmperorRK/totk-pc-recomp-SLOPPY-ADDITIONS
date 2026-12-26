// Plays the game's movies (Event/Movie/*.webm: VP9, 1920x1080, 30 frames a second, no sound) in place of the SDK's
// movie::Decoder, which would hand them to the console's video hardware.
//
// The game reads the file itself. It asks the decoder for an empty input buffer, fills it with one compressed frame and
// sends it; it asks for finished frames, has one copied into a buffer of its own and gives the frame back. Buffers go by
// a number. Four events tell it when it is worth asking again.
//
// Each decoder has a thread of ours that decompresses with libvpx, so that no thread of the game waits for it. A decoder
// of another kind than the game uses is left to the SDK.
//
// Time: the game shows a new frame at every picture it draws, right only when it draws 30 a second. So a finished frame
// is held back until its time has come, counted from the first one, and looked at once per picture (movie_tick), one frame
// at most. When the game draws more slowly, frames that are too late are left out, and the movie keeps time with its sound.
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include <vpx/vp8dx.h>
#include <vpx/vpx_decoder.h>

#include "cfg.h"
#include "fps_scene.h"
#include "host.h"
#include "movie_fit.h"
#include "platform/platform.h"

enum {                                           // movie::Status
    DONE_OK = 0,
    FAILED = 0x1000,
    NO_ARGUMENT = 0x100b,
    NO_FRAME = 0x100e,                           // no finished frame, try again
    NO_BUFFER = 0x1011,                          // no empty input buffer, try again
    UNSUPPORTED = 0x2001,
    NOT_CONFIGURED = 0x2002,
};
enum { VP9 = 3, INTO_BUFFERS = 1, NV12 = 4 };    // DecoderType, DecoderMode and DecoderOutputFormat of the game's decoder
enum { LAST = 4 };                               // buffer flag: the movie ends here
enum { INPUTS = 4, INPUT_BYTES = 2 << 20, FRAMES = 8, MOVIES = 16, THREADS = 4 };
enum { INPUT_READY, FRAME_READY, FORMAT_KNOWN, TROUBLE, EVENTS };   // the order of the game's DecoderEvents

// Buffer numbers in the order they came.
typedef struct { uint8_t at[8]; int n; } Line;
static void join_line(Line *l, int i) { l->at[l->n++] = (uint8_t)i; }
static int leave_line(Line *l) {
    const int i = l->at[0];
    memmove(l->at, l->at + 1, (size_t)--l->n);
    return i;
}

// Whose a buffer is. An input goes round EMPTY, GAMES, FULL; a frame EMPTY, DECODING, EARLY (its time has not come), DUE,
// GAMES.
enum { EMPTY, GAMES, FULL, DECODING, EARLY, DUE };
typedef struct { int state, offset, size; unsigned flags; int64_t time; uint8_t *data; } Input;
typedef struct { int state, bytes; unsigned flags; int64_t time; uint8_t *data; } Frame;   // time in microseconds

typedef struct {
    uint64_t object;                             // the game's movie::Decoder; 0 for a free place
    int users;                                   // calls that are inside this movie (under `all.lock`)
    PlatThread *thread;

    PlatMutex lock;                              // for everything below
    PlatCond work, rest;                         // for the thread: something may have come; from it: it does not decode
    int format, configured, started, ended, end; // ended: the last input was taken; end: the thread has to finish
    int w, h, format_told, last_error;
    int decoding, stopping;                      // stopping: a call waits for the thread to rest, and then empties all
    vpx_codec_ctx_t vpx;
    int vpx_open;
    Input input[INPUTS];
    Frame frame[FRAMES];
    Line empty, full, early, due;
    MovieFit *fit;
    int running;                                 // the first frame was shown, at `began`, and has the time `first`
    uint64_t began;
    int64_t first;
    uint64_t events;                             // the game's DecoderEvents: an EventType * each
    unsigned to_tell;                            // events to signal, as bits
    struct { uint64_t frames, errors, late, ns, most_ns; } count;
} Movie;

static struct { PlatMutex lock; PlatCond left; Movie *movie[MOVIES]; _Atomic int n; } all = {.lock = PLAT_MUTEX_INIT, .left = PLAT_COND_INIT};

int movie_playing(void) { return atomic_load(&all.n) > 0; }

static int switched_off(const char *setting) {
    const char *v = cfg_get(setting);
    return v && !strcmp(v, "0");
}

// ---- the SDK's functions the decoder needs
enum { SIGNAL, SET_RANGE, SET_DATA, BASE, CAPACITY, FIND_NUMBER, FIND_TEXT, SET_NUMBER, SET_RECT, SET_TEXT, DECODER_TABLE, SDK_NAMES };
static const char *const sdk_names[SDK_NAMES] = {
    "_ZN2nn2os11SignalEventEPNS0_9EventTypeE",
    "_ZN5movie6Buffer8SetRangeEii", "_ZN5movie6Buffer18SetDataAndCapacityEPvm", "_ZNK5movie6Buffer4BaseEv", "_ZNK5movie6Buffer8CapacityEv",
    "_ZNK5movie9MediaData9FindInt32EPKcPi", "_ZNK5movie9MediaData10FindStringEPKcPS2_",
    "_ZN5movie9MediaData8SetInt32EPKci", "_ZN5movie9MediaData7SetRectEPKciiii", "_ZN5movie9MediaData9SetStringEPKcS2_",
    "_ZTVN5movie7DecoderE",
};
static uint64_t address_of(const char *symbol) {
    const uint64_t a = ldr_symbol(symbol);
    if (!a) rt_fatal("movie: the game's SDK has no %s", symbol);
    return a;
}
static void find_sdk(void *addresses) {
    for (int i = 0; i < SDK_NAMES; i++) ((uint64_t *)addresses)[i] = address_of(sdk_names[i]);
}
static uint64_t sdk(int which) {
    static PlatOnce once = PLAT_ONCE_INIT;
    static uint64_t address[SDK_NAMES];
    plat_once(&once, find_sdk, address);
    return address[which];
}
#define AT(p) ((uint64_t)(uintptr_t)(p))

// The SDK's own code for the entry the game has called, with the game's arguments.
static void leave_to_sdk(Cpu *c) {
    const char *symbol = hostfn_name(c->pc);
    if (!symbol) rt_fatal("movie: called at %#llx, which is no entry", (unsigned long long)c->pc);
    rt_call(c, address_of(symbol), 8, c->x[0], c->x[1], c->x[2], c->x[3], c->x[4], c->x[5], c->x[6], c->x[7]);
}

// ---- finding a movie. Whoever has one keeps it alive until let_go.
static Movie *use(uint64_t object) {
    Movie *m = NULL;
    plat_mutex_lock(&all.lock);
    for (int i = 0; i < MOVIES && !m; i++)
        if (all.movie[i] && all.movie[i]->object == object) m = all.movie[i];
    if (m) m->users++;
    plat_mutex_unlock(&all.lock);
    return m;
}
static void let_go(Movie *m) {
    plat_mutex_lock(&all.lock);
    if (!--m->users) plat_cond_broadcast(&all.left);
    plat_mutex_unlock(&all.lock);
}

// Signals what the game has not been told yet. Without the lock, since a thread it wakes calls straight back.
static void tell(Cpu *c, Movie *m) {
    uint64_t event[EVENTS] = {0};
    plat_mutex_lock(&m->lock);
    for (int i = 0; i < EVENTS; i++)
        if (m->to_tell >> i & 1 && m->events) event[i] = LD64(m->events + 8 * (uint64_t)i);
    m->to_tell = 0;
    plat_mutex_unlock(&m->lock);
    for (int i = 0; i < EVENTS; i++)
        if (event[i]) rt_call(c, sdk(SIGNAL), 1, event[i]);
}

// ---- decoding
static int frame_bytes(const Movie *m) { return m->w * m->h / 2 * 3; }
static int empty_frame(const Movie *m) {         // -1: none
    for (int i = 0; i < FRAMES; i++)
        if (m->frame[i].state == EMPTY) return i;
    return -1;
}
static int is_last(const Movie *m, const Input *in) { return in->flags & LAST && !m->ended; }

// The next input can be decoded when there are frames for what comes out: a picture, and a frame without one that tells
// the end.
static int can_decode(const Movie *m) {
    if (m->stopping || !m->full.n) return 0;
    const Input *in = &m->input[m->full.at[0]];
    int empty = 0;
    for (int i = 0; i < FRAMES; i++) empty += m->frame[i].state == EMPTY;
    return empty >= (in->size > 0) + is_last(m, in);
}
static void finished(Movie *m, int i, int bytes, unsigned flags, int64_t time) {
    m->frame[i] = (Frame){EARLY, bytes, flags, time, m->frame[i].data};
    join_line(&m->early, i);
}
static double ms_per_frame(const Movie *m) { return m->count.frames ? (double)m->count.ns / 1e6 / (double)m->count.frames : 0; }

typedef struct { vpx_codec_err_t error; int pictures, odd; uint64_t ns; } Decoded;
static Decoded decode(Movie *m, const Input *in, uint8_t *to) {
    const uint64_t start = kern_now_ns();
    Decoded d = {.error = vpx_codec_decode(&m->vpx, in->data + in->offset, (unsigned)in->size, NULL, 0)};
    vpx_codec_iter_t next = NULL;
    const vpx_image_t *p;
    while (!d.error && (p = vpx_codec_get_frame(&m->vpx, &next)) != NULL) {
        d.odd |= p->fmt != VPX_IMG_FMT_I420 || (int)p->d_w != m->w || (int)p->d_h != m->h;
        if (!d.odd && !d.pictures) movie_fit_frame(m->fit, (const uint8_t *const *)p->planes, p->stride, to);
        d.pictures++;
    }
    d.ns = kern_now_ns() - start;
    return d;
}

static void take_picture(Movie *m, const Input *in, int i, Decoded d) {
    if (d.odd) rt_fatal("movie: a picture is not %dx%d with 8 bits and half-size colour", m->w, m->h);
    m->count.ns += d.ns;
    if (d.ns > m->count.most_ns) m->count.most_ns = d.ns;
    if (d.error) {
        m->last_error = FAILED;
        m->to_tell |= 1u << TROUBLE;
        const char *why = vpx_codec_error_detail(&m->vpx);
        if (m->count.errors++ < 4)
            rt_log("movie: cannot decode %d bytes at %lld us: %s", in->size, (long long)in->time, why ? why : vpx_codec_err_to_string(d.error));
    }
    if (!d.pictures) {
        m->frame[i].state = EMPTY;
        return;
    }
    if (d.pictures > 1) rt_log("movie: %d pictures at %lld us, the first is shown", d.pictures, (long long)in->time);
    if (!m->format_told) m->to_tell |= 1u << FORMAT_KNOWN;
    m->format_told = 1;
    finished(m, i, frame_bytes(m), 0, in->time);
    if (++m->count.frames % 600 == 0)
        rt_log("movie: %llu frames, %.2f ms each, at most %.2f", (unsigned long long)m->count.frames, ms_per_frame(m), (double)m->count.most_ns / 1e6);
}

static void movie_thread(void *movie) {
    Movie *m = movie;
    plat_mutex_lock(&m->lock);
    while (!m->end) {
        if (!can_decode(m)) {
            plat_cond_wait(&m->work, &m->lock);
            continue;
        }
        const int number = leave_line(&m->full), to = m->input[number].size > 0 ? empty_frame(m) : -1;
        const Input in = m->input[number];
        Decoded d = {0};
        if (to >= 0) {
            m->frame[to].state = DECODING;
            m->decoding = 1;
            plat_mutex_unlock(&m->lock);
            d = decode(m, &in, m->frame[to].data);
            plat_mutex_lock(&m->lock);
            m->decoding = 0;
            plat_cond_broadcast(&m->rest);
        }
        m->input[number].state = EMPTY;
        join_line(&m->empty, number);
        m->to_tell |= 1u << INPUT_READY;
        if (to >= 0) take_picture(m, &in, to, d);
        if (is_last(m, &in)) {
            m->ended = 1;
            finished(m, empty_frame(m), 0, LAST, in.time);
            rt_log("movie: the end, after %llu frames of %.2f ms each, at most %.2f, and %llu errors", (unsigned long long)m->count.frames, ms_per_frame(m),
                   (double)m->count.most_ns / 1e6, (unsigned long long)m->count.errors);
        }
    }
    plat_mutex_unlock(&m->lock);
}

// Under the lock: waits until the thread does not decode, and keeps it from the next input. The game may run another
// thread on this one's core meanwhile; `away` goes to kern_core_back when the lock is free again.
static int stop_decoding(Movie *m) {
    int away = 0;
    while (m->decoding) {
        m->stopping = 1;
        if (!away) away = kern_core_away();
        plat_cond_wait(&m->rest, &m->lock);
    }
    m->stopping = 0;
    return away;
}
static void all_empty(Movie *m) {
    m->empty.n = m->full.n = m->early.n = m->due.n = 0;
    for (int i = 0; i < INPUTS; i++) {
        m->input[i].state = EMPTY;
        join_line(&m->empty, i);
    }
    for (int i = 0; i < FRAMES; i++) m->frame[i].state = EMPTY;
    m->ended = m->running = 0;
}
static void open_vpx(Movie *m) {
    const vpx_codec_dec_cfg_t c = {.threads = THREADS, .w = (unsigned)m->w, .h = (unsigned)m->h};
    if (vpx_codec_dec_init(&m->vpx, vpx_codec_vp9_dx(), &c, 0)) rt_fatal("movie: libvpx does not start");
    vpx_codec_control(&m->vpx, VP9D_SET_ROW_MT, 1);
    m->vpx_open = 1;
}
static void close_vpx(Movie *m) {
    if (m->vpx_open) vpx_codec_destroy(&m->vpx);
    m->vpx_open = 0;
}
static void unconfigure(Movie *m) {              // back to a new decoder's state
    close_vpx(m);
    for (int i = 0; i < INPUTS; i++) {
        if (m->input[i].data) mem_kernel_free(m->input[i].data, INPUT_BYTES);
        m->input[i].data = NULL;
    }
    for (int i = 0; i < FRAMES; i++) {
        free(m->frame[i].data);
        m->frame[i].data = NULL;
    }
    movie_fit_free(m->fit);
    m->fit = NULL;
    m->configured = m->started = 0;
    all_empty(m);
}

// ---- time
static uint64_t show_time(const Movie *m, int i) {   // never before the first frame's
    const int64_t after = m->frame[i].time - m->first;
    return m->began + (after > 0 ? (uint64_t)after * 1000 : 0);
}
static void hand_over(Movie *m) {
    const int i = leave_line(&m->early);
    m->frame[i].state = DUE;
    join_line(&m->due, i);
    m->to_tell |= 1u << FRAME_READY;
}
static void picture_drawn(Movie *m, uint64_t now) {
    if (switched_off("TOTK_MOVIE_PACE")) {
        while (m->early.n) hand_over(m);
        return;
    }
    // A frame is left out when the next one's time has come too and it is itself more than one and a half frames late.
    while (m->running && m->early.n > 1) {
        const int i = m->early.at[0], next = m->early.at[1];
        if ((m->frame[i].flags | m->frame[next].flags) & LAST) break;
        const uint64_t mine = show_time(m, i), its = show_time(m, next);
        if (now < its || (mine < its && 2 * (now - mine) <= 3 * (its - mine))) break;
        leave_line(&m->early);
        m->frame[i].state = EMPTY;
        m->count.late++;
        plat_cond_signal(&m->work);
    }
    if (!m->early.n) return;
    const int i = m->early.at[0];
    if (!(m->frame[i].flags & LAST)) {
        if (!m->running) {
            m->running = 1;
            m->began = now;
            m->first = m->frame[i].time;
        }
        if (now < show_time(m, i)) return;
    }
    hand_over(m);
}

void movie_tick(Cpu *c) {
    for (int i = 0; movie_playing() && i < MOVIES; i++) {
        plat_mutex_lock(&all.lock);
        Movie *m = all.movie[i];
        if (m) m->users++;
        plat_mutex_unlock(&all.lock);
        if (!m) continue;
        plat_mutex_lock(&m->lock);
        picture_drawn(m, kern_now_ns());
        plat_mutex_unlock(&m->lock);
        tell(c, m);
        let_go(m);
    }
}

// ---- the game's calls. Each returns a movie::Status.
// Status Configure(MediaData *): what the movie is
static uint32_t configure(Cpu *c, Movie *m) {
    const uint64_t data = arg_x(c, 1);
    if (!data) return NO_ARGUMENT;
    const char *type = NULL;
    int32_t w = 0, h = 0;
    rt_call(c, sdk(FIND_TEXT), 3, data, AT("mime"), AT(&type));
    rt_call(c, sdk(FIND_NUMBER), 3, data, AT("width"), AT(&w));
    rt_call(c, sdk(FIND_NUMBER), 3, data, AT("height"), AT(&h));
    if (m->format != NV12 || !type || strcmp(type, "video/x-vnd.on2.vp9") || w <= 0 || h <= 0 || w > 8192 || h > 8192 || w % 2 || h % 2) {
        rt_log("movie: cannot play %s, %dx%d, into format %d", type ? type : "(no type)", w, h, m->format);
        return UNSUPPORTED;
    }
    plat_mutex_lock(&m->lock);
    int away = stop_decoding(m);
    unconfigure(m);
    m->w = w;
    m->h = h;
    open_vpx(m);
    for (int i = 0; i < INPUTS; i++) m->input[i].data = mem_kernel_alloc(INPUT_BYTES, 0x1000);
    for (int i = 0; i < FRAMES; i++)
        if (!(m->frame[i].data = malloc((size_t)frame_bytes(m)))) rt_fatal("movie: no memory for the frames");
    m->configured = 1;
    m->format_told = m->last_error = 0;
    plat_mutex_unlock(&m->lock);
    kern_core_back(&away);
    rt_log("movie: VP9, %dx%d", w, h);
    return DONE_OK;
}

// Status RegisterClientEvents(DecoderEvents *)
static uint32_t register_events(Cpu *c, Movie *m) {
    plat_mutex_lock(&m->lock);
    m->events = arg_x(c, 1);
    plat_mutex_unlock(&m->lock);
    return DONE_OK;
}

// The picture keeps its shape on the output the player has now.
static MovieFit *fit_output(const Movie *m) {
    unsigned out[2] = {0, 0};
    if (strcmp(cfg_value("TOTK_MOVIE_ASPECT"), "stretch")) res_wanted(out);
    MovieFit *f = movie_fit_new(m->w, m->h, out[0], out[1]);
    int w, h;
    if (!f) rt_fatal("movie: no memory for the picture's shape");
    if (movie_fit_size(f, &w, &h)) rt_log("movie: %dx%d in the frame, for an output of %ux%u", w, h, out[0], out[1]);
    return f;
}
static uint32_t start(Cpu *c, Movie *m) {
    (void)c;
    plat_mutex_lock(&m->lock);
    const int ok = m->configured;
    if (ok && !m->started) m->fit = fit_output(m);   // nothing is decoded before the start
    if (ok) {
        m->started = 1;
        m->to_tell |= 1u << INPUT_READY;
        plat_cond_signal(&m->work);
    }
    plat_mutex_unlock(&m->lock);
    return ok ? DONE_OK : NOT_CONFIGURED;
}

static uint32_t stop_and(Movie *m, void (*then)(Movie *)) {
    plat_mutex_lock(&m->lock);
    int away = stop_decoding(m);
    then(m);
    plat_mutex_unlock(&m->lock);
    kern_core_back(&away);
    return DONE_OK;
}
static void end_movie(Movie *m) {
    rt_log("movie: stopped after %llu frames of %.2f ms each, at most %.2f; %llu left out", (unsigned long long)m->count.frames, ms_per_frame(m),
           (double)m->count.most_ns / 1e6, (unsigned long long)m->count.late);
    unconfigure(m);
}
static void forget_error(Movie *m) {
    unconfigure(m);
    m->last_error = 0;
}
static void go_on_elsewhere(Movie *m) {          // the next input is a frame that needs none before it
    if (!m->configured) return;
    close_vpx(m);
    open_vpx(m);
    all_empty(m);
}
static uint32_t stop(Cpu *c, Movie *m) { (void)c; return stop_and(m, end_movie); }
static uint32_t reset(Cpu *c, Movie *m) { (void)c; return stop_and(m, forget_error); }
static uint32_t flush(Cpu *c, Movie *m) { (void)c; return stop_and(m, go_on_elsewhere); }

// Status AcquireInputBufferIndex(int *number, int *more)
static uint32_t acquire_input(Cpu *c, Movie *m) {
    int32_t *number = arg_p(c, 1), *more = arg_p(c, 2);
    if (!number || !more) return NO_ARGUMENT;
    *number = -1;
    *more = 0;
    plat_mutex_lock(&m->lock);
    const int ok = m->started && m->empty.n;
    if (ok) {
        *number = leave_line(&m->empty);
        *more = m->empty.n;
        m->input[*number].state = GAMES;
    }
    plat_mutex_unlock(&m->lock);
    return ok ? DONE_OK : NO_BUFFER;
}

// Status GetInputBuffer(int number, Buffer *)
static uint32_t get_input(Cpu *c, Movie *m) {
    const int number = (int)arg_x(c, 1);
    const uint64_t buffer = arg_x(c, 2);
    if (!buffer) return NO_ARGUMENT;
    uint8_t *data = NULL;
    plat_mutex_lock(&m->lock);
    if (number >= 0 && number < INPUTS) data = m->input[number].data;
    plat_mutex_unlock(&m->lock);
    const uint64_t bytes = data ? INPUT_BYTES : 0;
    rt_call(c, sdk(SET_RANGE), 3, buffer, (uint64_t)0, bytes);
    rt_call(c, sdk(SET_DATA), 3, buffer, AT(data), bytes);
    return data ? DONE_OK : FAILED;
}

// Status SendInputBufferForDecode(int number, int offset, int size, long time, unsigned flags)
static uint32_t send_input(Cpu *c, Movie *m) {
    const int number = (int)arg_x(c, 1);
    const Input in = {FULL, (int)arg_x(c, 2), (int)arg_x(c, 3), (unsigned)arg_x(c, 5), (int64_t)arg_x(c, 4), NULL};
    if (number < 0 || number >= INPUTS || in.offset < 0 || in.size < 0 || in.size > INPUT_BYTES - in.offset) return FAILED;
    plat_mutex_lock(&m->lock);
    Input *mine = &m->input[number];
    const int ok = m->started && mine->state == GAMES;
    if (ok && m->ended) {                        // nothing comes after the end
        mine->state = EMPTY;
        join_line(&m->empty, number);
        m->to_tell |= 1u << INPUT_READY;
    } else if (ok) {
        uint8_t *data = mine->data;
        *mine = in;
        mine->data = data;
        join_line(&m->full, number);
        plat_cond_signal(&m->work);
    }
    plat_mutex_unlock(&m->lock);
    return ok ? DONE_OK : FAILED;
}

// Status AcquireOutputBufferIndex(int *number, long *time, unsigned *flags, int *more)
static uint32_t acquire_frame(Cpu *c, Movie *m) {
    int32_t *number = arg_p(c, 1), *more = arg_p(c, 4);
    int64_t *time = arg_p(c, 2);
    uint32_t *flags = arg_p(c, 3);
    if (!number || !time || !flags || !more) return NO_ARGUMENT;
    *number = -1;
    *time = 0;
    *flags = 0;
    *more = 0;
    plat_mutex_lock(&m->lock);
    const int ok = m->due.n > 0;
    if (ok) {
        *number = leave_line(&m->due);
        Frame *f = &m->frame[*number];
        f->state = GAMES;
        *time = f->time;
        *flags = f->flags;
        *more = m->due.n;
    }
    plat_mutex_unlock(&m->lock);
    return ok ? DONE_OK : NO_FRAME;
}
static Frame *games_frame(Movie *m, int number) {   // under the lock; NULL when the game does not have it
    return number >= 0 && number < FRAMES && m->frame[number].state == GAMES ? &m->frame[number] : NULL;
}

static uint32_t copy_frame(Cpu *c, Movie *m, int number, uint64_t buffer) {
    rt_call(c, sdk(SET_RANGE), 3, buffer, (uint64_t)0, (uint64_t)0);
    void *to = (void *)(uintptr_t)rt_call(c, sdk(BASE), 1, buffer);
    const uint64_t room = to ? rt_call(c, sdk(CAPACITY), 1, buffer) : 0;
    plat_mutex_lock(&m->lock);
    const Frame *f = games_frame(m, number);
    const int bytes = f ? f->bytes : 0, fits = (uint64_t)bytes <= room;
    if (bytes && fits) memcpy(to, f->data, (size_t)bytes);
    plat_mutex_unlock(&m->lock);
    if (!fits) rt_log("movie: a buffer of %llu bytes for a frame of %d", (unsigned long long)room, bytes);
    if (!f || !fits) return FAILED;
    if (bytes) rt_call(c, sdk(SET_RANGE), 3, buffer, (uint64_t)0, (uint64_t)bytes);
    return DONE_OK;
}

static void describe(Cpu *c, uint64_t data, int w, int h) {
    const struct { const char *name; int value; } number[] = {
        {"width", w}, {"height", h}, {"stride", w}, {"slice-height", h}, {"color-format", 21},   // 21: Android's name for NV12
        {"crop-width", w}, {"crop-height", h},
        {"nv12-y-stride", w}, {"nv12-uv-stride", w}, {"nv12-y-offset", 0}, {"nv12-uv-offset", w * h},
    };
    rt_call(c, sdk(SET_TEXT), 3, data, AT("mime"), AT("video/raw"));
    for (size_t i = 0; i < sizeof number / sizeof *number; i++) rt_call(c, sdk(SET_NUMBER), 3, data, AT(number[i].name), (uint64_t)number[i].value);
    rt_call(c, sdk(SET_RECT), 6, data, AT("crop"), (uint64_t)0, (uint64_t)0, (uint64_t)(w - 1), (uint64_t)(h - 1));
}
static uint32_t describe_frame(Cpu *c, Movie *m, int number, uint64_t data) {
    plat_mutex_lock(&m->lock);
    const int ok = games_frame(m, number) != NULL, w = m->w, h = m->h;
    plat_mutex_unlock(&m->lock);
    if (ok) describe(c, data, w, h);
    return ok ? DONE_OK : FAILED;
}

// Status GetOutputFormat(MediaData *)
static uint32_t get_format(Cpu *c, Movie *m) {
    const uint64_t data = arg_x(c, 1);
    if (!data) return NO_ARGUMENT;
    plat_mutex_lock(&m->lock);
    const int ok = m->configured, w = m->w, h = m->h;
    plat_mutex_unlock(&m->lock);
    if (ok) describe(c, data, w, h);
    return ok ? DONE_OK : FAILED;
}
// Status GetOutputBuffer(int number, Buffer *)
static uint32_t get_frame(Cpu *c, Movie *m) {
    const uint64_t buffer = arg_x(c, 2);
    return buffer ? copy_frame(c, m, (int)arg_x(c, 1), buffer) : NO_ARGUMENT;
}
// Status GetOutputBufferFormat(int number, MediaData *)
static uint32_t get_frame_format(Cpu *c, Movie *m) {
    const uint64_t data = arg_x(c, 2);
    return data ? describe_frame(c, m, (int)arg_x(c, 1), data) : NO_ARGUMENT;
}
// Status GetOutputBuffer(int number, Buffer *, MediaData *): either may be missing
static uint32_t get_frame_and_format(Cpu *c, Movie *m) {
    const int number = (int)arg_x(c, 1);
    const uint64_t buffer = arg_x(c, 2), data = arg_x(c, 3);
    if (!buffer && !data) return NO_ARGUMENT;
    const uint32_t r = data ? describe_frame(c, m, number, data) : DONE_OK;
    return r || !buffer ? r : copy_frame(c, m, number, buffer);
}

// Status GetOutputBufferSize(int *bytes, int *buffers)
static uint32_t get_frame_size(Cpu *c, Movie *m) {
    int32_t *bytes = arg_p(c, 1), *buffers = arg_p(c, 2);
    if (!bytes || !buffers) return NO_ARGUMENT;
    plat_mutex_lock(&m->lock);
    *bytes = m->configured ? frame_bytes(m) : 0;
    plat_mutex_unlock(&m->lock);
    *buffers = 1;
    return DONE_OK;
}

// Status ReleaseOutputBufferIndex(int number)
static uint32_t release_frame(Cpu *c, Movie *m) {
    plat_mutex_lock(&m->lock);
    Frame *f = games_frame(m, (int)arg_x(c, 1));
    if (f) f->state = EMPTY;
    plat_cond_signal(&m->work);
    plat_mutex_unlock(&m->lock);
    return f ? DONE_OK : FAILED;
}

static uint32_t get_last_error(Cpu *c, Movie *m) {
    (void)c;
    plat_mutex_lock(&m->lock);
    const int e = m->last_error;
    plat_mutex_unlock(&m->lock);
    return (uint32_t)e;
}

static void enter(Cpu *c, uint32_t (*call)(Cpu *, Movie *)) {
    Movie *m = use(arg_x(c, 0));
    if (!m) {
        leave_to_sdk(c);
        return;
    }
    const uint32_t status = call(c, m);
    tell(c, m);
    let_go(m);
    ret_x(c, status);
}

// ---- making and destroying one
// Decoder(DecoderType, DecoderOutputFormat, DecoderMode, int priority)
static void construct(Cpu *c) {
    const uint64_t object = arg_x(c, 0);
    const int type = (int)arg_x(c, 1), format = (int)arg_x(c, 2), mode = (int)arg_x(c, 3), off = switched_off("TOTK_MOVIE_HOST");
    if (type != VP9 || mode != INTO_BUFFERS || off) {
        rt_log("movie: decoder of type %d, mode %d, format %d left to the SDK%s", type, mode, format, off ? " (TOTK_MOVIE_HOST=0)" : "");
        leave_to_sdk(c);
        return;
    }
    Movie *m = calloc(1, sizeof *m);
    if (!m) rt_fatal("movie: no memory for a decoder");
    m->object = object;
    m->format = format;
    plat_mutex_init(&m->lock);
    plat_cond_init(&m->work);
    plat_cond_init(&m->rest);
    int place = -1;
    plat_mutex_lock(&all.lock);
    for (int i = 0; i < MOVIES; i++) {
        if (all.movie[i] && all.movie[i]->object == object) rt_fatal("movie: the decoder at %#llx is there already", (unsigned long long)object);
        if (!all.movie[i] && place < 0) place = i;
    }
    if (place < 0) rt_fatal("movie: more than %d decoders", MOVIES);
    m->thread = plat_thread_new(movie_thread, m, "movie");
    if (!m->thread) rt_fatal("movie: no thread for a decoder");
    all.movie[place] = m;
    atomic_fetch_add(&all.n, 1);
    plat_mutex_unlock(&all.lock);
    ST64(object, sdk(DECODER_TABLE) + 0x10);     // the class's functions; the game calls through it
    ST64(object + 8, AT(m));                     // where the SDK has its own data, so not 0
    rt_log("movie: decoder %#llx, libvpx %s", (unsigned long long)object, vpx_codec_version_str());
}

// 0 when the decoder is not one of ours.
static int destroy(uint64_t object) {
    Movie *m = NULL;
    plat_mutex_lock(&all.lock);
    for (int i = 0; i < MOVIES; i++)
        if (all.movie[i] && all.movie[i]->object == object) {
            m = all.movie[i];
            all.movie[i] = NULL;
            atomic_fetch_sub(&all.n, 1);
        }
    plat_mutex_unlock(&all.lock);
    if (!m) return 0;
    plat_mutex_lock(&m->lock);
    m->end = 1;
    plat_cond_broadcast(&m->work);
    plat_mutex_unlock(&m->lock);
    int away = kern_core_away();
    plat_mutex_lock(&all.lock);
    while (m->users) plat_cond_wait(&all.left, &all.lock);
    plat_mutex_unlock(&all.lock);
    plat_thread_join(m->thread);
    kern_core_back(&away);
    rt_log("movie: decoder %#llx gone after %llu frames, %llu left out", (unsigned long long)object, (unsigned long long)m->count.frames, (unsigned long long)m->count.late);
    unconfigure(m);
    free(m);
    ST64(object, sdk(DECODER_TABLE) + 0x10);
    ST64(object + 8, 0);                         // nothing left for the SDK's destructor
    return 1;
}
static void destruct(Cpu *c) {
    if (!destroy(arg_x(c, 0))) leave_to_sdk(c);
}
static void destruct_and_delete(Cpu *c) {        // the SDK's own frees the object
    destroy(arg_x(c, 0));
    leave_to_sdk(c);
}

HOST_OVERRIDE("_ZN5movie7DecoderC1ENS_11DecoderTypeENS_19DecoderOutputFormatENS_11DecoderModeEi", construct);
HOST_OVERRIDE("_ZN5movie7DecoderD2Ev", destruct);
HOST_OVERRIDE("_ZN5movie7DecoderD1Ev", destruct);   // 1.4.3 has it under this name too
HOST_OVERRIDE("_ZN5movie7DecoderD0Ev", destruct_and_delete);
#define CALL(symbol, function) \
    static void enter_##function(Cpu *c) { enter(c, function); } \
    HOST_OVERRIDE("_ZN5movie7Decoder" symbol, enter_##function)
CALL("9ConfigureEPNS_9MediaDataE", configure);
CALL("20RegisterClientEventsEPNS_13DecoderEventsE", register_events);
CALL("5StartEv", start);
CALL("4StopEv", stop);
CALL("5ResetEv", reset);
CALL("5FlushEv", flush);
CALL("23AcquireInputBufferIndexEPiS1_", acquire_input);
CALL("14GetInputBufferEiPNS_6BufferE", get_input);
CALL("24SendInputBufferForDecodeEiiilj", send_input);
CALL("24AcquireOutputBufferIndexEPiPlPjS1_", acquire_frame);
CALL("15GetOutputBufferEiPNS_6BufferE", get_frame);
CALL("15GetOutputBufferEiPNS_6BufferEPNS_9MediaDataE", get_frame_and_format);
CALL("21GetOutputBufferFormatEiPNS_9MediaDataE", get_frame_format);
CALL("15GetOutputFormatEPNS_9MediaDataE", get_format);
CALL("19GetOutputBufferSizeEPiS1_", get_frame_size);
CALL("24ReleaseOutputBufferIndexEi", release_frame);
CALL("12GetLastErrorEv", get_last_error);
