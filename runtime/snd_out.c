// Sound output: the renderer's frames through SDL3 to a playback device.
//
// The render thread writes frames into a ring, SDL's audio thread takes them out, and neither ever waits for the other.
// The device sets the pace, as the console's does: a frame is rendered when the ring holds less than `goal` samples, so
// the delay from the game to the speakers stays the same and the two clocks cannot drift apart. When the device stops
// asking (unplugged, asleep) the renderer goes on by its own timer, and the reader skips what has piled up meanwhile.
//
// A worker thread moves the output to another device while the game plays. It is the only one that touches the SDL
// stream once it runs.
#include "snd_out.h"

#include <SDL3/SDL.h>
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "platform/platform.h"
#include "problem_report.h"
#include "snd.h"
#include "snd_volume.h"

enum {
    CHANNELS_MAX = 6,
    RING = 16384,                         // samples per channel, 340 ms; a power of two
    SPARE_MS = 40,                        // queued beyond the goal and one request before the reader skips
    STALL_MS = 50,                        // the device has asked for nothing this long, or for 4 of its periods
    STEP_MS = 5,                          // the prefill counts in steps of this
};
// Samples queued before the output starts, and again after it ran dry. PipeWire asks for 1024 samples at a time, and in
// busy scenes 20 ms ran dry thousands of times within minutes there; 60 ms ended that.
#ifdef __linux__
#define PREFILL_MS 60
#else
#define PREFILL_MS 20
#endif
#define FADE_SAMPLES 960.0f               // to silence and back when the window loses the focus: 20 ms

struct SndOut {
    int rate, frame, channels, prefill;   // prefill: samples
    _Atomic uint64_t written, taken;      // samples per channel since the start: the ring holds [taken, written)
    _Atomic uint64_t drop_to;             // the reader skips to here: set when the renderer stops
    _Atomic int on;
    int filled;                           // reader: the prefill is reached
    _Atomic uint64_t asked_ns;            // the device's last request, 0 before its first
    _Atomic int goal;                     // samples queued at which rendering waits
    _Atomic uint64_t stall_ns;

    int has_device;                       // set once in snd_out_open
    int period;                           // samples the device asks for at a time
    SDL_AudioStream *stream;
    SDL_AudioDeviceID device, refused;    // refused: did not open; not tried again until the setting leads elsewhere
    PlatThread *worker;                   // NULL until a device is chosen by name
    PlatEvent wake;
    _Atomic int quit;
    unsigned seen_settings;

    float fade;                           // 1 while the window is in front
    struct {                              // for the log and problem reports
        _Atomic uint64_t dry, missing, skipped, asked, sounding;
        uint64_t lost, frames;            // frames rendered into a full ring; all frames
        double sum, peak;
        uint64_t samples;
        int heard;
    } meter;
    float mix[CHANNELS_MAX][SND_FRAME_MAX], out[CHANNELS_MAX * SND_FRAME_MAX];
    float ring[RING * CHANNELS_MAX];
};

// ---- the game's device volume
static _Atomic float game_volume = 1.0f;
float snd_out_game_volume(void) { return atomic_load(&game_volume); }
void snd_out_set_game_volume(float v) { atomic_store(&game_volume, isfinite(v) ? v : 0.0f); }

// ---- the reader, on SDL's audio thread
static void copy_out(const SndOut *o, uint64_t from, float *to, uint32_t n) {
    const uint32_t at = (uint32_t)(from % RING), first = n < RING - at ? n : RING - at;
    const size_t one = (size_t)o->channels * sizeof(float);
    memcpy(to, o->ring + (size_t)at * (size_t)o->channels, first * one);
    memcpy(to + (size_t)first * (size_t)o->channels, o->ring, (n - first) * one);
}

static uint32_t count_sounding(const float *samples, uint32_t n, int channels) {
    uint32_t sounding = 0;
    for (uint32_t i = 0; i < n; i++) {
        int any = 0;
        for (int c = 0; c < channels; c++) any |= samples[i * (uint32_t)channels + (uint32_t)c] != 0;
        sounding += (uint32_t)any;
    }
    return sounding;
}

// The device's next n samples; returns how many of them came out of the ring, always the first ones.
static uint32_t take_queued(SndOut *o, float *to, uint32_t n) {
    uint64_t from = atomic_load_explicit(&o->taken, memory_order_relaxed);
    const uint64_t written = atomic_load_explicit(&o->written, memory_order_acquire);
    const uint64_t drop = atomic_load_explicit(&o->drop_to, memory_order_acquire);
    const int on = atomic_load_explicit(&o->on, memory_order_acquire);
    if (!on || drop > from) {
        from = on && drop < written ? drop : written;
        o->filled = 0;
    }
    uint64_t have = written - from;
    const uint64_t start = (uint64_t)o->prefill > n ? (uint64_t)o->prefill : n;
    if (have >= start) o->filled = 1;
    uint32_t got = 0;
    if (on && o->filled) {
        const uint64_t goal = (uint64_t)atomic_load_explicit(&o->goal, memory_order_relaxed);
        const uint64_t keep = (start > goal ? start : goal) + n;
        if (have > keep + (uint64_t)o->rate * SPARE_MS / 1000) {
            atomic_fetch_add_explicit(&o->meter.skipped, have - keep, memory_order_relaxed);
            from = written - keep;
            have = keep;
        }
        got = have < n ? (uint32_t)have : n;
        copy_out(o, from, to, got);
        if (got < n) {
            o->filled = 0;
            atomic_fetch_add_explicit(&o->meter.dry, 1, memory_order_relaxed);
            atomic_fetch_add_explicit(&o->meter.missing, n - got, memory_order_relaxed);
        }
    }
    atomic_store_explicit(&o->taken, from + got, memory_order_release);
    return got;
}

static void SDLCALL device_asks(void *user, SDL_AudioStream *stream, int bytes, int total) {
    (void)total;
    SndOut *o = user;
    atomic_store_explicit(&o->asked_ns, kern_now_ns(), memory_order_release);
    float block[1024 * CHANNELS_MAX];
    const int one = o->channels * (int)sizeof(float);
    for (uint32_t left = (uint32_t)(bytes / one), n; left; left -= n) {
        n = left < 1024 ? left : 1024;
        const uint32_t got = take_queued(o, block, n);
        memset(block + (size_t)got * (size_t)o->channels, 0, (size_t)(n - got) * (size_t)one);
        atomic_fetch_add_explicit(&o->meter.asked, n, memory_order_relaxed);
        atomic_fetch_add_explicit(&o->meter.sounding, count_sounding(block, got, o->channels), memory_order_relaxed);
        if (!SDL_PutAudioStreamData(stream, block, (int)n * one)) return;
    }
}

// ---- settings
static int output_off(void) {
    const char *mode = cfg_get("TOTK_AUDIO");
    return (mode && !strcmp(mode, "none")) || cfg_get("TOTK_AUDIO_OFF") != NULL;
}

// TOTK_AUDIO_PREFILL_MS, 0 to 500, in whole steps upwards.
static int prefill_samples(int rate) {
    const char *text = cfg_get("TOTK_AUDIO_PREFILL_MS");
    double ms = PREFILL_MS;
    if (text && *text) {
        char *end;
        const double v = strtod(text, &end);
        if (end != text && !*end && v >= 0 && v <= 500) ms = v;
        else rt_log("audio: TOTK_AUDIO_PREFILL_MS=%s is not 0..500 ms: using %d", text, PREFILL_MS);
    }
    return (int)ceil(ms / STEP_MS) * STEP_MS * rate / 1000;
}

// TOTK_AUDIO_DEVICE holds a name because SDL numbers the devices anew in every run. NULL: the system default, which SDL
// itself follows when the player changes it in Windows.
static const char *device_wanted(void) {
    const char *name = cfg_get("TOTK_AUDIO_DEVICE");
    return name && *name && strcmp(name, "default") ? name : NULL;
}

static const char *or_unknown(const char *name) { return name ? name : "?"; }

static SDL_AudioDeviceID find_device(const char *name) {   // 0: not connected
    if (!name) return SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    SDL_AudioDeviceID found = 0, *all = SDL_GetAudioPlaybackDevices(NULL);
    for (int i = 0; all && all[i] && !found; i++)
        if (!strcmp(or_unknown(SDL_GetAudioDeviceName(all[i])), name)) found = all[i];
    SDL_free(all);
    return found;
}

int audio_output_devices(char (*names)[AUDIO_DEVICE_NAME_MAX], int max) {
    if (!SDL_WasInit(SDL_INIT_AUDIO)) return 0;
    SDL_AudioDeviceID *all = SDL_GetAudioPlaybackDevices(NULL);
    int n = 0;
    for (int i = 0; all && all[i] && n < max; i++) {
        const char *name = SDL_GetAudioDeviceName(all[i]);
        const size_t length = name ? strlen(name) : 0;
        if (length && length < AUDIO_DEVICE_NAME_MAX) memcpy(names[n++], name, length + 1);   // a cut name would not be found again
    }
    SDL_free(all);
    return n;
}

// TOTK_AUDIO_CHANNELS: stereo, 5.1, or auto: 5.1 when the playback device has six speakers or more. The game asks for
// the number once and picks its sink by it, so it cannot change later.
static int choose_channels(void) {
    const char *want = cfg_value("TOTK_AUDIO_CHANNELS");
    if (output_off() || !strcmp(want, "stereo")) return 2;
    if (!strcmp(want, "5.1")) return 6;
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) return 2;
    SDL_AudioDeviceID id = find_device(device_wanted());
    if (!id) id = SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    SDL_AudioSpec spec = {0};
    const int n = SDL_GetAudioDeviceFormat(id, &spec, NULL) && spec.channels >= 6 ? 6 : 2;
    rt_log("audio: TOTK_AUDIO_CHANNELS=auto: device '%s' has %d channels, output %s", or_unknown(SDL_GetAudioDeviceName(id)),
           spec.channels, n == 6 ? "5.1" : "stereo");
    return n;
}

int snd_out_channels(void) {
    static PlatMutex lock = PLAT_MUTEX_INIT;
    static int chosen;
    plat_mutex_lock(&lock);
    if (!chosen) chosen = choose_channels();
    const int n = chosen;
    plat_mutex_unlock(&lock);
    return n;
}

// ---- the device
typedef struct { int period, goal; uint64_t stall_ns; } Timing;

static Timing timing_of(const SndOut *o, SDL_AudioStream *stream, int *speakers) {
    SDL_AudioSpec spec = {0};
    Timing t = {0};
    if (!SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(stream), &spec, &t.period) || t.period <= 0) t.period = o->frame;
    *speakers = spec.channels;
    t.goal = o->prefill > 2 * t.period ? o->prefill : 2 * t.period;
    if (t.goal > RING / 2) t.goal = RING / 2;
    const uint64_t periods = 4ull * (uint64_t)t.period * 1000000000ull / (uint64_t)o->rate;
    t.stall_ns = periods > STALL_MS * 1000000ull ? periods : STALL_MS * 1000000ull;
    return t;
}

static void set_timing(SndOut *o, Timing t) {
    o->period = t.period;
    atomic_store_explicit(&o->goal, t.goal, memory_order_relaxed);
    atomic_store_explicit(&o->stall_ns, t.stall_ns, memory_order_relaxed);
}

// Plays on device `id` from now on. The ring has one reader, so the old device is silent before the new one starts, and
// it stays open until that has worked: any failure leaves the output as it was. Returns 1 when `id` plays.
static int play_on(SndOut *o, SDL_AudioDeviceID id) {
    const SDL_AudioSpec spec = {SDL_AUDIO_F32, o->channels, o->rate};
    const char *failed = "opening";
    SDL_AudioStream *old = o->stream, *new = SDL_OpenAudioDeviceStream(id, &spec, device_asks, o);   // paused
    if (new && old && !SDL_PauseAudioStreamDevice(old)) {   // returns when no request is being answered any more
        failed = "leaving the previous device for";
        SDL_DestroyAudioStream(new);
        new = NULL;
    }
    if (!new) {
        rt_log("audio: %s device '%s' failed (%s): %s", failed, or_unknown(SDL_GetAudioDeviceName(id)), SDL_GetError(),
               old ? "the output stays where it was" : "mixing without sound");
        o->refused = id;
        return 0;
    }
    const Timing before = {o->period, atomic_load(&o->goal), atomic_load(&o->stall_ns)};
    const uint64_t asked = atomic_load(&o->asked_ns);
    const int filled = o->filled;
    int speakers;
    o->filled = 0;                        // no reader runs here
    atomic_store(&o->asked_ns, 0);        // the renderer keeps its own time until the new device asks
    set_timing(o, timing_of(o, new, &speakers));
    o->stream = new;
    if (!SDL_ResumeAudioStreamDevice(new)) {
        rt_log("audio: starting device '%s' failed (%s): %s", or_unknown(SDL_GetAudioDeviceName(id)), SDL_GetError(),
               old ? "restoring the previous output" : "mixing without sound");
        SDL_DestroyAudioStream(new);
        o->stream = old;
        o->refused = id;
        o->filled = filled;
        set_timing(o, before);
        atomic_store(&o->asked_ns, asked);
        if (old && !SDL_ResumeAudioStreamDevice(old)) rt_log("audio: restoring the previous output failed (%s): mixing without sound", SDL_GetError());
        return 0;
    }
    if (old) SDL_DestroyAudioStream(old);
    o->device = id;
    o->refused = 0;
    rt_log("audio: SDL device '%s' %s, %d Hz %s float (device %d channels), prefill %d ms, device period %d frames; the "
           "device paces rendering at %.1f ms queued", or_unknown(SDL_GetAudioDeviceName(SDL_GetAudioStreamDevice(new))),
           old ? "switched to" : "opened", o->rate, o->channels == 6 ? "5.1" : "stereo", speakers, o->prefill * 1000 / o->rate,
           o->period, atomic_load(&o->goal) * 1000.0 / o->rate);
    return 1;
}

// The device the settings lead to now: the chosen one, or the system default while that is not connected.
static SDL_AudioDeviceID device_now(const SndOut *o) {
    const char *name = device_wanted();
    SDL_AudioDeviceID id = find_device(name);
    if (id) return id;
    if (o->device != SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK) rt_log("audio: TOTK_AUDIO_DEVICE '%s' is not connected: the system default plays", name);
    return SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
}

// Looks once a second, so a chosen device that is plugged in again gets the sound back. SDL's own device events do not
// arrive on Windows, where nothing pumps its event queue; its list of devices is current all the same.
static void follow_devices(void *user) {
    SndOut *o = user;
    while (!atomic_load(&o->quit)) {
        const SDL_AudioDeviceID id = device_now(o);
        if (id == o->device) o->refused = 0;
        else if (id != o->refused) play_on(o, id);
        plat_event_wait_ns(&o->wake, 1000000000ull);
    }
}

// The worker starts with the first named device: until then the system default plays, and SDL follows that by itself.
static void follow_settings(SndOut *o) {
    const unsigned now = cfg_version();
    if (now == o->seen_settings) return;
    o->seen_settings = now;
    if (o->worker) {
        plat_event_set(&o->wake);
        return;
    }
    if (!device_wanted()) return;
    plat_event_init(&o->wake, 0, 0);
    o->worker = plat_thread_new(follow_devices, o, "audio-out");
    if (!o->worker) rt_log("audio: no output worker thread: the device stays as it is until the next start");
}

SndOut *snd_out_open(int rate, int frame) {
    SndOut *o = calloc(1, sizeof *o);
    if (!o) rt_fatal("sound output: out of memory");
    o->rate = rate;
    o->frame = frame;
    o->fade = 1;
    o->channels = snd_out_channels();
    o->prefill = prefill_samples(rate);
    if (output_off()) rt_log("audio: TOTK_AUDIO=none: mixing without a device");
    else if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) rt_log("audio: SDL audio init failed (%s): mixing without sound", SDL_GetError());
    else if (play_on(o, device_now(o))) {
        o->has_device = 1;
        o->seen_settings = cfg_version() - 1;   // a device chosen before the start is followed as well
        follow_settings(o);
    }
    return o;
}

void snd_out_close(SndOut *o) {
    if (!o) return;
    if (o->worker) {
        atomic_store(&o->quit, 1);
        plat_event_set(&o->wake);
        plat_thread_join(o->worker);
    }
    if (o->stream) {
        SDL_DestroyAudioStream(o->stream);   // returns when no request is being answered any more
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
    }
    free(o);
}

void snd_out_run(SndOut *o, int on) {
    if (!on) atomic_store_explicit(&o->drop_to, atomic_load(&o->written), memory_order_release);
    atomic_store_explicit(&o->on, on, memory_order_release);
}

int64_t snd_out_pace(SndOut *o, uint64_t now) {
    if (!o->has_device) return -1;
    follow_settings(o);
    const uint64_t asked = atomic_load_explicit(&o->asked_ns, memory_order_acquire);
    if (!atomic_load_explicit(&o->on, memory_order_acquire) || !asked) return -1;
    if (now > asked && now - asked > atomic_load_explicit(&o->stall_ns, memory_order_relaxed)) return -1;
    const int64_t queued = (int64_t)(atomic_load(&o->written) - atomic_load_explicit(&o->taken, memory_order_acquire));
    const int64_t over = queued - atomic_load_explicit(&o->goal, memory_order_relaxed);
    if (over < 0) return 0;
    const int64_t ns = (over + 1) * 1000000000ll / o->rate;   // until the device has taken it below the goal
    return ns > 500000 ? ns : 500000;
}

// ---- the writer, on the render thread
static void queue_frame(SndOut *o) {
    const uint64_t to = atomic_load_explicit(&o->written, memory_order_relaxed);
    if (!o->has_device) {                 // nobody reads: only the counters go on
        atomic_store(&o->written, to + (uint64_t)o->frame);
        atomic_store(&o->taken, to + (uint64_t)o->frame);
        return;
    }
    if (to + (uint64_t)o->frame - atomic_load_explicit(&o->taken, memory_order_acquire) > RING) {
        o->meter.lost++;
        return;
    }
    const uint32_t at = (uint32_t)(to % RING), n = (uint32_t)o->frame, first = n < RING - at ? n : RING - at;
    const size_t one = (size_t)o->channels * sizeof(float);
    memcpy(o->ring + (size_t)at * (size_t)o->channels, o->out, first * one);
    memcpy(o->ring, o->out + (size_t)first * (size_t)o->channels, (n - first) * one);
    atomic_store_explicit(&o->written, to + n, memory_order_release);
}

static void add_row(float *restrict to, const float *restrict from, float gain, int n) {
    if (!from) return;
    for (int i = 0; i < n; i++) to[i] += from[i] * gain;
}

// The game's channels onto the output's. Six become two without the bass channel, as on the console; two stay two on a 5.1 output.
static void seat_channels(SndOut *o, const SndFeed *f, float gain) {
    const int n = o->frame;
    memset(o->mix, 0, sizeof o->mix[0] * (size_t)o->channels);
    if (f->channels == 6 && o->channels == 6) {
        for (int c = 0; c < 6; c++) add_row(o->mix[c], f->samples[c], gain, n);
    } else if (f->channels == 6) {
        for (int side = 0; side < 2; side++) {
            add_row(o->mix[side], f->samples[side], f->front * gain, n);
            add_row(o->mix[side], f->samples[2], f->centre * gain, n);
            add_row(o->mix[side], f->samples[4 + side], f->back * gain, n);
        }
    } else
        for (int side = 0; side < 2; side++) add_row(o->mix[side], f->samples[f->channels >= 2 ? side : 0], gain, n);
}

static void interleave(SndOut *o) {
    const float goal = snd_volume_wants_silence() ? 0.0f : 1.0f, step = 1.0f / FADE_SAMPLES;
    for (int i = 0; i < o->frame; i++) {
        if (o->fade < goal) o->fade = o->fade + step < goal ? o->fade + step : goal;
        else if (o->fade > goal) o->fade = o->fade - step > goal ? o->fade - step : goal;
        for (int c = 0; c < o->channels; c++) {
            const float v = o->mix[c][i] * o->fade;
            o->out[i * o->channels + c] = v > 1 ? 1 : v < -1 ? -1 : v == v ? v : 0;
        }
    }
}

// TOTK_AUDIO_DUMP=<file>: the front pair before the fade and the clipping, as raw 32-bit float stereo, and a line every
// 5 s that says how many frames came in a rush. The render thread writes the file, so this is for tests only.
static void dump(const SndOut *o) {
    static FILE *f;
    static int looked;
    static uint64_t last, since, frames, rushed;
    if (!looked) {
        looked = 1;
        const char *path = cfg_get("TOTK_AUDIO_DUMP");
        if (path && *path) f = fopen(path, "wb");
    }
    if (!f) return;
    float pair[2 * SND_FRAME_MAX];
    for (int i = 0; i < o->frame; i++) pair[2 * i] = o->mix[0][i], pair[2 * i + 1] = o->mix[1][i];
    fwrite(pair, 2 * sizeof(float), (size_t)o->frame, f);
    const uint64_t now = kern_now_ns();
    frames++;
    rushed += last && now - last < 1000000;
    last = now;
    if (!since) since = now;
    if (now - since < 5000000000ull) return;
    rt_log("audio: dump: %llu frames in %.1f s, %llu rendered under 1 ms after the previous", (unsigned long long)frames,
           (double)(now - since) / 1e9, (unsigned long long)rushed);
    fflush(f);
    frames = rushed = 0;
    since = now;
}

// A line every 5 s of sound while sound is traced or problems are recorded, and one for the first sound at all.
static void measure(SndOut *o) {
    if (!(rt_trace & RT_TRACE_AUDIO) && !problem_rec_active()) return;
    const int n = o->frame * o->channels;
    double peak = 0;
    for (int i = 0; i < n; i++) {
        const double v = fabs((double)o->out[i]);
        o->meter.sum += v * v;
        if (v > peak) peak = v;
    }
    o->meter.samples += (uint64_t)n;
    if (peak > o->meter.peak) o->meter.peak = peak;
    if (peak > 0 && !o->meter.heard++) rt_log("audio: first nonzero output after %llu frames", (unsigned long long)o->meter.frames);
    const uint64_t each = o->meter.samples / (uint64_t)o->channels;
    if (each < (uint64_t)o->rate * 5) return;
    const uint64_t written = atomic_load(&o->written);
    rt_log("audio: level rms %.4f peak %.4f over %.1f s; written %llu frames, underruns %llu, overruns %llu, missing frames "
           "%llu, callback frames %llu (nonzero %llu), queued %.1f ms, skipped %llu frames",
           sqrt(o->meter.sum / (double)o->meter.samples), o->meter.peak, (double)each / o->rate, (unsigned long long)written,
           (unsigned long long)atomic_load(&o->meter.dry), (unsigned long long)o->meter.lost,
           (unsigned long long)atomic_load(&o->meter.missing), (unsigned long long)atomic_load(&o->meter.asked),
           (unsigned long long)atomic_load(&o->meter.sounding), (double)(written - atomic_load(&o->taken)) * 1000.0 / o->rate,
           (unsigned long long)atomic_load(&o->meter.skipped));
    o->meter.sum = o->meter.peak = 0;
    o->meter.samples = 0;
}

void snd_out_play(SndOut *o, const SndFeed *feed) {
    seat_channels(o, feed, feed->gain * snd_volume_player() * snd_out_game_volume());
    if (feed->channels) dump(o);
    interleave(o);
    measure(o);
    if (problem_rec_active()) problem_report_audio(o->out, o->frame, o->channels, o->rate, kern_now_ns());
    queue_frame(o);
    o->meter.frames++;
}
