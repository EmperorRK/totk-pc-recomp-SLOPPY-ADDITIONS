// runtime/mv_measure.c on made-up pictures: a background and a box in front of it, each moving its own way, drawn with a
// jitter as the game does. The motion is known, so right vectors have to come out as right, and each kind of wrong ones
// as what it is.
#include "mv_measure.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void failed(int line, const char *c) { printf("line %d: %s\n", line, c); fflush(stdout); _Exit(1); }
#define CHECK(c) ((c) ? (void)0 : failed(__LINE__, #c))

enum { W = 260, H = 180, X0 = 90, Y0 = 60, X1 = 190, Y1 = 140 };
static float now[W * H], before[W * H], camera[W * H][2], all[W * H][2], shown[4 * W * H];
static const float cam[2] = {1.75f, -0.5f}, box[2] = {-3.25f, 2.5f}, jit[2] = {0.25f, -0.375f}, jit_before[2] = {-0.125f, 0.4375f};

static float wave(float x, float y, int kind) {     // detail of a few pixels, never the same twice nearby
    static const float dir[2][5][3] = {{{0.9f, 0.2f, 1}, {-0.3f, 0.8f, 2}, {0.45f, 0.53f, 0}, {0.13f, -0.31f, 4}, {0.71f, -0.63f, 3}},
                                       {{0.7f, 0.5f, 3}, {0.4f, -0.75f, 1}, {0.83f, 0.11f, 5}, {-0.21f, 0.35f, 2}, {0.29f, 0.93f, 0}}};
    float v = 0;
    for (int i = 0; i < 5; i++) v += sinf(dir[kind][i][0] * x + dir[kind][i][1] * y + dir[kind][i][2]);
    return kind ? 2.4f + 0.45f * v : 1.2f + 0.2f * v;
}
static int in_box(float x, float y) { return x >= X0 && x < X1 && y >= Y0 && y < Y1; }

typedef struct { float cx, cy, bx, by; } Wrong;     // what the given vectors have of the true ones: the background's, the box's own part
static MvMeasure one(Wrong k, float turn, int drag, float light) {
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            int i = y * W + x;
            float u = (float)x - jit[0], v = (float)y - jit[1];         // where this frame has it, without the jitter
            now[i] = in_box(u, v) ? wave(u + box[0], v + box[1], 1) : wave(u + cam[0], v + cam[1], 0);
            u = (float)x - jit_before[0], v = (float)y - jit_before[1];
            before[i] = light * (in_box(u - box[0], v - box[1]) ? wave(u, v, 1) : wave(u, v, 0));
            camera[i][0] = k.cx * cam[0], camera[i][1] = k.cy * cam[1];
            int b = in_box((float)x - jit[0], (float)y - jit[1]);
            all[i][0] = camera[i][0] + (b ? k.bx * (box[0] - cam[0]) : 0), all[i][1] = camera[i][1] + (b ? k.by * (box[1] - cam[1]) : 0);
        }
    for (int y = 0; y < 2 * H; y++)
        for (int x = 0; x < 2 * W; x++) {
            float u = ((float)x + 0.5f) / 2 - 0.5f, v = ((float)y + 0.5f) / 2 - 0.5f;
            shown[y * 2 * W + x] = in_box(u, v) ? (drag ? 0.5f : 1) * wave(u + box[0], v + box[1], 1) : wave(u + cam[0], v + cam[1], 0);
        }
    MvPictures p = {.w = W, .h = H, .now = now, .before = before, .camera = camera, .all = all, .shift = {turn * (jit_before[0] - jit[0]), turn * (jit_before[1] - jit[1])},
                    .shown = drag < 0 ? NULL : shown, .shown_w = 2 * W, .shown_h = 2 * H, .jitter = {jit[0], jit[1]}};
    MvMeasure m;
    CHECK(mv_measure(&p, &m));
    CHECK(m.pixels == (W - 4) * (H - 4) && m.camera_way > 0.99 * hypotf(k.cx * cam[0], k.cy * cam[1]) && m.camera_way < 1.01 * hypotf(k.cx * cam[0], k.cy * cam[1]));
    return m;
}
static double every(const MvMeasure *m, int g) { return mv_mean(&m->every[g]); }

static void pictures(void) {
    const Wrong right = {1, 1, 1, 1};
    MvMeasure m = one(right, 1, 0, 1), n;
    // The vectors are right: least difference, on what was measured, of the right length
    CHECK(m.objects > 7500 && m.objects < 8200 && !m.wild && m.tried > 7400 && m.tried <= m.objects && mv_best_object(&m) == MV_O_AS_IS);
    for (int g = 0; g < MV_EVERY_N; g++) CHECK(g == MV_ALL || every(&m, g) > 1.25 * every(&m, MV_ALL));
    CHECK(every(&m, MV_STILL) > every(&m, MV_CAMERA) && every(&m, MV_ALL_BACK) > every(&m, MV_ALL_BARE));
    for (int g = 0; g < MV_OBJECT_N; g++) CHECK(g == MV_O_AS_IS || mv_mean(&m.object[g]) > 2 * mv_mean(&m.object[MV_O_AS_IS]));
    CHECK(mv_spread_at(&m.off[MV_OFF_ALL], 0.5) < 0.2 && mv_spread_at(&m.off[MV_OFF_ALL], 0.9) < 0.55 && mv_spread_at(&m.off[MV_OFF_FLOOR], 0.5) < 0.15 && mv_spread_at(&m.off[MV_OFF_FLOOR], 0.9) < 0.55);
    CHECK(fabs(mv_spread_at(&m.off[MV_OFF_CAMERA], 0.5) - hypotf(box[0] - cam[0], box[1] - cam[1])) < 0.1);
    CHECK(m.off[MV_OFF_ALL].n > m.tried * 8 / 10 && m.nearer > m.off[MV_OFF_ALL].n * 96 / 100 && fabs(m.along / m.square - 1) < 0.05);
    CHECK(m.off[MV_OFF_FLOOR].n > 2800 && m.off[MV_OFF_FLOOR].n < 4300 && m.lost < 250);
    // The picture shown is as sharp where something moves
    CHECK(m.trail[0].n > 2000 && m.trail[1].n > 350 && mv_mean(&m.trail[0]) < 0.02 && mv_mean(&m.trail[1]) < 0.02);
    n = one(right, 1, 1, 1);
    CHECK(mv_mean(&n.trail[1]) > 0.25 && mv_mean(&n.trail[0]) < 0.01);
    n = one(right, 1, -1, 1);
    CHECK(!n.trail[0].n && !n.trail[1].n && isnan(mv_mean(&n.trail[0])));
    // New light costs every guess the same
    n = one(right, 1, 0, 0.9f);
    CHECK(every(&n, MV_ALL) > 0.04 && mv_best_object(&n) == MV_O_AS_IS && mv_spread_at(&n.off[MV_OFF_ALL], 0.5) < 0.2);
    // The jitter the wrong way round
    n = one(right, -1, 0, 1);
    CHECK(every(&n, MV_ALL_BACK) < every(&n, MV_ALL_BARE) && every(&n, MV_ALL_BARE) < every(&n, MV_ALL));
    // The object's part is wrong: the guess that mends it wins
    static const struct { float x, y; int best; } parts[] = {{0.5f, 0.5f, MV_O_TWICE}, {2, 2, MV_O_HALF}, {-1, -1, MV_O_BACK}, {-1, 1, MV_O_TURN_X}, {1, -1, MV_O_TURN_Y}, {1 / 1.5f, 1 / 1.5f, MV_O_MORE}};
    for (int i = 0; i < 6; i++) {
        n = one((Wrong){1, 1, parts[i].x, parts[i].y}, 1, 0, 1);
        CHECK(mv_best_object(&n) == parts[i].best);
        if (parts[i].x == parts[i].y) CHECK(fabs(n.along / n.square * parts[i].x - 1) < 0.15);
    }
    n = one((Wrong){1, 1, -1, -1}, 1, 0, 1);            // worse than nothing: lost, and where
    CHECK(n.lost > n.off[MV_OFF_ALL].n * 9 / 10 && n.nearer < 150);
    CHECK(n.box[0] >= X0 && n.box[0] <= X0 + 8 && n.box[1] >= Y0 - 1 && n.box[1] <= Y0 + 8 && n.box[2] < X1 + 1 && n.box[2] >= X1 - 9 && n.box[3] < Y1 && n.box[3] >= Y1 - 9);
    // Sums
    MvMeasure sum = m;
    mv_measure_add(&sum, &n);
    CHECK(sum.pixels == 2 * m.pixels && sum.objects == m.objects + n.objects && fabs(sum.camera_way - m.camera_way) < 1e-6 && sum.tried == m.tried + n.tried && sum.nearer == m.nearer + n.nearer);
    CHECK(sum.lost == m.lost + n.lost && sum.box[0] <= n.box[0] && sum.box[3] >= n.box[3] && sum.off[MV_OFF_ALL].n == m.off[MV_OFF_ALL].n + n.off[MV_OFF_ALL].n);
    CHECK(sum.off[1].bin[1] == m.off[1].bin[1] + n.off[1].bin[1] && fabs(mv_mean(&sum.every[MV_ALL]) - (every(&m, MV_ALL) + every(&n, MV_ALL)) / 2) < 1e-6);
    CHECK(sum.trail[1].n == m.trail[1].n + n.trail[1].n && sum.object[3].n == m.object[3].n + n.object[3].n && sum.along == m.along + n.along);
    MvMeasure none = {0};
    mv_measure_add(&none, &n);
    CHECK(!memcmp(none.box, n.box, sizeof n.box) && fabs(none.camera_way - n.camera_way) < 1e-9);
    // In words
    static char s[1800];
    CHECK(mv_measure_text(&n, s, sizeof s) && strstr(s, "best: turned round") && strstr(s, "lost in x ") && strstr(s, "ratio "));
    memset(s, 'x', sizeof s);
    CHECK(!mv_measure_text(&n, s, 100) && strlen(s) == 99 && s[100] == 'x');
    MvMeasure zero = {0};
    CHECK(mv_measure_text(&zero, s, sizeof s) && !strstr(s, "best") && mv_best_object(&zero) == -1);
}

static void odd_ones(void) {
    MvMeasure m = one((Wrong){1, 1, 1, 1}, 1, 0, 1), n;
    MvPictures p = {.w = W, .h = H, .now = now, .before = before, .camera = camera, .all = all, .shift = {jit_before[0] - jit[0], jit_before[1] - jit[1]}};
    camera[50 * W + 50][0] = NAN, camera[50 * W + 60][1] = 300, camera[50 * W + 70][0] = -INFINITY, all[51 * W + 50][0] = NAN;
    CHECK(mv_measure(&p, &n) && n.wild == 3 && n.every[MV_ALL].n < m.every[MV_ALL].n && n.every[MV_ALL].n >= m.every[MV_ALL].n - 4 && isfinite(n.camera_way));
    CHECK(n.every[MV_STILL].n == m.every[MV_STILL].n - 3 && isfinite(mv_mean(&n.every[MV_CAMERA])) && n.objects == m.objects + 1);      // the far one is told apart from its `all`
    for (int i = 0; i < W * H; i++) now[i] = before[i] = 1;            // nothing to be found, and nothing wrong
    CHECK(mv_measure(&p, &n) && !n.off[MV_OFF_ALL].n && !n.off[MV_OFF_FLOOR].n && every(&n, MV_ALL) == 0 && n.tried);
    CHECK(isnan(mv_spread_at(&n.off[MV_OFF_ALL], 0.5)));
    for (int i = 0; i < W * H; i++) now[i] = before[i] = 0;
    CHECK(mv_measure(&p, &n) && every(&n, MV_ALL) == 0 && !n.off[MV_OFF_FLOOR].n);
    for (int i = 0; i < W * H; i++) now[i] = before[i] = 1 + 0.01f * wave((float)(i % W), (float)(i / W), 0);
    CHECK(mv_measure(&p, &n) && !n.off[MV_OFF_FLOOR].n);                // too even: noise would do as well
    // Between pixels, on a slope
    memset(camera, 0, sizeof camera), memset(all, 0, sizeof all);
    for (int i = 0; i < W * H; i++) before[i] = 10 + (float)(i % W) + 3 * (float)(i / W), now[i] = before[i] + 0.25f + 3 * 0.75f;
    p.shift[0] = 0.25f, p.shift[1] = 0.75f;
    CHECK(mv_measure(&p, &n) && every(&n, MV_ALL) < 1e-6 && n.every[MV_ALL].n == (W - 4) * (H - 4));
    // What was beyond the right edge is not looked for in the next row
    uint32_t v = 1;
    for (int i = 0; i < W * H; i++) v = v * 1664525 + 1013904223, before[i] = 0.2f + (float)(v >> 20) / 4096;
    for (int i = 0; i < W * H; i++) now[i] = before[(i + 6) % (W * H)], camera[i][0] = all[i][0] = i % W > W - 30 ? 6 : NAN;
    p.shift[0] = p.shift[1] = 0;
    CHECK(mv_measure(&p, &n) && n.off[MV_OFF_FLOOR].n > 270 && n.off[MV_OFF_FLOOR].n < 370);
    p.w = 4;
    CHECK(!mv_measure(&p, &n) && !n.pixels);
    p.w = 5, p.h = 5;
    CHECK(mv_measure(&p, &n) && n.pixels == 1);
    MvSpread s = {0};
    s.bin[2] = 5, s.bin[10] = 4, s.bin[MV_BINS - 1] = 1, s.n = 10;
    CHECK(fabsf(mv_spread_at(&s, 0.4) - 0.125f) < 1e-4f && fabsf(mv_spread_at(&s, 0.5) - 0.525f) < 1e-4f && mv_spread_at(&s, 0.95) > 29);
}

static void many_objects(void) {        // more than are looked for: a pick of them, spread over the picture
    enum { BIG = 600 };
    static float a[BIG * BIG], b[BIG * BIG], v[BIG * BIG][2], c[BIG * BIG][2];
    for (int y = 0; y < BIG; y++)
        for (int x = 0; x < BIG; x++) {
            int i = y * BIG + x;
            a[i] = wave((float)x, (float)y + 2, 0), b[i] = wave((float)x, (float)y, 0), v[i][0] = c[i][0] = 0, c[i][1] = y < 300 ? 2 : -1;
        }
    MvPictures p = {.w = BIG, .h = BIG, .now = a, .before = b, .camera = v, .all = c};
    MvMeasure m;
    CHECK(mv_measure(&p, &m) && m.objects == 596 * 596 && m.tried > 7600 && m.tried < 8400);
    CHECK(m.lost > 3400 && m.lost < 4400 && m.box[0] < 10 && m.box[2] > 585 && m.box[1] >= 300 && m.box[1] < 306 && m.box[3] > 585);
}

int main(void) {
    pictures();
    odd_ones();
    many_objects();
    return 0;
}
