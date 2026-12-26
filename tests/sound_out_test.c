// The sound output with this file in SDL's place: devices that fail at each step, a reader that asks for uneven blocks,
// a game that renders too much or too little.
#include "services_check.h"
#include MODULE

// ---- the settings and the rest of the port
static const char *mode, *wanted, *prefill = "20", *channels = "stereo";
static unsigned settings = 1;
static uint64_t clock_ns = 1;
static int silent;
static float player = 1;
const char *cfg_get(const char *k) { return !strcmp(k, "TOTK_AUDIO") ? mode : !strcmp(k, "TOTK_AUDIO_DEVICE") ? wanted : !strcmp(k, "TOTK_AUDIO_PREFILL_MS") ? prefill : NULL; }
const char *cfg_value(const char *k) { (void)k; return channels; }
unsigned cfg_version(void) { return settings; }
uint64_t kern_now_ns(void) { return clock_ns; }
int problem_rec_active(void) { return 0; }
void problem_report_audio(const float *o, int f, int c, int r, uint64_t t) { (void)o, (void)f, (void)c, (void)r, (void)t; }
float snd_volume_player(void) { return player; }
int snd_volume_wants_silence(void) { return silent; }
void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }
void plat_event_init(PlatEvent *e, int manual, int set) { (void)e, (void)manual, (void)set; }
static int woken, threads;
void plat_event_set(PlatEvent *e) { (void)e; woken++; }
static void (*in_wait)(void);
int plat_event_wait_ns(PlatEvent *e, uint64_t ns) { (void)e, (void)ns; in_wait(); return 0; }
PlatThread *plat_thread_new(PlatThreadFn fn, void *arg, const char *name) { (void)fn, (void)arg, (void)name; threads++; return (PlatThread *)&threads; }
void plat_thread_join(PlatThread *t) { (void)t; threads--; }

// ---- SDL
struct SDL_AudioStream { SDL_AudioDeviceID id; int alive, playing, channels; SDL_AudioStreamCallback ask; void *user; };
static SDL_AudioStream streams[64];
static int opened, playing, playing_most, inits;
static int fail_open, fail_pause, fail_resume;   // the device id that fails at it
static int absent;                        // the device id that is unplugged
static float heard[2 * 48000 * 6];
static int heard_floats;
bool SDL_InitSubSystem(uint32_t w) { (void)w; inits++; return true; }
void SDL_QuitSubSystem(uint32_t w) { (void)w; inits--; }
uint32_t SDL_WasInit(uint32_t w) { return inits ? w : 0; }
const char *SDL_GetError(void) { return "planted"; }
void SDL_free(void *p) { free(p); }
SDL_AudioDeviceID *SDL_GetAudioPlaybackDevices(int *count) {
    SDL_AudioDeviceID *all = calloc(4, sizeof *all);
    int n = 0;
    for (int id = 1; id <= 3; id++) if (id != absent) all[n++] = (SDL_AudioDeviceID)id;
    if (count) *count = n;
    return all;
}
const char *SDL_GetAudioDeviceName(SDL_AudioDeviceID id) { static const char *names[] = {"?", "one", "two", "three"}; return id <= 3 ? names[id] : "the default"; }
bool SDL_GetAudioDeviceFormat(SDL_AudioDeviceID id, SDL_AudioSpec *spec, int *frames) {
    *spec = (SDL_AudioSpec){SDL_AUDIO_F32, id == 3 ? 8 : 2, 48000};
    if (frames) *frames = id == 2 ? 1024 : 480;
    return true;
}
SDL_AudioStream *SDL_OpenAudioDeviceStream(SDL_AudioDeviceID id, const SDL_AudioSpec *spec, SDL_AudioStreamCallback callback, void *user) {
    if ((int)id == fail_open) return NULL;
    streams[opened] = (SDL_AudioStream){id, 1, 0, spec->channels, callback, user};
    return &streams[opened++];
}
SDL_AudioDeviceID SDL_GetAudioStreamDevice(SDL_AudioStream *s) { return s->id; }
bool SDL_PauseAudioStreamDevice(SDL_AudioStream *s) {
    CHECK(s->alive, "a closed stream is paused");
    if ((int)s->id == fail_pause) return false;
    playing -= s->playing, s->playing = 0;
    return true;
}
bool SDL_ResumeAudioStreamDevice(SDL_AudioStream *s) {
    CHECK(s->alive, "a closed stream is started");
    if ((int)s->id == fail_resume) return false;
    playing += !s->playing, s->playing = 1;
    if (playing > playing_most) playing_most = playing;
    return true;
}
void SDL_DestroyAudioStream(SDL_AudioStream *s) {
    CHECK(s->alive, "a stream is closed twice");
    playing -= s->playing;
    s->alive = s->playing = 0;
}
bool SDL_PutAudioStreamData(SDL_AudioStream *s, const void *data, int bytes) {
    (void)s;
    memcpy(heard + heard_floats, data, (size_t)bytes);
    heard_floats += bytes / 4;
    return true;
}
static void ask(SndOut *o, int n) {       // the device wants n samples
    heard_floats = 0;
    o->stream->ask(o->stream->user, o->stream, n * o->channels * 4, 0);
}

// ---- the tests
static float rows[6][240];
static float next_sample;                 // the game's sound counts up in steps of 1/65536, so every sample tells its number
static void play(SndOut *o, int frames) {
    SndFeed f = {.channels = 2, .samples = {rows[0], rows[1]}, .gain = 1, .front = 1};
    for (; frames; frames--) {
        for (int i = 0; i < 240; i++, next_sample += 1.0f / 65536) rows[0][i] = next_sample, rows[1][i] = -next_sample;
        snd_out_play(o, &f);
    }
}

static void test_ring(void) {
    SndOut *o = snd_out_open(48000, 240);
    CHECK(o->has_device && playing == 1, "no device");
    SAME(o->prefill, 960);
    SAME(o->goal, 960);
    SAME(snd_out_pace(o, clock_ns), -1);  // off
    snd_out_run(o, 1);
    SAME(snd_out_pace(o, clock_ns), -1);  // on, but the device has not asked yet
    next_sample = 1.0f / 65536;
    play(o, 3);
    ask(o, 480);
    for (int i = 0; i < 960; i++) CHECK(heard[i] == 0, "sound before the prefill");
    SAME(o->written - o->taken, 720);
    SAME(snd_out_pace(o, clock_ns), 0);
    play(o, 1);
    SAME(snd_out_pace(o, clock_ns), 500000);   // at the goal: at least half a millisecond
    play(o, 1);
    SAME(snd_out_pace(o, clock_ns), 241 * 1000000000ll / 48000);
    SAME(snd_out_pace(o, clock_ns + 51000000), -1);   // no request for 51 ms
    float want = 1.0f / 65536;
    for (int turn = 0; turn < 500; turn++) {   // uneven requests, over the ring's end many times; nothing lost or doubled
        const int n = 1 + (int)(random_bits() % 1500);
        while (o->written - o->taken < 1600) play(o, 1);
        if (next_sample > 0.8f) {
            while (o->written - o->taken >= 1) {
                const int left = (int)(o->written - o->taken);
                ask(o, left < 700 ? left : 700);
                for (int i = 0; i < heard_floats; i += 2) if (heard[i] != 0) want += 1.0f / 65536;
            }
            next_sample = want = 1.0f / 65536;
            while (o->written - o->taken < 1600) play(o, 1);
        }
        ask(o, n);
        SAME(heard_floats, 2 * n);
        for (int i = 0; i < n; i++, want += 1.0f / 65536) CHECK(heard[2 * i] == want && heard[2 * i + 1] == -want, "turn %d, sample %d: %g, wanted %g", turn, i, heard[2 * i], want);
    }
    SAME(o->meter.dry, 0);
    // Dry: what is there plays, then silence until the prefill is reached again.
    while (o->written - o->taken > 900) ask(o, 100);
    const int left = (int)(o->written - o->taken);
    ask(o, 1000);
    CHECK(heard[2 * (left - 1)] != 0 && heard[2 * left] == 0, "%d left", left);
    SAME(o->meter.dry, 1);
    SAME(o->meter.missing, 1000 - left);
    play(o, 3);
    ask(o, 100);
    SAME(heard[0] != 0, 0);
    play(o, 1);
    ask(o, 100);
    SAME(heard[0] != 0, 1);
    // Too much: the reader skips to the goal and one request; a full ring loses new frames, not old ones.
    play(o, 100);
    CHECK(o->written - o->taken <= RING && o->meter.lost > 0, "%d queued", (int)(o->written - o->taken));
    ask(o, 480);
    SAME(o->written - o->taken, 960);
    // Off: silence at once, and what was queued never comes.
    snd_out_run(o, 0);
    ask(o, 480);
    SAME(heard[0] != 0, 0);
    snd_out_run(o, 1);
    next_sample = 0.5f;
    play(o, 5);
    ask(o, 10);
    NEAR(heard[0], 0.5, 0);
    snd_out_run(o, 0), snd_out_run(o, 1);   // also when the device did not ask in between
    next_sample = 0.25f;
    play(o, 5);
    ask(o, 10);
    NEAR(heard[0], 0.25, 0);
    snd_out_close(o);
    SAME(playing, 0);
    SAME(inits, 0);
}

static void test_seats(void) {
    SndOut *o = snd_out_open(48000, 240);
    for (int c = 0; c < 6; c++) for (int i = 0; i < 240; i++) rows[c][i] = 0.01f * (float)(1 << c);
    const float *const all[6] = {rows[0], rows[1], rows[2], rows[3], rows[4], rows[5]};
    SndFeed f = {.channels = 6, .gain = 0.5f, .front = 1, .centre = 0.7f, .back = 0.6f};
    memcpy(f.samples, all, sizeof all);
    snd_out_play(o, &f);
    NEAR(o->out[0], 0.5 * (0.01 + 0.04 * 0.7 + 0.16 * 0.6), 1e-7);   // no bass
    NEAR(o->out[1], 0.5 * (0.02 + 0.04 * 0.7 + 0.32 * 0.6), 1e-7);
    f.samples[2] = NULL;
    snd_out_play(o, &f);
    NEAR(o->out[0], 0.5 * (0.01 + 0.16 * 0.6), 1e-7);
    f.channels = 1;
    snd_out_play(o, &f);
    NEAR(o->out[1], 0.005, 1e-8);         // one channel plays on both sides
    o->channels = 6;
    f.channels = 6, f.samples[2] = rows[2];
    snd_out_play(o, &f);
    for (int c = 0; c < 6; c++) NEAR(o->out[c], 0.005 * (1 << c), 1e-7);
    f.channels = 2;
    snd_out_play(o, &f);
    CHECK(o->out[1] == rows[1][0] * 0.5f && !o->out[2] && !o->out[5], "two channels on a 5.1 output");
    o->channels = 2;
    // Volumes, clipping, and a value that is no number.
    player = 2;
    snd_out_set_game_volume(0.25f);
    snd_out_play(o, &f);
    NEAR(o->out[0], 0.01 * 0.5 * 2 * 0.25, 1e-8);
    snd_out_set_game_volume(NAN);
    SAME(snd_out_game_volume() == 0, 1);
    snd_out_set_game_volume(1);
    player = 1;
    rows[0][0] = 9, rows[1][0] = -9, rows[0][1] = NAN;
    snd_out_play(o, &f);
    CHECK(o->out[0] == 1 && o->out[1] == -1 && o->out[2] == 0, "%g %g %g", o->out[0], o->out[1], o->out[2]);
    // Behind another window: 20 ms down to silence, and 20 ms back.
    for (int i = 0; i < 240; i++) rows[0][i] = 1;
    f.gain = 1, silent = 1;
    for (int k = 0; k < 4; k++) { snd_out_play(o, &f); NEAR(o->out[478], 0.75 - 0.25 * k, 1e-4); }
    silent = 0;
    for (int k = 0; k < 4; k++) { snd_out_play(o, &f); NEAR(o->out[478], 0.25 + 0.25 * k, 1e-4); }
    snd_out_close(o);
}

// Only one device ever plays, and a device that fails leaves everything as it was.
static void test_switch(void) {
    for (int fails = 0; fails < 4; fails++) {   // nothing, opening, leaving the old one, starting the new one
        wanted = "one";
        SndOut *o = snd_out_open(48000, 240);
        SAME(o->device, 1);
        SAME(threads, 1);
        snd_out_run(o, 1);
        play(o, 5);
        ask(o, 100);
        const Timing before = {o->period, o->goal, o->stall_ns};
        const uint64_t asked = o->asked_ns;
        SDL_AudioStream *old = o->stream;
        playing_most = 1;
        fail_open = fails == 1 ? 2 : 0, fail_pause = fails == 2 ? 1 : 0, fail_resume = fails == 3 ? 2 : 0;
        SAME(play_on(o, 2), fails == 0);
        SAME(playing, 1);
        SAME(playing_most, 1);
        if (fails) {
            CHECK(o->stream == old && old->alive && old->playing && o->device == 1 && o->refused == 2 && o->filled, "failure %d", fails);
            CHECK(o->period == before.period && o->goal == before.goal && o->stall_ns == before.stall_ns && o->asked_ns == asked, "failure %d", fails);
        } else {
            CHECK(!old->alive && o->device == 2 && !o->refused && !o->filled && !o->asked_ns, "the switch");
            SAME(o->period, 1024);
            SAME(o->goal, 2048);
            SAME(o->stall_ns, 4 * 1024 * 1000000000ull / 48000);
        }
        int alive = 0;
        for (int i = 0; i < opened; i++) alive += streams[i].alive;
        SAME(alive, 1);
        fail_open = fail_pause = fail_resume = 0;
        snd_out_close(o);
        SAME(threads, 0);
        SAME(playing, 0);
    }
    // Neither device starts any more: no sound, and closing still works.
    SndOut *o = snd_out_open(48000, 240);
    fail_resume = 2;
    SDL_AudioStream *old = o->stream;
    old->id = 2;                          // it fails as well
    SAME(play_on(o, 2), 0);
    CHECK(o->stream == old && !playing && log_has("restoring the previous output failed"), "restoring");
    fail_resume = 0;
    snd_out_close(o);
}

static SndOut *followed;
static int step;
static void next_step(void) {             // each time the worker goes to sleep
    SndOut *o = followed;
    switch (step++) {
    case 0: SAME(o->device, 1); wanted = "two"; break;
    case 1: SAME(o->device, 2); absent = 2; break;
    case 2: CHECK(o->device == SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK && log_has("'two' is not connected"), "an unplugged device"); break;
    case 3: CHECK(!log_has("not connected"), "said twice"); absent = 0; fail_open = 2; break;
    case 4: CHECK(o->refused == 2 && log_has("opening device 'two' failed"), "a refusal"); break;
    case 5: CHECK(!log_has("failed"), "tried again"); fail_open = 0; wanted = "three"; break;
    case 6: SAME(o->device, 3); wanted = NULL; break;
    default: SAME(o->device, SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK); atomic_store(&o->quit, 1);
    }
}
static void test_following(void) {
    wanted = NULL;
    followed = snd_out_open(48000, 240);
    SAME(threads, 0);                     // SDL follows the system default by itself
    wanted = "one", settings++;
    snd_out_run(followed, 1);
    snd_out_pace(followed, clock_ns);
    SAME(threads, 1);
    in_wait = next_step;
    follow_devices(followed);
    SAME(step, 8);
    woken = 0, settings++;
    snd_out_pace(followed, clock_ns);
    snd_out_pace(followed, clock_ns);
    SAME(woken, 1);
    char names[2][AUDIO_DEVICE_NAME_MAX];
    SAME(audio_output_devices(names, 2), 2);
    CHECK(!strcmp(names[1], "two"), "%s", names[1]);
    snd_out_close(followed);
    SAME(audio_output_devices(names, 2), 0);
}

static void test_without_device(void) {
    for (int k = 0; k < 2; k++) {
        mode = k ? NULL : "none", fail_open = k ? -1 : 0;
        SndOut *o = snd_out_open(48000, 240);
        snd_out_run(o, 1);
        play(o, 100);
        SAME(o->has_device, 0);
        SAME(o->written, 24000);
        SAME(o->taken, 24000);
        SAME(snd_out_pace(o, clock_ns), -1);
        SAME(o->meter.lost, 0);
        snd_out_close(o);
    }
    mode = NULL, fail_open = 0;
    prefill = "33";
    SAME(prefill_samples(48000), 35 * 48);
    prefill = "501";
    SAME(prefill_samples(48000), PREFILL_MS * 48);
    prefill = "x";
    SAME(prefill_samples(48000), PREFILL_MS * 48);
    channels = "auto", wanted = "three";
    SAME(choose_channels(), 6);
    wanted = "one";
    SAME(choose_channels(), 2);
    channels = "5.1";
    SAME(choose_channels(), 6);
    mode = "none";
    SAME(choose_channels(), 2);
}

int main(void) {
    test_ring();
    test_seats();
    test_switch();
    test_following();
    test_without_device();
    DONE("sound_out");
}
