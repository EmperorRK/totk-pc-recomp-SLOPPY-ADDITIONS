// runtime/movie_fit.c: a movie frame in the game's format, and its picture made smaller by exact averages.
#include "movie_fit.h"
#include "services_check.h"

enum { MOST_W = 320, MOST_H = 200, GAP = 13 };
static uint8_t source[3][MOST_H][MOST_W + GAP], frame[MOST_W * MOST_H * 2];
static const uint8_t *const planes[3] = {source[0][0], source[1][0], source[2][0]};
static const int strides[3] = {MOST_W + GAP, MOST_W + GAP, MOST_W + GAP};

// The mean of the plane over the area that pixel x, y of a to_w x to_h picture covers, added up slowly.
static double mean(const uint8_t (*p)[MOST_W + GAP], int w, int h, int to_w, int to_h, int x, int y) {
    const double x0 = (double)x * w / to_w, x1 = (double)(x + 1) * w / to_w, y0 = (double)y * h / to_h, y1 = (double)(y + 1) * h / to_h;
    double sum = 0;
    for (int j = (int)y0; j < h && j < y1; j++)
        for (int i = (int)x0; i < w && i < x1; i++) sum += p[j][i] * (fmin(x1, i + 1) - fmax(x0, i)) * (fmin(y1, j + 1) - fmax(y0, j));
    return sum / ((x1 - x0) * (y1 - y0));
}

static void check(int w, int h, unsigned out_w, unsigned out_h, int want_w, int want_h) {
    int pw = 0, ph = 0, wrong = 0;
    MovieFit *f = movie_fit_new(w, h, out_w, out_h);
    SAME(movie_fit_size(f, &pw, &ph), want_w != w || want_h != h);
    CHECK(pw == want_w && ph == want_h, "%dx%d on %ux%u: %dx%d, wanted %dx%d", w, h, out_w, out_h, pw, ph, want_w, want_h);
    memset(frame, 0xee, sizeof frame);
    movie_fit_frame(f, planes, strides, frame);
    const int left = (w - pw) / 4 * 2, top = (h - ph) / 4 * 2;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const int in = x >= left && x < left + pw && y >= top && y < top + ph;
            wrong += fabs(frame[y * w + x] - (in ? mean(source[0], w, h, pw, ph, x - left, y - top) : 16)) > 0.501;
        }
    for (int y = 0; y < h / 2; y++)
        for (int x = 0; x < w; x++) {
            const int px = x / 2 - left / 2, py = y - top / 2, in = px >= 0 && px < pw / 2 && py >= 0 && py < ph / 2;
            wrong += fabs(frame[w * h + y * w + x] - (in ? mean(source[1 + x % 2], w / 2, h / 2, pw / 2, ph / 2, px, py) : 128)) > 0.501;
        }
    CHECK(!wrong, "%dx%d on %ux%u: %d bytes are not the mean", w, h, out_w, out_h, wrong);
    CHECK(frame[w * h * 3 / 2] == 0xee, "nothing after the frame");
    movie_fit_free(f);
}

int main(void) {
    for (int p = 0; p < 3; p++)
        for (int y = 0; y < MOST_H; y++)
            for (int x = 0; x < MOST_W + GAP; x++) source[p][y][x] = y < 20 ? 255 : (uint8_t)random_bits();
    check(320, 180, 0, 0, 320, 180);
    check(320, 180, 1920, 1080, 320, 180);
    check(320, 180, 0, 1080, 320, 180);
    check(320, 180, 1920, 0, 320, 180);
    check(320, 180, 1939, 1080, 320, 180);       // less than a hundredth wider
    check(320, 180, 1905, 1080, 320, 180);
    check(320, 180, 3440, 1440, 238, 180);
    check(320, 180, 2560, 1080, 240, 180);
    check(320, 180, 5120, 1440, 160, 180);
    check(320, 180, 1280, 800, 320, 162);
    check(320, 180, 1024, 768, 320, 136);
    check(320, 180, 1080, 1920, 320, 56);
    check(320, 180, 100000, 10, 2, 180);
    check(320, 180, 10, 100000, 320, 2);
    check(16, 16, 32, 16, 8, 16);
    check(18, 16, 16, 32, 18, 8);
    check(14, 16, 64, 16, 14, 16);               // too small to matter
    check(16, 14, 64, 16, 16, 14);
    movie_fit_free(NULL);
    DONE("movie_fit");
}
