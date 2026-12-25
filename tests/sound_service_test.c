// audren:u from the game's side: requests as bytes, answers as bytes, and the lines about sound that stopped.
#include "services_check.h"
#include MODULE

enum { N_VOICES = 2, N_EFFECTS = 2, N_SINKS = 1, N_MIXES = 2 };
static const SndOpen form = {48000, 240, 8, N_MIXES - 1, N_VOICES, N_SINKS, N_EFFECTS, 0, 0, 0, 1, 0, 0, 0, 0, SND_REV_WORD(11)};

// ---- the rest of the port
static uint64_t clock_ns = 1000;
static int waits, paces, closed, joined;
static int64_t pace[8];
static float game_volume = 1;
static Renderer *opened;
static IpcHandler handler;
static void (*close_it)(void *);
static float last_level;
static int runs = -1;
static IpcTransferMemory memory = {0x1000, 0x20000, 0};
uint64_t kern_now_ns(void) { return clock_ns; }
void *ipc_guest(uint64_t address, uint64_t size) { (void)size; return (void *)(uintptr_t)address; }
const void *ipc_arg(const IpcRequest *rq, uint32_t at, uint32_t n) { CHECK(at + n <= rq->data_size, "arguments"); return rq->data + at; }
void ipc_out(IpcResponse *rs, const void *p, uint32_t n) { memcpy(rs->data + rs->data_size, p, n); rs->data_size += n; }
void ipc_unimplemented(const IpcSession *s, const IpcRequest *rq) { (void)s; rt_fatal("command %u", rq->cmd); }
void ipc_backtrace(void) {}
uint32_t ipc_session_new(const char *name, IpcHandler h, void *state, void (*end)(void *)) { (void)name; handler = h, opened = state, close_it = end; return 77; }
void *kern_handle_get(uint32_t h, int kind) { return h == 5 && kind == KERN_TMEM ? &memory : NULL; }
uint32_t kern_event_new(void) { return 40; }
uint32_t kern_event_readable(uint32_t w) { return w + 1; }
void kern_event_signal(uint32_t w) { SAME(w, 40); }
void kern_handle_close(uint32_t h) { SAME(h, 40); closed++; }
int kern_core_away(void) { return 0; }
void kern_core_back(int *away) { (void)away; }
float snd_volume_voice(SndVoice *v) { (void)v; return 1; }
struct SndOut { int unused; };
static SndOut the_out;
SndOut *snd_out_open(int rate, int n) { SAME(rate * 1000 + n, 48000240); return &the_out; }
void snd_out_close(SndOut *o) { SAME(o == &the_out, 1); closed++; }
void snd_out_run(SndOut *o, int on) { (void)o; runs = on; }
void snd_out_play(SndOut *o, const SndFeed *f) { (void)o; last_level = f->channels ? f->samples[0][0] * f->gain : 0; }
int64_t snd_out_pace(SndOut *o, uint64_t now) { (void)o, (void)now; return pace[paces < 7 ? paces++ : 7]; }
int snd_out_channels(void) { return 6; }
float snd_out_game_volume(void) { return game_volume; }
void snd_out_set_game_volume(float v) { game_volume = v; }
void plat_mutex_init(PlatMutex *l) { (void)l; }
void plat_mutex_lock(PlatMutex *l) { (void)l; }
void plat_mutex_unlock(PlatMutex *l) { (void)l; }
PlatThread *plat_thread_new(PlatThreadFn fn, void *arg, const char *name) { (void)fn, (void)arg, (void)name; return (PlatThread *)&waits; }
void plat_thread_join(PlatThread *t) { (void)t; joined++; }
void plat_thread_priority(int p) { (void)p; }
void plat_wait_ns(uint64_t ns) { waits++; clock_ns += ns; }

// ---- a request like the game's
static uint8_t request[60000], reply[8192];
typedef struct { uint8_t *channels, *voices, *effects, *mixes, *sinks, *pools; uint32_t bytes; } Places;
static float ones[4800];
static Places build(int rev) {
    const uint32_t voice = rev >= 15 ? 0x188 : 0x170;
    SndUpdateHead h = {.revision = SND_REV_WORD(rev), .behavior = 0x10, .pools = (N_EFFECTS + 4 * N_VOICES) * 0x20, .voices = N_VOICES * voice,
                       .channels = 0x70, .effects = N_EFFECTS * 0xc0, .mixes = N_MIXES * 0x930, .sinks = N_SINKS * 0x140, .perf = 0x10, .render_info = 0x10};
    memset(request, 0, sizeof request);
    Places p;
    p.pools = request + 0x40 + h.behavior;
    p.channels = p.pools + h.pools;       // the order in the request is not the order of the sizes
    p.voices = p.channels + h.channels;
    p.effects = p.voices + h.voices;
    p.mixes = p.effects + h.effects;
    p.sinks = p.mixes + h.mixes;
    p.bytes = h.total = (uint32_t)(p.sinks + h.sinks + h.perf + h.render_info - request);
    memcpy(request, &h, sizeof h);
    *(SndChannelGains *)p.channels = (SndChannelGains){.id = 0, .gain = {0.5f}, .in_use = 1};
    for (uint32_t i = 0; i < N_VOICES; i++) {
        SndVoiceHead head = {.id = i, .is_new = 1, .in_use = i == 0, .play = SND_PLAY, .format = SND_FLOAT, .rate = 48000, .channels = 1, .pitch = 1, .volume = 1};
        SndVoiceTail tail = {.mix = 0, .splitter = SND_NONE};
        for (int k = 0; k < 4; k++) tail.buffers[k].taken = k > 0;
        for (int k = 0; k < 4800; k++) ones[k] = 1;
        tail.buffers[0] = (SndBuffer){.address = (uintptr_t)ones, .size = sizeof ones, .end = 4800, .loop = 1, .loop_count = -1};
        memcpy(p.voices + i * voice, &head, sizeof head);
        memcpy(p.voices + (i + 1) * voice - sizeof tail, &tail, sizeof tail);
    }
    ((SndEffect *)p.effects)[0] = (SndEffect){.type = SND_FX_MIX, .enabled = 1};
    for (int i = 0; i < N_MIXES; i++) ((SndMix *)p.mixes)[i] = (SndMix){.volume = 1, .buffers = 1, .in_use = i == 0, .id = i, .dest_splitter = SND_NONE};
    *(SndSink *)p.sinks = (SndSink){.type = SND_SINK_DEVICE, .in_use = 1, .device = {.inputs = 1}};
    ((SndPool *)p.pools)[0].state = SND_POOL_ASK_ATTACH;
    ((SndPool *)p.pools)[1].state = SND_POOL_ASK_DETACH;
    ((SndPool *)p.pools)[9].state = SND_POOL_ATTACHED;
    return p;
}
static uint32_t word(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }

static void test_update(void) {
    static const int revs[] = {8, 11, 15};
    for (int k = 0; k < 3; k++) {
        const int rev = revs[k];
        Renderer *r = renderer_new(&form);
        const Places p = build(rev);
        const uint32_t per_effect = rev >= 9 ? 0x90 : 0x10, wanted = 0x40 + 10 * 0x10 + N_VOICES * 0x10 + N_EFFECTS * per_effect + 0x20 + 0x10 + 0xb0 + 0x10;
        memset(reply, 0xee, sizeof reply);
        update(r, request, p.bytes, reply, wanted + 0x30);
        SAME(word(reply), SND_REV_WORD(rev));
        SAME(word(reply + offsetof(SndUpdateHead, total)), wanted);
        SAME(word(reply + offsetof(SndUpdateHead, behavior)), 0xb0);
        SAME(word(reply + 0x40), SND_POOL_ATTACHED);
        SAME(word(reply + 0x50), SND_POOL_DETACHED);
        SAME(word(reply + 0x40 + 0x90), SND_POOL_ATTACHED);
        SAME(word(reply + 0x40 + 0x20), 0);
        SAME(reply[0x40 + 0xa0 + 0x20], 3);
        SAME(reply[0x40 + 0xa0 + 0x20 + per_effect], 4);
        SAME(reply[wanted], 0);
        for (int f = 0; f < 3; f++) render_frame(r);
        NEAR(last_level, 0.5, 0);
        memcpy(p.voices + offsetof(SndVoiceHead, is_new), "", 1);
        update(r, request, p.bytes, reply, wanted);
        SAME(word(reply + 0x40 + 0xa0), 720);   // samples played
        SAME(word(reply + wanted - 0x10), 3);   // frames
        memset(reply, 0xee, sizeof reply);
        CHECK(FATAL(update(r, request, p.bytes, reply, wanted - 1)) && reply[0] == 0xee, "a reply too small");
        renderer_free(r);
    }
}

static void test_refused(void) {
    static const size_t sizes[] = {offsetof(SndUpdateHead, behavior), offsetof(SndUpdateHead, pools), offsetof(SndUpdateHead, voices), offsetof(SndUpdateHead, channels),
                                   offsetof(SndUpdateHead, effects), offsetof(SndUpdateHead, sinks), offsetof(SndUpdateHead, total), offsetof(SndUpdateHead, perf)};
    Renderer *r = renderer_new(&form);
    for (size_t k = 0; k < sizeof sizes / sizeof *sizes; k++)
        for (int by = -16; by <= 16; by += 32) {
            const Places p = build(11);
            const uint32_t v = word(request + sizes[k]) + (uint32_t)by;
            memcpy(request + sizes[k], &v, 4);
            CHECK(FATAL(update(r, request, p.bytes + 64, reply, sizeof reply)), "size %zu off by %d", k, by);
        }
    Places p = build(11);
    CHECK(FATAL(update(r, request, p.bytes - 1, reply, sizeof reply)), "a request cut short");
    CHECK(FATAL(update(r, request, 0x3f, reply, sizeof reply)), "a request without a header");
    const uint32_t bad = N_VOICES;
    memcpy(p.voices, &bad, 4);
    CHECK(FATAL(update(r, request, p.bytes, reply, sizeof reply)), "a voice that does not exist");
    p = build(11);
    p.voices[0x170 - sizeof(SndVoiceTail) + offsetof(SndVoiceTail, buffer_index)] = 4;
    CHECK(FATAL(update(r, request, p.bytes, reply, sizeof reply)), "a buffer that does not exist");
    p = build(15);
    const SndFilter f = {.on = 1, .b = {NAN}};
    memcpy(p.voices + 0x24, &f, sizeof f);
    CHECK(FATAL(update(r, request, p.bytes, reply, sizeof reply)), "a filter that is no number");
    renderer_free(r);
    SndOpen o = form;
    o.rate = 44100;
    CHECK(FATAL(renderer_new(&o)), "44100 Hz");
    o = form, o.frame_samples = 4800;
    CHECK(FATAL(renderer_new(&o)), "4800 samples");
    o = form, o.voices = 1025;
    CHECK(FATAL(renderer_new(&o)), "1025 voices");
}

static void test_commands(void) {
    struct __attribute__((packed)) { SndOpen o; uint32_t more; uint64_t work, process; } args = {form, 0, 0x20000, 0};
    IpcSession s = {.name = "test"};
    IpcRequest rq = {.cmd = 1, .data = (const uint8_t *)&args, .data_size = sizeof args, .copy = {5}, .ncopy = 1};
    IpcResponse rs = {0};
    snd_service(&s, &rq, &rs);
    SAME(*(uint64_t *)rs.data, 0x10000);
    rs = (IpcResponse){0}, rq.cmd = 0;
    snd_service(&s, &rq, &rs);
    CHECK(rs.nmove == 1 && rs.move[0] == 77 && snd_renderers_live() == 1, "the renderer's session");
    s.state = opened;
    Renderer *r = opened;
    static const struct { unsigned cmd; uint32_t want; } numbers[] = {{0, 48000}, {1, 240}, {2, 8}, {3, 1}, {9, 100}};
    for (int k = 0; k < 5; k++) {
        rs = (IpcResponse){0}, rq.cmd = numbers[k].cmd;
        handler(&s, &rq, &rs);
        SAME(rs.data_size, 4);
        SAME(*(uint32_t *)rs.data, numbers[k].want);
    }
    rq.cmd = 5, handler(&s, &rq, &rs);
    SAME(r->stopped, 0);
    SAME(runs, 1);
    rq.cmd = 6, handler(&s, &rq, &rs);
    SAME(r->stopped, 1);
    SAME(runs, 0);
    rs = (IpcResponse){0}, rq.cmd = 7, handler(&s, &rq, &rs);
    SAME(rs.copy[0], 41);
    const uint32_t limit = 60;
    rq.data = (const uint8_t *)&limit, rq.data_size = 4;
    rq.cmd = 8, handler(&s, &rq, &rs);
    SAME(r->time_limit, 60);
    rq.cmd = 11;
    CHECK(FATAL(handler(&s, &rq, &rs)), "command 11");
    // Update through mapped buffers, and through the pointer buffers of the "auto" call.
    const Places p = build(11);
    rq = (IpcRequest){.cmd = 4, .a = {{(uintptr_t)request, p.bytes, 0}}, .na = 1, .b = {{(uintptr_t)reply, sizeof reply, 0}}, .nb = 1};
    rs = (IpcResponse){0}, memset(reply, 0, 64);
    handler(&s, &rq, &rs);
    CHECK(word(reply) && !rs.nxout, "update");
    rq = (IpcRequest){.cmd = 10, .x = {{(uintptr_t)request, p.bytes, 0}}, .nx = 1, .c = {{(uintptr_t)reply, sizeof reply, 0}}, .nc = 1, .na = 1, .nb = 1};
    memset(reply, 0, 64);
    handler(&s, &rq, &rs);
    CHECK(word(reply) && rs.nxout == 1 && rs.xout[0].addr == (uintptr_t)reply, "update through pointers");
    rq = (IpcRequest){.cmd = 4};
    CHECK(FATAL(handler(&s, &rq, &rs)), "update without buffers");
    const int before = closed;
    close_it(r);
    SAME(snd_renderers_live(), 0);
    SAME(joined, 1);
    SAME(closed, before + 2);
    memory.size = 0x1ffff;
    rq = (IpcRequest){.cmd = 0, .data = (const uint8_t *)&args, .data_size = sizeof args, .copy = {5}, .ncopy = 1};
    CHECK(FATAL(snd_service(&s, &rq, &rs)), "a work buffer too small");
    rq.cmd = 3;
    CHECK(FATAL(snd_service(&s, &rq, &rs)), "command 3");
    // IAudioDevice
    static const unsigned with_revision[] = {2, 4};
    for (int k = 0; k < 2; k++) {
        rs = (IpcResponse){0}, rq.cmd = with_revision[k];
        snd_service(&s, &rq, &rs);
        CHECK(rs.nmove == 1 && !opened, "the device's session");
    }
    char name[0x100];
    for (int k = 0; k < 6; k++) {
        static const unsigned names[] = {0, 6, 14, 3, 10, 13};
        memset(name, 'x', sizeof name);
        rs = (IpcResponse){0};
        rq = (IpcRequest){.cmd = names[k]};
        if (k & 1) rq.c[0] = (IpcBuffer){(uintptr_t)name, sizeof name, 0}, rq.nc = 1;
        else rq.b[0] = (IpcBuffer){(uintptr_t)name, sizeof name, 0}, rq.nb = 1;
        handler(&s, &rq, &rs);
        CHECK(!strcmp(name, "AudioTvOutput") && !name[0xff] && (int)rs.nxout == (k & 1), "command %u: %.20s", names[k], name);
        if (k < 3) SAME(*(int32_t *)rs.data, 1);
        else SAME(rs.data_size, 0);
    }
    rq.nb = rq.nc = 0, rq.cmd = 0, rs = (IpcResponse){0};
    handler(&s, &rq, &rs);
    SAME(*(int32_t *)rs.data, 0);         // no room for a name
    const float half = 0.5f;
    rq = (IpcRequest){.cmd = 1, .data = (const uint8_t *)&half, .data_size = 4}, handler(&s, &rq, &rs);
    rs = (IpcResponse){0}, rq.cmd = 8, handler(&s, &rq, &rs);
    NEAR(*(float *)rs.data, 0.5, 0);
    rs = (IpcResponse){0}, rq.cmd = 5, handler(&s, &rq, &rs);
    SAME(*(int32_t *)rs.data, 6);
    for (unsigned cmd = 4; cmd <= 12; cmd += cmd == 4 ? 7 : 1) {
        rs = (IpcResponse){0}, rq.cmd = cmd;
        handler(&s, &rq, &rs);
        CHECK(rs.copy[0] == 41, "command %u", cmd);
    }
    rq.cmd = 9;
    CHECK(FATAL(handler(&s, &rq, &rs)), "device command 9");
}

static void test_watch(void) {
    const uint64_t s = 1000000000ull;
    Renderer *r = renderer_new(&form);
    const Places p = build(11);
    r->seen.update_ns = 100 * s;
    log_text[0] = 0;
    watch(r, 140 * s);                    // no sound yet: the start is no failure
    CHECK(!log_text[0], "%s", log_text);
    clock_ns = 200 * s;
    update(r, request, p.bytes, reply, sizeof reply);
    render_frame(r);
    watch(r, clock_ns);
    p.voices[offsetof(SndVoiceHead, is_new)] = 0;
    p.voices[0x170 - sizeof(SndVoiceTail) + offsetof(SndVoiceTail, buffers) + offsetof(SndBuffer, taken)] = 1;
    log_text[0] = 0;
    for (uint64_t t = 201; t <= 290; t++) {   // updates go on without a new sound: after 30 s, again 60 s later
        clock_ns = t * s;
        update(r, request, p.bytes, reply, sizeof reply);
        watch(r, clock_ns);
        char line[200] = "";
        snprintf(line, sizeof line, "audren: no new sound for %llu.0 s while the game sent %llu updates; 1 voices started, 1 with a buffer, 1 of them endless loops",
                 (unsigned long long)(t - 200), (unsigned long long)(t - 200));
        if (t == 230 || t == 290) CHECK(log_has(line), "at %llu", (unsigned long long)t);
        else CHECK(!log_text[0], "at %llu: %s", (unsigned long long)t, log_text);
    }
    r->tally.begun++;
    watch(r, 291 * s);
    CHECK(log_has("audren: the game starts sounds again after 91.0 s"), "sounds again");
    r->seen.update_ns = 291 * s;
    for (uint64_t t = 292; t <= 340; t++) {   // the updates stop: after 5 s, again 30 s later
        watch(r, t * s);
        if (t == 296) CHECK(log_has("audren: no update from the game for 5.0 s; 1 voices started, 1 with a buffer, 1 of them endless loops"), "5 s");
        else if (t == 326) CHECK(log_has("for 35.0 s"), "35 s");
        else CHECK(!log_text[0], "at %llu: %s", (unsigned long long)t, log_text);
    }
    clock_ns = 341 * s;
    update(r, request, p.bytes, reply, sizeof reply);
    CHECK(log_has("audren: updates from the game again after 50.0 s"), "updates again");
    set_running(r, 0);
    clock_ns = 900 * s;
    set_running(r, 1);
    log_text[0] = 0;
    watch(r, 901 * s);
    CHECK(!log_text[0], "the time spent stopped: %s", log_text);
    renderer_free(r);
}

static void test_clock(void) {
    Renderer r = {.alive = 1};
    Clock c = {.frame_ns = 5000000, .next = clock_ns};
    const uint64_t begin = clock_ns;
    memcpy(pace, (const int64_t[8]){-1, -1, 700, 0, 0, -1, -1, -1}, sizeof pace);
    SAME(wait_for_turn(&r, &c), 1);       // the timer: at once, then a frame later
    SAME(clock_ns - begin, 0);
    SAME(wait_for_turn(&r, &c), 1);
    SAME(clock_ns - begin, 5000000);
    SAME(wait_for_turn(&r, &c), 1);       // the device: wait, then at once
    SAME(clock_ns - begin, 5000700);
    SAME(wait_for_turn(&r, &c), 1);
    SAME(clock_ns - begin, 5000700);
    SAME(wait_for_turn(&r, &c), 1);       // it stopped asking: a frame after the last
    SAME(clock_ns - begin, 10000700);
    clock_ns += 3000000000;               // the PC slept: one frame, not 600
    SAME(wait_for_turn(&r, &c), 1);
    const uint64_t woke = clock_ns;
    SAME(wait_for_turn(&r, &c), 1);
    SAME(clock_ns - woke, 5000000);
    paces = 3, c.gap_ns = 4000000;        // two frames for one request keep a distance
    pace[4] = pace[5] = 0;
    c.last = clock_ns;
    const uint64_t now = clock_ns;
    SAME(wait_for_turn(&r, &c), 1);
    SAME(clock_ns - now, 4000000);
    r.alive = 0;
    SAME(wait_for_turn(&r, &c), 0);
}

int main(void) {
    test_update();
    test_refused();
    test_commands();
    test_watch();
    test_clock();
    DONE("sound_service");
}
