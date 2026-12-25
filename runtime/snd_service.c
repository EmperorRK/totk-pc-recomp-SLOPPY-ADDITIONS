// audren:u, the console's audio renderer service, and IAudioDevice.
//
// The game's own sound library sends its whole state in every update and reads the answer; the voices, the mix graph and
// the output behind this file never see a request. An update is a row of sections, each with its size in the header. The
// table `sections` says for each one how large it has to be and what takes it, so that a request is checked completely
// before anything of it is used.
#include "snd.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "platform/platform.h"
#include "snd_mix.h"
#include "snd_out.h"

typedef struct {
    SndOpen open;
    PlatMutex lock;                       // guards all below between the game's calls and the render thread
    PlatThread *thread;
    volatile int32_t alive;
    int stopped, told;                    // told: the first update is logged
    uint32_t time_limit, event;           // event: writable handle, signalled at every frame
    uint64_t frames;
    SndVoice *voice;
    SndTally tally;
    SndMixer *mixer;
    SndOut *out;
    struct {                              // for watch
        uint64_t update_ns, sound_ns;     // the last update; the last frame a sound began in, 0 before the first
        uint64_t told_update, told_sound; // when each line was last logged, 0 while all is well
        uint64_t begun, updates;          // tally.begun as last seen; updates since the last sound
    } seen;
} Renderer;

static volatile int32_t live;
long snd_renderers_live(void) { return plat_cas32(&live, 0, 0); }

static void need(int ok, const char *what) {
    if (ok) return;
    ipc_backtrace();
    rt_fatal("audren: %s", what);
}

// ---- an update
enum { BEHAVIOR, POOLS, CHANNELS, VOICES, EFFECTS, SPLITTERS, MIXES, SINKS, PERF, RENDER_INFO, SECTIONS };
enum { ANY_SIZE = 0xffffffff };           // the section's taker checks it
typedef struct { const uint8_t *at; uint32_t bytes; } Part;
typedef struct { Renderer *r; int rev; Part part[SECTIONS]; } Update;

static uint32_t pool_count(const SndOpen *o) { return (uint32_t)o->effects + 4u * (uint32_t)o->voices; }

static uint32_t size_wanted(const Update *u, int section, uint32_t given) {
    const SndOpen *o = &u->r->open;
    switch (section) {
    case BEHAVIOR: return 0x10;
    case POOLS: return pool_count(o) * sizeof(SndPool);
    case CHANNELS: return given % sizeof(SndChannelGains) == 0 && given / sizeof(SndChannelGains) <= (uint32_t)o->voices * SND_CHANNELS ? given : 0;
    case VOICES: return (uint32_t)o->voices * (u->rev >= 15 ? SND_VOICE_BYTES_REV15 : SND_VOICE_BYTES);
    case EFFECTS: return (uint32_t)o->effects * sizeof(SndEffect);
    case SINKS: return (uint32_t)o->sinks * sizeof(SndSink);
    default: return ANY_SIZE;
    }
}

static void split_update(Update *u, const uint8_t *in, uint64_t size) {
    static const struct { const char *name; size_t head; } sections[SECTIONS] = {
#define SECTION(field) {#field, offsetof(SndUpdateHead, field)}
        SECTION(behavior), SECTION(pools), SECTION(channels), SECTION(voices), SECTION(effects),
        SECTION(splitters), SECTION(mixes), SECTION(sinks), SECTION(perf), SECTION(render_info),
#undef SECTION
    };
    SndUpdateHead head;
    need(size >= sizeof head, "the update has no header");
    memcpy(&head, in, sizeof head);
    need(head.total <= size, "the update is shorter than its header says");
    u->rev = snd_rev(head.revision);
    uint32_t at = sizeof head;
    for (int i = 0; i < SECTIONS; i++) {
        uint32_t bytes;
        memcpy(&bytes, (const uint8_t *)&head + sections[i].head, sizeof bytes);
        const uint32_t wanted = size_wanted(u, i, bytes);
        if ((wanted != ANY_SIZE && bytes != wanted) || at > head.total || bytes > head.total - at) {
            rt_log("audren: update REV%d of %u bytes: section %s is %u bytes at %u, wanted %u", u->rev, head.total, sections[i].name, bytes, at, wanted);
            need(0, "an update section has the wrong size");
        }
        u->part[i] = (Part){in + at, bytes};
        at += bytes;
    }
    need(at == head.total, "the update is longer than its sections");
}

static void take_voices(const Update *u) {
    const int wide = u->rev >= 15;
    const uint8_t *p = u->part[VOICES].at;
    for (int i = 0; i < u->r->open.voices; i++, p += wide ? SND_VOICE_BYTES_REV15 : SND_VOICE_BYTES) {
        SndVoiceHead head;
        SndFilter filter[2];
        SndVoiceTail tail;
        const uint8_t *q = p + sizeof head;
        memcpy(&head, p, sizeof head);
        for (int f = 0; f < 2; f++) {
            if (wide) memcpy(&filter[f], q, sizeof filter[f]), q += sizeof filter[f];
            else filter[f] = snd_filter_from_q14(q), q += sizeof(SndFilterQ14);
            for (int k = 0; k < 5 && filter[f].on; k++) need(isfinite(k < 3 ? filter[f].b[k] : filter[f].a[k - 3]), "a voice filter is not a number");
        }
        memcpy(&tail, q, sizeof tail);
        need(head.id < (uint32_t)u->r->open.voices, "voice id out of range");
        need(!head.in_use || tail.buffer_index < SND_SLOTS, "wave buffer index out of range");
        snd_voice_update(&u->r->voice[head.id], &head, filter, &tail);
    }
}

// The answer: a header of the same form, and what became of each part. Returns the bytes it needs; writes nothing when
// they are more than `size`.
static uint32_t answer(const Update *u, uint8_t *out, uint64_t size) {
    const Renderer *r = u->r;
    const uint32_t per_effect = u->rev >= 9 ? 0x90 : 0x10;   // from REV9 on with room for what it measured
    SndUpdateHead head = {
        .revision = SND_REV_WORD(u->rev >= 1 ? u->rev : 1),
        .pools = pool_count(&r->open) * sizeof(SndPoolAnswer),
        .voices = (uint32_t)r->open.voices * sizeof(SndVoiceAnswer),
        .effects = (uint32_t)r->open.effects * per_effect,
        .sinks = (uint32_t)r->open.sinks * sizeof(SndSinkAnswer),
        .perf = 0x10,                     // no counters
        .behavior = 0xb0,                 // no errors
        .render_info = 0x10,
    };
    head.total = sizeof head + head.pools + head.voices + head.effects + head.sinks + head.perf + head.behavior + head.render_info;
    if (head.total > size) return head.total;
    memset(out, 0, size);
    memcpy(out, &head, sizeof head);
    out += sizeof head;
    for (uint32_t i = 0; i < pool_count(&r->open); i++, out += sizeof(SndPoolAnswer)) {
        // The game's memory is ours without mapping it, so a pool is attached or detached as soon as it is asked for.
        SndPool p;
        memcpy(&p, u->part[POOLS].at + i * sizeof p, sizeof p);
        const uint32_t state = p.state == SND_POOL_ASK_ATTACH ? SND_POOL_ATTACHED : p.state == SND_POOL_ASK_DETACH ? SND_POOL_DETACHED : p.state;
        memcpy(out, &state, sizeof state);
    }
    for (int i = 0; i < r->open.voices; i++, out += sizeof(SndVoiceAnswer)) {
        const SndVoiceAnswer a = {r->voice[i].played, r->voice[i].done, 0};   // no voice is ever dropped
        memcpy(out, &a, sizeof a);
    }
    snd_mix_answer_effects(r->mixer, out, per_effect);
    out += head.effects;
    snd_mix_answer_sinks(r->mixer, (SndSinkAnswer *)out);
    out += head.sinks + head.perf + head.behavior;
    memcpy(out, &r->frames, sizeof r->frames);
    return head.total;
}

static void update_seen(Renderer *r, uint64_t now) {
    if (r->seen.told_update) {
        rt_log("audren: updates from the game again after %.1f s", (double)(now - r->seen.update_ns) / 1e9);
        r->seen.told_update = 0;
        r->seen.sound_ns = now;           // the wait for new sounds counts from here
        r->seen.updates = 0;
    }
    r->seen.updates++;
    r->seen.update_ns = now;
}

static void update(Renderer *r, const uint8_t *in, uint64_t in_size, uint8_t *out, uint64_t out_size) {
    Update u = {.r = r};
    const uint64_t now = kern_now_ns();
    split_update(&u, in, in_size);
    plat_mutex_lock(&r->lock);
    update_seen(r, now);
    if (!r->told) {
        r->told = 1;
        rt_log("audren: update REV%d of %llu bytes: channels %u, splitters %u, mixes %u, perf %u, render info %u; room for %llu", u.rev,
               (unsigned long long)in_size, u.part[CHANNELS].bytes, u.part[SPLITTERS].bytes, u.part[MIXES].bytes, u.part[PERF].bytes,
               u.part[RENDER_INFO].bytes, (unsigned long long)out_size);
    }
    snd_mix_take_channels(r->mixer, u.part[CHANNELS].at, u.part[CHANNELS].bytes);
    take_voices(&u);
    snd_mix_take_effects(r->mixer, u.part[EFFECTS].at, u.rev);
    snd_mix_take_splitters(r->mixer, u.part[SPLITTERS].at, u.part[SPLITTERS].bytes, u.rev);
    snd_mix_take_mixes(r->mixer, u.part[MIXES].at, u.part[MIXES].bytes);
    snd_mix_take_sinks(r->mixer, u.part[SINKS].at);
    const uint32_t wanted = answer(&u, out, out_size);
    if (wanted > out_size) rt_fatal("audren: the answer needs %u bytes, the game gave %llu", wanted, (unsigned long long)out_size);
    plat_mutex_unlock(&r->lock);
}

// ---- watching for sound that stopped
// The game's sound can end in two ways while the renderer runs on: its sound thread stops sending updates, or it sends
// them and never starts a sound again (what is left when the game's own guard has switched its sound commands off,
// recomp/patches-v121.txt, set audiodrain). Each gives a line, repeated while it lasts, so that the end of a long log
// has one. A quiet scene can last minutes too, so the second line only reports. Under the lock, once per frame.
static void watch(Renderer *r, uint64_t now) {
    enum { SECOND = 1000000000 };
    if (r->tally.begun != r->seen.begun) {
        if (r->seen.told_sound) rt_log("audren: the game starts sounds again after %.1f s", (double)(now - r->seen.sound_ns) / 1e9);
        r->seen.begun = r->tally.begun;
        r->seen.sound_ns = now;
        r->seen.told_sound = r->seen.updates = 0;
    }
    if (!r->seen.update_ns || !r->seen.sound_ns) return;   // the game is still starting
    const uint64_t no_update = now > r->seen.update_ns ? now - r->seen.update_ns : 0;   // an update may be newer than `now`
    const uint64_t no_sound = now > r->seen.sound_ns ? now - r->seen.sound_ns : 0;
    const int stalled = no_update >= 5ull * SECOND;
    uint64_t *told = stalled ? &r->seen.told_update : &r->seen.told_sound;
    if (!stalled && no_sound < 30ull * SECOND) return;
    if (*told && now - *told < (stalled ? 30ull : 60ull) * SECOND) return;
    *told = now;
    int started = 0, playing = 0, endless = 0;
    for (int i = 0; i < r->open.voices; i++) {
        const SndVoice *v = &r->voice[i];
        if (!v->head.in_use || v->state != SND_PLAYING) continue;
        started++;
        if (!v->slot[v->now].queued) continue;
        playing++;
        endless += snd_buffer_endless(&v->slot[v->now].b);
    }
    if (stalled)
        rt_log("audren: no update from the game for %.1f s; %d voices started, %d with a buffer, %d of them endless loops",
               (double)no_update / 1e9, started, playing, endless);
    else
        rt_log("audren: no new sound for %.1f s while the game sent %llu updates; %d voices started, %d with a buffer, %d of "
               "them endless loops", (double)no_sound / 1e9, (unsigned long long)r->seen.updates, started, playing, endless);
}

// ---- the render thread
static void render_frame(Renderer *r) {
    for (int i = 0; i < r->open.voices; i++) snd_voice_begin(&r->voice[i], &r->tally);
    const SndFeed feed = snd_mix_frame(r->mixer, r->voice, &r->tally);
    snd_out_play(r->out, &feed);
    r->frames++;
    if ((rt_trace & RT_TRACE_IPC) && r->frames % 1000 == 0)
        rt_log("audren: wave buffers given back: %llu by stopped voices, %llu without samples, %llu flushed",
               (unsigned long long)r->tally.stopped, (unsigned long long)r->tally.empty, (unsigned long long)r->tally.flushed);
}

// Waits until the next frame is due: when the device has room for it, or a frame's time after the last one while no
// device sets the pace. Returns 0 when the renderer is closed meanwhile.
typedef struct { uint64_t frame_ns, gap_ns, next, last; } Clock;
static int wait_for_turn(Renderer *r, Clock *c) {
    while (plat_cas32(&r->alive, 0, 0)) {
        const uint64_t now = kern_now_ns();
        const int64_t wait = snd_out_pace(r->out, now);
        if (wait > 0) plat_wait_ns((uint64_t)wait);
        else if (wait == 0 && c->last && now - c->last < c->gap_ns) plat_wait_ns(c->gap_ns - (now - c->last));
        else if (wait == 0) {
            c->next = now + c->frame_ns;  // the timer goes on from here should the device stop asking
            c->last = kern_now_ns();
            return 1;
        } else {
            if (c->next > now) plat_wait_ns(c->next - now);
            else if (now - c->next > 100000000) c->next = now;   // the PC slept or a debugger held it: no rush to catch up
            c->next += c->frame_ns;
            c->last = kern_now_ns();
            return 1;
        }
    }
    return 0;
}

static void render_thread(void *user) {
    Renderer *r = user;
    plat_thread_priority(PLAT_PRIO_HIGHEST);
    Clock c = {.frame_ns = (uint64_t)r->open.frame_samples * 1000000000ull / (uint64_t)r->open.rate, .next = kern_now_ns()};
#ifdef __linux__
    // PipeWire asks for 1024 samples at once, 4 or 5 frames. Rendered back to back they leave the game's own effects no time
    // to fill their ring in between (snd_fx.c run_aux), which is heard as clicks. Windows asks for 480 at a time.
    c.gap_ns = c.frame_ns * 4 / 5;
#endif
    while (wait_for_turn(r, &c)) {
        plat_mutex_lock(&r->lock);
        if (!r->stopped) {
            render_frame(r);
            watch(r, c.last);
        }
        plat_mutex_unlock(&r->lock);
        kern_event_signal(r->event);      // also while stopped: the game's thread waits on it
    }
}

// ---- IAudioRenderer
static void set_running(Renderer *r, int on) {
    plat_mutex_lock(&r->lock);
    r->stopped = !on;
    if (on) {                             // the time spent stopped is no silence
        const uint64_t now = kern_now_ns();
        r->seen.update_ns = now;
        if (r->seen.sound_ns) r->seen.sound_ns = now;
        r->seen.told_update = r->seen.told_sound = r->seen.updates = 0;
    }
    snd_out_run(r->out, on);
    plat_mutex_unlock(&r->lock);
}

// The k-th output or input buffer of an "auto" call: mapped when the client could, else through its pointer buffer.
static IpcBuffer either(const IpcBuffer *mapped, unsigned n, const IpcBuffer *pointer, unsigned np, unsigned k) {
    if (k < n && mapped[k].size) return mapped[k];
    return k < np ? pointer[k] : (IpcBuffer){0};
}

static void renderer_service(IpcSession *s, const IpcRequest *rq, IpcResponse *rs) {
    enum { GET_RATE, GET_SAMPLES, GET_MIX_BUFFERS, GET_STATE, UPDATE, START, STOP, GET_EVENT, SET_TIME_LIMIT, GET_TIME_LIMIT, UPDATE_AUTO };
    Renderer *r = s->state;
    uint32_t v;
    switch (rq->cmd) {
    case GET_RATE: v = (uint32_t)r->open.rate; break;
    case GET_SAMPLES: v = (uint32_t)r->open.frame_samples; break;
    case GET_MIX_BUFFERS: v = (uint32_t)r->open.mix_buffers; break;
    case GET_STATE: v = r->stopped ? 1 : 0; break;
    case GET_TIME_LIMIT: v = r->time_limit; break;
    case SET_TIME_LIMIT: r->time_limit = IPC_ARG(rq, uint32_t, 0); return;
    case START: set_running(r, 1); return;
    case STOP: set_running(r, 0); return;
    case GET_EVENT: rs->copy[rs->ncopy++] = kern_event_readable(r->event); return;
    case UPDATE: case UPDATE_AUTO: {
        const IpcBuffer in = either(rq->a, rq->na, rq->x, rq->nx, 0), out = either(rq->b, rq->nb, rq->c, rq->nc, 0);
        need(in.size && out.size, "an update without its buffers");
        update(r, ipc_guest(in.addr, in.size), in.size, ipc_guest(out.addr, out.size), out.size);
        for (unsigned i = 0; rq->cmd == UPDATE_AUTO && i < rq->nc; i++)
            if (rq->c[i].size && !(i < rq->nb && rq->b[i].size)) rs->xout[rs->nxout++] = (IpcBuffer){rq->c[i].addr, rq->c[i].size, i};
        return;
    }
    default: ipc_unimplemented(s, rq);
    }
    IPC_OUT(rs, v);
}

static void renderer_free(Renderer *r) {
    snd_out_close(r->out);
    snd_mix_free(r->mixer);
    free(r->voice);
    free(r);
}

static void renderer_close(void *state) {
    Renderer *r = state;
    plat_xchg32(&r->alive, 0);
    int away = kern_core_away();
    plat_thread_join(r->thread);
    kern_core_back(&away);
    plat_dec32(&live);
    kern_handle_close(r->event);
    rt_log("audren: renderer closed after %llu frames", (unsigned long long)r->frames);
    renderer_free(r);
}

// ---- IAudioRendererManager
static Renderer *renderer_new(const SndOpen *o) {
    need(o->rate == 48000 || o->rate == 32000, "unsupported output rate");
    need(o->frame_samples > 0 && o->frame_samples <= SND_FRAME_MAX, "unsupported frame length");
    need(o->voices > 0 && o->voices <= 1024 && o->sinks > 0 && o->sinks <= 256 && o->effects >= 0 && o->effects <= 4096, "unsupported counts");
    Renderer *r = calloc(1, sizeof *r);
    SndVoice *voice = calloc((size_t)o->voices, sizeof *voice);
    need(r && voice, "out of memory");
    r->open = *o;
    r->voice = voice;
    r->stopped = 1;
    r->time_limit = 100;                  // percent
    plat_mutex_init(&r->lock);
    r->mixer = snd_mix_new(o);
    r->out = snd_out_open(o->rate, o->frame_samples);
    return r;
}

static uint32_t renderer_open(const IpcRequest *rq) {
    const SndOpen open = IPC_ARG(rq, SndOpen, 0);
    const uint64_t work = IPC_ARG(rq, uint64_t, 0x38);
    IpcTransferMemory *memory = rq->ncopy ? kern_handle_get(rq->copy[0], KERN_TMEM) : NULL;
    need(memory && memory->size >= work, "no work buffer of the stated size");
    Renderer *r = renderer_new(&open);
    r->event = kern_event_new();
    r->alive = 1;
    r->thread = plat_thread_new(render_thread, r, "audren");
    need(r->thread != NULL, "cannot start the render thread");
    plat_inc32(&live);
    rt_log("audren: renderer open %d Hz x%d, mix buffers %d, voices %d, effects %d, submixes %d, sinks %d, splitters %d/%d, "
           "REV%d, work buffer %#llx+%#llx", open.rate, open.frame_samples, open.mix_buffers, open.voices, open.effects,
           open.submixes, open.sinks, open.splitters, open.splitter_dests, snd_rev(open.revision), (unsigned long long)memory->addr,
           (unsigned long long)work);
    return ipc_session_new("IAudioRenderer", renderer_service, r, renderer_close);
}

// ---- IAudioDevice: one device, the output. It has a name, a volume and a channel count, and it never changes.
static void device_name(const IpcRequest *rq, IpcResponse *rs) {
    static const char name[] = "AudioTvOutput";
    const int mapped = rq->nb && rq->b[0].size;
    const IpcBuffer b = either(rq->b, rq->nb, rq->c, rq->nc, 0);
    if (!b.size) return;
    char *to = ipc_guest(b.addr, b.size);
    memset(to, 0, b.size);
    memcpy(to, name, b.size < sizeof name ? b.size : sizeof name);
    if (!mapped) rs->xout[rs->nxout++] = b;
}

static uint32_t device_event(void) {
    static PlatMutex lock = PLAT_MUTEX_INIT;
    static uint32_t event;
    plat_mutex_lock(&lock);
    if (!event) event = kern_event_new();
    plat_mutex_unlock(&lock);
    return kern_event_readable(event);
}

static void device_service(IpcSession *s, const IpcRequest *rq, IpcResponse *rs) {
    enum { LIST_NAMES, SET_VOLUME, GET_VOLUME, GET_NAME, GET_EVENT, GET_CHANNELS, LIST_NAMES_AUTO, SET_VOLUME_AUTO, GET_VOLUME_AUTO,
           GET_NAME_AUTO = 10, GET_INPUT_EVENT, GET_OUTPUT_EVENT, GET_OUTPUT_NAME, LIST_OUTPUT_NAMES };
    switch (rq->cmd) {
    case LIST_NAMES: case LIST_NAMES_AUTO: case LIST_OUTPUT_NAMES: {
        enum { ENTRY = 0x100 };
        const int32_t n = either(rq->b, rq->nb, rq->c, rq->nc, 0).size >= ENTRY;
        if (n) device_name(rq, rs);
        IPC_OUT(rs, n);
        return;
    }
    case GET_NAME: case GET_NAME_AUTO: case GET_OUTPUT_NAME: device_name(rq, rs); return;
    case SET_VOLUME: case SET_VOLUME_AUTO: snd_out_set_game_volume(IPC_ARG(rq, float, 0)); return;
    case GET_VOLUME: case GET_VOLUME_AUTO: {
        const float v = snd_out_game_volume();
        IPC_OUT(rs, v);
        return;
    }
    case GET_CHANNELS: {
        const int32_t n = snd_out_channels();
        IPC_OUT(rs, n);
        return;
    }
    case GET_EVENT: case GET_INPUT_EVENT: case GET_OUTPUT_EVENT: rs->copy[rs->ncopy++] = device_event(); return;
    default: ipc_unimplemented(s, rq);
    }
}

void snd_service(IpcSession *s, const IpcRequest *rq, IpcResponse *rs) {
    enum { OPEN_RENDERER, GET_WORK_SIZE, GET_DEVICE, GET_DEVICE_WITH_REVISION = 4 };
    switch (rq->cmd) {
    case OPEN_RENDERER: rs->move[rs->nmove++] = renderer_open(rq); return;
    case GET_WORK_SIZE: {
        const int32_t rate = IPC_ARG(rq, SndOpen, 0).rate;
        need(rate == 48000 || rate == 32000, "unsupported output rate");
        const uint64_t bytes = 0x10000;   // the renderer keeps its state in memory of its own; the game's stays unused
        IPC_OUT(rs, bytes);
        return;
    }
    case GET_DEVICE: case GET_DEVICE_WITH_REVISION:
        rs->move[rs->nmove++] = ipc_session_new("IAudioDevice", device_service, NULL, NULL);
        return;
    default: ipc_unimplemented(s, rq);
    }
}
