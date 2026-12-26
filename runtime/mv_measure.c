// Motion vectors against pictures: see mv_measure.h.
#include "mv_measure.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

enum { EDGE = 2, SIDE = 2 * EDGE + 1,       // a patch, and the border that has none
       REACH = 3,                           // looked at around the vectors
       WIDE = 12,                           // and around the camera's when no vector is to be believed
       WINDOW = 44,                         // places a side at most
       OBJECT_PICKS = 8000, CAMERA_PICKS = 4000, TRAIL_PICKS = 4000 };
#define OBJECT_LEAST 0.25f                  // pixels an object's part has at least
#define OWN_LEAST 1.5f                      // of measured motion beside the camera's: it moves by itself

typedef struct { float x, y; } Vec;
static Vec plus(Vec a, Vec b, float k) { return (Vec){a.x + k * b.x, a.y + k * b.y}; }
static float length(Vec a) { return hypotf(a.x, a.y); }
static float apart(Vec a, Vec b) { return length(plus(a, b, -1)); }
static float unlike(float a, float b) { return fabsf(a - b) / (a + b + 1e-4f); }

static void add(MvMean *m, double v) { m->sum += v, m->n++; }
double mv_mean(const MvMean *m) { return m->n ? m->sum / (double)m->n : NAN; }

// ---- pictures
static int between(const float *px, uint32_t w, uint32_t h, Vec at, float *v) {     // bilinear; 0: outside
    if (!(at.x >= 0 && at.y >= 0 && at.x <= (float)(w - 1) && at.y <= (float)(h - 1))) return 0;
    uint32_t x = (uint32_t)at.x, y = (uint32_t)at.y;
    float fx = at.x - (float)x, fy = at.y - (float)y;
    const float *row = px + (size_t)y * w + x;
    size_t right = x + 1 < w, down = y + 1 < h ? w : 0;
    float top = row[0] + (row[right] - row[0]) * fx, low = row[down] + (row[down + right] - row[down]) * fx;
    *v = top + (low - top) * fy;
    return 1;
}

static void warp(const MvPictures *p, uint32_t x, uint32_t y, Vec v, MvMean *m) {
    float was;
    if (between(p->before, p->w, p->h, (Vec){(float)x + v.x, (float)y + v.y}, &was)) add(m, unlike(p->now[(size_t)y * p->w + x], was));
}

// ---- where a patch was
typedef struct { float v[SIDE * SIDE], sum; } Patch;

static int patch_at(const MvPictures *p, uint32_t x, uint32_t y, Patch *q) {        // 0: too even to be found again
    float mean = 0, var = 0, *v = q->v;
    for (uint32_t r = y - EDGE; r <= y + EDGE; r++, v += SIDE) memcpy(v, p->now + (size_t)r * p->w + x - EDGE, SIDE * sizeof *v);
    for (int i = 0; i < SIDE * SIDE; i++) mean += q->v[i] / (SIDE * SIDE);
    for (int i = 0; i < SIDE * SIDE; i++) var += (q->v[i] - mean) * (q->v[i] - mean) / (SIDE * SIDE);
    q->sum = mean * (SIDE * SIDE);
    return mean > 0 && var >= 0.0025f * mean * mean;
}

// Squares: around the place they lie on a curve, whose bottom can be worked out. Plain differences make a V, and put
// the place 0.3 px off.
static float patch_cost(const MvPictures *p, const Patch *q, int x, int y) {        // with its middle there; infinite: outside
    if (x < EDGE || y < EDGE || x + EDGE >= (int)p->w || y + EDGE >= (int)p->h) return INFINITY;
    const float *was = p->before + (size_t)(y - EDGE) * p->w + x - EDGE, *v = q->v, *at = was;
    float sum = 0, light = 0;
    for (int r = 0; r < SIDE; r++, at += p->w) for (int c = 0; c < SIDE; c++) light += at[c];
    light = light > 0 ? fminf(2, fmaxf(0.5f, q->sum / light)) : 1;       // as bright as the patch: light may have changed
    for (int r = 0; r < SIDE; r++, was += p->w)
        for (int c = 0; c < SIDE; c++, v++) sum += unlike(*v, light * was[c]) * unlike(*v, light * was[c]);
    return sum;
}

// From the least cost to the bottom of the bowl through it and its eight neighbours: c points at it, a row is WINDOW on.
// Both sides together, for detail that runs aslant makes a slanting valley, where each side by itself is 0.2 px off.
static Vec bottom(const float *c) {
    const float *up = c - WINDOW, *low = c + WINDOW;
    for (int i = -1; i <= 1; i++) if (!isfinite(up[i] + c[i] + low[i])) return (Vec){0, 0};
    float gx = (c[1] - c[-1]) / 2, gy = (low[0] - up[0]) / 2, xx = c[1] + c[-1] - 2 * c[0], yy = low[0] + up[0] - 2 * c[0];
    float xy = (low[1] - low[-1] - up[1] + up[-1]) / 4, det = xx * yy - xy * xy;
    if (!(det > 0.02f * xx * yy)) return (Vec){0, 0};           // along an edge any place is as good
    Vec o = {(xy * gy - yy * gx) / det, (xy * gx - xx * gy) / det};
    return fabsf(o.x) <= 1 && fabsf(o.y) <= 1 ? o : (Vec){0, 0};
}

// The motion of (x, y) in the pictures, looked for in the box around a and b and reach beyond. 0: it cannot be told.
static int found(const MvPictures *p, uint32_t x, uint32_t y, Vec a, Vec b, int reach, Vec *v) {
    Patch q;
    float cost[WINDOW][WINDOW], sum = 0, least = INFINITY;
    int x0 = (int)floorf(fminf(a.x, b.x)) - reach, y0 = (int)floorf(fminf(a.y, b.y)) - reach;
    int nx = (int)ceilf(fmaxf(a.x, b.x)) + reach - x0 + 1, ny = (int)ceilf(fmaxf(a.y, b.y)) + reach - y0 + 1, n = 0, bx = 0, by = 0;
    if (nx > WINDOW || ny > WINDOW || !patch_at(p, x, y, &q)) return 0;
    for (int j = 0; j < ny; j++)
        for (int i = 0; i < nx; i++) {
            float c = cost[j][i] = patch_cost(p, &q, (int)x + x0 + i, (int)y + y0 + j);
            if (!isfinite(c)) continue;
            sum += c, n++;
            if (c < least) least = c, bx = i, by = j;
        }
    if (!n || least * (float)n > 0.12f * sum) return 0;          // the whole neighbourhood looks like it
    // On the rim the true place may lie beyond
    if (!bx || !by || bx == nx - 1 || by == ny - 1) return 0;
    *v = plus((Vec){(float)(x0 + bx), (float)(y0 + by)}, bottom(&cost[by][bx]), 1);
    return 1;
}

// ---- how far off
static void spread_add(MvSpread *s, float off) {
    int b = off < MV_BIN * (MV_BINS - 1) ? (int)(off / MV_BIN) : MV_BINS - 1;
    s->bin[b]++, s->n++;
}
float mv_spread_at(const MvSpread *s, double part) {
    double left = part * s->n;
    for (int b = 0; b < MV_BINS; b++)
        if ((left -= s->bin[b]) < 0) return ((float)b + 0.5f) * MV_BIN;
    return NAN;
}

// ---- the measurement
const char *const mv_every_name[MV_EVERY_N] = {"none", "camera", "all", "all with the jitter turned round", "all without jitter"};
const char *const mv_object_name[MV_OBJECT_N] = {"camera only", "as they are", "turned round", "half", "one and a half", "twice", "x turned round", "y turned round"};
static const struct { float part, shift; } every_guess[MV_EVERY_N] = {{0, 1}, {0, 1}, {1, 1}, {1, -1}, {1, 0}};
static const Vec object_guess[MV_OBJECT_N] = {{0, 0}, {1, 1}, {-1, -1}, {0.5f, 0.5f}, {1.5f, 1.5f}, {2, 2}, {-1, 1}, {1, -1}};

// Spreads `picks` of `from` pixels over the picture, the same ones in every run. salt: another set.
typedef struct { uint64_t below; uint32_t salt; } Picks;
static Picks picks(uint64_t want, uint64_t from, uint32_t salt) { return (Picks){from > want ? (want << 32) / from : 1ull << 32, salt}; }
static int picked(Picks k, uint32_t x, uint32_t y) {
    uint64_t v = ((uint64_t)y << 32 | x) + ((uint64_t)k.salt << 48);
    v = (v ^ v >> 31) * 0x7fb5d329728ea185ull, v = (v ^ v >> 27) * 0x81dadef4bc2dd44dull;
    return v >> 32 < k.below;
}

typedef struct { Vec camera, own; int ok, object; } Pixel;
static Pixel pixel(const MvPictures *p, uint32_t x, uint32_t y) {
    size_t i = (size_t)y * p->w + x;
    Pixel o = {.camera = {p->camera[i][0], p->camera[i][1]}};
    o.own = (Vec){p->all[i][0] - o.camera.x, p->all[i][1] - o.camera.y};
    o.ok = isfinite(length(o.camera)) && isfinite(length(o.own));
    o.object = o.ok && (fabsf(o.own.x) > OBJECT_LEAST || fabsf(o.own.y) > OBJECT_LEAST);
    return o;
}

static void object_match(MvMeasure *m, uint32_t x, uint32_t y, const Pixel *o, Vec was) {     // was: without the shift
    Vec truly = plus(was, o->camera, -1);       // its own motion, measured
    float by_camera = length(truly), by_all = apart(truly, o->own);
    spread_add(&m->off[MV_OFF_CAMERA], by_camera), spread_add(&m->off[MV_OFF_ALL], by_all);
    m->nearer += by_all < by_camera;
    m->along += truly.x * o->own.x + truly.y * o->own.y, m->square += o->own.x * o->own.x + o->own.y * o->own.y;
    if (by_all <= OWN_LEAST || by_all <= by_camera) return;
    if (!m->lost++) m->box[0] = x, m->box[1] = y;
    if (x < m->box[0]) m->box[0] = x;
    if (x > m->box[2]) m->box[2] = x;
    if (y > m->box[3]) m->box[3] = y;
}

static void trail(const MvPictures *p, MvMeasure *m, uint32_t x, uint32_t y, Vec camera) {
    Vec was, to = {((float)x + 0.5f - p->jitter[0]) * (float)p->shown_w / (float)p->w - 0.5f, ((float)y + 0.5f - p->jitter[1]) * (float)p->shown_h / (float)p->h - 0.5f};
    float shown;
    if (found(p, x, y, camera, camera, WIDE, &was) && between(p->shown, p->shown_w, p->shown_h, to, &shown))
        add(&m->trail[apart(was, camera) > OWN_LEAST], unlike(shown, p->now[(size_t)y * p->w + x]));
}

int mv_measure(const MvPictures *p, MvMeasure *m) {
    *m = (MvMeasure){0};
    if (p->w < SIDE || p->h < SIDE) return 0;
    const Vec shift = {p->shift[0], p->shift[1]};
    MvMean way = {0};
#define PIXELS for (uint32_t y = EDGE; y + EDGE < p->h; y++) for (uint32_t x = EDGE; x + EDGE < p->w; x++)
    PIXELS {
        Pixel o = pixel(p, x, y);
        float l = length(o.camera);
        m->pixels++, m->objects += (uint64_t)o.object, m->wild += !(l <= 256);
        if (isfinite(l)) add(&way, l);
    }
    m->camera_way = mv_mean(&way);
    Picks of_objects = picks(OBJECT_PICKS, m->objects, 1), of_camera = picks(CAMERA_PICKS, m->pixels - m->objects, 2), of_trail = picks(TRAIL_PICKS, m->pixels, 3);
    PIXELS {
        Pixel o = pixel(p, x, y);
        if (!o.ok) continue;
        Vec camera = plus(o.camera, shift, 1), all = plus(camera, o.own, 1), was;
        warp(p, x, y, shift, &m->every[MV_STILL]);
        for (int g = MV_CAMERA; g < MV_EVERY_N; g++) warp(p, x, y, plus(plus(o.camera, o.own, every_guess[g].part), shift, every_guess[g].shift), &m->every[g]);
        if (p->shown && picked(of_trail, x, y)) trail(p, m, x, y, camera);
        if (!o.object) {
            if (picked(of_camera, x, y) && found(p, x, y, camera, camera, REACH, &was)) spread_add(&m->off[MV_OFF_FLOOR], apart(was, camera));
            continue;
        }
        for (int g = 0; g < MV_OBJECT_N; g++) warp(p, x, y, (Vec){camera.x + object_guess[g].x * o.own.x, camera.y + object_guess[g].y * o.own.y}, &m->object[g]);
        if (!picked(of_objects, x, y)) continue;
        m->tried++;
        // On the other side, too, or vectors the wrong way round would never be found out; a long way only on theirs
        Vec back = plus(camera, o.own, length(o.own) < 12 ? -1 : 0);
        if (found(p, x, y, back, all, REACH, &was)) object_match(m, x, y, &o, plus(was, shift, -1));
    }
    return 1;
}

int mv_best_object(const MvMeasure *m) {
    int best = -1;
    for (int g = 0; g < MV_OBJECT_N; g++)
        if (m->object[g].n && (best < 0 || mv_mean(&m->object[g]) < mv_mean(&m->object[best]))) best = g;
    return best;
}

static void join(MvMean *a, const MvMean *b) { a->sum += b->sum, a->n += b->n; }
void mv_measure_add(MvMeasure *s, const MvMeasure *m) {
    double way = s->camera_way * (double)s->pixels + m->camera_way * (double)m->pixels;
    if (m->lost) for (int i = 0; i < 4; i++) if (!s->lost || (i < 2 ? m->box[i] < s->box[i] : m->box[i] > s->box[i])) s->box[i] = m->box[i];
    s->pixels += m->pixels, s->objects += m->objects, s->wild += m->wild, s->tried += m->tried, s->nearer += m->nearer, s->lost += m->lost;
    s->camera_way = s->pixels ? way / (double)s->pixels : 0;
    s->along += m->along, s->square += m->square;
    for (int g = 0; g < MV_EVERY_N; g++) join(&s->every[g], &m->every[g]);
    for (int g = 0; g < MV_OBJECT_N; g++) join(&s->object[g], &m->object[g]);
    join(&s->trail[0], &m->trail[0]), join(&s->trail[1], &m->trail[1]);
    for (int k = 0; k < MV_OFF_N; k++) {
        s->off[k].n += m->off[k].n;
        for (int b = 0; b < MV_BINS; b++) s->off[k].bin[b] += m->off[k].bin[b];
    }
}

int mv_measure_text(const MvMeasure *m, char *to, size_t room) {
    int n = 0;
#define SAY(...) (n += snprintf(to + ((size_t)n < room ? (size_t)n : room), (size_t)n < room ? room - (size_t)n : 0, __VA_ARGS__))
    SAY("camera moves %.2f px", m->camera_way);
    if (m->wild) SAY(", %llu wild vectors", (unsigned long long)m->wild);
    SAY("; difference by vectors:");
    for (int g = 0; g < MV_EVERY_N; g++) SAY("%s %s %.4f", g ? "," : "", mv_every_name[g], mv_mean(&m->every[g]));
    SAY("; objects %.2f%%", m->pixels ? 100.0 * (double)m->objects / (double)m->pixels : 0.0);
    int best = mv_best_object(m);
    if (best >= 0) {
        for (int g = 0; g < MV_OBJECT_N; g++) SAY("%s %s %.4f", g ? "," : ", their part", mv_object_name[g], mv_mean(&m->object[g]));
        SAY(", best: %s", mv_object_name[best]);
    }
    static const char *const by[MV_OFF_N] = {"objects by the camera's vectors", "by all", "the rest"};
    SAY("; pixels off what was measured, half / 90%% / 99%% below:");
    for (int k = 0; k < MV_OFF_N; k++)
        SAY("%s %s %.2f / %.2f / %.2f", k ? "," : "", by[k], mv_spread_at(&m->off[k], 0.5), mv_spread_at(&m->off[k], 0.9), mv_spread_at(&m->off[k], 0.99));
    uint32_t seen = m->off[MV_OFF_ALL].n;
    SAY(" (%u of %u objects' pixels found, %u of the rest)", seen, m->tried, m->off[MV_OFF_FLOOR].n);
    if (seen) SAY("; all nearer than the camera's %.0f%%, right length %.2f times theirs", 100.0 * m->nearer / seen, m->along / m->square);
    if (m->lost) SAY("; %u lost in x %u-%u y %u-%u", m->lost, m->box[0], m->box[2], m->box[1], m->box[3]);
    if (m->trail[0].n + m->trail[1].n)
        SAY("; shown against drawn: moving by itself %.4f (%llu), the rest %.4f (%llu), ratio %.3f", mv_mean(&m->trail[1]), (unsigned long long)m->trail[1].n,
            mv_mean(&m->trail[0]), (unsigned long long)m->trail[0].n, mv_mean(&m->trail[1]) / mv_mean(&m->trail[0]));
    return (size_t)n < room;
}
