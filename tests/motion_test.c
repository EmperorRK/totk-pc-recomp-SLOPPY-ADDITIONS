// The motion sensor the game aims with (runtime/motion_fusion.c), fed 4 ms samples of a controller that lies still,
// turns, shakes or is rolled: orientation, restart, calibration, learned drift and roll-free aiming. PIECE is
// input_motion_axes out of runtime/gamepad_motion.c, which turns the gamepad's axes into the console's.
#include "services_check.h"

#include "cfg.h"
#include "input.h"
#include "platform/platform.h"

// ---- settings: the switches, and what a finished calibration writes
static struct { const char *name; char value[64]; } settings[8] = {
    {"TOTK_GYRO_CALIBRATION", "1"}, {"TOTK_GYRO_AUTO_BIAS", "0"}, {"TOTK_GYRO_ROLL_FREE", "0"},
    {"TOTK_GYRO_BIAS_X"}, {"TOTK_GYRO_BIAS_Y"}, {"TOTK_GYRO_BIAS_Z"}, {"TOTK_GYRO_BIAS_PAD"},
};
static unsigned version = 1;
static int saves;
static char *setting(const char *name) {
    for (int i = 0; i < 7; i++)
        if (!strcmp(settings[i].name, name)) return settings[i].value;
    printf("no setting %s\n", name);
    exit(1);
}
const char *cfg_get(const char *name) { return setting(name); }
int cfg_bool(const char *name) { return strcmp(setting(name), "0") != 0; }
unsigned cfg_version(void) { return version; }
void cfg_set(const char *name, const char *value) { snprintf(setting(name), 64, "%s", value); version++; }
int cfg_save(void) { saves++; return 1; }

void plat_mutex_init(PlatMutex *m) { (void)m; }
void plat_mutex_lock(PlatMutex *m) { if (m->p) rt_fatal("locked twice"); m->p = m; }
void plat_mutex_unlock(PlatMutex *m) { m->p = NULL; }
void plat_mutex_lock_shared(PlatMutex *m) { plat_mutex_lock(m); }
void plat_mutex_unlock_shared(PlatMutex *m) { plat_mutex_unlock(m); }
void plat_once(PlatOnce *o, void (*fn)(void *), void *arg) { if (!o->state) { fn(arg); o->state = 1; } }

#define SDL_STANDARD_GRAVITY 9.80665f
#include PIECE

// ---- a controller: seconds of samples with `noise` rad/s of white noise, and what the game then reads
typedef const double Axes[3];
static Axes flat = {0, 0, -1}, standing = {0, -1, 0}, still = {0, 0, 0};
static uint64_t now = 1000000000ull;
static MotionState seen[70];
static int feed(MotionFusion *m, Axes acc, Axes gyro, double noise, double seconds) {
    for (int i = 0; i < (int)(seconds * 250 + 0.5); i++) {
        double g[3];
        for (int k = 0; k < 3; k++) g[k] = gyro[k] + (noise ? random_float((float)-noise, (float)noise) : 0);
        motion_feed(m, acc, g, now += 4000000);
    }
    return motion_read(m, seen, 16, now + 1000000);
}
static double yaw_rate(MotionFusion *m, Axes gyro, double noise, double seconds) {   // rad/s of a flat controller
    const double before = seen[0].angle[2];
    feed(m, flat, gyro, noise, seconds);
    return (seen[0].angle[2] - before) * 2 * M_PI / seconds;
}
#define AXIS(v, x, y, z, by) do { NEAR((v)[0], x, by); NEAR((v)[1], y, by); NEAR((v)[2], z, by); } while (0)

static void axes(void) {
    // {the gamepad's push and turn, the console's gravity and turn}: flat, on the bottom edge, on the right side
    static const float in[3][6] = {{0, 9.80665f, 0, 0, 1, 0}, {0, 0, -9.80665f, 0, 0, 1}, {-9.80665f, 0, 0, 1, 0, 0}};
    static const double out[3][6] = {{0, 0, -1, 0, 0, 1}, {0, -1, 0, 0, -1, 0}, {1, 0, 0, 1, 0, 0}};
    for (int i = 0; i < 3; i++) {
        double acc[3], gyro[3];
        input_motion_axes(in[i], in[i] + 3, acc, gyro);
        AXIS(acc, out[i][0], out[i][1], out[i][2], 1e-6);
        AXIS(gyro, out[i][3], out[i][4], out[i][5], 1e-6);
    }
}

static void turning(void) {
    MotionFusion *m = motion_new();
    Axes quarter = {0, 0, M_PI / 2};
    SAME(motion_read(m, seen, 16, now), 0);
    feed(m, flat, still, 0, 0.004);
    SAME(feed(m, flat, quarter, 0, 1), 16);      // a quarter turn in a second: the x axis is where y was
    SAME(seen[0].sampling, 251);
    SAME(seen[15].sampling, 236);
    SAME(seen[0].attributes, 1);
    SAME(seen[0].delta_ns, 4000000);
    NEAR(seen[0].angle[2], 0.25, 0.002);
    NEAR(seen[0].gyro[2], 0.25, 1e-6);
    AXIS(seen[0].acc, 0, 0, -1, 1e-6);
    AXIS(seen[0].dir, 0, 1, 0, 0.01);
    AXIS(seen[0].dir + 3, -1, 0, 0, 0.01);
    AXIS(seen[0].dir + 6, 0, 0, 1, 0.01);
    SAME(motion_read(m, seen, 70, now), 64);     // so many are kept
    SAME(seen[63].sampling, 188);
    SAME(motion_read(m, seen, 0, now), 0);
    SAME(motion_read(m, seen, 16, now + 199000000), 16);
    SAME(motion_read(m, seen, 16, now + 200000000), 0);   // the controller went away
    SAME(motion_read(m, seen, 16, now - 1), 16);          // a reader that looked at the clock before the sample came
    // the bow is drawn again in the middle of a turn: nothing from before, a fresh frame, the numbers go on
    feed(m, flat, quarter, 0, 1);
    motion_restart(m);
    SAME(motion_read(m, seen, 16, now), 0);
    now += 30000000;                             // the time until the next sample is not part of the new turn
    SAME(feed(m, flat, quarter, 0, 0.004), 1);
    SAME(seen[0].delta_ns, 4000000);
    SAME(seen[0].sampling, 502);
    NEAR(seen[0].angle[2], 0, 0.002);
    AXIS(seen[0].dir, 1, 0, 0, 0.01);
    // a gap (the controller was away for a second) turns nothing by itself
    now += 1000000000;
    feed(m, flat, quarter, 0, 0.004);
    SAME(seen[0].delta_ns, 4000000);
    NEAR(seen[0].angle[2], 0.002, 0.0002);
}

static void levelling(void) {
    MotionFusion *m = motion_new();
    SAME(feed(m, still, still, 0, 0.1), 0);      // a sensor just switched on reads zero: no frame yet
    SAME(feed(m, standing, still, 0, 0.004), 1);
    AXIS(seen[0].dir + 3, 0, 0, 1, 0.01);        // the controller's y is up
    feed(m, flat, still, 0, 1);                  // the down is wrong by a quarter turn: held still it comes right
    CHECK(seen[0].dir[8] > 0.99, "after a second up is still %.3f", seen[0].dir[8]);
    // a shake says nothing about where down is
    Axes shaken = {0.9, 0, -1};
    feed(m, flat, still, 0, 3);
    feed(m, shaken, still, 0, 1);
    CHECK(seen[0].dir[8] > 0.9999, "a shake tilts the frame to %.4f", seen[0].dir[8]);
    // turning, the pull is weak: a second of it moves the frame less than a tenth of the way
    m = motion_new();
    feed(m, standing, still, 0, 0.004);
    Axes about_up = {0, 3, 0}, leaning = {-0.5, -0.8660254, 0};
    feed(m, leaning, about_up, 0, 0.02);
    CHECK(seen[0].dir[5] > 0.999, "turning, the frame follows gravity at once: %.4f", seen[0].dir[5]);
}

static void calibration(void) {
    Axes bias = {-0.031, -0.011, -0.141}, kicked = {3, 3, 3};
    MotionFusion *m = motion_new();
    SAME(motion_calib_poll(m, now), MOTION_CALIB_NONE);
    motion_calibrate_start(m, "a pad", now);
    feed(m, flat, kicked, 0, 0.5);               // the button press that started it is not measured
    SAME(motion_calib_poll(m, now), MOTION_CALIB_COLLECTING);
    feed(m, flat, bias, 0.01, 0.996);
    SAME(motion_calib_poll(m, now), MOTION_CALIB_COLLECTING);
    feed(m, flat, bias, 0.01, 0.004);
    SAME(motion_calib_poll(m, now), MOTION_CALIB_DONE);
    SAME(saves, 0);                              // only the gamepad's own is written down
    feed(m, flat, bias, 0, 1);
    AXIS(seen[0].gyro, 0, 0, 0, 3e-4);
    NEAR(seen[0].angle[2], 0, 1e-3);
    AXIS(seen[0].dir, 1, 0, 0, 0.003);
    // the switch off: the raw gyro; on again: the bias is still there
    cfg_set("TOTK_GYRO_CALIBRATION", "0");
    feed(m, flat, bias, 0, 0.004);
    NEAR(seen[0].gyro[2], bias[2] / (2 * M_PI), 1e-6);
    cfg_set("TOTK_GYRO_CALIBRATION", "1");
    feed(m, flat, bias, 0, 0.004);
    NEAR(seen[0].gyro[2], 0, 3e-4);
    // moved while it measured: refused, and the old bias stays
    motion_calibrate_start(m, "a pad", now);
    for (int i = 0; i < 375; i++) motion_feed(m, flat, (double[3]){bias[0] + (i & 1) * 0.2, bias[1], bias[2]}, now += 4000000);
    SAME(motion_calib_poll(m, now), MOTION_CALIB_MOVED);
    feed(m, flat, bias, 0, 0.004);
    NEAR(seen[0].gyro[2], 0, 3e-4);
    // no samples for five seconds: with a bias in effect that one stays, without one it failed
    motion_calibrate_start(m, "a pad", now);
    SAME(motion_calib_poll(m, now + 5000000000ull), MOTION_CALIB_COLLECTING);
    SAME(motion_calib_poll(m, now + 5000000001ull), MOTION_CALIB_DONE);
    motion_bias_reset(m);
    SAME(motion_calib_poll(m, now), MOTION_CALIB_NONE);
    motion_calibrate_start(m, "a pad", now);
    SAME(motion_calib_poll(m, now + 6000000000ull), MOTION_CALIB_FAILED);
    feed(m, flat, bias, 0, 0.004);
    NEAR(seen[0].gyro[2], bias[2] / (2 * M_PI), 1e-6);
    // the switch turned off ends an attempt
    motion_calibrate_start(m, "a pad", now);
    cfg_set("TOTK_GYRO_CALIBRATION", "0");
    feed(m, flat, bias, 0, 0.004);
    SAME(motion_calib_poll(m, now), MOTION_CALIB_NONE);
    cfg_set("TOTK_GYRO_CALIBRATION", "1");

    // the gamepad's is written to the settings, with its name, and read from there at the next start
    log_text[0] = 0;
    motion_calibrate_start(motion_global(), "Pad (é)", now);
    feed(motion_global(), flat, bias, 0, 1.5);
    SAME(motion_calib_poll(motion_global(), now), MOTION_CALIB_DONE);
    SAME(saves, 1);
    CHECK(!strcmp(setting("TOTK_GYRO_BIAS_X"), "-0.031000") && !strcmp(setting("TOTK_GYRO_BIAS_Y"), "-0.011000") &&
          !strcmp(setting("TOTK_GYRO_BIAS_Z"), "-0.141000") && !strcmp(setting("TOTK_GYRO_BIAS_PAD"), "Pad (é)"), "written: %s %s %s %s",
          setting("TOTK_GYRO_BIAS_X"), setting("TOTK_GYRO_BIAS_Y"), setting("TOTK_GYRO_BIAS_Z"), setting("TOTK_GYRO_BIAS_PAD"));
    m = motion_new();
    cfg_set("TOTK_GYRO_BIAS_Y", "x");            // a damaged line: that axis only
    motion_bias_load(m);
    CHECK(log_has("TOTK_GYRO_BIAS_Y"), "a damaged bias is not named");
    SAME(motion_calib_poll(m, now), MOTION_CALIB_DONE);
    feed(m, flat, bias, 0, 0.004);
    AXIS(seen[0].gyro, 0, bias[1] / (2 * M_PI), 0, 1e-6);
}

// Noise: +-0.006 rad/s on a table, +-0.03 in a hand.
static void drift(void) {
    Axes bias = {0.02, -0.03, 0.05}, warmer = {0.02, -0.03, 0.04};
    for (int on = 0; on < 2; on++) {             // ten seconds to learn, ten to look
        cfg_set("TOTK_GYRO_AUTO_BIAS", on ? "1" : "0");
        MotionFusion *m = motion_new();
        feed(m, flat, bias, 0.006, 10);
        NEAR(yaw_rate(m, bias, 0.006, 10), on ? 0 : 0.05, 0.001);
    }
    // on top of a calibration: the controller grew warm
    MotionFusion *m = motion_new();
    motion_calibrate_start(m, "a pad", now);
    feed(m, flat, bias, 0.006, 1.6);
    SAME(motion_calib_poll(m, now), MOTION_CALIB_DONE);
    NEAR(yaw_rate(m, warmer, 0.006, 0.5), -0.01, 0.002);
    feed(m, flat, warmer, 0.006, 10);
    NEAR(yaw_rate(m, warmer, 0.006, 10), 0, 0.001);
    // a slow aim held in the hand is not a drift, and neither is one much larger than a sensor's
    Axes pan = {0, 0, 0.05}, large = {0, 0, 0.2};
    m = motion_new();
    feed(m, flat, pan, 0.03, 0.004);
    NEAR(yaw_rate(m, pan, 0.03, 10), 0.05, 0.001);
    m = motion_new();
    feed(m, flat, large, 0.006, 0.004);
    NEAR(yaw_rate(m, large, 0.006, 10), 0.2, 0.001);
    // levelling with a bias on every axis: quickly almost right, and exactly right once it is learned
    m = motion_new();
    feed(m, standing, bias, 0.006, 0.004);
    feed(m, flat, bias, 0.006, 1);
    CHECK(seen[0].dir[8] > 0.99, "after a second up is still %.4f", seen[0].dir[8]);
    feed(m, flat, bias, 0.006, 10);
    NEAR(yaw_rate(m, bias, 0.006, 10), 0, 0.001);
    CHECK(seen[0].dir[8] > 0.99999, "with the drift learned up is still %.6f", seen[0].dir[8]);
    cfg_set("TOTK_GYRO_AUTO_BIAS", "0");
}

// The yaw rate, rad/s about the vertical, the game works out from a held pose that turns for a moment.
static double game_yaw(Axes acc, Axes gyro) {
    MotionFusion *m = motion_new();
    feed(m, acc, still, 0, 0.004);
    feed(m, acc, gyro, 0, 0.004);
    double yaw = 0;
    for (int i = 0; i < 3; i++) yaw += seen[0].gyro[i] * seen[0].dir[3 * i + 2] * 2 * M_PI;
    return yaw;
}
static void roll_free(void) {
    const double roll = M_PI / 6;                // a handheld standing up, one grip lower by 30 degrees
    Axes rolled = {-sin(roll), -cos(roll), 0}, tilt = {0.5, 0, 0}, turn = {0.5 * sin(roll), 0.5 * cos(roll), 0}, any = {0.3, -0.2, 0.4};
    NEAR(game_yaw(rolled, tilt), 0.25, 0.01);    // tilting the screen also turns the aim to the side
    NEAR(game_yaw(rolled, turn), 0.5, 0.01);
    game_yaw(standing, any);
    const MotionState off = seen[0];
    cfg_set("TOTK_GYRO_ROLL_FREE", "1");
    NEAR(game_yaw(rolled, tilt), 0, 0.005);
    NEAR(game_yaw(rolled, turn), 0.5, 0.01);
    game_yaw(standing, tilt);                    // held level the switch changes nothing
    const MotionState level = seen[0];
    cfg_set("TOTK_GYRO_ROLL_FREE", "0");
    game_yaw(standing, tilt);
    for (int i = 0; i < 9; i++) NEAR(level.dir[i], seen[0].dir[i], 1e-4);
    AXIS(level.gyro, seen[0].gyro[0], seen[0].gyro[1], seen[0].gyro[2], 1e-4);
    AXIS(level.acc, seen[0].acc[0], seen[0].acc[1], seen[0].acc[2], 0.003);
    NEAR(off.gyro[0], 0.3 / (2 * M_PI), 1e-6);
    // turned on while the player aims: a fresh frame, whose down belongs to the new way
    MotionFusion *m = motion_new();
    feed(m, rolled, still, 0, 0.004);
    CHECK(fabs(seen[0].dir[2]) > 0.4, "the rolled controller reads level");
    cfg_set("TOTK_GYRO_ROLL_FREE", "1");
    feed(m, rolled, still, 0, 0.004);
    NEAR(seen[0].dir[2], 0, 1e-6);
    cfg_set("TOTK_GYRO_ROLL_FREE", "0");
}

int main(void) {
    axes();
    turning();
    levelling();
    calibration();
    drift();
    roll_free();
    DONE("motion");
}
