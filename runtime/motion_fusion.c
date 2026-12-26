// Six-axis sensor states from gyro and accelerometer samples (motion.h).
//
// The gyro says how fast the controller turns; added up, that gives where it points, right away and smoothly, but the
// small errors add up as well. The accelerometer says where down is, but only while the hand does not push or shake.
// So the frame below turns with the gyro and is drawn gently toward the measured down. That matters for aiming: the
// game divides a turn into "up and down" and "left and right" by this down, and with a wrong one a tilt of the
// controller also moves the aim sideways. Nothing corrects the direction along the horizon; there only a good gyro bias
// helps (motion_bias.c).
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "cfg_live.h"
#include "host.h"
#include "motion.h"
#include "motion_bias.h"
#include "platform/platform.h"

enum { KEPT = 64 };                // states kept for reading
#define FRESH_NS 200000000ull      // the newest state is current for this long
#define USUAL_STEP 0.004           // s between samples, when the clock cannot tell
#define LONGEST_STEP 0.05          // s; more is a gap, over which nothing is known
#define ANY_READING 0.5            // G; a sensor that was just switched on reports zeros until its first reading
#define TURN (2 * M_PI)

typedef struct { double x, y, z; } Vec;
static Vec vec(const double v[3]) { return (Vec){v[0], v[1], v[2]}; }
static Vec add(Vec a, Vec b, double times) { return (Vec){a.x + b.x * times, a.y + b.y * times, a.z + b.z * times}; }
static Vec scaled(Vec a, double by) { return (Vec){a.x * by, a.y * by, a.z * by}; }
static double dot(Vec a, Vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static double size(Vec a) { return sqrt(dot(a, a)); }
static Vec cross(Vec a, Vec b) { return (Vec){a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }

struct MotionFusion {
    PlatMutex lock;
    int saves;                     // a measured bias goes to totk.ini
    GyroBias bias;
    // The world as the controller sees it: the directions of the world's up and of its x axis in controller
    // coordinates. The world's y axis is up x ahead.
    Vec up, ahead;
    double angle[3];
    int begin;                     // the next reading begins a new world
    int slant_free;                // the gyro_roll_free the world was begun with
    Vec real_up;                   // gyro_roll_free: up as last measured, and
    double tilt;                   // how far the controller without its slant is tilted: 0 on its back, a quarter turn standing
    MotionState kept[KEPT];        // state number n (from 1) is in kept[n % KEPT]
    uint64_t count, count_at_begin;
    uint64_t last_ns;              // of the newest sample, 0 none
};

// ---- settings ----

int motion_calibration_enabled(void) {
    static CfgLiveBool on = {.name = "TOTK_GYRO_CALIBRATION"};
    return cfg_live_bool(&on);
}

// Off by default: players found aiming worse with it, for a reason not found yet.
int motion_auto_bias_enabled(void) {
    static CfgLiveBool on = {.name = "TOTK_GYRO_AUTO_BIAS"};
    return cfg_live_bool(&on);
}

int motion_roll_free_enabled(void) {
    static CfgLiveBool on = {.name = "TOTK_GYRO_ROLL_FREE"};
    return cfg_live_bool(&on);
}

// ---- the world frame ----

// v, a fixed direction of the world, as the controller sees it after turning at rate (rad/s) for dt.
static Vec seen_after(Vec v, Vec rate, double dt) {
    double speed = size(rate), by = speed * dt;
    if (by < 1e-12) return v;
    Vec axis = scaled(rate, 1 / speed);
    Vec turned = add(scaled(v, cos(by)), cross(axis, v), -sin(by));
    return add(turned, axis, dot(axis, v) * (1 - cos(by)));
}

// Keeps the two directions of length one and at a right angle; up is the one that is measured, so ahead gives way.
static void frame_square(MotionFusion *m) {
    m->up = scaled(m->up, 1 / size(m->up));
    Vec flat = add(m->ahead, m->up, -dot(m->ahead, m->up));
    m->ahead = scaled(flat, 1 / size(flat));
}

// A new world around a controller at rest: up against gravity, x where the controller's x points (its y when x stands
// nearly upright).
static void frame_begin(MotionFusion *m, Vec acc) {
    m->up = scaled(acc, -1 / size(acc));
    m->ahead = fabs(m->up.x) > 0.9 ? (Vec){0, 1, 0} : (Vec){1, 0, 0};
    frame_square(m);
}

// How fast (1/s) to believe the measured down. Not at all while the hand accelerates the controller; slowly while it
// moves; quickly while it is held still or aims slowly, so that a down that went wrong is right again for the next shot.
static double down_trust(double pull, double speed) {
    double off = fabs(pull - 1);
    if (off >= 0.15) return 0;
    return off < 0.05 && speed < 0.5 ? 4.0 : 0.5;
}

static void frame_turn(MotionFusion *m, Vec acc, Vec gyro, double dt) {
    double pull = size(acc), trust = down_trust(pull, size(gyro));
    Vec rate = gyro;
    if (trust > 0) rate = add(rate, cross(m->up, scaled(acc, 1 / pull)), trust);   // the turn that brings up opposite to down
    m->up = seen_after(m->up, rate, dt);
    m->ahead = seen_after(m->ahead, rate, dt);
    frame_square(m);
}

// ---- gyro_roll_free ----

// Many hold a handheld with one side lower. Its x axis then is not level, and tilting the screen, a turn about that
// axis, is for the game partly a turn along the horizon: the aim goes up at a slant. This turns a sample into that of
// the same controller held without the slant, making the same aim:
// - tilting it (about its own x axis) stays tilting, at the same speed;
// - turning it along the horizon keeps its full speed. That speed is what the gyro's y and z show of the turn about
//   up, divided by how much of up lies in the y-z plane (the rest shows on x and is taken for tilting). When x is
//   steeper than 60 degrees too little of it is left to divide by, and the divisor stops there;
// - gravity points down as such a controller would measure it, with the measured strength, so that shaking still works.
static void slant_out(MotionFusion *m, Vec *acc, Vec *gyro, double dt) {
    const double least = 0.25;   // cos^2 of 60 degrees
    double pull = size(*acc), trust = down_trust(pull, size(*gyro));
    if (m->begin || trust > 0) m->real_up = scaled(*acc, -1 / pull);   // while shaken, the last good one
    Vec up = m->real_up;
    double share = up.y * up.y + up.z * up.z, measured = atan2(up.y, up.z);
    if (m->begin) m->tilt = share >= least ? measured : M_PI / 2;
    double before = m->tilt, halfway = before + gyro->x * dt / 2, after = before + gyro->x * dt;
    if (!m->begin && share >= least) after += trust * dt * remainder(measured - after, TURN);
    m->tilt = remainder(after, TURN);
    double along = (gyro->y * up.y + gyro->z * up.z) / fmax(share, least);
    *gyro = (Vec){gyro->x, along * sin(halfway), along * cos(halfway)};
    *acc = (Vec){0, -pull * sin(m->tilt), -pull * cos(m->tilt)};
}

// ---- the instance ----

MotionFusion *motion_new(void) {
    MotionFusion *m = calloc(1, sizeof *m);
    if (!m) rt_fatal("motion: out of memory");
    plat_mutex_init(&m->lock);
    bias_forget(&m->bias);
    m->begin = 1;
    return m;
}

static MotionFusion *of_gamepad;
static void of_gamepad_make(void *unused) {
    (void)unused;
    of_gamepad = motion_new();
    of_gamepad->saves = 1;
}

MotionFusion *motion_global(void) {
    static PlatOnce once = PLAT_ONCE_INIT;
    plat_once(&once, of_gamepad_make, NULL);
    return of_gamepad;
}

static void state_keep(MotionFusion *m, Vec acc, Vec gyro, double dt) {
    Vec side = cross(m->up, m->ahead);
    const double a[3] = {acc.x, acc.y, acc.z}, g[3] = {gyro.x, gyro.y, gyro.z};
    const double world[3][3] = {{m->ahead.x, m->ahead.y, m->ahead.z}, {side.x, side.y, side.z}, {m->up.x, m->up.y, m->up.z}};
    MotionState *s = &m->kept[++m->count % KEPT];
    *s = (MotionState){.delta_ns = (int64_t)(dt * 1e9), .sampling = (int64_t)m->count, .attributes = 1};
    for (int i = 0; i < 3; i++) {
        m->angle[i] += g[i] / TURN * dt;
        s->acc[i] = (float)a[i];
        s->gyro[i] = (float)(g[i] / TURN);
        s->angle[i] = (float)m->angle[i];
        for (int w = 0; w < 3; w++) s->dir[3 * i + w] = (float)world[w][i];
    }
}

void motion_feed(MotionFusion *m, const double acc_g[3], const double gyro_rad_s[3], uint64_t now) {
    int calibrated = motion_calibration_enabled(), learn = motion_auto_bias_enabled(), slant_free = motion_roll_free_enabled();
    BiasNews news = {BIAS_QUIET};
    Vec acc = vec(acc_g);
    int reading = size(acc) >= ANY_READING;
    plat_mutex_lock(&m->lock);
    double dt = m->last_ns && now > m->last_ns ? (double)(now - m->last_ns) / 1e9 : USUAL_STEP;
    if (dt > LONGEST_STEP) {
        dt = USUAL_STEP;
        bias_gap(&m->bias);
    }
    m->last_ns = now;
    double turning[3];
    if (bias_take_out(&m->bias, acc_g, gyro_rad_s, dt, now, calibrated, learn, reading, turning, &news)) m->begin = 1;
    if (slant_free != m->slant_free) {   // the other way has another down
        m->slant_free = slant_free;
        m->begin = 1;
    }
    if (reading || !m->begin) {
        Vec gyro = vec(turning);
        if (slant_free) slant_out(m, &acc, &gyro, dt);
        if (m->begin) {
            frame_begin(m, acc);
            memset(m->angle, 0, sizeof m->angle);
            m->begin = 0;
        } else {
            frame_turn(m, acc, gyro, dt);
        }
        state_keep(m, acc, gyro, dt);
    }
    plat_mutex_unlock(&m->lock);
    bias_tell(&news, m->saves);   // writes files and the log: not while the menu waits for the lock
}

int motion_read(MotionFusion *m, MotionState *out, int max, uint64_t now) {
    uint64_t n = 0;
    plat_mutex_lock_shared(&m->lock);
    // A sample can be newer than now: the caller took the time before it came.
    if (max > 0 && (now < m->last_ns || now - m->last_ns < FRESH_NS)) {
        n = m->count - m->count_at_begin;
        if (n > KEPT) n = KEPT;
        if (n > (uint64_t)max) n = (uint64_t)max;
        for (uint64_t i = 0; i < n; i++) out[i] = m->kept[(m->count - i) % KEPT];
    }
    plat_mutex_unlock_shared(&m->lock);
    return (int)n;
}

void motion_restart(MotionFusion *m) {
    plat_mutex_lock(&m->lock);
    m->begin = 1;
    m->count_at_begin = m->count;
    m->last_ns = 0;   // the pause is not a step
    plat_mutex_unlock(&m->lock);
}

// ---- the menu's side of the bias ----

void motion_calibrate_start(MotionFusion *m, const char *pad, uint64_t now) {
    plat_mutex_lock(&m->lock);
    bias_measure(&m->bias, pad, now);
    plat_mutex_unlock(&m->lock);
}

int motion_calib_poll(MotionFusion *m, uint64_t now) {
    BiasNews news = {BIAS_QUIET};
    plat_mutex_lock(&m->lock);
    bias_silent(&m->bias, now, &news);
    int state = bias_state(&m->bias);
    plat_mutex_unlock(&m->lock);
    bias_tell(&news, 0);
    return state;
}

void motion_bias_load(MotionFusion *m) {
    double value[3];
    bias_read_settings(value);
    plat_mutex_lock(&m->lock);
    bias_set(&m->bias, value);
    plat_mutex_unlock(&m->lock);
}

void motion_bias_reset(MotionFusion *m) {
    plat_mutex_lock(&m->lock);
    bias_forget(&m->bias);
    plat_mutex_unlock(&m->lock);
}
