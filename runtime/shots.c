// Pictures of presented frames for tools and tests: one at the end of a run (--shot), or a series over some time (TOTK_SHOTS), to
// find a glitch that is there for a frame or two. Pipelines go on being built in the background during a series, so its
// pictures have what a player sees.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "nvn_api.h"
#include "platform/platform.h"
#include "png.h"
#include "shots.h"

// The texture's pixels as RGBA, to be freed. NULL if it has another kind of pixel
static uint8_t *pixels_of(const tex_t *t) {
    int format = t->d.format, swapped = format == NVN_FORMAT_BGRA8 || format == NVN_FORMAT_BGRA8_SRGB;
    if (!swapped && format != NVN_FORMAT_RGBA8 && format != NVN_FORMAT_RGBA8_SRGB) return NULL;
    uint64_t w = t->d.width, h = t->d.height;
    uint8_t *pixels = malloc(4 * w * h);
    if (!pixels) rt_fatal("no memory for a picture of %llux%llu", (unsigned long long)w, (unsigned long long)h);
    if (gfx_replay_async()) gfx_backend()->finish();   // the frame may not have been drawn yet
    const view_t whole = {0};
    const NVNcopyRegion all = {.width = (int)w, .height = (int)h, .depth = 1};
    gfx_backend()->read_texels(t, &whole, &all, pixels, 4 * w, 4 * w * h);
    for (uint64_t i = 0; swapped && i < w * h; i++) {
        uint8_t *p = pixels + 4 * i, blue = p[0];
        p[0] = p[2], p[2] = blue;
    }
    return pixels;
}

void shot_save(const tex_t *t, const char *path) {
    uint8_t *pixels = pixels_of(t);
    if (!pixels) rt_fatal("boot: --shot supports 8-bit RGBA and BGRA targets, the presented texture has NVN format %#x", t->d.format);
    rt_write_png(path, pixels, (uint32_t)t->d.width, (uint32_t)t->d.height);
    free(pixels);
    rt_logf("boot: shot %s (%ux%u)\n", path, (unsigned)t->d.width, (unsigned)t->d.height);
}

// ---------------------------------------------------------------- a series

ShotSeries shot_series(const char *text, const char **wrong) {
    ShotSeries s = {0};
    *wrong = NULL;
    if (!text || !*text) return s;
    int end = 0;
    if (*text == 'w') {
        double first, last, step;
        const double most = 9e12;   // seconds that still fit in signed microseconds
        if (sscanf(text + 1, "%lf-%lf:%lf %n", &first, &last, &step, &end) != 3 || text[1 + end] || !(first >= 0 && first <= last && last < most) ||
            !(step * 1e6 >= 1 && step < most)) {   // a smaller step would be none, and the series stand still
            *wrong = "invalid TOTK_SHOTS world range or step (minimum 1 microsecond), shots disabled";
            return s;
        }
        s = (ShotSeries){1, (uint64_t)(first * 1e6), (uint64_t)(last * 1e6), (uint64_t)(step * 1e6), 0};
    } else {
        unsigned long long first, last, step;
        if (sscanf(text, "%llu-%llu:%llu", &first, &last, &step) != 3 || !step) {
            *wrong = "invalid TOTK_SHOTS range or step, shots disabled";
            return s;
        }
        s = (ShotSeries){0, first, last, step, 0};
    }
    s.next = s.first;
    return s;
}

// Each time of the series is due once, at the first present that is not before it. Times that passed in between are left out
int shot_due(ShotSeries *s, uint64_t n, int64_t clock_us) {
    if (!s->step || (s->by_clock && clock_us < 0)) return 0;
    uint64_t now = s->by_clock ? (uint64_t)clock_us : n;
    if (now < s->next || s->next > s->last) return 0;
    int due = s->by_clock || (now <= s->last && (now - s->first) % s->step == 0);
    s->next = s->first + ((now - s->first) / s->step + 1) * s->step;
    return due;
}

void shot_shrink(const uint8_t *in, uint32_t w, uint32_t h, uint8_t *out, uint32_t to_w, uint32_t to_h) {
    for (uint64_t y = 0; y < to_h; y++) {
        uint64_t top = y * h / to_h, bottom = (y + 1) * h / to_h;
        if (bottom <= top) bottom = top + 1;
        for (uint64_t x = 0; x < to_w; x++, out += 4) {
            uint64_t left = x * w / to_w, right = (x + 1) * w / to_w;
            if (right <= left) right = left + 1;
            uint64_t red = 0, green = 0, blue = 0, count = (bottom - top) * (right - left);
            for (uint64_t r = top; r < bottom; r++)
                for (const uint8_t *p = in + 4 * (r * w + left), *end = p + 4 * (right - left); p < end; p += 4) red += p[0], green += p[1], blue += p[2];
            out[0] = (uint8_t)(red / count), out[1] = (uint8_t)(green / count), out[2] = (uint8_t)(blue / count), out[3] = 255;
        }
    }
}

void shots_presented(const tex_t *t, uint64_t n) {
    enum { SMALL_W = 480, SMALL_H = 270 };
    static struct { int known, full; const char *folder; ShotSeries series; } is;
    if (!is.known) {
        is.known = 1;
        const char *wrong, *folder = cfg_get("TOTK_SHOTS_DIR");
        is.series = shot_series(cfg_get("TOTK_SHOTS"), &wrong);
        if (wrong) rt_log("boot: %s", wrong);
        is.folder = folder ? folder : ".";
        is.full = cfg_get("TOTK_SHOTS_FULL") != NULL;
        if (is.series.step) plat_file_mkdir_p(is.folder);
    }
    if (!shot_due(&is.series, n, is.series.by_clock ? frame_step_world_us() : 0)) return;
    uint8_t *pixels = pixels_of(t);
    if (!pixels) return;
    uint32_t w = (uint32_t)t->d.width, h = (uint32_t)t->d.height, to_w = is.full ? w : SMALL_W, to_h = is.full ? h : SMALL_H;
    uint8_t *out = malloc(4ull * to_w * to_h);
    if (!out) rt_fatal("no memory for a TOTK_SHOTS picture");
    shot_shrink(pixels, w, h, out, to_w, to_h);
    char path[PLAT_PATH_MAX];
    snprintf(path, sizeof path, "%s/f%05llu.png", is.folder, (unsigned long long)n);
    rt_write_png(path, out, to_w, to_h);
    free(out);
    free(pixels);
}
