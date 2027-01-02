// Problem reports (problem_report.h).
//
// Three rings run while the game does, so a report holds the seconds before the key press:
// - video (for problem reports or standalone clips): gfx_present.c blits the picture into its small ring PROBLEM_VID_FPS times a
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
// home folders, user and computer names, key files, key-length hex values, e-mail addresses and private co-op details
// (redact.h). No saves, keys or game files are read.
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

#define KEEP_S 20                                    // seconds of video, frame times and input a problem report holds
#define KEEP_NS ((uint64_t)KEEP_S * 1000000000ull)
#define CLIP_MAX_S 60                                // maximum configurable clip length (seconds)
#define CLIP_MAX_FPS 60                              // maximum configurable clip frame rate
#define REPORT_VID_W 854
#define REPORT_VID_H 480
#define VID_MAX (CLIP_MAX_S * CLIP_MAX_FPS + 64)     // frames in the ring
#define ZIP_LIMIT ((9u << 20) + (512u << 10))        // 9.5 MiB: under Discord's 10 MiB with room to spare
#define CLIP_BYTES ((size_t)512 << 20)              // most memory the clip frames take; the oldest go first
#define VIDEO_BUDGET (7u << 20)                      // what the quality control aims a problem report's video at
#define AUD_RING_SAMPLES (24000u * (CLIP_MAX_S + 4u))   // up to 64 s of 24 kHz mono int16 (~3.0 MiB, allocated while recording)
#define AUD_MAX_CHUNKS ((CLIP_MAX_S + 4u) * 200u + 256u) // 5 ms audio frames over 64 s
#define FT_MAX 16384                                 // frame-time records: 20 s up to 800 fps
#define IN_MAX 8192                                  // input changes
#define SHOT_WAIT_MS 2000
#define MENU_CLOSE_MS 300

// ---------------------------------------------------------------- the setting (present thread)
static volatile int g_rec_on;
static volatile int g_rec_fps = PROBLEM_VID_FPS;
static volatile int g_rec_max_w = REPORT_VID_W, g_rec_max_h = REPORT_VID_H;
static volatile int g_clip_keep_s = KEEP_S;
static volatile int g_clip_quality = 72;
static volatile int g_rec_audio = 1;
static volatile int g_clip_audio = 1;
// Each opt-in starts its own window, even while the other one keeps the encoder running.
static uint64_t g_report_since, g_clip_since;
static unsigned g_cfg_seen = ~0u;
static uint64_t g_next_ns;
static volatile int g_enc_started;

static void enc_main(void *arg);

int problem_rec_active(void) { return __atomic_load_n(&g_rec_on, __ATOMIC_ACQUIRE) != 0; }

void problem_rec_size(int *max_w, int *max_h) {
    *max_w = __atomic_load_n(&g_rec_max_w, __ATOMIC_ACQUIRE);
    *max_h = __atomic_load_n(&g_rec_max_h, __ATOMIC_ACQUIRE);
}

static void clip_parse_res(const char *s, int *w, int *h) {
    if (s && !strcasecmp(s, "1080p")) *w = 1920, *h = 1080;
    else if (s && !strcasecmp(s, "480p")) *w = 854, *h = 480;
    else *w = 1280, *h = 720;
}

static int clip_parse_fps(int v) { return v >= 60 ? 60 : v <= 15 && v > 0 ? 15 : 30; }

static int clip_parse_time(int v) {
    if (v <= 0) return KEEP_S;
    if (v < 5) return 5;
    if (v > CLIP_MAX_S) return CLIP_MAX_S;
    return v;
}

static int clip_parse_quality(const char *s) {
    if (s && !strcasecmp(s, "low")) return 55;
    if (s && !strcasecmp(s, "high")) return 88;
    return 72;
}

int problem_rec_due(uint64_t now_ns) {
    unsigned v = cfg_version();
    if (v != g_cfg_seen) {
        g_cfg_seen = v;
        int reports = cfg_bool("TOTK_PROBLEM_REC"), clips = cfg_bool("TOTK_SCREENSHOT_CLIPS");
        int on = reports || clips;
        int max_w = REPORT_VID_W, max_h = REPORT_VID_H;
        int fps = PROBLEM_VID_FPS, clip_s = KEEP_S, qual = 72, clip_aud = 1;
        if (clips) {
            clip_parse_res(cfg_value("TOTK_SCREENSHOT_CLIP_RES"), &max_w, &max_h);
            fps = clip_parse_fps(cfg_int("TOTK_SCREENSHOT_CLIP_FPS"));
            clip_s = clip_parse_time(cfg_int("TOTK_SCREENSHOT_CLIP_TIME"));
            qual = clip_parse_quality(cfg_value("TOTK_SCREENSHOT_CLIP_QUALITY"));
            clip_aud = cfg_bool("TOTK_SCREENSHOT_CLIP_AUDIO");
        }
        int rec_aud = reports || (clips && clip_aud);
        int prev_w = __atomic_load_n(&g_rec_max_w, __ATOMIC_RELAXED);
        int prev_h = __atomic_load_n(&g_rec_max_h, __ATOMIC_RELAXED);
        int prev_fps = __atomic_load_n(&g_rec_fps, __ATOMIC_RELAXED);
        int prev_keep = __atomic_load_n(&g_clip_keep_s, __ATOMIC_RELAXED);
        __atomic_store_n(&g_rec_max_w, max_w, __ATOMIC_RELEASE);
        __atomic_store_n(&g_rec_max_h, max_h, __ATOMIC_RELEASE);
        __atomic_store_n(&g_rec_fps, fps, __ATOMIC_RELEASE);
        __atomic_store_n(&g_clip_keep_s, clip_s, __ATOMIC_RELEASE);
        __atomic_store_n(&g_clip_quality, qual, __ATOMIC_RELEASE);
        __atomic_store_n(&g_clip_audio, clip_aud, __ATOMIC_RELEASE);
        __atomic_store_n(&g_rec_audio, rec_aud, __ATOMIC_RELEASE);
        if (reports != !!__atomic_load_n(&g_report_since, __ATOMIC_RELAXED))
            __atomic_store_n(&g_report_since, reports ? now_ns : 0, __ATOMIC_RELEASE);
        if (clips != !!__atomic_load_n(&g_clip_since, __ATOMIC_RELAXED))
            __atomic_store_n(&g_clip_since, clips ? now_ns : 0, __ATOMIC_RELEASE);
        if (on != g_rec_on || (on && (max_w != prev_w || max_h != prev_h || fps != prev_fps || clip_s != prev_keep))) {
            if (on)
                rt_log("recorder: on (up to %dx%d at %d fps, last %d s%s)", max_w, max_h, fps, clip_s,
                       rec_aud ? " with audio" : ", video only");
            else
                rt_log("recorder: off");
        }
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
    uint64_t period_ns = 1000000000ull / (uint64_t)__atomic_load_n(&g_rec_fps, __ATOMIC_RELAXED);
    // the next frame one period on, or a period from now after a gap (a pause, a loading screen)
    g_next_ns = now_ns - g_next_ns > period_ns ? now_ns + period_ns : g_next_ns + period_ns;
    return 1;
}

// ---------------------------------------------------------------- video ring (encoder thread; g_vid_lock)
typedef struct {
    uint8_t *jpg;
    size_t n;
    int w, h;
    uint64_t t_ns, frame;
} VidFrame;

// A report has to fit Discord's limit whatever the clips are set to, so each keeps its own frames.
typedef struct {
    VidFrame f[VID_MAX];
    int head, n;   // oldest at head
    size_t bytes;
} VidRing;

static PlatMutex g_vid_lock = PLAT_MUTEX_INIT;
static VidRing g_clip_vid, g_report_vid;

static void vid_drop_oldest_locked(VidRing *r) {
    VidFrame *f = &r->f[r->head];
    r->bytes -= f->n;
    free(f->jpg);
    f->jpg = NULL;
    r->head = (r->head + 1) % VID_MAX;
    r->n--;
}

static void vid_clear(VidRing *r) {
    plat_mutex_lock(&g_vid_lock);
    while (r->n) vid_drop_oldest_locked(r);
    plat_mutex_unlock(&g_vid_lock);
}

// 1: the size limit, not the time, pushed frames out.
static int vid_push(VidRing *r, const VidFrame *f, uint64_t keep_ns, size_t limit) {
    int full = 0;
    plat_mutex_lock(&g_vid_lock);
    while (r->n && (r->n == VID_MAX || f->t_ns - r->f[r->head].t_ns > keep_ns)) vid_drop_oldest_locked(r);
    while (r->n && r->bytes + f->n > limit) vid_drop_oldest_locked(r), full = 1;
    r->f[(r->head + r->n) % VID_MAX] = *f;
    r->n++;
    r->bytes += f->n;
    plat_mutex_unlock(&g_vid_lock);
    return full;
}

// Copy a window in one allocation. The encoder can evict frames while either writer packs
// its AVI, and neither a clip nor a report consumes the history needed by the next request.
static int vid_snapshot(const VidRing *r, VidFrame **out, uint64_t since, uint64_t end, uint64_t keep_ns) {
    *out = NULL;
    if (!since) return 0;
    plat_mutex_lock(&g_vid_lock);
    VidFrame *v = r->n ? malloc(sizeof *v * (size_t)r->n + r->bytes) : NULL;
    int n = 0;
    if (v) {
        uint8_t *p = (uint8_t *)(v + r->n);
        for (int i = 0; i < r->n; i++) {
            VidFrame f = r->f[(r->head + i) % VID_MAX];
            if (f.t_ns < since || f.t_ns > end || end - f.t_ns > keep_ns) continue;
            memcpy(p, f.jpg, f.n);
            f.jpg = p;
            p += f.n;
            v[n++] = f;
        }
    }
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
    if (!__atomic_load_n(&g_rec_audio, __ATOMIC_ACQUIRE)) return;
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

static void aud_snapshot(uint64_t t0, uint64_t keep_ns, AudSnap *out) {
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
        if (c->pos >= oldest_sample && (t0 <= c->t_ns || t0 - c->t_ns <= keep_ns + 2000000000ull)) break;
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

// The report's video: at most 480p at 15 frames a second, its quality following VIDEO_BUDGET.
static int g_report_quality = 70;
static double g_report_avg = (double)VIDEO_BUDGET / (KEEP_S * PROBLEM_VID_FPS);   // bytes per frame
static uint64_t g_report_next;

// Fit w x h into the report's size, the shape kept and the sides even. 0: it fits already.
static int report_size(int w, int h, int *out_w, int *out_h) {
    if (w <= REPORT_VID_W && h <= REPORT_VID_H) return 0;
    const int64_t fw = w, fh = h;
    const int wide = fw * REPORT_VID_H >= fh * REPORT_VID_W;
    *out_w = (int)(wide ? REPORT_VID_W : REPORT_VID_H * fw / fh) & ~1;
    *out_h = (int)(wide ? REPORT_VID_W * fh / fw : REPORT_VID_H) & ~1;
    return *out_w > 0 && *out_h > 0;
}

// Shrink in place: each pixel is the average of the ones it covers. It is never written ahead of where it reads.
static void shrink_rgba(uint8_t *px, int w, int h, int to_w, int to_h) {
    uint8_t *out = px;
    for (int y = 0; y < to_h; y++) {
        int y0 = (int)((int64_t)y * h / to_h), y1 = (int)((int64_t)(y + 1) * h / to_h);
        for (int x = 0; x < to_w; x++, out += 4) {
            int x0 = (int)((int64_t)x * w / to_w), x1 = (int)((int64_t)(x + 1) * w / to_w);
            unsigned sum[3] = {0}, n = (unsigned)((y1 - y0) * (x1 - x0));
            for (int sy = y0; sy < y1; sy++)
                for (int sx = x0; sx < x1; sx++)
                    for (int c = 0; c < 3; c++) sum[c] += px[((size_t)sy * (size_t)w + (size_t)sx) * 4 + (size_t)c];
            for (int c = 0; c < 3; c++) out[c] = (uint8_t)((sum[c] + n / 2) / n);
            out[3] = 255;
        }
    }
}

// Encode one recorded picture for the clips, the report or both. rgba is scratch afterwards.
static int enc_frame(uint8_t *rgba, const VidFrame *in) {
    int done = 0;
    if (__atomic_load_n(&g_clip_since, __ATOMIC_ACQUIRE)) {
        VidFrame f = *in;
        f.n = jpeg_encode_rgba(rgba, f.w, f.h, (size_t)f.w * 4, __atomic_load_n(&g_clip_quality, __ATOMIC_ACQUIRE), &f.jpg);
        if (f.n) {
            static int told;
            uint64_t keep_ns = (uint64_t)__atomic_load_n(&g_clip_keep_s, __ATOMIC_ACQUIRE) * 1000000000ull;
            if (vid_push(&g_clip_vid, &f, keep_ns, CLIP_BYTES) && !told) {
                told = 1;
                rt_log("recorder: the clip frames reached %d MiB; clips are shorter than set", (int)(CLIP_BYTES >> 20));
            }
            done = 1;
        }
    }
    // Presents are not evenly spaced: a frame up to half a report period early still counts as due.
    const uint64_t period = 1000000000ull / PROBLEM_VID_FPS;
    const uint64_t early = 500000000ull / (uint64_t)__atomic_load_n(&g_rec_fps, __ATOMIC_ACQUIRE);
    if (__atomic_load_n(&g_report_since, __ATOMIC_ACQUIRE) && in->t_ns + early >= g_report_next) {
        g_report_next = in->t_ns > g_report_next + period ? in->t_ns + period : g_report_next + period;
        VidFrame f = *in;
        int w, h;
        if (report_size(f.w, f.h, &w, &h)) {
            shrink_rgba(rgba, f.w, f.h, w, h);
            f.w = w, f.h = h;
        }
        f.n = jpeg_encode_rgba(rgba, f.w, f.h, (size_t)f.w * 4, g_report_quality, &f.jpg);
        if (f.n) {
            vid_push(&g_report_vid, &f, KEEP_NS, SIZE_MAX);
            // quality follows the sizes: a 5-step move once the running average is 15% off the target
            const double target = (double)VIDEO_BUDGET / (KEEP_S * PROBLEM_VID_FPS);
            g_report_avg += ((double)f.n - g_report_avg) * 0.1;
            if (g_report_avg > target * 1.15 && g_report_quality > 30) g_report_quality -= 5, g_report_avg = target;
            else if (g_report_avg < target * 0.85 && g_report_quality < 85) g_report_quality += 5, g_report_avg = target;
            done = 1;
        }
    }
    return done;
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
    uint32_t done = vk_recvid_newest();
    uint64_t enc_ns = 0, encoded = 0, lost = 0;
    for (;;) {
        int fps = __atomic_load_n(&g_rec_fps, __ATOMIC_ACQUIRE);
        plat_sleep_ms(fps >= 60 ? 5 : fps >= 30 ? 8 : 15);
        // off: the memory goes back, the next clip or report has no older video
        if (!__atomic_load_n(&g_clip_since, __ATOMIC_ACQUIRE)) vid_clear(&g_clip_vid);
        if (!__atomic_load_n(&g_report_since, __ATOMIC_ACQUIRE)) vid_clear(&g_report_vid);
        if (!__atomic_load_n(&g_rec_audio, __ATOMIC_ACQUIRE) && g_aud_pcm) aud_clear();
        if (!__atomic_load_n(&g_rec_on, __ATOMIC_ACQUIRE)) {
            if (g_aud_pcm) aud_clear();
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
            int ok = enc_frame(rgba, &f);
            enc_ns += kern_now_ns() - t0;
            if (ok && ++encoded == 300)
                rt_log("report: recorder: %.1f ms per frame encoded, %llu frames lost to a busy CPU",
                       enc_ns / 1e6 / (double)encoded, (unsigned long long)lost);
        }
    }
}

// ---------------------------------------------------------------- frame times and input (always on)
typedef struct { uint64_t frame, t_ns; uint32_t interval_us, pipe_us, xlate_us; } FtRec;
typedef struct { uint64_t t_ns, buttons; int32_t sl[2], sr[2]; } InRec;

static PlatMutex g_ft_lock = PLAT_MUTEX_INIT, g_in_lock = PLAT_MUTEX_INIT;
static FtRec g_ft[FT_MAX];
// The meter belongs to the render thread. Copy its latest sample under the frame lock so the report writer
// can see pressure after the two startup measurements in the log, even with video recording off.
typedef struct { uint64_t used, peak, size; } TextureSample;
static TextureSample g_textures;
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
    heap_meter_tex(&g_textures.used, &g_textures.peak, &g_textures.size);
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

static void capture_folder(char *out, size_t cap, const char *name) {
    char exe[PLAT_PATH_MAX];
    char *cut = plat_exe_path(exe, sizeof exe) ? plat_last_sep(exe) : NULL;
    if (cut) {
        *cut = 0;
        snprintf(out, cap, "%s/%s", exe, name);
    } else {
        snprintf(out, cap, "%s", name);
    }
}

void problem_report_folder(char *out, size_t cap) { capture_folder(out, cap, "reports"); }

int gameplay_clip_open_folder(void) {
    char dir[PLAT_PATH_MAX];
    capture_folder(dir, sizeof dir, "clips");
    plat_file_mkdir_p(dir);
    return plat_open_folder(dir);
}

// Both writers use the same local timestamp and leave earlier files from the same second intact.
static int save_capture(const char *dir, const char *prefix, const char *ext, const struct tm *now,
                        const void *data, size_t size, char *path, size_t cap) {
    char stamp[32];
    strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", now);
    plat_file_mkdir_p(dir);
    for (int attempt = 1; attempt <= 20; attempt++) {
        char suffix[16] = "";
        if (attempt > 1) snprintf(suffix, sizeof suffix, "-%d", attempt);
        if (snprintf(path, cap, "%s/%s%s%s.%s", dir, prefix, stamp, suffix, ext) >= (int)cap) return 0;
        if (!plat_file_exists(path)) return plat_file_write_atomic(path, data, size);
    }
    return 0;
}

// AVI uses a constant frame rate. Hold the last picture over missed presents and fill
// gaps in the game audio with silence so a pause does not move the rest of the sound.
static uint8_t *clip_avi(const VidFrame *vid, int n, const AudSnap *aud, uint64_t since, uint64_t end,
                         int fps, int keep_s, int with_audio, size_t *size) {
    const VidFrame *last = &vid[n - 1];
    uint64_t period_ns = 1000000000ull / (uint64_t)fps;
    uint64_t keep_ns = (uint64_t)keep_s * 1000000000ull;
    // A change of aspect ratio or clip resolution can change the encoded size. Keep the newest continuous run.
    int first = n - 1;
    while (first && vid[first - 1].w == last->w && vid[first - 1].h == last->h) first--;
    uint64_t start = vid[first].t_ns;
    // The first present can fall just after the window boundary. Keep a full clip
    // when recording has warmed up, even if the request fell between presents.
    if (!first && end >= keep_ns && start - (end - keep_ns) < period_ns &&
        since <= end - keep_ns) start = end - keep_ns;
    int max_frames = keep_s * fps;
    int count = (int)(((end - start) * (uint64_t)fps + 500000000ull) / 1000000000ull);
    if (!count) count = 1;
    if (count > max_frames) count = max_frames;
    PackBlob *frames = malloc(sizeof *frames * (size_t)count);
    if (!frames) return NULL;
    int at = first;
    for (int i = 0; i < count; i++) {
        uint64_t t = start + (uint64_t)i * 1000000000ull / (uint64_t)fps;
        while (at + 1 < n && vid[at + 1].t_ns <= t + period_ns / 2) at++;
        frames[i] = (PackBlob){vid[at].jpg, vid[at].n};
    }
    size_t samples = with_audio ? (size_t)count * (size_t)aud->rate / (size_t)fps : 0;
    int16_t *pcm = samples ? calloc(samples, sizeof *pcm) : NULL;
    if (samples && !pcm) {
        free(frames);
        return NULL;
    }
    size_t pos = 0;
    int has_audio = 0;
    if (pcm) {
        for (size_t i = 0; i < aud->nchunks; i++) {
            const AudChunk *c = &aud->chunks[i];
            if (c->t_ns < start || c->t_ns >= end) continue;
            size_t time = (size_t)((c->t_ns - start) * (uint64_t)aud->rate / 1000000000ull);
            // Keep adjacent 5 ms chunks contiguous despite scheduling jitter.
            if (!has_audio || time > pos + (size_t)aud->rate / 20) pos = time;
            if (pos >= samples) break;
            size_t len = c->n < samples - pos ? c->n : samples - pos;
            memcpy(pcm + pos, aud->pcm + c->pos, len * sizeof *pcm);
            pos += len;
            has_audio = 1;
        }
    }
    PackAudio audio = {pcm, samples, aud->rate, 1};
    uint8_t *avi = pack_avi_mjpeg(frames, count, last->w, last->h, (uint32_t)((period_ns + 500) / 1000),
                                  has_audio ? &audio : NULL, size);
    free(pcm);
    free(frames);
    return avi;
}

static volatile int32_t g_clip_busy;
static uint64_t g_clip_end;   // set before starting the sole clip writer

static void clip_main(void *arg) {
    (void)arg;
    plat_thread_priority(PLAT_PRIO_BELOW_NORMAL);
    uint64_t since = __atomic_load_n(&g_clip_since, __ATOMIC_ACQUIRE);
    int fps = __atomic_load_n(&g_rec_fps, __ATOMIC_ACQUIRE);
    int keep_s = __atomic_load_n(&g_clip_keep_s, __ATOMIC_ACQUIRE);
    int with_audio = __atomic_load_n(&g_clip_audio, __ATOMIC_ACQUIRE);
    uint64_t keep_ns = (uint64_t)keep_s * 1000000000ull;
    VidFrame *vid;
    int n = vid_snapshot(&g_clip_vid, &vid, since, g_clip_end, keep_ns);
    if (n) {
        AudSnap aud = {0};
        if (with_audio) aud_snapshot(g_clip_end, keep_ns, &aud);
        size_t size = 0;
        uint8_t *avi = clip_avi(vid, n, &aud, since, g_clip_end, fps, keep_s, with_audio, &size);
        free(aud.pcm);
        free(aud.chunks);
        struct tm now;
        plat_local_time(&now);
        char dir[PLAT_PATH_MAX], path[PLAT_PATH_MAX + 64] = "";
        capture_folder(dir, sizeof dir, "clips");
        int ok = avi && save_capture(dir, "clip-", "avi", &now, avi, size, path, sizeof path);
        free(avi);
        rt_log("clip: %s %s", ok ? "saved" : "could not save", path);
        menu_toast(ok ? UI_CLIP_SAVED : UI_CLIP_FAILED, 3500);
    } else {
        menu_toast(UI_CLIP_EMPTY, 3000);
    }
    free(vid);
    plat_xchg32(&g_clip_busy, 0);
}

void gameplay_clip_request(void) {
    if (plat_cas32(&g_clip_busy, 1, 0)) {
        menu_toast(UI_CLIP_BUSY, 2500);
        return;
    }
    g_clip_end = kern_now_ns();
    if (!plat_thread_spawn(clip_main, NULL, "gameplay clip", 0)) {
        plat_xchg32(&g_clip_busy, 0);
        menu_toast(UI_CLIP_FAILED, 3500);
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
    "Co-op passwords, names in settings, connection details and the address of a motion server are marked\n<private>.\n"
    "The report holds no keys, saves or game files. The video and the screenshot show the game as you saw it.\n";

static void report_main(void *arg) {
    (void)arg;
    uint64_t t0 = kern_now_ns(), w0 = plat_now_ms();
    plat_thread_priority(PLAT_PRIO_BELOW_NORMAL);
    uint64_t since = __atomic_load_n(&g_report_since, __ATOMIC_ACQUIRE);
    int from_menu = g_from_menu, rec_on = since && problem_rec_active() && cfg_bool("TOTK_PROBLEM_REC");
    // the moment of the request: the video, audio, frame times and input up to now
    VidFrame *vid;
    int nvid = vid_snapshot(&g_report_vid, &vid, rec_on ? since : 0, t0, KEEP_NS);
    AudSnap aud = {0};
    if (nvid) aud_snapshot(t0, KEEP_NS, &aud);
    FtRec *ft = malloc(sizeof *ft * FT_MAX);
    InRec *in = malloc(sizeof *in * IN_MAX);
    int nft = 0, nin = 0;
    plat_mutex_lock(&g_ft_lock);
    TextureSample textures = g_textures;
    if (ft) {
        uint64_t first = g_ft_n > FT_MAX ? g_ft_n - FT_MAX : 0;
        for (uint64_t i = first; i < g_ft_n; i++)
            if (t0 - g_ft[i % FT_MAX].t_ns <= KEEP_NS) ft[nft++] = g_ft[i % FT_MAX];
    }
    plat_mutex_unlock(&g_ft_lock);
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

    // report.txt
    Str rep = {0}, sys = {0};
    s_printf(&rep, "# TotK Recomp problem report\nreport_format: 1\nsaved: %04d-%02d-%02d %02d:%02d:%02d (local time)\n",
             now.tm_year + 1900, now.tm_mon + 1, now.tm_mday, now.tm_hour, now.tm_min, now.tm_sec);
    s_printf(&rep, "build: %s\ngame_version: %d.%d.%d\ntrigger: %s\n", rt_port_version, rt_game_version / 100,
             rt_game_version / 10 % 10, rt_game_version % 10, from_menu ? "settings menu" : "Ctrl+F8");
    s_printf(&rep, "problem_recorder: %s\n", rec_on ? "on" : "off (no video: turn it on in F1 > Advanced)");
    if (textures.size)
        s_printf(&rep, "texture_heap: %llu of %llu MiB used, peak %llu MiB\n", (unsigned long long)(textures.used >> 20),
                 (unsigned long long)(textures.size >> 20), (unsigned long long)(textures.peak >> 20));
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
    int ok = zip && save_capture(dir, "totk-report-", "zip", &now, zip, zip_n, path, sizeof path);
    if (ok) {
        rt_log("report: saved %s (%.1f MB: %d video frames over %.1f s, %s, %d frame times, %d input changes) in %llu ms",
               path, zip_n / 1048576.0, avi ? nb : 0, vid_s, jpg_n ? "screenshot" : "no screenshot", nft, nin,
               (unsigned long long)(plat_now_ms() - w0));
        menu_toast(!rec_on ? UI_REPORT_TOAST_SAVED_NO_VIDEO : UI_REPORT_TOAST_SAVED, 6000);
    } else {
        rt_log("report: could not write the problem report%s%s", path[0] ? " " : "", path);
        menu_toast(UI_REPORT_TOAST_FAILED, 6000);
    }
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
