// Motion for the game's gyro aiming: from a controller's gyro and accelerometer to the console's six-axis sensor states
// (motion_fusion.c), with the gyro's error at rest taken out (motion_bias.c). gamepad_motion.c feeds it, ov_input.c hands the
// states to the game.
//
// Everything is in the controller's own frame as the Switch has it: x to the right, y to the top edge, z out of the
// face. Accelerations are in G and show gravity where it pulls: lying on a table, face up, the controller reads z = -1.
#pragma once
#include <stddef.h>
#include <stdint.h>

// nn::hid::SixAxisSensorState, byte for byte.
typedef struct {
    int64_t delta_ns, sampling;    // time since the sample before, number of the sample
    float acc[3];                  // G
    float gyro[3];                 // turns a second
    float angle[3];                // turns since the sensor started
    float dir[9];                  // the controller's x, y and z axis in a world whose z is up
    uint32_t attributes, reserved; // bit 0: connected
} MotionState;
_Static_assert(sizeof(MotionState) == 0x60, "the size the game expects");

typedef struct MotionFusion MotionFusion;
MotionFusion *motion_new(void);
MotionFusion *motion_global(void);   // the player's gamepad; the only one whose calibration goes to totk.ini

// One thread feeds; any thread may do the rest. Times are kern_now_ns.
void motion_feed(MotionFusion *m, const double acc_g[3], const double gyro_rad_s[3], uint64_t now_ns);
// Up to max states, newest first. 0 when no sample came for 200 ms or since the restart.
int motion_read(MotionFusion *m, MotionState *out, int max, uint64_t now_ns);
// The game started the sensor, or another controller took over: the next real reading begins a new world frame with all
// angles at 0. Sample numbers go on.
void motion_restart(MotionFusion *m);

// Measuring the gyro's error (the menu's Calibrate gyro). pad names the controller it is for; the name is saved with it.
enum {
    MOTION_CALIB_NONE,         // nothing is known about this controller
    MOTION_CALIB_COLLECTING,
    MOTION_CALIB_DONE,         // an error is known and taken out, from this run or from totk.ini
    MOTION_CALIB_FAILED,       // no samples came, and none is known
    MOTION_CALIB_MOVED         // the controller moved; what was known before still counts
};
void motion_calibrate_start(MotionFusion *m, const char *pad, uint64_t now_ns);
int motion_calib_poll(MotionFusion *m, uint64_t now_ns);   // MOTION_CALIB_*; also gives up when samples stop coming
void motion_bias_load(MotionFusion *m);                    // from totk.ini (gyro_bias_x, _y, _z)
void motion_bias_reset(MotionFusion *m);                   // another controller: forget everything, end a measurement

// The settings, live.
int motion_calibration_enabled(void);   // gyro_calibration: take the measured error out
int motion_auto_bias_enabled(void);     // gyro_auto_bias: also learn what is left whenever the controller lies still
int motion_roll_free_enabled(void);     // gyro_roll_free: aim as if the controller were not held slanted
