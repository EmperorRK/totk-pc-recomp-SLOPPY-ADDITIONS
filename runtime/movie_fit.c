// Movie frames in the game's format and in the movie's own shape; see movie_fit.h.
//
// Making the picture smaller is an exact average: an output pixel is the mean of the area of the source it covers. Of
// `from` pixels becoming `to`, each source pixel is `to` units long and each output pixel `from` units, so all borders
// are whole numbers. A row is narrowed with running sums, whose cost does not depend on the scale: an output pixel is the
// difference of the sums at its two borders. Rows are averaged by adding up each row times the units it is covered.
#include "movie_fit.h"

#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

enum { BLACK = 16, NO_COLOUR = 128 };            // black as video has it

typedef struct {
    int w, h;                                    // the plane
    int to_w, to_h;                              // the picture in it; one of them is the plane's
    int32_t *border, *part;                      // of each narrowed pixel's left side: the source pixel, and units into it
} Plane;
struct MovieFit {
    int w, h, x, y;                              // the frame, and the picture's corner in it
    Plane bright, colour;                        // the colour planes are alike
    uint32_t *sum;                               // running sums of a row, or the sums of several rows
    uint8_t *row[2];                             // a finished row of each colour plane
};

static int even(double v) { const int n = 2 * (int)floor(v / 2 + 0.5); return n < 2 ? 2 : n; }

static int plan(Plane *p, int w, int h, int to_w, int to_h) {
    *p = (Plane){.w = w, .h = h, .to_w = to_w, .to_h = to_h};
    if (to_w == w) return 1;
    p->border = malloc(2 * ((size_t)to_w + 1) * sizeof *p->border);
    if (!p->border) return 0;
    p->part = p->border + to_w + 1;
    for (int i = 0; i <= to_w; i++) {
        const int64_t at = (int64_t)i * w;
        p->border[i] = (int32_t)(at / to_w);
        p->part[i] = (int32_t)(at % to_w);
    }
    return 1;
}

MovieFit *movie_fit_new(int w, int h, unsigned out_w, unsigned out_h) {
    MovieFit *f = calloc(1, sizeof *f);
    if (!f) return NULL;
    int to_w = w, to_h = h;
    if (out_w && out_h && w >= 16 && h >= 16) {
        const double wider = (double)out_w * h / ((double)out_h * w);   // how much wider the output is than the movie
        if (wider >= 1.01) to_w = even(w / wider);
        if (wider <= 0.99) to_h = even(h * wider);
    }
    f->w = w;
    f->h = h;
    f->x = (w - to_w) / 4 * 2;                   // even, so that it falls between two colour pixels
    f->y = (h - to_h) / 4 * 2;
    f->sum = malloc((size_t)w * sizeof *f->sum);
    f->row[0] = malloc((size_t)w);
    f->row[1] = f->row[0] ? f->row[0] + w / 2 : NULL;
    if (plan(&f->bright, w, h, to_w, to_h) && plan(&f->colour, w / 2, h / 2, to_w / 2, to_h / 2) && f->sum && f->row[0]) return f;
    movie_fit_free(f);
    return NULL;
}

void movie_fit_free(MovieFit *f) {
    if (!f) return;
    free(f->bright.border);
    free(f->colour.border);
    free(f->sum);
    free(f->row[0]);
    free(f);
}

int movie_fit_size(const MovieFit *f, int *w, int *h) {
    *w = f->bright.to_w;
    *h = f->bright.to_h;
    return *w != f->w || *h != f->h;
}

static void narrow_row(const Plane *p, const uint8_t *restrict src, uint8_t *restrict to, uint32_t *restrict sum) {
    uint32_t s = 0;
    for (int i = 0; i < p->w; i++) {
        sum[i] = s;
        s += src[i];
    }
    // Sums times `to_w` units; as they are only subtracted from each other, it does not matter if they pass 32 bits.
    const uint32_t units = (uint32_t)p->to_w;
    const float mean = 1.0f / (float)p->w;
    uint32_t left = 0;
    for (int i = 1; i < p->to_w; i++) {
        const uint32_t right = sum[p->border[i]] * units + (uint32_t)p->part[i] * src[p->border[i]];
        to[i - 1] = (uint8_t)((float)(int32_t)(right - left) * mean + 0.5f);
        left = right;
    }
    to[p->to_w - 1] = (uint8_t)((float)(int32_t)(s * units - left) * mean + 0.5f);
}

// Row y of the lower picture from the rows it covers.
static void lower_row(const Plane *p, const uint8_t *src, int stride, int y, uint8_t *restrict to, uint32_t *restrict sum) {
    int64_t at = (int64_t)y * p->h;
    const int64_t end = at + p->h;
    const int n = p->w;
    memset(sum, 0, (size_t)n * sizeof *sum);
    while (at < end) {
        const int64_t line = at / p->to_h, next = (line + 1) * p->to_h;
        const uint32_t units = (uint32_t)((next < end ? next : end) - at);
        const uint8_t *restrict row = src + line * stride;
        for (int i = 0; i < n; i++) sum[i] += units * row[i];
        at = next;
    }
    const float mean = 1.0f / (float)p->h;
    for (int i = 0; i < n; i++) to[i] = (uint8_t)((float)(int32_t)sum[i] * mean + 0.5f);
}

// Row y of the picture: in `room`, or in the plane itself where nothing has to be done.
static const uint8_t *picture_row(MovieFit *f, const Plane *p, const uint8_t *src, int stride, int y, uint8_t *room) {
    if (p->to_h != p->h) lower_row(p, src, stride, y, room, f->sum);
    else if (p->to_w != p->w) narrow_row(p, src + (ptrdiff_t)y * stride, room, f->sum);
    else return src + (ptrdiff_t)y * stride;
    return room;
}

static void pair_up(const uint8_t *restrict u, const uint8_t *restrict v, uint8_t *restrict to, int n) {
    for (int i = 0; i < n; i++) {
        to[2 * i] = u[i];
        to[2 * i + 1] = v[i];
    }
}

void movie_fit_frame(MovieFit *f, const uint8_t *const plane[3], const int stride[3], uint8_t *nv12) {
    const size_t w = (size_t)f->w;
    const int left = f->x, across = f->bright.to_w, right = f->w - left - across;
    uint8_t *to = nv12;
    memset(to, BLACK, w * (size_t)f->y);
    to += w * (size_t)f->y;
    for (int y = 0; y < f->bright.to_h; y++, to += w) {
        const uint8_t *row = picture_row(f, &f->bright, plane[0], stride[0], y, to + left);
        if (row != to + left) memcpy(to + left, row, (size_t)across);
        memset(to, BLACK, (size_t)left);
        memset(to + left + across, BLACK, (size_t)right);
    }
    memset(to, BLACK, (size_t)(nv12 + w * (size_t)f->h - to));
    to = nv12 + w * (size_t)f->h;
    memset(to, NO_COLOUR, w * (size_t)(f->y / 2));
    to += w * (size_t)(f->y / 2);
    for (int y = 0; y < f->colour.to_h; y++, to += w) {
        const uint8_t *u = picture_row(f, &f->colour, plane[1], stride[1], y, f->row[0]);
        const uint8_t *v = picture_row(f, &f->colour, plane[2], stride[2], y, f->row[1]);
        pair_up(u, v, to + left, f->colour.to_w);
        memset(to, NO_COLOUR, (size_t)left);
        memset(to + left + across, NO_COLOUR, (size_t)right);
    }
    memset(to, NO_COLOUR, (size_t)(nv12 + w * (size_t)f->h + w * (size_t)(f->h / 2) - to));
}
