// runtime/movie.c: the calls of the game's movie player, with a decoder of the test's in libvpx's place and real threads.
#include <pthread.h>
#include <stdatomic.h>
#include <time.h>

#include "cfg.h"
#include "platform/platform.h"
#include "services_check.h"

// ---- locks and threads: one lock and one condition of the system below all of the module's
static pthread_mutex_t below = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t changed = PTHREAD_COND_INITIALIZER;
void plat_mutex_init(PlatMutex *m) { m->p = NULL; }
void plat_cond_init(PlatCond *c) { c->p = NULL; }
static void take(PlatMutex *m) { while (m->p) pthread_cond_wait(&changed, &below); m->p = m; }
static void give(PlatMutex *m) { m->p = NULL; pthread_cond_broadcast(&changed); }
void plat_mutex_lock(PlatMutex *m) { pthread_mutex_lock(&below); take(m); pthread_mutex_unlock(&below); }
void plat_mutex_unlock(PlatMutex *m) { pthread_mutex_lock(&below); if (!m->p) rt_fatal("not locked"); give(m); pthread_mutex_unlock(&below); }
void plat_cond_wait(PlatCond *c, PlatMutex *m) {
    pthread_mutex_lock(&below);
    const uintptr_t seen = (uintptr_t)c->p;
    give(m);
    while ((uintptr_t)c->p == seen) pthread_cond_wait(&changed, &below);
    take(m);
    pthread_mutex_unlock(&below);
}
void plat_cond_broadcast(PlatCond *c) { pthread_mutex_lock(&below); c->p = (void *)((uintptr_t)c->p + 1); pthread_cond_broadcast(&changed); pthread_mutex_unlock(&below); }
void plat_cond_signal(PlatCond *c) { plat_cond_broadcast(c); }
void plat_once(PlatOnce *o, void (*fn)(void *), void *arg) { if (!o->state) { fn(arg); o->state = 1; } }
struct PlatThread { pthread_t t; PlatThreadFn fn; void *arg; };
static _Atomic int threads;
static void *run(void *t) { ((PlatThread *)t)->fn(((PlatThread *)t)->arg); atomic_fetch_sub(&threads, 1); return NULL; }
PlatThread *plat_thread_new(PlatThreadFn fn, void *arg, const char *name) {
    (void)name;
    PlatThread *t = malloc(sizeof *t);
    *t = (PlatThread){.fn = fn, .arg = arg};
    atomic_fetch_add(&threads, 1);
    pthread_create(&t->t, NULL, run, t);
    return t;
}
void plat_thread_join(PlatThread *t) { pthread_join(t->t, NULL); free(t); }

// ---- the decoder. An input's bytes: how many pictures, their brightness, TROUBLE_.
enum { FAILS = 1, OTHER_SIZE = 2, OTHER_FORMAT = 4, HOLDS = 8 };
#include <vpx/vp8dx.h>
static int width, height, vpx_opened, vpx_open_now, vpx_threads;
static uint8_t pixels[4][256 * 128];
static _Atomic int held, go_on;
vpx_codec_iface_t *vpx_codec_vp9_dx(void) { return "vp9"; }
vpx_codec_err_t vpx_codec_dec_init(vpx_codec_ctx_t *v, vpx_codec_iface_t *i, const vpx_codec_dec_cfg_t *c, long f) {
    (void)i, (void)f;
    memset(v, 0, sizeof *v);
    v->opened = 1;
    width = (int)c->w, height = (int)c->h, vpx_threads = (int)c->threads;
    vpx_opened++, vpx_open_now++;
    return VPX_CODEC_OK;
}
vpx_codec_err_t vpx_codec_destroy(vpx_codec_ctx_t *v) { if (!v->opened) rt_fatal("libvpx closed twice"); v->opened = 0; vpx_open_now--; return VPX_CODEC_OK; }
vpx_codec_err_t vpx_codec_control(vpx_codec_ctx_t *v, int what, int on) { (void)v, (void)what, (void)on; return VPX_CODEC_OK; }
vpx_codec_err_t vpx_codec_decode(vpx_codec_ctx_t *v, const uint8_t *data, unsigned bytes, void *u, long l) {
    (void)u, (void)l;
    if (!v->opened || bytes != 3) rt_fatal("libvpx: open %d, %u bytes", v->opened, bytes);
    v->data = data;
    if (data[2] & HOLDS) {
        atomic_store(&held, 1);
        while (!atomic_load(&go_on)) sched_yield();
        atomic_store(&held, 0);
        atomic_store(&go_on, 0);
    }
    return data[2] & FAILS ? VPX_CODEC_ERROR : VPX_CODEC_OK;
}
vpx_image_t *vpx_codec_get_frame(vpx_codec_ctx_t *v, vpx_codec_iter_t *next) {
    const uintptr_t n = (uintptr_t)*next;
    if (n >= v->data[0]) return NULL;
    *next = (void *)(n + 1);
    for (int i = 0; i < 3; i++) memset(pixels[i], v->data[1] + i + 10 * (int)n, sizeof pixels[i]);
    v->image = (vpx_image_t){v->data[2] & OTHER_FORMAT ? VPX_IMG_FMT_I444 : VPX_IMG_FMT_I420, (unsigned)width + (v->data[2] & OTHER_SIZE), (unsigned)height,
                             {pixels[0], pixels[1], pixels[2]}, {width, width / 2, width / 2}};
    return &v->image;
}
const char *vpx_codec_error_detail(vpx_codec_ctx_t *v) { (void)v; return "broken"; }
const char *vpx_codec_err_to_string(vpx_codec_err_t e) { (void)e; return "?"; }
const char *vpx_codec_version_str(void) { return "test"; }

// ---- the game's SDK
typedef struct { uint64_t data, room; int offset, size; } Buffer;
typedef struct { int n; struct { char name[24], text[24]; int v[4]; } e[20]; } MediaData;
static const char *symbols[64];
static int symbol_count, signalled[4], to_sdk, aways, backs;
static char sdk_symbol[128];
static uint64_t sdk_arguments[8];
static const char *missing;
static uint32_t event_types[4];
uint64_t ldr_symbol(const char *name) {
    if (missing && !strcmp(name, missing)) return 0;
    int i = 0;
    while (i < symbol_count && strcmp(symbols[i], name)) i++;
    if (i == symbol_count) symbols[symbol_count++] = name;
    return 0x1000 + 0x10 * (uint64_t)i;
}
const char *hostfn_name(uint64_t a) { return a >= 0x1000 ? symbols[(a - 0x1000) / 0x10] : NULL; }
static int entry_of(MediaData *m, const char *name, int make) {
    for (int i = 0; i < m->n; i++) if (!strcmp(m->e[i].name, name)) return i;
    if (make) strcpy(m->e[m->n].name, name);
    return make ? m->n++ : -1;
}
static void (*during_signal)(void);
uint64_t rt_call(Cpu *c, uint64_t fn, int n, ...) {
    uint64_t a[8] = {0}, r = 0;
    va_list v;
    va_start(v, n);
    for (int i = 0; i < n; i++) a[i] = va_arg(v, uint64_t);
    va_end(v);
    const char *s = hostfn_name(fn), *name = (const char *)(uintptr_t)a[1];
    Buffer *b = (Buffer *)(uintptr_t)a[0];
    MediaData *m = (MediaData *)(uintptr_t)a[0];
    int i;
    if (strstr(s, "SignalEvent")) {
        signalled[(uint32_t *)b - event_types]++;
        if (during_signal) during_signal();
    } else if (strstr(s, "8SetRange")) b->offset = (int)a[1], b->size = (int)a[2];
    else if (strstr(s, "SetDataAnd")) b->data = a[1], b->room = a[2];
    else if (strstr(s, "4Base")) r = b->data;
    else if (strstr(s, "8Capacity")) r = b->room;
    else if (strstr(s, "FindInt32")) { if ((i = entry_of(m, name, 0)) >= 0) *(int *)(uintptr_t)a[2] = m->e[i].v[0]; }
    else if (strstr(s, "FindString")) { if ((i = entry_of(m, name, 0)) >= 0) *(const char **)(uintptr_t)a[2] = m->e[i].text; }
    else if (strstr(s, "SetInt32")) i = entry_of(m, name, 1), m->e[i].v[0] = (int)a[2];
    else if (strstr(s, "7SetRect")) { i = entry_of(m, name, 1); for (int k = 0; k < 4; k++) m->e[i].v[k] = (int)a[2 + k]; }
    else if (strstr(s, "SetString")) i = entry_of(m, name, 1), strcpy(m->e[i].text, (const char *)(uintptr_t)a[2]);
    else to_sdk++, strcpy(sdk_symbol, s), memcpy(sdk_arguments, a, sizeof a), r = 0x99;
    memset(c->x, 0xbb, 18 * sizeof *c->x);       // a call keeps none of these
    return c->x[0] = r;
}
static uint64_t now = 1000000000;
uint64_t kern_now_ns(void) { return now; }
int kern_core_away(void) { atomic_store(&go_on, atomic_load(&held)); return ++aways; }   // who waits lets the decoder go on
void kern_core_back(int *away) { backs += *away > 0; }
static int kernel_blocks;
void *mem_kernel_alloc(uint64_t n, uint64_t align) { (void)align; kernel_blocks++; return malloc(n); }
void mem_kernel_free(void *p, uint64_t n) { (void)n; kernel_blocks--; free(p); }
static const char *pace, *host, *shape = "keep";
static unsigned output[2] = {1280, 640};
const char *cfg_get(const char *n) { return !strcmp(n, "TOTK_MOVIE_PACE") ? pace : !strcmp(n, "TOTK_MOVIE_HOST") ? host : NULL; }
const char *cfg_value(const char *n) { return !strcmp(n, "TOTK_MOVIE_ASPECT") ? shape : ""; }
void res_wanted(unsigned out[2]) { memcpy(out, output, sizeof output); }

// ---- the module, its functions called by the game's names
static struct { const char *symbol; GuestFn fn; } entries[32];
static int entry_count;
#undef HOST_OVERRIDE
#define HOST_OVERRIDE(s, f) __attribute__((constructor)) static void RT_CAT(add_, __COUNTER__)(void) { entries[entry_count].symbol = s; entries[entry_count++].fn = f; } struct RT_CAT(unused_, __LINE__)
#include MODULE

static Cpu cpu;
static uint32_t call_entry(const char *symbol, int n, const uint64_t *x) {
    for (int i = 0; i < entry_count; i++)
        if (!strcmp(entries[i].symbol + strlen("_ZN5movie7Decoder"), symbol)) {
            for (int k = 0; k < 8; k++) cpu.x[k] = k < n ? x[k] : 0x7000 + (uint64_t)k;
            cpu.pc = ldr_symbol(entries[i].symbol);
            entries[i].fn(&cpu);
            return (uint32_t)cpu.x[0];
        }
    printf("no entry %s\n", symbol);
    exit(1);
}
static uint64_t object[4], other[4], events[4];
#define CALL_ON(o, symbol, ...) ({ const uint64_t x_[] = {AT(o), ##__VA_ARGS__}; call_entry(symbol, sizeof x_ / sizeof *x_, x_); })
#undef CALL
#define CALL(symbol, ...) CALL_ON(object, symbol, ##__VA_ARGS__)
#define NEW_KIND(o, type, format, mode) CALL_ON(o, "C1ENS_11DecoderTypeENS_19DecoderOutputFormatENS_11DecoderModeEi", type, format, mode, 0)
#define NEW() NEW_KIND(object, 3, 4, 1)
#define START() CALL("5StartEv")

static void settle(void) {                       // until the thread has nothing to do
    Movie *m = use(AT(object));
    for (int busy = 1; m && busy;) {
        plat_mutex_lock(&m->lock);
        busy = m->decoding || can_decode(m);
        plat_mutex_unlock(&m->lock);
        sched_yield();
    }
    if (m) let_go(m);
}
static int told(int which) { const int n = signalled[which]; signalled[which] = 0; return n; }
static uint32_t configure_as(const char *type, int w, int h) {
    MediaData m = {3, {{"mime", "", {0}}, {"width", "", {w}}, {"height", "", {h}}}};
    if (type) strcpy(m.e[0].text, type);
    else strcpy(m.e[0].name, "none");
    return CALL("9ConfigureEPNS_9MediaDataE", AT(&m));
}
#define CONFIGURE() configure_as("video/x-vnd.on2.vp9", 64, 32)
static int32_t get_empty(int *more) {
    int32_t i[2] = {7, 7};
    const uint32_t r = CALL("23AcquireInputBufferIndexEPiS1_", AT(&i[0]), AT(&i[1]));
    CHECK(r == 0 ? i[0] >= 0 : r == NO_BUFFER && i[0] == -1 && i[1] == 0, "%#x: %d, %d", r, i[0], i[1]);
    if (more) *more = i[1];
    return i[0];
}
static uint32_t send_as(int number, int offset, int size, int64_t time, unsigned flags) {
    return CALL("24SendInputBufferForDecodeEiiilj", (uint64_t)number, (uint64_t)offset, (uint64_t)size, (uint64_t)time, flags);
}
static uint32_t send(int pictures, int brightness, int trouble, int64_t time, unsigned flags) {   // and lets it be decoded
    const int i = get_empty(NULL);
    Buffer b = {0};
    if (i < 0) return NO_BUFFER;
    SAME(CALL("14GetInputBufferEiPNS_6BufferE", (uint64_t)i, AT(&b)), 0);
    memcpy((uint8_t *)(uintptr_t)b.data + 5, (uint8_t[]){(uint8_t)pictures, (uint8_t)brightness, (uint8_t)trouble}, 3);
    const uint32_t r = send_as(i, 5, pictures < 0 ? 0 : 3, time, flags);
    if (!(trouble & HOLDS)) settle();
    return r;
}
typedef struct { int32_t number, more; int64_t time; uint32_t flags, status; } Got;
static Got get(void) {
    Got g = {7, 7, 7, 7, 0};
    g.status = CALL("24AcquireOutputBufferIndexEPiPlPjS1_", AT(&g.number), AT(&g.time), AT(&g.flags), AT(&g.more));
    return g;
}
static uint32_t release(int number) { return CALL("24ReleaseOutputBufferIndexEi", (uint64_t)number); }
static void draw(int64_t after_us) { now += (uint64_t)after_us * 1000; movie_tick(&cpu); settle(); }
static int brightness_of(int number) {
    static uint8_t to[64 * 32 * 3 / 2 + 1];
    Buffer b = {AT(to), sizeof to - 1, 9, 9};
    to[sizeof to - 1] = 0xee;
    SAME(CALL("15GetOutputBufferEiPNS_6BufferE", (uint64_t)number, AT(&b)), 0);
    CHECK(b.offset == 0 && b.size == 64 * 32 * 3 / 2 && to[sizeof to - 1] == 0xee, "offset %d size %d", b.offset, b.size);
    CHECK(to[64 * 32] == to[0] + 1 && to[64 * 32 + 1] == to[0] + 2 && to[64 * 32 - 1] == to[0], "the colours are %d, %d for %d", to[64 * 32], to[64 * 32 + 1], to[0]);
    return to[0];
}

static void begin(void) {                        // a started movie, its events attached and all quiet
    NEW();
    for (int i = 0; i < 4; i++) events[i] = AT(&event_types[i]);
    CALL("20RegisterClientEventsEPNS_13DecoderEventsE", AT(events));
    SAME(CONFIGURE(), 0);
    SAME(START(), 0);
    memset(signalled, 0, sizeof signalled);
}
static void finish(void) {
    CALL("D2Ev");
    CHECK(!vpx_open_now && !kernel_blocks && !atomic_load(&threads), "left: %d libvpx, %d blocks, %d threads", vpx_open_now, kernel_blocks, atomic_load(&threads));
    CHECK(!object[1] && !movie_playing(), "the object is empty");
}

static void kinds(void) {
    missing = "_ZTVN5movie7DecoderE";
    CHECK(FATAL(sdk(SIGNAL)) && strstr(fatal_text, missing), "an SDK without a function: %s", fatal_text);
    missing = NULL;
    static const int kind[][3] = {{1, 4, 1}, {3, 4, 0}, {3, 4, 1}};
    for (int i = 0; i < 3; i++) {
        host = i == 2 ? "0" : NULL;
        to_sdk = 0;
        SAME(NEW_KIND(object, kind[i][0], kind[i][1], kind[i][2]), 0x99);
        CHECK(to_sdk == 1 && strstr(sdk_symbol, "DecoderC1") && sdk_arguments[0] == AT(object) && sdk_arguments[3] == (uint64_t)kind[i][2] && sdk_arguments[7] == 0x7007, "left to the SDK with its arguments");
        CHECK(!movie_playing(), "not ours");
    }
    host = "1";
    static const char *const calls[] = {"9ConfigureEPNS_9MediaDataE", "5StartEv", "12GetLastErrorEv", "D2Ev", "D1Ev", "D0Ev"};
    for (int i = 0; i < 6; i++) {
        SAME(CALL(calls[i], 5), 0x99);
        CHECK(strstr(sdk_symbol, calls[i]) && sdk_arguments[0] == AT(object) && sdk_arguments[1] == 5, "%s", sdk_symbol);
    }
    to_sdk = 0;
    NEW();
    CHECK(object[0] == ldr_symbol("_ZTVN5movie7DecoderE") + 0x10 && object[1] && movie_playing() && !to_sdk, "our own");
    CHECK(FATAL(NEW()) && strstr(fatal_text, "already"), "twice: %s", fatal_text);
    plat_mutex_unlock(&all.lock);
    NEW_KIND(other, 3, 4, 1);
    CHECK(other[1] && other[1] != object[1], "a second one");
    CALL_ON(other, "D1Ev");
    CHECK(!other[1] && movie_playing() && !to_sdk, "one of two");
    CALL("D0Ev");
    CHECK(to_sdk == 1 && strstr(sdk_symbol, "D0Ev") && sdk_arguments[0] == AT(object) && !object[1] && !movie_playing(), "the SDK frees the object");
    static uint64_t many[17][2];
    for (int i = 0; i < 16; i++) NEW_KIND(many[i], 3, 4, 1);
    CHECK(FATAL(NEW_KIND(many[16], 3, 4, 1)), "more than 16");
    plat_mutex_unlock(&all.lock);
    for (int i = 0; i < 16; i++) CALL_ON(many[i], "D2Ev");
    SAME(atomic_load(&threads), 0);
}

static void before_the_start(void) {
    NEW();
    SAME(START(), NOT_CONFIGURED);
    SAME(CALL("9ConfigureEPNS_9MediaDataE", 0), NO_ARGUMENT);
    SAME(configure_as("video/avc", 64, 32), UNSUPPORTED);
    SAME(configure_as(NULL, 64, 32), UNSUPPORTED);
    static const int sizes[][2] = {{0, 32}, {64, 0}, {-2, 32}, {64, -2}, {63, 32}, {64, 31}, {8194, 32}, {64, 8194}};
    for (int i = 0; i < 8; i++) SAME(configure_as("video/x-vnd.on2.vp9", sizes[i][0], sizes[i][1]), UNSUPPORTED);
    MediaData m = {0};
    int32_t size[2] = {7, 7};
    SAME(CALL("15GetOutputFormatEPNS_9MediaDataE", AT(&m)), FAILED);
    SAME(CALL("19GetOutputBufferSizeEPiS1_", AT(&size[0]), AT(&size[1])), 0);
    CHECK(size[0] == 0 && size[1] == 1, "%d, %d", size[0], size[1]);
    SAME(get_empty(NULL), -1);
    SAME(CONFIGURE(), 0);
    CHECK(vpx_open_now == 1 && vpx_threads == 4 && kernel_blocks == 4, "ready");
    SAME(CALL("19GetOutputBufferSizeEPiS1_", AT(&size[0]), AT(&size[1])), 0);
    SAME(size[0], 64 * 32 * 3 / 2);
    SAME(CALL("19GetOutputBufferSizeEPiS1_", 0, AT(&size[1])), NO_ARGUMENT);
    SAME(CALL("19GetOutputBufferSizeEPiS1_", AT(&size[0]), 0), NO_ARGUMENT);
    SAME(CALL("15GetOutputFormatEPNS_9MediaDataE", 0), NO_ARGUMENT);
    SAME(CALL("15GetOutputFormatEPNS_9MediaDataE", AT(&m)), 0);
    static const struct { const char *name; int v[4]; } want[] = {{"width", {64}}, {"height", {32}}, {"stride", {64}}, {"slice-height", {32}}, {"color-format", {21}}, {"crop", {0, 0, 63, 31}}, {"crop-width", {64}},
        {"crop-height", {32}}, {"nv12-y-stride", {64}}, {"nv12-uv-stride", {64}}, {"nv12-y-offset", {0}}, {"nv12-uv-offset", {64 * 32}}};
    SAME(m.n, 13);
    for (int i = 0; i < 12; i++) {
        const int e = entry_of(&m, want[i].name, 0);
        CHECK(e >= 0 && !memcmp(m.e[e].v, want[i].v, sizeof want[i].v), "%s", want[i].name);
    }
    CHECK(!strcmp(m.e[entry_of(&m, "mime", 1)].text, "video/raw"), "the type");
    SAME(get_empty(NULL), -1);                   // not started
    SAME(CONFIGURE(), 0);                        // again
    CHECK(vpx_open_now == 1 && kernel_blocks == 4, "the first ones are gone");
    finish();
    NEW_KIND(object, 3, 5, 1);
    SAME(CONFIGURE(), UNSUPPORTED);
    finish();
}

static void inputs(void) {
    begin();
    CALL("5StartEv");
    SAME(told(INPUT_READY), 1);
    int32_t x[2];
    SAME(CALL("23AcquireInputBufferIndexEPiS1_", 0, AT(&x[1])), NO_ARGUMENT);
    SAME(CALL("23AcquireInputBufferIndexEPiS1_", AT(&x[0]), 0), NO_ARGUMENT);
    Buffer b = {5, 5, 5, 5};
    for (int i = 0; i < 4; i++) {
        int more = 9;
        SAME(get_empty(&more), i);
        SAME(more, 3 - i);
        SAME(CALL("14GetInputBufferEiPNS_6BufferE", (uint64_t)i, AT(&b)), 0);
        CHECK(b.data && b.room == INPUT_BYTES && b.offset == 0 && b.size == INPUT_BYTES, "buffer %d", i);
        memset((void *)(uintptr_t)b.data, 0, INPUT_BYTES);
    }
    SAME(get_empty(NULL), -1);
    for (int i = -1; i < 5; i += 5) {
        SAME(CALL("14GetInputBufferEiPNS_6BufferE", (uint64_t)i, AT(&b)), FAILED);
        CHECK(!b.data && !b.room && !b.size, "no such buffer");
        SAME(send_as(i, 0, 3, 0, 0), FAILED);
    }
    SAME(CALL("14GetInputBufferEiPNS_6BufferE", 0, 0), NO_ARGUMENT);
    SAME(send_as(2, -1, 3, 0, 0), FAILED);
    SAME(send_as(2, 0, -3, 0, 0), FAILED);
    SAME(send_as(2, INPUT_BYTES - 2, 3, 0, 0), FAILED);
    SAME(send_as(2, 0x7ffffff0, 0x7ffffff0, 0, 0), FAILED);
    SAME(send_as(2, INPUT_BYTES - 3, 3, 0, 0), 0);
    settle();
    SAME(told(INPUT_READY), 0);
    SAME(send_as(2, 0, 3, 0, 0), FAILED);        // the game does not have it now
    SAME(told(INPUT_READY), 1);
    SAME(send_as(0, 0, 0, 0, 0), 0);             // nothing in it
    settle();
    SAME(get_empty(NULL), 2);
    SAME(get_empty(NULL), 0);
    SAME(CALL("5FlushEv"), 0);
    SAME(send_as(1, 0, 3, 0, 0), FAILED);        // a flush takes them all back
    SAME(get_empty(NULL), 0);
    finish();
}

static void pictures(void) {
    begin();
    SAME(send(1, 50, 0, 1000, 0), 0);
    SAME(get().status, NO_FRAME);
    CHECK(told(FORMAT_KNOWN) == 1 && told(INPUT_READY) == 1 && !told(FRAME_READY), "the first picture's events");
    draw(0);
    SAME(told(FRAME_READY), 1);
    Got g = get();
    CHECK(!g.status && g.time == 1000 && !g.flags && !g.more, "%#x, %lld", g.status, (long long)g.time);
    SAME(brightness_of(g.number), 50);
    SAME(get().status, NO_FRAME);

    int32_t n[4];
    SAME(CALL("24AcquireOutputBufferIndexEPiPlPjS1_", 0, AT(n), AT(n), AT(n)), NO_ARGUMENT);
    SAME(CALL("24AcquireOutputBufferIndexEPiPlPjS1_", AT(n), 0, AT(n), AT(n)), NO_ARGUMENT);
    SAME(CALL("24AcquireOutputBufferIndexEPiPlPjS1_", AT(n), AT(n), 0, AT(n)), NO_ARGUMENT);
    SAME(CALL("24AcquireOutputBufferIndexEPiPlPjS1_", AT(n), AT(n), AT(n), 0), NO_ARGUMENT);
    MediaData m = {0};
    Buffer small = {AT(object), 64 * 32 * 3 / 2 - 1, 9, 9}, none = {0, 1 << 20, 9, 9};
#define FRAME(i, b, d) CALL("15GetOutputBufferEiPNS_6BufferEPNS_9MediaDataE", (uint64_t)(i), AT(b), AT(d))
    SAME(CALL("15GetOutputBufferEiPNS_6BufferE", (uint64_t)g.number, 0), NO_ARGUMENT);
    SAME(CALL("15GetOutputBufferEiPNS_6BufferE", (uint64_t)g.number, AT(&small)), FAILED);
    SAME(small.size, 0);
    SAME(CALL("15GetOutputBufferEiPNS_6BufferE", (uint64_t)g.number, AT(&none)), FAILED);
    SAME(FRAME(g.number, 0, 0), NO_ARGUMENT);
    SAME(FRAME(g.number, 0, &m), 0);
    SAME(m.n, 13);
    m.n = 0;
    SAME(CALL("21GetOutputBufferFormatEiPNS_9MediaDataE", (uint64_t)g.number, 0), NO_ARGUMENT);
    SAME(CALL("21GetOutputBufferFormatEiPNS_9MediaDataE", (uint64_t)g.number, AT(&m)), 0);
    SAME(m.n, 13);
    static uint8_t to[64 * 32 * 3 / 2];
    Buffer b = {AT(to), sizeof to, 9, 9};
    m.n = 0;
    SAME(FRAME(g.number, &b, &m), 0);
    CHECK(m.n == 13 && b.size == sizeof to && to[0] == 50, "both at once");
    b.size = 9;
    m.n = 0;
    for (int i = -1; i < 9; i++)
        if (i != g.number) {
            CHECK(FRAME(i, &b, &m) == FAILED && !m.n && b.size == 9, "frame %d is not the game's", i);
            CHECK(FRAME(i, &b, 0) == FAILED && b.size == 0, "frame %d is not the game's", i);
            b.size = 9;
            SAME(release(i), FAILED);
        }
    SAME(release(g.number), 0);
    SAME(release(g.number), FAILED);

    send(1, 60, 0, 34333, 0);
    draw(33333);
    CHECK(!told(FORMAT_KNOWN), "told once");
    release(get().number);
    log_text[0] = 0;
    send(3, 70, 0, 67666, 0);                    // several pictures: the first counts
    CHECK(log_has("3 pictures"), "in the log");
    draw(33333);
    g = get();
    SAME(brightness_of(g.number), 70);
    release(g.number);
    for (int i = 0; i < 9; i++) SAME(send(0, 80, 0, 90000, 0), 0);   // none that is shown
    SAME(get_empty(NULL) >= 0, 1);
    send(1, 90, FAILS, 95000, 0);
    CHECK(log_has("cannot decode 3 bytes at 95000 us: broken"), "in the log");
    SAME(CALL("12GetLastErrorEv"), FAILED);
    SAME(told(TROUBLE), 1);
    SAME(CONFIGURE() | START(), 0);              // a new movie: the error is forgotten, the format told again
    SAME(CALL("12GetLastErrorEv"), 0);
    send(1, 90, FAILS, 0, 0);
    send(1, 90, 0, 0, 0);
    draw(0);
    SAME(told(FORMAT_KNOWN), 1);
    SAME(CALL("5ResetEv"), 0);
    SAME(CALL("12GetLastErrorEv"), 0);
    finish();

    for (int odd = OTHER_SIZE; odd <= OTHER_FORMAT; odd *= 2) {
        NEW();
        CONFIGURE();
        Movie *mo = use(AT(object));
        Decoded d = {.pictures = 1, .odd = 1};
        plat_mutex_lock(&mo->lock);
        CHECK(FATAL(take_picture(mo, &mo->input[0], 0, d)), "another kind of picture stops the game");
        mo->fit = movie_fit_new(64, 32, 0, 0);
        memcpy(mo->input[0].data, (uint8_t[]){1, 1, (uint8_t)odd}, 3);
        mo->input[0].size = 3;
        SAME(decode(mo, &mo->input[0], mo->frame[0].data).odd, 1);
        plat_mutex_unlock(&mo->lock);
        let_go(mo);
        finish();
    }
}

static void many_frames(void) {                  // eight frames, then the thread waits for the game
    begin();
    for (int i = 0; i < 8; i++) SAME(send(1, 20 + i, 0, i, 0), 0);
    for (int i = 0; i < 4; i++) SAME(send(1, 30 + i, 0, 8 + i, i == 3 ? LAST : 0), 0);
    SAME(get_empty(NULL), -1);
    pace = "0";
    draw(0);
    pace = NULL;
    SAME(told(FRAME_READY), 1);
    int number[8];
    for (int i = 0; i < 8; i++) {
        const Got g = get();
        CHECK(!g.status && g.time == i && g.more == 7 - i, "frame %d: %lld, %d more", i, (long long)g.time, g.more);
        SAME(brightness_of(number[i] = g.number), 20 + i);
    }
    for (int i = 0; i < 3; i++) SAME(release(number[7 - i]), 0);
    settle();
    CHECK(get_empty(NULL) >= 0, "a buffer is free again");
    pace = "0";
    draw(0);
    pace = NULL;
    for (int i = 0; i < 3; i++) {
        const Got g = get();
        CHECK(!g.status && g.time == 8 + i, "frame %d", 8 + i);
        SAME(brightness_of(number[7 - i] = g.number), 30 + i);
    }
    release(number[0]);                          // one is not enough for the last picture and the end
    settle();
    draw(0);
    SAME(get().status, NO_FRAME);
    release(number[1]);
    settle();
    draw(0);
    Got g = get();
    CHECK(!g.status && g.time == 11 && !g.flags, "the last picture");
    draw(0);
    g = get();
    CHECK(!g.status && g.time == 11 && g.flags == LAST, "the end");
    Buffer b = {0, 0, 9, 9};
    SAME(CALL("15GetOutputBufferEiPNS_6BufferE", (uint64_t)g.number, AT(&b)), 0);
    SAME(b.size, 0);
    told(INPUT_READY);
    const int empty = get_empty(NULL);
    SAME(send_as(empty, 0, 3, 50, LAST), 0);     // after the end nothing is decoded
    SAME(send_as(empty, 0, 3, 50, 0), FAILED);
    SAME(told(INPUT_READY), 1);
    settle();
    draw(100000);
    SAME(get().status, NO_FRAME);
    SAME(CALL("5FlushEv"), 0);
    SAME(send(1, 99, 0, 5, 0), 0);               // from elsewhere in the movie
    draw(0);
    g = get();
    CHECK(!g.status && g.time == 5 && brightness_of(g.number) == 99, "after a flush");
    finish();
    begin();
    SAME(send(-1, 0, 0, 77, LAST), 0);           // the end alone
    draw(0);
    g = get();
    CHECK(!g.status && g.time == 77 && g.flags == LAST, "an end without a picture");
    CALL("5FlushEv");
    for (int i = 0; i < 8; i++) send(1, i, 0, 0, 0);
    draw(0);
    told(INPUT_READY);
    send(-1, 0, 0, 0, 0);                        // nothing in it: needs no frame
    draw(0);
    SAME(told(INPUT_READY), 1);
    CALL("5FlushEv");
    send(1, 1, 0, 0, 0);
    draw(0);
    release(get().number);
    send(-1, 0, 0, 500000, LAST);
    draw(0);
    SAME(get().flags, LAST);                     // the end does not wait for its time
    finish();
}

static int next_time(void) {                     // of the frame that is due, -1 for none; gives it back
    const Got g = get();
    if (!g.status) release(g.number);
    return g.status ? -1 : (int)g.time;
}
static void keeping_time(void) {
    enum { P = 30000 };
    begin();
    draw(0);
    SAME(next_time(), -1);
    for (int i = 0; i < 6; i++) send(1, i, 0, 500000 + i * P, 0);
    static const struct { int wait, time; } at[] = {{0, 0}, {P / 2, -1}, {P / 2 - 1, -1}, {1, 1}, {P, 2}, {P + P / 2, 3}, {0, -1}, {P / 2, 4}, {P / 2, -1}, {P / 2, 5}, {9 * P, -1}};
    for (int i = 0; i < 11; i++) {
        draw(at[i].wait);
        const int t = next_time();
        CHECK(t == (at[i].time < 0 ? -1 : 500000 + at[i].time * P), "picture %d shows %d, wanted frame %d", i, t, at[i].time);
    }
    CALL("5FlushEv");
    for (int i = 0; i < 6; i++) send(1, i, 0, i * P, i == 5 ? LAST : 0);
    draw(1);                                     // counted anew
    SAME(next_time(), 0);
    draw(P + 3 * P / 2);                         // frame 1 is one and a half frames late: still shown
    SAME(next_time(), P);
    draw(P + 1);                                 // 3.5 frames: 2 is more than that late, 3 is not
    SAME(next_time(), 3 * P);
    draw(5 * P);                                 // 4 is late, but the last picture's successor is the end
    SAME(next_time(), 5 * P);
    draw(0);
    Got g = get();
    CHECK(g.flags == LAST, "the end at once");
    log_text[0] = 0;
    CALL("4StopEv");
    CHECK(log_has("stopped after 12 frames"), "in the log");
    SAME(START(), NOT_CONFIGURED);
    int32_t size[2];
    CALL("19GetOutputBufferSizeEPiS1_", AT(&size[0]), AT(&size[1]));
    SAME(size[0], 0);
    CALL("5FlushEv");
    SAME(vpx_open_now, 0);
    SAME(CONFIGURE(), 0);
    START();
    for (int i = 0; i < 3; i++) send(1, i, 0, (int[]){100000, 90000, 200000}[i], 0);
    draw(0);
    SAME(next_time(), 100000);
    draw(0);                                     // an earlier time than the first counts as the first's
    SAME(next_time(), 90000);
    draw(99999);
    SAME(next_time(), -1);
    draw(1);
    SAME(next_time(), 200000);
    CALL("5FlushEv");
    for (int i = 0; i < 4; i++) send(1, i, 0, (int[]){0, 900000, 30000, 60000}[i], 0);
    draw(0);
    SAME(next_time(), 0);
    draw(30000);                                 // the next one's time is here first
    SAME(next_time(), 30000);
    CALL("5FlushEv");
    for (int i = 0; i < 3; i++) send(1, i, 0, (int[]){0, 500000, 30000}[i], 0);
    draw(0);
    SAME(next_time(), 0);
    draw(600000);                                // both are late: the one with the later time goes
    SAME(next_time(), 30000);
    CALL("5FlushEv");
    for (int i = 0; i < 3; i++) send(1, i, 0, (int[]){100000, 40000, 130000}[i], 0);
    draw(0);
    SAME(next_time(), 100000);
    draw(46000);                                 // late counted from the first frame's time, not from its own
    SAME(next_time(), 130000);
    CALL("5FlushEv");
    send(1, 0, 0, 0, 0);
    draw(0);
    SAME(next_time(), 0);
    for (int i = 1; i < 10; i++) {               // frames that are left out are used again
        send(1, 0, 0, (2 * i - 1) * P, 0);
        send(1, 0, 0, 2 * i * P, 0);
        draw(2 * P + (i == 1) * P);
        SAME(next_time(), 2 * i * P);
    }
    finish();
}

static void shapes(void) {
    static const struct { const char *shape; unsigned out[2]; int black; } s[] = {{"keep", {128, 32}, 1}, {"stretch", {128, 32}, 0}, {"keep", {64, 32}, 0}, {"keep", {0, 0}, 0}};
    for (int i = 0; i < 4; i++) {
        shape = s[i].shape;
        memcpy(output, s[i].out, sizeof output);
        begin();
        output[0] = 1;                           // counts from the next start on
        START();
        send(1, 100, 0, 0, 0);
        draw(0);
        const Got g = get();
        static uint8_t to[64 * 32 * 3 / 2];
        Buffer b = {AT(to), sizeof to, 0, 0};
        CALL("15GetOutputBufferEiPNS_6BufferE", (uint64_t)g.number, AT(&b));
        CHECK(to[0] == (s[i].black ? 16 : 100) && to[32] == 100, "%s on %ux%u: %d, %d", s[i].shape, s[i].out[0], s[i].out[1], to[0], to[32]);
        finish();
    }
    shape = "keep";
    memcpy(output, (unsigned[]){1280, 640}, sizeof output);
}

static void while_decoding(void) {               // calls that come while a frame is being decoded wait for it
    static const char *const calls[] = {"4StopEv", "5ResetEv", "5FlushEv", "D2Ev"};
    for (int i = 0; i < 4; i++) {
        begin();
        send(1, 1, HOLDS, 0, 0);
        send(1, 2, HOLDS, 0, 0);
        while (!atomic_load(&held)) sched_yield();
        const int before = aways, opened = vpx_opened;
        CALL(calls[i]);
        CHECK(aways == before + 1 && backs == aways, "%s gives the core to others", calls[i]);
        SAME(vpx_opened - opened, i == 2);
        CHECK(!atomic_load(&held), "%s: the second one is not begun", calls[i]);
        draw(0);
        if (i == 3) {
            CHECK(!object[1] && !atomic_load(&threads) && !vpx_open_now && !kernel_blocks, "destroyed");
            continue;
        }
        SAME(get().status, NO_FRAME);
        SAME(get_empty(NULL), i == 2 ? 0 : -1);
        if (i != 2) SAME(CONFIGURE() | START(), 0);
        send(1, 3, 0, 0, 0);
        draw(0);
        const Got g = get();
        CHECK(!g.status && brightness_of(g.number) == 3, "%s: goes on", calls[i]);
        finish();
    }
}

static void *destroys(void *own) { (void)own; static Cpu mine; mine.x[0] = AT(object); destruct(&mine); return NULL; }
static void while_in_use(void) {                 // a decoder that a call is inside of is not freed
    begin();
    Movie *m = use(AT(object));
    const int before = aways;
    pthread_t t;
    pthread_create(&t, NULL, destroys, NULL);
    while (*(volatile int *)&aways == before) sched_yield();
    plat_mutex_lock(&all.lock);
    CHECK(m->users == 1 && object[1], "it is still there");
    plat_mutex_unlock(&all.lock);
    nanosleep(&(struct timespec){.tv_nsec = 20000000}, NULL);
    let_go(m);
    pthread_join(t, NULL);
    CHECK(!object[1] && !atomic_load(&threads), "now it is gone");
}

static int woken;
static void game_wakes(void) { woken++; during_signal = NULL; get_empty(NULL); }
static void waking(void) {                       // a woken thread calls back before the signal returns
    begin();
    during_signal = game_wakes;
    START();
    SAME(woken, 1);
    CALL("20RegisterClientEventsEPNS_13DecoderEventsE", 0);
    START();
    SAME(told(INPUT_READY), 1);
    events[INPUT_READY] = 0;
    CALL("20RegisterClientEventsEPNS_13DecoderEventsE", AT(events));
    START();
    SAME(told(INPUT_READY), 0);
    finish();
}

int main(void) {
    kinds();
    before_the_start();
    inputs();
    pictures();
    many_frames();
    keeping_time();
    shapes();
    while_decoding();
    while_in_use();
    waking();
    DONE("movie");
}
