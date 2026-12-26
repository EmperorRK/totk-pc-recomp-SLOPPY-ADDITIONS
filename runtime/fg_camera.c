// The camera for frame generation and AMD's upscalers, out of the game's camera block (vk_fg.h vk_fg_camera).
#include <math.h>
#include <string.h>

#include "host.h"
#include "vk_fg.h"

static float dot(const float *a, const float *b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

// A jump of the place by more than 10 m or of the view by more than 35 degrees is no motion of one frame
static int is_cut(const VkFgScene *s) {
    static float pos[3], fwd[3];          // no view at first, from which any is a jump
    const float way[3] = {s->pos[0] - pos[0], s->pos[1] - pos[1], s->pos[2] - pos[2]};
    const int cut = dot(way, way) > 10 * 10 || dot(s->fwd, fwd) < 0.82f;
    memcpy(pos, s->pos, sizeof pos), memcpy(fwd, s->fwd, sizeof fwd);
    return cut;
}

static void tell(const VkFgScene *s, int minus_w, const float dr[2]) {
    static int told = -1;
    const int now = s->inverted | s->infinite << 1;
    if (now == told) return;
    told = now;
    rt_log("fg: the camera sees from %.3g m to %.6g m%s, %.1f degrees high; depth is %d at the near plane", s->near_m, s->far_m,
           s->infinite ? " (without an end)" : "", s->fov_y * 57.29578f, s->inverted);
    if (!minus_w || fabsf(dr[0]) > 1e-6f || fabsf(dr[1] - 1) > 1e-6f)
        rt_log("fg: clip space or the depth range (%g to %g) is not what shaders/scene_motion.comp expects: the motion is wrong", dr[0], dr[1]);
}

int vk_fg_camera(const float *rows, int minus_w, const float dr[2], VkFgScene *s) {
    // The view: right, up and back, each with the way to the origin along it
    const float *right = rows, *up = rows + 4, *back = rows + 8, *y = rows + 32, *z = rows + 36, *w = rows + 40;
    for (int i = 0; i < 3; i++) {
        s->right[i] = right[i], s->up[i] = up[i], s->fwd[i] = -back[i];
        s->pos[i] = -(right[i] * right[3] + up[i] * up[3] + back[i] * back[3]);
    }
    s->fov_y = 2 * atanf(1 / (y[1] > 1e-3f ? y[1] : 1));

    // t metres ahead, clip z is z3 - z2 t and clip w is w3 - w2 t. Their quotient goes one way with t, up if this holds:
    const int grows = (double)z[3] * w[2] > (double)z[2] * w[3];
    // and has the value `end` at the t of
    const double low = minus_w ? -1 : 0, ends[2] = {grows ? low : 1, grows ? 1 : low};
    double t[2];
    for (int i = 0; i < 2; i++) {
        const double under = z[2] - ends[i] * w[2];
        t[i] = fabs(under) > 1e-12 ? (z[3] - ends[i] * w[3]) / under : -1;
    }
    s->near_m = t[0] > 0 ? (float)t[0] : 0.1f;
    s->infinite = !(t[1] > 0 && t[1] < 1e7);
    s->far_m = s->infinite ? 1e7f : (float)t[1];
    s->inverted = grows == (dr[1] < dr[0]);   // the viewport may turn depth round once more
    tell(s, minus_w, dr);
    return is_cut(s);
}
