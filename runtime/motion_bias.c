// The gyro's error at rest (motion_bias.h). A gyro that lies still does not read zero: every axis has a small constant
// error, which would turn the aim slowly on its own. Two ways to find it:
// - the player asks for it (Calibrate gyro) and holds the controller still for a second and a half. The mean of the
//   last second is the error. It is saved together with the controller's name.
// - gyro_auto_bias: the error changes as a controller warms up. Whenever the readings stay as calm as only a controller
//   that was put down gives, their mean slowly becomes the estimate of what is left.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "motion.h"
#include "motion_bias.h"

// The measurement, in samples of the sensor thread's 4 ms. The button press that starts it shakes the controller, so
// the first half second is left out.
enum { SHAKY_SAMPLES = 125, MEAN_SAMPLES = 250 };
#define SILENCE_NS 5000000000ull
// The largest standard deviation (rad/s) on any axis that still counts as held still. It judges how much the readings
// scatter and not how large they are: one Pro Controller reads 0.14 on its z axis lying on a table, with a scatter of
// 0.01 like any other; a steady hand stays under 0.02.
#define HELD_STILL 0.04

// Learning. The limits are ranges (largest minus smallest) over REST_SAMPLES. On a table a Pro Controller stays under
// 0.012 rad/s; in the calmest hand it is two to four times that and mostly above the limit, so a slow aim is not
// mistaken for an error.
#define REST_GYRO_RANGE 0.04     // rad/s
#define REST_ACC_RANGE 0.03      // G
#define REST_ACC_ERROR 0.25      // G: how far from 1 G an accelerometer at rest may read
#define REST_BEFORE_LEARNING 0.5 // s
// The mean must also be near the estimate: far off is a turn at an even speed, not an error. Until the estimate has
// settled it may be further off, and follows quickly; afterwards it follows as slowly as a controller warms up.
#define NEAR_AT_FIRST 0.1        // rad/s
#define NEAR_LATER 0.05
#define FOLLOW_AT_FIRST 0.25     // s
#define FOLLOW_LATER 30.0
#define SETTLE_TIME 1.5          // s of learning
#define SETTLE_NEAR 0.01         // rad/s
#define DRIFT_MOST 0.3           // rad/s on an axis

static double largest3(const double v[3]) { return fmax(fabs(v[0]), fmax(fabs(v[1]), fabs(v[2]))); }

// ---- learning at rest ----

static void drift_forget(GyroBias *b) {
    memset(b->drift, 0, sizeof b->drift);
    b->settled = 0;
    b->learned_with = -1;
    b->learned_s = 0;
    bias_gap(b);
}

void bias_gap(GyroBias *b) {
    b->quiet_s = 0;
    b->rests = 0;
}

// Whether the samples in rest are those of a controller lying still. mean gets their mean rate.
static int lies_still(const GyroBias *b, double mean[3]) {
    double acc_mean[3], gyro_range = 0, acc_range = 0;
    for (int axis = 0; axis < 3; axis++) {
        double sum = 0, acc_sum = 0;
        double lo = b->rest[0].gyro[axis], hi = lo, acc_lo = b->rest[0].acc[axis], acc_hi = acc_lo;
        for (int i = 0; i < REST_SAMPLES; i++) {
            double g = b->rest[i].gyro[axis], a = b->rest[i].acc[axis];
            sum += g, acc_sum += a;
            lo = fmin(lo, g), hi = fmax(hi, g);
            acc_lo = fmin(acc_lo, a), acc_hi = fmax(acc_hi, a);
        }
        mean[axis] = sum / REST_SAMPLES, acc_mean[axis] = acc_sum / REST_SAMPLES;
        gyro_range = fmax(gyro_range, hi - lo), acc_range = fmax(acc_range, acc_hi - acc_lo);
    }
    double pull = sqrt(acc_mean[0] * acc_mean[0] + acc_mean[1] * acc_mean[1] + acc_mean[2] * acc_mean[2]);
    return gyro_range < REST_GYRO_RANGE && acc_range < REST_ACC_RANGE && fabs(pull - 1) < REST_ACC_ERROR;
}

// Learns from one sample (gyro without the measured error, if that is in use). 1 when the estimate settled with it.
static int drift_learn(GyroBias *b, const double acc[3], const double gyro[3], double dt) {
    int at = b->rests++ % REST_SAMPLES;
    memcpy(b->rest[at].gyro, gyro, sizeof b->rest[at].gyro);
    memcpy(b->rest[at].acc, acc, sizeof b->rest[at].acc);
    if (b->rests < REST_SAMPLES) return 0;
    if (b->rests == 2 * REST_SAMPLES) b->rests = REST_SAMPLES;   // still full, and never overflows
    double mean[3], off[3];
    int still = lies_still(b, mean);
    for (int i = 0; i < 3; i++) off[i] = mean[i] - b->drift[i];
    double far = largest3(off);
    if (!still || far >= (b->settled ? NEAR_LATER : NEAR_AT_FIRST)) {
        b->quiet_s = 0;
        if (!b->settled) b->learned_s = 0;
        return 0;
    }
    b->quiet_s += dt;
    if (b->quiet_s < REST_BEFORE_LEARNING) return 0;
    double step = dt / (b->settled ? FOLLOW_LATER : FOLLOW_AT_FIRST);
    for (int i = 0; i < 3; i++) b->drift[i] = fmin(fmax(b->drift[i] + step * off[i], -DRIFT_MOST), DRIFT_MOST);
    b->learned_s += dt;
    if (b->settled || b->learned_s < SETTLE_TIME || far >= SETTLE_NEAR) return 0;
    return b->settled = 1;
}

// ---- the measurement ----

void bias_forget(GyroBias *b) {
    memset(b, 0, sizeof *b);
    b->outcome = MOTION_CALIB_NONE;
    drift_forget(b);
}

void bias_set(GyroBias *b, const double value[3]) {
    memcpy(b->bias, value, sizeof b->bias);
    b->known = 1;
    b->outcome = MOTION_CALIB_DONE;
    drift_forget(b);   // it was what the error before this one left over
}

void bias_measure(GyroBias *b, const char *pad, uint64_t now) {
    b->measuring = 1;
    b->samples = 0;
    memset(b->mean, 0, sizeof b->mean);
    memset(b->spread, 0, sizeof b->spread);
    b->begun_ns = b->heard_ns = now;
    snprintf(b->pad, sizeof b->pad, "%s", pad ? pad : "");
}

int bias_state(const GyroBias *b) { return b->measuring ? MOTION_CALIB_COLLECTING : b->outcome; }

// Ends a measurement that led to nothing. An error known from before stays in use, and the menu goes on showing it.
static void measure_drop(GyroBias *b, int outcome) {
    b->measuring = 0;
    b->outcome = b->known ? MOTION_CALIB_DONE : outcome;
}

// The time of a sample may be later than now, when the menu asks while the sensor thread stores one.
int bias_silent(GyroBias *b, uint64_t now, BiasNews *news) {
    if (!b->measuring || now <= b->heard_ns || now - b->heard_ns <= SILENCE_NS) return 0;
    measure_drop(b, MOTION_CALIB_FAILED);
    news->what = BIAS_SILENT;
    news->samples = b->samples;
    news->seconds = (double)(now - b->begun_ns) / 1e9;
    return 1;
}

// One raw sample of a measurement. 1 when it was the last one and an error is known now.
static int measure_sample(GyroBias *b, const double raw[3], BiasNews *news) {
    int n = ++b->samples - SHAKY_SAMPLES;
    if (n <= 0) return 0;
    for (int i = 0; i < 3; i++) {   // mean and spread as they grow, without large sums
        double before = raw[i] - b->mean[i];
        b->mean[i] += before / n;
        b->spread[i] += before * (raw[i] - b->mean[i]);
    }
    if (n < MEAN_SAMPLES) return 0;
    b->measuring = 0;
    news->spread = sqrt(largest3(b->spread) / n);
    news->samples = n;
    memcpy(news->value, b->mean, sizeof news->value);
    snprintf(news->pad, sizeof news->pad, "%s", b->pad);
    if (news->spread > HELD_STILL) {
        b->outcome = MOTION_CALIB_MOVED;
        news->what = BIAS_MOVED;
        return 0;
    }
    bias_set(b, b->mean);
    news->what = BIAS_MEASURED;
    return 1;
}

int bias_take_out(GyroBias *b, const double acc[3], const double raw[3], double dt, uint64_t now, int measured_on,
                  int learn_on, int quiet_possible, double out[3], BiasNews *news) {
    int fresh = 0;
    if (b->measuring && !measured_on) measure_drop(b, MOTION_CALIB_NONE);   // switched off meanwhile
    if (b->measuring && !bias_silent(b, now, news)) {
        b->heard_ns = now;
        fresh = measure_sample(b, raw, news);
    }
    for (int i = 0; i < 3; i++) out[i] = raw[i] - (measured_on ? b->bias[i] : 0);
    // What was learned is only right on top of the same measured error.
    if (b->learned_with != (learn_on ? measured_on : -1)) {
        drift_forget(b);
        if (learn_on && quiet_possible) b->learned_with = measured_on;
    }
    if (learn_on && quiet_possible && drift_learn(b, acc, out, dt)) {
        news->what = BIAS_LEARNED;
        news->samples = measured_on;
        memcpy(news->value, b->drift, sizeof news->value);
    }
    for (int i = 0; i < 3; i++) out[i] -= b->drift[i];
    return fresh;
}

// ---- totk.ini and the log ----

static const char *const setting[3] = {"TOTK_GYRO_BIAS_X", "TOTK_GYRO_BIAS_Y", "TOTK_GYRO_BIAS_Z"};

void bias_read_settings(double value[3]) {
    for (int i = 0; i < 3; i++) {
        const char *text = cfg_get(setting[i]);
        value[i] = 0;
        if (!text || !*text) continue;
        char *end;
        double v = strtod(text, &end);
        if (end != text && !*end && isfinite(v)) value[i] = v;
        else rt_log("motion: %s = \"%s\" is not a number; that axis starts uncalibrated", setting[i], text);
    }
}

void bias_tell(const BiasNews *news, int save) {
    const double *v = news->value;
    switch (news->what) {
    case BIAS_QUIET:
        return;
    case BIAS_LEARNED:
        rt_log("motion: gyro drift at rest learned: %.5f %.5f %.5f rad/s, taken off %s", v[0], v[1], v[2],
               news->samples ? "on top of the calibrated bias" : "the raw gyro");
        return;
    case BIAS_SILENT:
        rt_log("motion: gyro calibration timed out after %.1f s (%d samples): sensor data not arriving", news->seconds, news->samples);
        return;
    case BIAS_MOVED:
        rt_log("motion: gyro calibration rejected, the controller moved: spread %.4f rad/s over the limit %.2f "
               "(mean %.5f %.5f %.5f rad/s)", news->spread, HELD_STILL, v[0], v[1], v[2]);
        return;
    case BIAS_MEASURED:
        break;
    }
    if (save) {
        for (int i = 0; i < 3; i++) {
            char text[32];
            snprintf(text, sizeof text, "%.6f", v[i]);
            cfg_set(setting[i], text);
        }
        cfg_set("TOTK_GYRO_BIAS_PAD", news->pad);
        // At once: the menu saves its changes a moment later, and may be closed before that.
        if (!cfg_save()) {
            rt_log("motion: gyro bias %.5f %.5f %.5f rad/s could not be written to totk.ini; it applies to this run only", v[0], v[1], v[2]);
            return;
        }
    }
    rt_log("motion: gyro bias calibrated from %d samples: %.5f %.5f %.5f rad/s (spread %.4f rad/s)", news->samples, v[0], v[1], v[2],
           news->spread);
}
