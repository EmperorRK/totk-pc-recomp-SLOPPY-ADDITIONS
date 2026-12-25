// runtime/fg_camera.c: cameras with known planes, places and views, through both ways of clip space and the viewport's depth
// range, against what comes back.
#include "host.h"
#include "vk_fg.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void failed(int line, const char *c) { printf("line %d: %s\n", line, c); fflush(stdout); _Exit(1); }
#define CHECK(c) ((c) ? (void)0 : failed(__LINE__, #c))
static int said;
void rt_log(const char *f, ...) { (void)f, said++; }

static float rows[44];
static void view(const double pos[3], double yaw, double pitch) {
    const double r[3] = {cos(yaw), 0, -sin(yaw)}, b[3] = {sin(yaw) * cos(pitch), -sin(pitch), cos(yaw) * cos(pitch)};
    const double u[3] = {b[1] * r[2] - b[2] * r[1], b[2] * r[0] - b[0] * r[2], b[0] * r[1] - b[1] * r[0]};
    const double *const axis[3] = {r, u, b};
    for (int k = 0; k < 3; k++) {
        double way = 0;
        for (int i = 0; i < 3; i++) rows[4 * k + i] = (float)axis[k][i], way += axis[k][i] * pos[i];
        rows[4 * k + 3] = (float)-way;
    }
}
// Clip z at distance t is a + b t, w is t; z / w runs from `first` at the near plane to `last` at the far one
static void lens(double near_m, double far_m, double first, double last, double fov) {
    const double a = isinf(far_m) ? (first - last) * near_m : (first - last) * near_m * far_m / (far_m - near_m), b = first - a / near_m;
    memset(rows + 32, 0, 12 * sizeof *rows);
    rows[33] = (float)(1 / tan(fov / 2)), rows[38] = (float)-b, rows[39] = (float)a, rows[42] = -1;
}
static int near_to(double a, double b, double part) { return fabs(a - b) <= part * fabs(b); }

int main(void) {
    VkFgScene s;
    const float usual[2] = {0, 1}, turned[2] = {1, 0};
    const double at[3] = {1200, 340, -77};
    // The planes, each way round
    for (int minus_w = 0; minus_w < 2; minus_w++)
        for (int back = 0; back < 2; back++)
            for (int over = 0; over < 2; over++)
                for (int endless = 0; endless < 2; endless++) {
                    const double low = minus_w ? -1 : 0, far_m = endless ? INFINITY : 800;
                    view(at, 0.7, 0.3), lens(0.5, far_m, back ? 1 : low, back ? low : 1, 0.9);
                    memset(&s, 0xcc, sizeof s);
                    vk_fg_camera(rows, minus_w, over ? turned : usual, &s);
                    CHECK(near_to(s.near_m, 0.5, 1e-3) && s.infinite == endless && near_to(s.far_m, endless ? 1e7 : 800, 0.01) && near_to(s.fov_y, 0.9, 1e-5));
                    CHECK(s.inverted == (back != over));
                }
    // The place and the view
    for (int i = 0; i < 3; i++) CHECK(near_to(s.pos[i], at[i], 1e-4));
    CHECK(near_to(s.fwd[0], -sin(0.7) * cos(0.3), 1e-5) && near_to(s.fwd[1], sin(0.3), 1e-5) && near_to(s.fwd[2], -cos(0.7) * cos(0.3), 1e-5));
    CHECK(near_to(s.right[0], cos(0.7), 1e-5) && fabsf(s.right[1]) < 1e-6f && near_to(s.up[1], cos(0.3), 1e-5));
    // Rows of a projection that is none
    memset(rows + 32, 0, 12 * sizeof *rows);
    vk_fg_camera(rows, 1, usual, &s);
    CHECK(s.near_m == 0.1f && s.infinite && s.far_m == 1e7f && near_to(s.fov_y, 1.5707963, 1e-6));
    rows[39] = 1;                       // the same depth everywhere
    vk_fg_camera(rows, 1, usual, &s);
    CHECK(s.near_m == 0.1f && s.infinite);

    // Cuts: 10 m, and 35 degrees (0.82 is the cosine of 34.9)
    lens(0.1, 5000, -1, 1, 1);
    double p[3] = {0, 0, 0};
#define LOOK(yaw) (view(p, yaw, 0), vk_fg_camera(rows, 1, usual, &s))
    LOOK(0);
    CHECK(!LOOK(0));
    p[0] = 9.9;
    CHECK(!LOOK(0));
    p[0] = 9.9, p[2] = 9.9;
    CHECK(!LOOK(0));                    // 9.9 m from the last one, not from the first
    p[0] = 17, p[2] = 17.1;
    CHECK(LOOK(0) && !LOOK(0));
    CHECK(!LOOK(0.59) && !LOOK(0) && LOOK(0.63) && !LOOK(0.63) && !LOOK(1.2));

    // The log: once for each kind of camera, and a warning where the motion shader would be wrong
    const float half[2] = {0, 0.5f};
    said = 0;
    LOOK(1.2);
    CHECK(said == 0);
    lens(0.1, 5000, 1, -1, 1), LOOK(1.2), LOOK(1.2);
    CHECK(said == 1);
    lens(0.1, INFINITY, 1, -1, 1), vk_fg_camera(rows, 1, half, &s), vk_fg_camera(rows, 1, half, &s);
    CHECK(said == 3);
    lens(0.1, 5000, 1, 0, 1), vk_fg_camera(rows, 0, usual, &s);
    CHECK(said == 5);
    puts("ok");
}
