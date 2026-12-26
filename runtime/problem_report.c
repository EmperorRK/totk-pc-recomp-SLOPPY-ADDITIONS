// Problem reports (problem_report.h).
//
// Three rings run while the game does, so a report holds the seconds before the key press:
// - video (only with TOTK_PROBLEM_REC=1): gfx_present.c blits the picture into its small ring PROBLEM_VID_FPS times a
//   second (problem_rec_due); the encoder thread here turns each frame into a JPEG and keeps the last KEEP_S seconds.
//   The JPEG quality follows the frame sizes so that KEEP_S seconds fit VIDEO_BUDGET, Discord's upload limit for the
//   whole zip being 10 MiB.
// - frame times (perf_present, every game frame) and controller input (input.c, when it changes): always, a few
//   hundred KB.
// A request (Ctrl+F8, the menu) starts the report thread: it takes the rings as they are at that moment, asks the next
// present for a full-size screenshot (after the menu has closed, when the menu asked), and writes
// reports/totk-report-<local time>.zip beside totk.exe from memory in one go.
//
// Privacy: the log, the mod names, the system text and the settings go through redact(), which replaces the install and
// home folders, the user and computer names, key files, key-length hex values and e-mail addresses (redact.h). No saves,
// keys or game files are read.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "cfg.h"
#include "host.h"
#include "jpeg_enc.h"
#include "mods.h"
#include "platform/platform.h"
#include "problem_report.h"
#include "redact.h"
#include "report_pack.h"
#include "sysinfo.h"
#include "ui/menu.h"
#include "ui_text.h"

#define KEEP_S 20                                    // seconds of video, frame times and input a report holds
#define KEEP_NS ((uint64_t)KEEP_S * 1000000000ull)
#define VID_PERIOD_NS (1000000000ull / PROBLEM_VID_FPS)
#define VID_MAX (KEEP_S * PROBLEM_VID_FPS + 64)      // frames in the ring
#define ZIP_LIMIT ((9u << 20) + (512u << 10))        // 9.5 MiB: under Discord's 10 MiB with room to spare
#define VIDEO_BUDGET (7u << 20)                      // what the quality control aims the video at (leaving ~1 MiB for audio)
#define AUD_RING_SAMPLES (24000u * (KEEP_S + 4u))    // 24 s of 24 kHz mono int16 (~1.1 MiB, allocated while recording)
#define AUD_MAX_CHUNKS 5120                          // 5 ms audio frames over 24 s
#define FT_MAX 16384                                 // frame-time records: 20 s up to 800 fps
#define IN_MAX 8192                                  // input changes
#define SHOT_WAIT_MS 2000
#define MENU_CLOSE_MS 300

// ---------------------------------------------------------------- the setting (present thread)
static volatile int g_rec_on;
static unsigned g_cfg_seen = ~0u;
static uint64_t g_next_ns;
static volatile int g_enc_started;

static void enc_main(void *arg);

int problem_rec_active(void) { return __atomic_load_n(&g_rec_on, __ATOMIC_ACQUIRE) != 0; }

int problem_rec_due(uint64_t now_ns) {
    unsigned v = cfg_version();
    if (v != g_cfg_seen) {
        g_cfg_seen = v;
        int on = cfg_bool("TOTK_PROBLEM_REC");
        if (on != g_rec_on) rt_log("report: problem recorder %s", on ? "on (last 20 s of video and audio kept)" : "off");
        __atomic_store_n(&g_rec_on, on, __ATOMIC_RELEASE);
        if (on && !g_enc_started) {
            g_enc_started = 1;
            if (!plat_thread_spawn(enc_main, NULL, "problem recorder", 0)) {
                rt_log("report: cannot start the encoder thread; the recorder stays off");
                __atomic_store_n(&g_rec_on, 0, __ATOMIC_RELEASE);
            }
        }
    }
    if (!g_rec_on || now_ns < g_next_ns) return 0;
    // the next frame one period on, or a period from now after a gap (a pause, a loading screen)
    g_next_ns = now_ns - g_next_ns > VID_PERIOD_NS ? now_ns + VID_PERIOD_NS : g_next_ns + VID_PERIOD_NS;
    return 1;
}

// ---------------------------------------------------------------- video ring (encoder thread; g_vid_lock)
typedef struct {
    uint8_t *jpg;
    size_t n;
    int w, h;
    uint64_t t_ns, frame;
} VidFrame;

static PlatMutex g_vid_lock = PLAT_MUTEX_INIT;
static VidFrame g_vid[VID_MAX];
static int g_vid_head, g_vid_n;   // oldest at g_vid_head
static size_t g_vid_bytes;

static void vid_drop_oldest_locked(void) {
    VidFrame *f = &g_vid[g_vid_head];
    g_vid_bytes -= f->n;
    free(f->jpg);
    f->jpg = NULL;
    g_vid_head = (g_vid_head + 1) % VID_MAX;
    g_vid_n--;
}

static void vid_push(const VidFrame *f) {
    plat_mutex_lock(&g_vid_lock);
    while (g_vid_n && (g_vid_n == VID_MAX || f->t_ns - g_vid[g_vid_head].t_ns > KEEP_NS)) vid_drop_oldest_locked();
    g_vid[(g_vid_head + g_vid_n) % VID_MAX] = *f;
    g_vid_n++;
    g_vid_bytes += f->n;
    plat_mutex_unlock(&g_vid_lock);
}

// Moves the ring's frames out (oldest first) and leaves it empty. Returns the count; *out is malloc'd.
static int vid_take(VidFrame **out) {
    plat_mutex_lock(&g_vid_lock);
    int n = g_vid_n;
    VidFrame *v = n ? malloc(sizeof *v * (size_t)n) : NULL;
    if (v)
        for (int i = 0; i < n; i++) v[i] = g_vid[(g_vid_head + i) % VID_MAX], g_vid[(g_vid_head + i) % VID_MAX].jpg = NULL;
    else n = 0;
    if (v || !g_vid_n) g_vid_head = g_vid_n = 0, g_vid_bytes = 0;
    plat_mutex_unlock(&g_vid_lock);
    *out = v;
    return n;
}

// ---------------------------------------------------------------- audio ring (audio render thread; g_aud_lock)
typedef struct { uint64_t t_ns, pos; uint16_t n; } AudChunk;
typedef struct { int16_t *pcm; size_t nsamples; AudChunk *chunks; size_t nchunks; int rate; } AudSnap;

static PlatMutex g_aud_lock = PLAT_MUTEX_INIT;
static int16_t *g_aud_pcm;
static AudChunk *g_aud_chunks;
static uint64_t g_aud_wr, g_aud_chunk_wr;
static int g_aud_rate;

static void aud_clear(void) {
    plat_mutex_lock(&g_aud_lock);
    free(g_aud_pcm);
    free(g_aud_chunks);
    g_aud_pcm = NULL;
    g_aud_chunks = NULL;
    g_aud_wr = g_aud_chunk_wr = 0;
    g_aud_rate = 0;
    plat_mutex_unlock(&g_aud_lock);
}

static float aud_mono_sample(const float *s, int channels) {
    if (channels >= 6) return (s[0] + s[1]) * 0.5f + s[2] * 0.7071f + (s[4] + s[5]) * 0.3536f;
    if (channels >= 2) return (s[0] + s[1]) * 0.5f;
    return s[0];
}

void problem_report_audio(const float *samples, int frames, int channels, int sample_rate, uint64_t now_ns) {
    if (!samples || frames < 2 || channels <= 0 || sample_rate < 2) return;
    int out_rate = sample_rate / 2;
    int16_t mono[512];
    int total_pairs = frames / 2;
    int done = 0;
    while (done < total_pairs) {
        int n = total_pairs - done;
        if (n > 512) n = 512;
        for (int i = 0; i < n; i++) {
            const float *p0 = samples + (size_t)(2 * (done + i)) * (size_t)channels;
            const float *p1 = p0 + channels;
            float x = 0.5f * (aud_mono_sample(p0, channels) + aud_mono_sample(p1, channels));
            if (x > 1.0f) x = 1.0f;
            else if (x < -1.0f) x = -1.0f;
            mono[i] = (int16_t)(x * 32767.0f);
        }
        plat_mutex_lock(&g_aud_lock);
        if (!g_aud_pcm) {
            g_aud_pcm = malloc(sizeof(int16_t) * AUD_RING_SAMPLES);
            g_aud_chunks = malloc(sizeof(AudChunk) * AUD_MAX_CHUNKS);
            if (!g_aud_pcm || !g_aud_chunks) {
                free(g_aud_pcm);
                free(g_aud_chunks);
                g_aud_pcm = NULL;
                g_aud_chunks = NULL;
                plat_mutex_unlock(&g_aud_lock);
                return;
            }
            g_aud_wr = g_aud_chunk_wr = 0;
            g_aud_rate = out_rate;
        } else if (g_aud_rate != out_rate) {
            g_aud_wr = g_aud_chunk_wr = 0;
            g_aud_rate = out_rate;
        }
        uint64_t start = g_aud_wr;
        size_t at = (size_t)(start % AUD_RING_SAMPLES);
        size_t first = AUD_RING_SAMPLES - at;
        if (first > (size_t)n) first = (size_t)n;
        memcpy(g_aud_pcm + at, mono, first * sizeof(int16_t));
        if ((size_t)n > first) memcpy(g_aud_pcm, mono + first, ((size_t)n - first) * sizeof(int16_t));
        g_aud_wr += (uint64_t)n;
        g_aud_chunks[g_aud_chunk_wr % AUD_MAX_CHUNKS] = (AudChunk){now_ns, start, (uint16_t)n};
        g_aud_chunk_wr++;
        plat_mutex_unlock(&g_aud_lock);
        done += n;
    }
}

static void aud_snapshot(uint64_t t0, AudSnap *out) {
    memset(out, 0, sizeof *out);
    plat_mutex_lock(&g_aud_lock);
    if (!g_aud_pcm || !g_aud_chunks || !g_aud_chunk_wr || g_aud_rate <= 0) {
        plat_mutex_unlock(&g_aud_lock);
        return;
    }
    uint64_t oldest_chunk = g_aud_chunk_wr > AUD_MAX_CHUNKS ? g_aud_chunk_wr - AUD_MAX_CHUNKS : 0;
    uint64_t oldest_sample = g_aud_wr > AUD_RING_SAMPLES ? g_aud_wr - AUD_RING_SAMPLES : 0;
    while (oldest_chunk < g_aud_chunk_wr) {
        const AudChunk *c = &g_aud_chunks[oldest_chunk % AUD_MAX_CHUNKS];
        if (c->pos >= oldest_sample && (t0 <= c->t_ns || t0 - c->t_ns <= KEEP_NS + 2000000000ull)) break;
        oldest_chunk++;
    }
    if (oldest_chunk < g_aud_chunk_wr) {
        uint64_t first_pos = g_aud_chunks[oldest_chunk % AUD_MAX_CHUNKS].pos;
        size_t nsamples = (size_t)(g_aud_wr - first_pos);
        size_t nchunks = (size_t)(g_aud_chunk_wr - oldest_chunk);
        int16_t *pcm = malloc(nsamples * sizeof(int16_t));
        AudChunk *chunks = malloc(nchunks * sizeof(AudChunk));
        if (pcm && chunks) {
            size_t at = (size_t)(first_pos % AUD_RING_SAMPLES);
            size_t first = AUD_RING_SAMPLES - at;
            if (first > nsamples) first = nsamples;
            memcpy(pcm, g_aud_pcm + at, first * sizeof(int16_t));
            if (nsamples > first) memcpy(pcm + first, g_aud_pcm, (nsamples - first) * sizeof(int16_t));
            for (size_t i = 0; i < nchunks; i++) {
                chunks[i] = g_aud_chunks[(oldest_chunk + i) % AUD_MAX_CHUNKS];
                chunks[i].pos -= first_pos;
            }
            out->pcm = pcm;
            out->nsamples = nsamples;
            out->chunks = chunks;
            out->nchunks = nchunks;
            out->rate = g_aud_rate;
        } else {
            free(pcm);
            free(chunks);
        }
    }
    plat_mutex_unlock(&g_aud_lock);
}

static void aud_slice(const AudSnap *s, uint64_t t_first, uint64_t t_end, size_t *s0, size_t *s1) {
    *s0 = *s1 = 0;
    if (!s->pcm || !s->nchunks) return;
    size_t i = 0;
    while (i < s->nchunks && s->chunks[i].t_ns < t_first) i++;
    if (i == s->nchunks) return;
    size_t j = i;
    while (j + 1 < s->nchunks && s->chunks[j + 1].t_ns <= t_end) j++;
    if (s->chunks[j].t_ns > t_end && j == i) return;
    *s0 = (size_t)s->chunks[i].pos;
    *s1 = (size_t)(s->chunks[j].pos + s->chunks[j].n);
    if (*s1 > s->nsamples) *s1 = s->nsamples;
}

static void enc_main(void *arg) {
    (void)arg;
    plat_thread_priority(PLAT_PRIO_BELOW_NORMAL);
    uint8_t *rgba = malloc((size_t)PROBLEM_VID_MAX_W * PROBLEM_VID_MAX_H * 4);
    if (!rgba) {
        rt_log("report: no memory for the encoder; the recorder stays off");
        __atomic_store_n(&g_rec_on, 0, __ATOMIC_RELEASE);
        return;
    }
    const size_t target = VIDEO_BUDGET / (KEEP_S * PROBLEM_VID_FPS);   // bytes per frame
    int quality = 70;
    double avg = (double)target;
    uint32_t done = vk_recvid_newest();
    uint64_t enc_ns = 0, encoded = 0, lost = 0;
    for (;;) {
        plat_sleep_ms(15);
        if (!__atomic_load_n(&g_rec_on, __ATOMIC_ACQUIRE)) {   // off: the memory goes back, the next report has no video
            VidFrame *v;
            int n = vid_take(&v);
            for (int i = 0; i < n; i++) free(v[i].jpg);
            free(v);
            aud_clear();
            done = vk_recvid_newest();
            continue;
        }
        uint32_t newest = vk_recvid_newest();
        if (newest - done > PROBLEM_VID_SLOTS) lost += newest - done - PROBLEM_VID_SLOTS, done = newest - PROBLEM_VID_SLOTS;
        while (done != newest) {
            uint32_t seq = ++done;
            VidFrame f = {0};
            if (!vk_recvid_read(seq, rgba, &f.w, &f.h, &f.t_ns, &f.frame)) { lost++; continue; }
            uint64_t t0 = kern_now_ns();
            f.n = jpeg_encode_rgba(rgba, f.w, f.h, (size_t)f.w * 4, quality, &f.jpg);
            enc_ns += kern_now_ns() - t0;
            if (!f.n) continue;
            vid_push(&f);
            // quality follows the sizes: a 5-step move once the running average is 15% off the target
            avg += ((double)f.n - avg) * 0.1;
            if (avg > target * 1.15 && quality > 30) quality -= 5, avg = (double)target;
            else if (avg < target * 0.85 && quality < 85) quality += 5, avg = (double)target;
            if (++encoded == 300)
                rt_log("report: recorder: %.1f ms per frame encoded, quality %d, %llu frames lost to a busy CPU",
                       enc_ns / 1e6 / (double)encoded, quality, (unsigned long long)lost);
        }
    }
}

// ---------------------------------------------------------------- frame times and input (always on)
typedef struct { uint64_t frame, t_ns; uint32_t interval_us, pipe_us, xlate_us; } FtRec;
typedef struct { uint64_t t_ns, buttons; int32_t sl[2], sr[2]; } InRec;

static PlatMutex g_ft_lock = PLAT_MUTEX_INIT, g_in_lock = PLAT_MUTEX_INIT;
static FtRec g_ft[FT_MAX];
static uint64_t g_ft_n;   // written so far
static InRec g_in[IN_MAX];
static uint64_t g_in_n;

void problem_report_frame(uint64_t frame, uint64_t now_ns, uint64_t interval_ns, const uint64_t *wait_ns) {
    // TOTK_PROBLEM_REPORT_AT=<world seconds>: one report then, as Ctrl+F8 would save it (scripted runs, tests)
    static int64_t at_us = -2;
    if (at_us == -2) {
        const char *v = cfg_get("TOTK_PROBLEM_REPORT_AT");
        at_us = v && *v ? (int64_t)(atof(v) * 1e6) : -1;
    }
    if (at_us >= 0 && frame_step_world_us() >= at_us) {
        at_us = -1;
        rt_log("report: problem_report_at reached");
        problem_report_request(0);
    }
    plat_mutex_lock(&g_ft_lock);
    FtRec *r = &g_ft[g_ft_n % FT_MAX];
    r->frame = frame, r->t_ns = now_ns, r->interval_us = (uint32_t)(interval_ns / 1000);
    r->pipe_us = wait_ns ? (uint32_t)(wait_ns[PERF_PIPE] / 1000) : 0;
    r->xlate_us = wait_ns ? (uint32_t)(wait_ns[PERF_XLATE] / 1000) : 0;
    g_ft_n++;
    plat_mutex_unlock(&g_ft_lock);
}

void problem_report_input(uint64_t buttons, const int32_t sl[2], const int32_t sr[2]) {
    enum { STEP = 2048 };   // a stick change smaller than this (of 32767) is not a new record
    plat_mutex_lock(&g_in_lock);
    const InRec *p = g_in_n ? &g_in[(g_in_n - 1) % IN_MAX] : NULL;
    int moved = !p || p->buttons != buttons;
    for (int k = 0; k < 2 && !moved; k++)
        moved = abs(sl[k] - p->sl[k]) > STEP || abs(sr[k] - p->sr[k]) > STEP ||
                ((sl[k] == 0) != (p->sl[k] == 0)) || ((sr[k] == 0) != (p->sr[k] == 0));
    if (moved) {
        InRec *r = &g_in[g_in_n % IN_MAX];
        r->t_ns = kern_now_ns(), r->buttons = buttons;
        r->sl[0] = sl[0], r->sl[1] = sl[1], r->sr[0] = sr[0], r->sr[1] = sr[1];
        g_in_n++;
    }
    plat_mutex_unlock(&g_in_lock);
}

// ---------------------------------------------------------------- text helpers
typedef struct { char *p; size_t n, cap; } Str;

static void s_put(Str *s, const char *d, size_t n) {
    if (s->n + n + 1 > s->cap) {
        size_t cap = s->cap ? s->cap : 4096;
        while (cap < s->n + n + 1) cap *= 2;
        char *p = realloc(s->p, cap);
        if (!p) return;
        s->p = p, s->cap = cap;
    }
    memcpy(s->p + s->n, d, n);
    s->n += n;
    s->p[s->n] = 0;
}

static void s_printf(Str *s, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void s_printf(Str *s, const char *fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    int k = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (k > 0) s_put(s, buf, (size_t)k < sizeof buf ? (size_t)k : sizeof buf - 1);
}

// What redact() takes out besides its own patterns (redact.h): the install folder, the home folder, the user (USERNAME,
// USER and the home folder's own name) and the computer.
static void collect_secrets(void) {
    char v[PLAT_PATH_MAX];
    redact_reset();
    char *cut = plat_exe_path(v, sizeof v) ? plat_last_sep(v) : NULL;
    if (cut) {
        *cut = 0;
        redact_add(v, "<install>");
    }
    const char *homes[] = {"USERPROFILE", "HOME"};
    for (int i = 0; i < 2; i++)
        if (plat_getenv(homes[i], v, sizeof v)) redact_add(v, "<home>");
    if (plat_getenv("USERNAME", v, sizeof v)) redact_add(v, "<user>");
    if (plat_getenv("USER", v, sizeof v)) redact_add(v, "<user>");
    for (int i = 0; i < 2; i++)
        if (plat_getenv(homes[i], v, sizeof v)) {
            char *end = v + strlen(v);
            while (end > v && (end[-1] == '\\' || end[-1] == '/')) *--end = 0;
            char *base = end;
            while (base > v && base[-1] != '\\' && base[-1] != '/') base--;
            redact_add(base, "<user>");
        }
    if (plat_getenv("COMPUTERNAME", v, sizeof v)) redact_add(v, "<computer>");
    if (plat_getenv("HOSTNAME", v, sizeof v)) redact_add(v, "<computer>");
}

static void put_str(void *out, const char *text, size_t n) { s_put(out, text, n); }

static void redact(Str *out, const char *text, size_t n) { redact_text(put_str, out, text, n); }

// The log: whole up to LOG_WHOLE bytes, else its first LOG_HEAD (the start: GPU, mods, settings) and last LOG_TAIL bytes,
// cut at line ends. The log is open for writing all the while (logfile.c log_file_open), so it is read through a shared handle.
static void read_log(Str *out) {
    enum { LOG_WHOLE = 3 << 20, LOG_HEAD = 256 << 10, LOG_TAIL = (3 << 20) - (256 << 10) };
    const char *path = rt_log_path();
    int64_t size = path ? plat_file_size(path) : -1;
    PlatFile *f = size >= 0 ? plat_file_open_shared(path) : NULL;
    char *buf = f ? malloc(LOG_WHOLE + 1) : NULL;
    if (!buf) {
        if (f) plat_file_close(f);
        s_printf(out, "(no log file to read: a run started with 2> writes its log to that file)\n");
        return;
    }
    if (size <= LOG_WHOLE) {
        int64_t n = plat_file_pread(f, buf, (uint32_t)size, 0);
        if (n > 0) redact(out, buf, (size_t)n);
    } else {
        int64_t h = plat_file_pread(f, buf, LOG_HEAD, 0);
        if (h < 0) h = 0;
        while (h && buf[h - 1] != '\n') h--;
        redact(out, buf, (size_t)h);
        int64_t t = plat_file_pread(f, buf, LOG_TAIL, (uint64_t)(size - LOG_TAIL)), skip = 0;
        if (t < 0) t = 0;
        while (skip < t && buf[skip] != '\n') skip++;
        if (skip < t) skip++;
        s_printf(out, "\n[... %lld bytes of the log left out ...]\n\n", (long long)(size - h - (t - skip)));
        redact(out, buf + skip, (size_t)(t - skip));
    }
    plat_file_close(f);
    free(buf);
}

// logs/update-fail.log (update.c, installer/selfupdate.py log_failure), beside the log: why in-game updates failed.
// Capped at 256 KiB by its writers; the last UPD_MAX bytes are taken, from a line start. 0 when there is none.
static int read_update_log(Str *out) {
    enum { UPD_MAX = 256 << 10 };
    const char *log = rt_log_path();
    char path[PLAT_PATH_MAX + 32];
    const char *cut = log ? strrchr(log, '/') : NULL;
    const char *cut2 = log ? strrchr(log, '\\') : NULL;
    if (cut2 > cut) cut = cut2;
    if (!cut || (size_t)(cut - log) + sizeof "/update-fail.log" > sizeof path) return 0;
    snprintf(path, sizeof path, "%.*s/update-fail.log", (int)(cut - log), log);
    uint64_t n = 0;
    char *text = (char *)plat_file_read(path, &n);
    if (!text) return 0;
    size_t from = n > UPD_MAX ? (size_t)n - UPD_MAX : 0;
    while (from && from < n && text[from - 1] != '\n') from++;
    redact(out, text + from, (size_t)n - from);
    free(text);
    return 1;
}

// ---------------------------------------------------------------- the report
static volatile int32_t g_busy;
static volatile int g_from_menu;
static volatile int32_t g_shot_want;      // 1: the next present takes the screenshot
static PlatMutex g_shot_lock = PLAT_MUTEX_INIT;
static uint8_t *g_shot;
static int g_shot_w, g_shot_h, g_shot_done;

int problem_report_busy(void) { return plat_cas32(&g_busy, 0, 0) != 0; }

int problem_report_shot_wanted(void) { return plat_cas32(&g_shot_want, 0, 1) == 1; }

void problem_report_shot(uint8_t *rgba, int w, int h) {
    plat_mutex_lock(&g_shot_lock);
    free(g_shot);
    g_shot = rgba, g_shot_w = w, g_shot_h = h, g_shot_done = 1;
    plat_mutex_unlock(&g_shot_lock);
}

void problem_report_folder(char *out, size_t cap) {
    char exe[PLAT_PATH_MAX];
    char *cut = plat_exe_path(exe, sizeof exe) ? plat_last_sep(exe) : NULL;
    if (cut) {
        *cut = 0;
        snprintf(out, cap, "%s/reports", exe);
    } else {
        snprintf(out, cap, "reports");
    }
}

static const char *const button_names[16] = {"A", "B", "X", "Y", "LCLICK", "RCLICK", "L", "R",
                                             "ZL", "ZR", "PLUS", "MINUS", "LEFT", "UP", "RIGHT", "DOWN"};

static const char g_readme[] =
    "TotK Recomp problem report\n"
    "==========================\n\n"
    "Saved with Ctrl+F8 or the settings menu (F1 > Advanced > Save problem report). Attach this zip to your bug report on\n"
    "Discord or GitHub and say in a sentence what went wrong and when, counted back from the end of the video.\n\n"
    "report.txt        the build, the game version, where the player stood, the mods, the machine and every setting\n"
    "video.avi         the last seconds before the report, 854x480 at 15 frames a second with game audio, without the\n"
    "                  settings menu (only when the problem recorder is on: F1 > Advanced > Problem recorder)\n"
    "video_frames.tsv  each video frame's time before the report and its game frame number\n"
    "screenshot.jpg    the picture at full size when the report was saved\n"
    "frametimes.tsv    every frame of the last seconds: how long it took and how long it waited for shaders\n"
    "inputs.tsv        the controller input of the last seconds, one line per change\n"
    "log.txt           the log of this run (start and end when it is long)\n"
    "update-fail.log   why in-game updates failed, when one ever did (logs/update-fail.log)\n\n"
    "Privacy: in the text files the game folder, your home folder, your user name, the computer name, key files, 32-digit\n"
    "hex values and e-mail addresses are replaced by <install>, <home>, <user>, <computer>, <keys>, <hex32> and <email>.\n"
    "The report holds no keys, saves or game files. The video and the screenshot show the game as you saw it.\n";

static void report_main(void *arg) {
    (void)arg;
    uint64_t t0 = kern_now_ns(), w0 = plat_now_ms();
    plat_thread_priority(PLAT_PRIO_BELOW_NORMAL);
    int from_menu = g_from_menu, rec_on = __atomic_load_n(&g_rec_on, __ATOMIC_ACQUIRE);
    // the moment of the request: the video, audio, frame times and input up to now
    VidFrame *vid;
    int nvid = vid_take(&vid);
    AudSnap aud;
    aud_snapshot(t0, &aud);
    FtRec *ft = malloc(sizeof *ft * FT_MAX);
    InRec *in = malloc(sizeof *in * IN_MAX);
    int nft = 0, nin = 0;
    if (ft) {
        plat_mutex_lock(&g_ft_lock);
        uint64_t first = g_ft_n > FT_MAX ? g_ft_n - FT_MAX : 0;
        for (uint64_t i = first; i < g_ft_n; i++)
            if (t0 - g_ft[i % FT_MAX].t_ns <= KEEP_NS) ft[nft++] = g_ft[i % FT_MAX];
        plat_mutex_unlock(&g_ft_lock);
    }
    if (in) {
        plat_mutex_lock(&g_in_lock);
        uint64_t first = g_in_n > IN_MAX ? g_in_n - IN_MAX : 0;
        for (uint64_t i = first; i < g_in_n; i++)
            if (t0 - g_in[i % IN_MAX].t_ns <= KEEP_NS) in[nin++] = g_in[i % IN_MAX];
        plat_mutex_unlock(&g_in_lock);
    }
    float pos[3];
    int has_pos = frame_step_player_pos(pos);
    int64_t world_us = frame_step_world_us();

    // the screenshot: after the menu has closed when it asked; the next present takes it
    if (from_menu) plat_sleep_ms(MENU_CLOSE_MS);
    plat_mutex_lock(&g_shot_lock);
    free(g_shot);
    g_shot = NULL, g_shot_done = 0;
    plat_mutex_unlock(&g_shot_lock);
    plat_xchg32(&g_shot_want, 1);
    uint8_t *shot = NULL;
    int shot_w = 0, shot_h = 0;
    for (int waited = 0; waited < SHOT_WAIT_MS; waited += 10) {
        plat_mutex_lock(&g_shot_lock);
        int done = g_shot_done;
        if (done) shot = g_shot, shot_w = g_shot_w, shot_h = g_shot_h, g_shot = NULL;
        plat_mutex_unlock(&g_shot_lock);
        if (done) break;
        plat_sleep_ms(10);
    }
    plat_xchg32(&g_shot_want, 0);   // a minimized window presents nothing: no screenshot
    menu_toast(UI_REPORT_TOAST_SAVING, 3000);

    collect_secrets();
    struct tm now;
    plat_local_time(&now);
    char stamp[32];
    snprintf(stamp, sizeof stamp, "%04d%02d%02d-%02d%02d%02d", now.tm_year + 1900, now.tm_mon + 1, now.tm_mday, now.tm_hour,
             now.tm_min, now.tm_sec);

    // report.txt
    Str rep = {0}, sys = {0};
    s_printf(&rep, "# TotK Recomp problem report\nreport_format: 1\nsaved: %04d-%02d-%02d %02d:%02d:%02d (local time)\n",
             now.tm_year + 1900, now.tm_mon + 1, now.tm_mday, now.tm_hour, now.tm_min, now.tm_sec);
    s_printf(&rep, "build: %s\ngame_version: %d.%d.%d\ntrigger: %s\n", rt_port_version, rt_game_version / 100,
             rt_game_version / 10 % 10, rt_game_version % 10, from_menu ? "settings menu" : "Ctrl+F8");
    s_printf(&rep, "problem_recorder: %s\n", rec_on ? "on" : "off (no video: turn it on in F1 > Advanced)");
    if (has_pos) s_printf(&rep, "player_position: %.2f %.2f %.2f\n", pos[0], pos[1], pos[2]);
    else s_printf(&rep, "player_position: unavailable\n");
    if (world_us >= 0) s_printf(&rep, "world_clock_s: %.1f\n", world_us / 1e6);
    s_printf(&rep, "\n## Mods (top of the order first)\n");
    int nmods = mods_count();
    if (!nmods) s_printf(&rep, "none\n");
    for (int i = 0; i < nmods; i++) {
        const ModInfo *m = mods_at(i);
        if (!m) continue;
        redact(&rep, m->name, strlen(m->name));
        s_printf(&rep, ": %s\n", m->enabled ? "on" : "off");
    }
    s_printf(&rep, "\n## System and settings\n");
    char *si = malloc(32768);
    int sin = si ? sysinfo_text(si, 32768) : 0;
    if (sin > 0) redact(&sys, si, (size_t)sin);
    free(si);
    if (sys.p) s_put(&rep, sys.p, sys.n);

    // frametimes.tsv, inputs.tsv: times in ms before the request (negative)
    Str fts = {0}, ins = {0}, vfs = {0}, log = {0};
    s_printf(&fts, "frame\tt_ms\tinterval_ms\tshader_pipeline_wait_ms\tshader_translate_wait_ms\n");
    for (int i = 0; i < nft; i++)
        s_printf(&fts, "%llu\t%.1f\t%.2f\t%.2f\t%.2f\n", (unsigned long long)ft[i].frame,
                 ((double)ft[i].t_ns - (double)t0) / 1e6, ft[i].interval_us / 1000.0, ft[i].pipe_us / 1000.0,
                 ft[i].xlate_us / 1000.0);
    s_printf(&ins, "t_ms\tbuttons\tleft_stick_x\tleft_stick_y\tright_stick_x\tright_stick_y\n");
    for (int i = 0; i < nin; i++) {
        char names[160] = "";
        size_t k = 0;
        for (int b = 0; b < 16; b++)
            if (in[i].buttons >> b & 1) k += (size_t)snprintf(names + k, sizeof names - k, "%s%s", k ? "+" : "", button_names[b]);
        s_printf(&ins, "%.1f\t%s\t%d\t%d\t%d\t%d\n", ((double)in[i].t_ns - (double)t0) / 1e6, k ? names : "-", in[i].sl[0],
                 in[i].sl[1], in[i].sr[0], in[i].sr[1]);
    }
    read_log(&log);
    Str upd = {0};
    int has_upd = read_update_log(&upd);

    // the screenshot, then as much of the video, newest last, as the size limit leaves
    uint8_t *jpg = NULL;
    size_t jpg_n = 0;
    if (shot) {
        for (int q = 90; q >= 60; q -= 10) {
            free(jpg);
            jpg_n = jpeg_encode_rgba(shot, shot_w, shot_h, (size_t)shot_w * 4, q, &jpg);
            if (jpg_n < (3u << 20)) break;   // a 4K picture at 90 can pass 3 MB
        }
        free(shot);
    }
    size_t fixed = 4096 + rep.n / 3 + fts.n / 3 + ins.n / 3 + log.n / 3 + upd.n / 3 + jpg_n;   // text deflates to about a fifth
    size_t aud_reserve = aud.nsamples ? aud.nsamples * sizeof(int16_t) + (size_t)nvid * 24 + 4096 : 0;
    size_t room = ZIP_LIMIT > fixed + aud_reserve + 65536 ? ZIP_LIMIT - fixed - aud_reserve - 65536 : 0;
    int first = nvid;
    size_t vbytes = 0;
    while (first > 0 && vbytes + vid[first - 1].n + 24 <= room) vbytes += vid[--first].n + 24;
    // one size for the AVI: the newest frame's; frames of another size (the window changed) are left out
    int vw = nvid ? vid[nvid - 1].w : 0, vh = nvid ? vid[nvid - 1].h : 0;
    PackBlob *blobs = nvid ? malloc(sizeof *blobs * (size_t)nvid) : NULL;
    int nb = 0;
    uint64_t t_first = 0;
    s_printf(&vfs, "index\tt_ms\tgame_frame\n");
    for (int i = first; i < nvid && blobs; i++)
        if (vid[i].w == vw && vid[i].h == vh) {
            if (!nb) t_first = vid[i].t_ns;
            s_printf(&vfs, "%d\t%.1f\t%llu\n", nb, ((double)vid[i].t_ns - (double)t0) / 1e6, (unsigned long long)vid[i].frame);
            blobs[nb].data = vid[i].jpg, blobs[nb].n = vid[i].n, nb++;
        }
    uint8_t *avi = NULL;
    size_t avi_n = 0;
    double vid_s = 0;
    PackAudio pa = {0};
    if (nb >= 2) {
        vid_s = (double)(vid[nvid - 1].t_ns - t_first) / 1e9;
        uint32_t usec = (uint32_t)(vid_s * 1e6 / (nb - 1));   // the average spacing: frames lost to load gaps shorten it
        if (!usec) usec = 66667;
        size_t s0 = 0, s1 = 0;
        aud_slice(&aud, t_first, vid[nvid - 1].t_ns + (uint64_t)usec * 1000ull, &s0, &s1);
        if (s1 > s0 && aud.rate > 0) pa = (PackAudio){aud.pcm + s0, s1 - s0, aud.rate, 1};
        avi = pack_avi_mjpeg(blobs, nb, vw, vh, usec, pa.frames ? &pa : NULL, &avi_n);
    }
    if (avi) {
        s_printf(&rep, "\n## Video\nframes: %d\nseconds: %.1f\nsize: %dx%d\ndropped_for_size: %d\n", nb, vid_s, vw, vh, first);
        if (pa.frames) s_printf(&rep, "audio: %d Hz mono, %.1f s\n", pa.sample_rate, (double)pa.frames / pa.sample_rate);
        else s_printf(&rep, "audio: none\n");
    } else s_printf(&rep, "\n## Video\nnone\n");

    PackEntry e[10];
    int ne = 0;
    e[ne++] = (PackEntry){"README.txt", g_readme, sizeof g_readme - 1, 1};
    e[ne++] = (PackEntry){"report.txt", rep.p ? rep.p : "", rep.n, 1};
    if (avi) e[ne++] = (PackEntry){"video.avi", avi, avi_n, 0};
    if (avi) e[ne++] = (PackEntry){"video_frames.tsv", vfs.p, vfs.n, 1};
    if (jpg_n) e[ne++] = (PackEntry){"screenshot.jpg", jpg, jpg_n, 0};
    e[ne++] = (PackEntry){"frametimes.tsv", fts.p ? fts.p : "", fts.n, 1};
    e[ne++] = (PackEntry){"inputs.tsv", ins.p ? ins.p : "", ins.n, 1};
    e[ne++] = (PackEntry){"log.txt", log.p ? log.p : "", log.n, 1};
    if (has_upd) e[ne++] = (PackEntry){"update-fail.log", upd.p ? upd.p : "", upd.n, 1};
    size_t zip_n = 0;
    uint8_t *zip = pack_zip(e, ne, &now, &zip_n);

    char dir[PLAT_PATH_MAX], path[PLAT_PATH_MAX + 64] = "";
    problem_report_folder(dir, sizeof dir);
    plat_file_mkdir_p(dir);
    int ok = 0;
    for (int attempt = 0; zip && attempt < 20 && !ok; attempt++) {
        if (attempt) snprintf(path, sizeof path, "%s/totk-report-%s-%d.zip", dir, stamp, attempt + 1);
        else snprintf(path, sizeof path, "%s/totk-report-%s.zip", dir, stamp);
        if (plat_file_exists(path)) continue;
        ok = plat_file_write_atomic(path, zip, zip_n);
        break;
    }
    if (ok) {
        rt_log("report: saved %s (%.1f MB: %d video frames over %.1f s, %s, %d frame times, %d input changes) in %llu ms",
               path, zip_n / 1048576.0, avi ? nb : 0, vid_s, jpg_n ? "screenshot" : "no screenshot", nft, nin,
               (unsigned long long)(plat_now_ms() - w0));
        menu_toast(!rec_on ? UI_REPORT_TOAST_SAVED_NO_VIDEO : UI_REPORT_TOAST_SAVED, 6000);
    } else {
        rt_log("report: could not write the problem report%s%s", path[0] ? " " : "", path);
        menu_toast(UI_REPORT_TOAST_FAILED, 6000);
    }
    for (int i = 0; i < nvid; i++) free(vid[i].jpg);
    free(vid), free(aud.pcm), free(aud.chunks), free(blobs), free(avi), free(jpg), free(zip), free(ft), free(in);
    free(rep.p), free(sys.p), free(fts.p), free(ins.p), free(vfs.p), free(log.p), free(upd.p);
    plat_xchg32(&g_busy, 0);
}

void problem_report_request(int from_menu) {
    if (plat_cas32(&g_busy, 1, 0) != 0) {   // one at a time
        menu_toast(UI_REPORT_TOAST_BUSY, 2500);
        return;
    }
    g_from_menu = from_menu;
    if (!plat_thread_spawn(report_main, NULL, "problem report", 0)) {
        rt_log("report: cannot start the report thread");
        menu_toast(UI_REPORT_TOAST_FAILED, 4000);
        plat_xchg32(&g_busy, 0);
    }
}
