// The loading window's hearts (hearts.h).
#include "hearts.h"

#include <math.h>
#include <stddef.h>

#define WIDTH 40.0          // of a heart, in 96-DPI units
#define APART 5.0           // between two
#define RIM 2.2
#define GLOW 7.0            // how far the glow falls to 1/e
#define HOLD 1.00           // seconds the panel stays after the game window opened
#define GONE 1.35           // and when it has faded away
#define PI 3.14159265358979

typedef struct { double r, g, b; } Colour;
static const Colour WHITE = {250, 252, 249}, RED = {224, 30, 42}, DARK_RED = {140, 8, 22}, SHINE = {255, 160, 160},
                    EMPTY = {36, 29, 25}, RIM_LIT = {244, 236, 224}, RIM_DARK = {104, 88, 68}, GLOW_RED = {255, 96, 86};

static double unit(double x) { return fmin(fmax(x, 0), 1); }
static double ease(double x) { return x = unit(x), x * x * (3 - 2 * x); }
static double hop(double x) { return x > 0 && x < 1 ? sin(PI * x) : 0; }
static double bell(double x, double width) { return exp(-(x * x) / width); }
static Colour blend(Colour a, Colour b, double k) {
    return (Colour){a.r + (b.r - a.r) * k, a.g + (b.g - a.g) * k, a.b + (b.b - a.b) * k};
}

// ---- time
void hearts_init(HeartRow *r) { *r = (HeartRow){.swept = -1, .leaving = -1}; }
void hearts_leave(HeartRow *r) { r->leaving = 0; }
void hearts_stay(HeartRow *r) { r->leaving = -1; }

double hearts_opacity(const HeartRow *r) { return 1 - unit((r->leaving - HOLD) / (GONE - HOLD)); }

void hearts_share(HeartRow *r, double share, double dt) {
    int leaving = r->leaving >= 0;
    r->age += dt;
    if (leaving) r->leaving += dt;
    else if (share > r->shown) r->shown += (share - r->shown) * fmin(dt / 0.5, 1);
    double at = r->shown * HEART_QUARTERS, step = leaving ? 0.015 : 0.06;
    int due = leaving ? HEART_QUARTERS : (int)fmin(at, HEART_QUARTERS);
    for (; r->quarters < due; r->quarters++) {
        double after = r->quarters ? r->came[r->quarters - 1] + step : 0;
        r->came[r->quarters] = fmax(r->age, after);
    }
    // The next one sweeps in as soon as those before it are all there
    int all_there = !r->quarters || r->came[r->quarters - 1] <= r->age;
    double part = at - r->quarters;
    r->part = !leaving && all_there && r->quarters < HEART_QUARTERS && part > 0 ? part : 0;
    if (r->part > 0) r->swept = r->quarters;
}

// ---- how one heart looks now
typedef struct {
    double red[4], white[4];   // per quarter, clockwise from 12 o'clock
    double swept[4];           // how far each has swept in
    double size, flash, glow, rim;
} Look;

static Look look_of(const HeartRow *r, int k) {
    Look l = {.size = 1};
    int there = 0;
    for (int j = 0; j < 4; j++) {
        int q = 4 * k + j;
        double since = q < r->quarters ? r->age - r->came[q] : -1;
        if (since < 0) break;
        there++;
        l.rim = 1;
        l.red[j] = ease(since / 0.10), l.white[j] = 1 - ease(since / 0.30);
        if (q == r->swept && since < 0.10) l.swept[j] = 1;   // stays under the red that comes
        if (j == 3) l.size += 0.20 * hop(since / 0.32), l.glow += 0.8 * (1 - ease(since / 0.45));
    }
    if (r->part > 0 && r->quarters / 4 == k) l.swept[r->quarters % 4] = r->part, l.rim = 1;
    if (r->leaving >= 0) {
        double since = r->leaving - 0.035 * k;   // the flash passes this heart
        if (since >= 0) {
            l.flash = ease(since / 0.04) * exp(-fmax(since - 0.04, 0) / 0.14);
            l.size += 0.16 * hop(since / 0.30);
            l.glow = fmin(l.glow + 0.25 + 0.75 * exp(-since / 0.35), 1.2);
        }
        return l;
    }
    // The heart being filled beats every second. It is the first one whose quarters are not all there, not the one the
    // share has reached: that can be further on while a jump's quarters still come.
    int before_full = !k || (4 * k <= r->quarters && r->came[4 * k - 1] <= r->age);
    if (there < 4 && before_full) {
        double t = r->age - floor(r->age);
        double beat = bell(t, 0.005) + bell(t - 1, 0.005) + 0.6 * bell(t - 0.22, 0.005);
        l.size += 0.08 * beat;
        l.rim = fmax(l.rim, 0.35 + 0.5 * beat);
    }
    return l;
}

// ---- pixels
// A heart is a square standing on its corner with half a disc on each upper side. In units of that side, y up, from the
// square's middle: the distance of a point to its edge, negative inside. Both halves are alike, so x is taken positive
// and one disc is enough.
static double to_edge(double x, double y) {
    const double r = 0.5, half_diagonal = sqrt(0.5);
    x = fabs(x);
    double disc = hypot(x - half_diagonal / 2, y - half_diagonal / 2) - r;
    double along = fabs(x + y) * half_diagonal - r, across = fabs(x - y) * half_diagonal - r;
    double square = hypot(fmax(along, 0), fmax(across, 0)) + fmin(fmax(along, across), 0);
    return fmin(disc, square);
}

static Colour filled(double x, double y) {
    Colour c = blend(RED, DARK_RED, 0.55 * unit((0.15 - y) / 0.85));                          // darker toward the point
    return blend(c, SHINE, 0.75 * bell(hypot(x + 0.36, y - 0.40), 0.018));   // a shine on the left lobe
}

// How red and how white the heart is at a point; side: pixels per unit. The quarters meet on the two axes, so the shares
// of a pixel right of the one and above the other tell how much of it lies in each.
static void quarters_at(const Look *l, double x, double y, double side, double *red, double *white) {
    double right = unit(x * side + 0.5), up = unit(y * side + 0.5);
    double in[4] = {right * up, right * (1 - up), (1 - right) * (1 - up), (1 - right) * up};
    *red = *white = 0;
    for (int j = 0; j < 4; j++) *red += in[j] * l->red[j], *white += in[j] * l->white[j];
    int here = x >= 0 ? y < 0 : 2 + (y >= 0);
    if (l->swept[here] <= 0) return;
    double turn = atan2(x, y) / (2 * PI);   // clockwise from 12 o'clock, in turns
    if (turn < 0) turn += 1;
    double ahead = ((here + l->swept[here]) / 4 - turn) * 2 * PI * hypot(x, y) * side;   // pixels to the sweep's edge
    *red = fmax(*red, 0.6 * unit(ahead + 0.5));
}

static void draw_one(const Look *l, uint32_t *px, int w, int h, double cx, double cy, double scale) {
    double side = WIDTH * scale / (1 + sqrt(0.5)) * l->size, rim = RIM * scale, glow = GLOW * scale;
    double reach = WIDTH * scale / 2 * l->size + (l->glow > 0 ? 2.5 * glow : 2);
    int x0 = (int)fmax(cx - reach, 0), x1 = (int)fmin(cx + reach + 1, w);
    int y0 = (int)fmax(cy - reach, 0), y1 = (int)fmin(cy + reach + 1, h);
    Colour edge = blend(RIM_DARK, RIM_LIT, l->rim);
    for (int j = y0; j < y1; j++)
        for (int i = x0; i < x1; i++) {
            // 0.0735: the heart reaches further up than down from the square's middle
            double x = (i + 0.5 - cx) / side, y = (cy - j - 0.5) / side + 0.0735, d = to_edge(x, y) * side;
            double shine = l->glow > 0 && d > 0 ? l->glow * bell(d, glow * glow) : 0;
            if (d > 1 && shine < 0.004) continue;
            uint32_t *p = &px[(size_t)j * w + i];
            Colour c = {*p >> 16 & 255, *p >> 8 & 255, *p & 255};
            double heart = unit(0.5 - d), inside = unit(0.5 - d - rim);
            if (heart > 0) {
                c = blend(c, edge, heart);
                if (inside > 0) {
                    double red, white;
                    quarters_at(l, x, y, side, &red, &white);
                    c = blend(c, blend(EMPTY, blend(filled(x, y), WHITE, white), red), inside);
                }
                c = blend(c, WHITE, l->flash * heart);
            }
            shine *= 0.55;
            uint32_t R = (uint32_t)fmin(c.r + GLOW_RED.r * shine, 255), G = (uint32_t)fmin(c.g + GLOW_RED.g * shine, 255),
                     B = (uint32_t)fmin(c.b + GLOW_RED.b * shine, 255);
            *p = R << 16 | G << 8 | B;
        }
}

void hearts_draw(const HeartRow *r, uint32_t *px, int w, int h, double cx, double cy, double scale) {
    double step = (WIDTH + APART) * scale;
    for (int k = 0; k < HEARTS; k++) {
        Look l = look_of(r, k);
        draw_one(&l, px, w, h, cx + (k - (HEARTS - 1) / 2.0) * step, cy, scale);
    }
}
