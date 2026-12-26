// What a gyro reads while nothing turns it: measured on request, and learned by itself while the controller lies still.
// Plain state without a lock; motion_fusion.c owns one per controller and guards it with its own.
#pragma once
#include <stdint.h>

enum { REST_SAMPLES = 64 };   // the stretch that must be quiet before anything is learned from it, 256 ms

typedef struct {
    // The measured error (rad/s) and what the menu shows about it (MOTION_CALIB_*, never COLLECTING).
    double bias[3];
    int known, outcome;
    // A measurement in progress: samples so far, their mean and summed squared distance from it, when one last came.
    int measuring, samples;
    double mean[3], spread[3];
    uint64_t begun_ns, heard_ns;
    char pad[128];
    // Learned on top of it: the estimate, whether it is trusted, and which gyro_calibration it was learned with (-1:
    // nothing is learned yet). quiet_s counts the time at rest, learned_s the time spent learning.
    double drift[3];
    int settled, learned_with;
    double quiet_s, learned_s;
    struct { double gyro[3], acc[3]; } rest[REST_SAMPLES];
    int rests;   // samples put into rest since it was last emptied
} GyroBias;

// Something to log or save once the owner's lock is free again.
typedef struct {
    enum { BIAS_QUIET, BIAS_MEASURED, BIAS_MOVED, BIAS_SILENT, BIAS_LEARNED } what;
    double value[3], spread, seconds;
    int samples;
    char pad[128];
} BiasNews;

void bias_forget(GyroBias *b);                                       // another controller
void bias_set(GyroBias *b, const double value[3]);                   // known from an earlier run
void bias_measure(GyroBias *b, const char *pad, uint64_t now_ns);    // begin
int bias_state(const GyroBias *b);                                   // MOTION_CALIB_*
int bias_silent(GyroBias *b, uint64_t now_ns, BiasNews *news);       // 1 when it gave up now, as no samples come
// One sample: goes to the measurement if one runs, and has the known error taken off where the settings ask for it.
// quiet_possible: the accelerometer reads something. Returns 1 when a new error was measured: directions derived with
// the old one are no longer right.
int bias_take_out(GyroBias *b, const double acc[3], const double raw[3], double dt, uint64_t now_ns, int measured_on,
                  int learn_on, int quiet_possible, double out[3], BiasNews *news);
void bias_gap(GyroBias *b);                                          // samples were missing: the rest seen so far does not count
void bias_tell(const BiasNews *news, int save);                      // log it; save writes a measured error to totk.ini
void bias_read_settings(double value[3]);                            // 0 for an axis without a number
