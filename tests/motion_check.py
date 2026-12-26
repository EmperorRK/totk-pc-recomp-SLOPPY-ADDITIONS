"""Check the gyro fusion and the gyro's error at rest (runtime/motion_fusion.c, motion_bias.c) with made-up controllers.

python tests/motion_check.py --cc clang
    runs the checks, then plants faults in copies of the sources and expects the checks to notice each one.
python tests/motion_check.py --cc clang --against <folder with another motion_fusion.c and input.h>
    also moves both versions the same way for minutes of game time and compares what the game would read.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import struct
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'runtime'

HOST = r'''
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "input.h"
#include "platform/platform.h"
#define STEP 4000000ull
static unsigned version = 1;
static char set[7][96];
static int saved, save_fails, locked;
static char last_log[512];
static char *setting(const char *name) {
    static const char *const names[] = {"TOTK_GYRO_CALIBRATION", "TOTK_GYRO_AUTO_BIAS", "TOTK_GYRO_ROLL_FREE", "TOTK_GYRO_BIAS_X",
                                        "TOTK_GYRO_BIAS_Y", "TOTK_GYRO_BIAS_Z", "TOTK_GYRO_BIAS_PAD"};
    for (int i = 0; i < 7; i++) if (!strcmp(name, names[i])) return set[i];
    abort();
}
unsigned cfg_version(void) { return version; }
int cfg_bool(const char *name) { return strcmp(setting(name), "0") != 0; }
const char *cfg_get(const char *name) { return *setting(name) ? setting(name) : NULL; }
void cfg_set(const char *name, const char *value) { if (locked) abort(); strcpy(setting(name), value); version++; }
int cfg_save(void) { if (locked) abort(); saved++; return !save_fails; }
void rt_log(const char *fmt, ...) { if (locked) abort(); va_list a; va_start(a, fmt); vsnprintf(last_log, sizeof last_log, fmt, a); va_end(a); }
_Noreturn void rt_fatal(const char *fmt, ...) { (void)fmt; abort(); }
void plat_mutex_init(PlatMutex *m) { (void)m; }
void plat_mutex_lock(PlatMutex *m) { (void)m; if (locked++) abort(); }
void plat_mutex_unlock(PlatMutex *m) { (void)m; locked--; }
void plat_mutex_lock_shared(PlatMutex *m) { plat_mutex_lock(m); }
void plat_mutex_unlock_shared(PlatMutex *m) { plat_mutex_unlock(m); }
void plat_once(PlatOnce *o, void (*fn)(void *), void *arg) { static int done; (void)o; if (!done++) fn(arg); }
static void switches(int calibration, int learn, int roll_free) {
    int v[] = {calibration, learn, roll_free};
    for (int i = 0; i < 3; i++) strcpy(set[i], v[i] ? "1" : "0");
    version++;
}
static unsigned seed = 1;
static double noise(double most) { seed = seed * 1664525u + 1013904223u; return ((seed >> 8) / 8388607.5 - 1) * most; }
'''

CHECKS = HOST + r'''
static int failed;
#define CHECK(ok) do { if (!(ok)) { printf("line %d: %s\n", __LINE__, #ok); failed = 1; } } while (0)
static uint64_t t = 1000000000ull;
static MotionState s[80];
// Feeds secs of the same sample with noise; the newest state is then in s[0].
static int feed(MotionFusion *m, double secs, const double acc[3], const double gyro[3], double shake) {
    for (int i = 0; i < (int)(secs * 250 + 0.5); i++) {
        double g[3];
        for (int j = 0; j < 3; j++) g[j] = gyro[j] + noise(shake);
        motion_feed(m, acc, g, t += STEP);
    }
    return motion_read(m, s, 80, t + 1000);
}
#define V(...) ((const double[3]){__VA_ARGS__})
static int near3(const float *v, double x, double y, double z, double by) { return fabs(v[0] - x) < by && fabs(v[1] - y) < by && fabs(v[2] - z) < by; }
static const double flat[3] = {0, 0, -1}, still[3], quarter[3] = {0, 0, M_PI / 2}, bias[3] = {0.02, -0.03, 0.05};

int main(void) {
    // A quarter turn on the table: x now points along the world's y. States come newest first and at most 64.
    switches(1, 0, 0);
    MotionFusion *m = motion_new();
    CHECK(motion_read(m, s, 16, t) == 0);
    feed(m, 0.004, flat, still, 0);
    CHECK(feed(m, 1, flat, quarter, 0) == 64 && s[0].sampling == 251 && s[63].sampling == 188 && s[0].attributes == 1);
    CHECK(near3(s[0].dir, 0, 1, 0, 1e-3) && near3(s[0].dir + 3, -1, 0, 0, 1e-3) && near3(s[0].dir + 6, 0, 0, 1, 1e-6));
    CHECK(near3(s[0].angle, 0, 0, 0.25, 1e-4) && near3(s[0].gyro, 0, 0, 0.25, 1e-6) && near3(s[0].acc, 0, 0, -1, 1e-9) && s[0].delta_ns == STEP);
    CHECK(motion_read(m, s, 0, t) == 0 && motion_read(m, s, 5, t - 100) == 5 && motion_read(m, s, 5, t + 200000000ull) == 0);
    // A restart empties the list until the next sample, which begins a new world; numbers go on.
    motion_restart(m);
    CHECK(motion_read(m, s, 16, t) == 0);
    CHECK(feed(m, 0.004, flat, quarter, 0) == 1 && s[0].sampling == 252 && near3(s[0].dir, 1, 0, 0, 1e-9) && fabs(s[0].angle[2]) < 0.002);
    // A gap is not a turn.
    t += 3000000000ull;
    feed(m, 0.004, flat, quarter, 0);
    CHECK(s[0].delta_ns == STEP && s[0].angle[2] < 0.003);

    // Zeros from a sensor that is waking up begin nothing; standing up, y is up; laid flat it levels within a second.
    m = motion_new();
    CHECK(feed(m, 0.1, still, still, 0) == 0);
    CHECK(feed(m, 0.004, V(0, -1, 0), still, 0) == 1 && near3(s[0].dir + 3, 0, 0, 1, 1e-6));
    feed(m, 1, flat, still, 0);
    CHECK(s[0].dir[8] > 0.99);
    // On its side the world's x comes from the controller's y; the axes stay square after a long wild turn.
    m = motion_new();
    feed(m, 0.004, V(-1, 0, 0), still, 0);
    CHECK(near3(s[0].dir, 0, 0, 1, 1e-6) && near3(s[0].dir + 3, 1, 0, 0, 1e-6));
    feed(m, 60, V(2, 0, 0), V(3, -2, 1), 5);
    const float *d = s[0].dir;
    CHECK(fabs(d[0] * d[3] + d[1] * d[4] + d[2] * d[5]) < 1e-6 && fabs(d[0] * d[0] + d[1] * d[1] + d[2] * d[2] - 1) < 1e-6);
    CHECK(fabs(d[0] * d[4] * d[8] + d[1] * d[5] * d[6] + d[2] * d[3] * d[7] - d[2] * d[4] * d[6] - d[1] * d[3] * d[8] - d[0] * d[5] * d[7] - 1) < 1e-6);
    // While shaken (2 G) down is not believed; at 0.9 G it is, slowly.
    m = motion_new();
    feed(m, 0.004, flat, still, 0);
    feed(m, 1, V(2, 0, 0), still, 0);
    CHECK(s[0].dir[8] > 0.999999);
    feed(m, 1, V(0.9, 0, 0), still, 0);
    CHECK(s[0].dir[8] > 0.8 && s[0].dir[8] < 0.95);

    // Calibration: error out, yaw stays, saved only for the gamepad, with its name.
    m = motion_new();
    feed(m, 0.004, flat, still, 0);
    motion_calibrate_start(m, "pad", t);
    CHECK(motion_calib_poll(m, t) == MOTION_CALIB_COLLECTING);
    feed(m, 0.5, flat, V(1, 1, 1), 1);    // the button press shakes it
    feed(m, 0.996, flat, bias, 0.02);
    CHECK(motion_calib_poll(m, t) == MOTION_CALIB_COLLECTING);
    feed(m, 0.004, flat, bias, 0.02);
    CHECK(motion_calib_poll(m, t) == MOTION_CALIB_DONE && !saved && s[0].delta_ns && near3(s[0].dir, 1, 0, 0, 1e-6));
    feed(m, 5, flat, bias, 0);
    CHECK(fabs(s[0].angle[2]) < 0.005 && near3(s[0].gyro, 0, 0, 0, 5e-4));
    // Moved: refused, the error from before stays. Switched off: raw, and a measurement ends.
    motion_calibrate_start(m, "pad", t);
    feed(m, 1.5, flat, still, 0.1);
    CHECK(motion_calib_poll(m, t) == MOTION_CALIB_MOVED && strstr(last_log, "moved"));
    feed(m, 0.004, flat, bias, 0);
    CHECK(near3(s[0].gyro, 0, 0, 0, 5e-4));
    motion_calibrate_start(m, "pad", t);
    switches(0, 0, 0);
    feed(m, 0.004, flat, bias, 0);
    CHECK(motion_calib_poll(m, t) == MOTION_CALIB_DONE && fabs(s[0].gyro[2] * 2 * M_PI - 0.05) < 1e-6);
    switches(1, 0, 0);
    // Silence: 5 s without a sample, counted from the last one.
    motion_calibrate_start(m, "pad", t);
    CHECK(motion_calib_poll(m, t + 4900000000ull) == MOTION_CALIB_COLLECTING);
    t += 4000000000ull;
    feed(m, 0.004, flat, bias, 0);
    CHECK(motion_calib_poll(m, t + 4900000000ull) == MOTION_CALIB_COLLECTING && motion_calib_poll(m, t - 5) == MOTION_CALIB_COLLECTING);
    CHECK(motion_calib_poll(m, t + 5100000000ull) == MOTION_CALIB_DONE && strstr(last_log, "timed out after 9.1 s (1 samples)"));
    // Another controller: nothing known, and a measurement of the last one ends.
    motion_calibrate_start(m, "pad", t);
    motion_bias_reset(m);
    CHECK(motion_calib_poll(m, t) == MOTION_CALIB_NONE);
    motion_calibrate_start(m, "pad", t);
    CHECK(motion_calib_poll(m, t + 5100000000ull) == MOTION_CALIB_FAILED);
    feed(m, 0.004, flat, bias, 0);
    CHECK(fabs(s[0].gyro[2] * 2 * M_PI - 0.05) < 1e-6);
    // The gamepad's own: saved with its name and read back; a damaged number is a zero.
    m = motion_global();
    CHECK(m == motion_global());
    motion_calibrate_start(m, "My \"pad\"", t);
    feed(m, 1.5, flat, bias, 0);
    CHECK(saved == 1 && !strcmp(set[3], "0.020000") && !strcmp(set[4], "-0.030000") && !strcmp(set[5], "0.050000") && !strcmp(set[6], "My \"pad\""));
    motion_bias_reset(m);
    strcpy(set[4], "0.03x");
    motion_bias_load(m);
    feed(m, 0.004, flat, bias, 0);
    CHECK(motion_calib_poll(m, t) == MOTION_CALIB_DONE && near3(s[0].gyro, 0, -0.03 / (2 * M_PI), 0, 1e-7) && strstr(last_log, "TOTK_GYRO_BIAS_Y"));
    save_fails = 1;
    motion_calibrate_start(m, "x", t);
    feed(m, 1.5, flat, bias, 0);
    CHECK(strstr(last_log, "could not be written"));

    // Learning on the table: gone after 10 s; not off when switched off; not learned from a slow turn in the hand.
    switches(1, 1, 0);
    m = motion_new();
    feed(m, 10, flat, bias, 0.006);
    CHECK(strstr(last_log, "learned") && strstr(last_log, "on top"));
    double from = s[0].angle[2];
    feed(m, 10, flat, bias, 0.006);
    CHECK(fabs(s[0].angle[2] - from) * 2 * M_PI < 0.005);
    // it follows an error that changes slowly
    feed(m, 90, flat, V(0.02, -0.03, 0.04), 0.006);
    feed(m, 0.004, flat, V(0.02, -0.03, 0.04), 0);
    CHECK(fabs(s[0].gyro[2] * 2 * M_PI) < 0.001);
    // and does not take a steady turn away from what it knows
    feed(m, 20, flat, V(0.02, -0.03, 0.14), 0.006);
    CHECK(fabs(s[0].gyro[2] * 2 * M_PI - 0.1) < 0.01);
    switches(1, 0, 0);
    feed(m, 0.004, flat, bias, 0);
    CHECK(fabs(s[0].gyro[2] * 2 * M_PI - 0.05) < 1e-6);
    switches(1, 1, 0);
    m = motion_new();
    feed(m, 0.004, flat, still, 0);
    feed(m, 10, flat, V(0, 0, 0.05), 0.03);
    CHECK(fabs(s[0].angle[2] * 2 * M_PI - 0.5) < 0.01);
    m = motion_new();   // on something that trembles
    for (int i = 0; i < 2500; i++) feed(m, 0.004, V(0.02 * (i & 1), 0.02 * (i & 1), i & 1 ? -1 : -1.04), V(0, 0, 0.03), 0.001);
    CHECK(fabs(s[0].gyro[2] * 2 * M_PI - 0.03) < 0.002);
    // another calibration begins the learning anew
    m = motion_new();
    feed(m, 5, flat, bias, 0);
    motion_calibrate_start(m, "pad", t);
    feed(m, 1.504, flat, bias, 0);
    CHECK(near3(s[0].gyro, 0, 0, 0, 1e-6));

    // Held slanted by 30 degrees: a tilt alone turns nothing along the horizon, a turn keeps its speed.
    double a = M_PI / 6, slanted[3] = {-sin(a), -cos(a), 0};
    for (int on = 0; on < 2; on++) {
        switches(1, 0, on);
        for (int turn = 0; turn < 2; turn++) {
            m = motion_new();
            feed(m, 1, slanted, still, 0);
            feed(m, 0.004, slanted, turn ? V(0.5 * sin(a), 0.5 * cos(a), 0) : V(0.5, 0, 0), 0);
            double along = 2 * M_PI * (s[0].gyro[0] * s[0].dir[2] + s[0].gyro[1] * s[0].dir[5] + s[0].gyro[2] * s[0].dir[8]);
            CHECK(fabs(along - (turn ? 0.5 : on ? 0 : 0.25)) < 0.002);
            if (on) CHECK(fabs(s[0].dir[2]) < 1e-6);
        }
    }
    // Level, the switch changes nothing; past 60 degrees it stays finite; a change of it begins a new world.
    MotionState with, without;
    switches(1, 0, 1), m = motion_new(), feed(m, 1, V(0, -0.6, -0.8), still, 0), feed(m, 0.02, V(0, -0.6, -0.8), V(0.3, 0.18, 0.24), 0), with = s[0];
    switches(1, 0, 0), m = motion_new(), feed(m, 1, V(0, -0.6, -0.8), still, 0), feed(m, 0.02, V(0, -0.6, -0.8), V(0.3, 0.18, 0.24), 0), without = s[0];
    for (int i = 0; i < 9; i++) CHECK(fabs(with.dir[i] - without.dir[i]) < 1e-3);
    feed(m, 1, flat, quarter, 0);
    switches(1, 0, 1), feed(m, 0.004, flat, still, 0);
    CHECK(near3(s[0].dir, 1, 0, 0, 1e-6) && s[0].angle[2] == 0);
    m = motion_new();
    feed(m, 2, V(-1, 0, 0), V(0, 1, 0), 0);
    CHECK(fabs(s[0].dir[5] - 1) < 1e-3 && fabs(s[0].gyro[1]) < 0.7);
    // shaken: the slant is the last one measured
    m = motion_new();
    feed(m, 1, slanted, still, 0);
    feed(m, 0.004, V(-2, 0, 0), V(0.5, 0, 0), 0);
    CHECK(fabs(s[0].gyro[2]) < 1e-3 && fabs(s[0].gyro[1]) < 1e-3 && near3(s[0].acc, 0, -2, 0, 0.02));
    feed(m, 0.004, V(-2, 0, 0), V(0.5 * sin(a), 0.5 * cos(a), 0), 0);
    CHECK(fabs(s[0].gyro[1] * 2 * M_PI - 0.5) < 0.002);
    return failed;
}
'''

# A controller in a hand, with rests on the table, shakes, pauses, settings changed and calibrations in between.
TRACE = HOST + r'''
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
int main(int argc, char **argv) {
    (void)argc;
#ifdef _WIN32
    _setmode(1, _O_BINARY);
#endif
    seed = (unsigned)atoi(argv[1]);
    switches(1, seed & 1, seed >> 1 & 1);
    MotionFusion *m = motion_new();
    uint64_t t = 1000000000ull;
    double up[3] = {0, 0, 1}, rate[3] = {0}, want[3] = {0}, bias[3] = {noise(0.03), noise(0.03), noise(0.03)};
    int mode = 0;
    for (int i = 0; i < 400000; i++) {
        double r = (noise(1) + 1) / 2;
        if (r < 0.002) { mode = (int)(noise(2) + 2); for (int j = 0; j < 3; j++) want[j] = mode ? noise(mode == 1 ? 0.6 : 6) : 0; }
        if (r > 0.99999) motion_restart(m);
        if (r > 0.9999 && r < 0.99993) motion_calibrate_start(m, "pad", t);
        if (r > 0.99993 && r < 0.99995) switches(noise(1) > -0.5, seed >> 9 & 1, seed >> 10 & 1);
        t += r > 0.9998 && r < 0.9999 ? 90000000 : 4000000 + (int)noise(900000);
        double hand = mode ? 0.02 : 0.005, a[3], g[3];
        for (int j = 0; j < 3; j++) rate[j] += (want[j] - rate[j]) * 0.05;
        double u[3] = {up[0], up[1], up[2]};
        up[0] += (u[1] * rate[2] - u[2] * rate[1]) * 0.004, up[1] += (u[2] * rate[0] - u[0] * rate[2]) * 0.004, up[2] += (u[0] * rate[1] - u[1] * rate[0]) * 0.004;
        double n = sqrt(up[0] * up[0] + up[1] * up[1] + up[2] * up[2]);
        for (int j = 0; j < 3; j++) up[j] /= n, g[j] = rate[j] + bias[j] + noise(hand), a[j] = -up[j] + noise(mode == 3 ? 0.8 : hand / 2);
        motion_feed(m, a, g, t);
        if (i % 20) continue;
        MotionState s = {0};
        double out[18] = {motion_read(m, &s, 1, t), motion_calib_poll(m, t)};
        for (int j = 0; j < 3; j++) out[2 + j] = s.gyro[j], out[5 + j] = s.angle[j];
        for (int j = 0; j < 9; j++) out[8 + j] = s.dir[j];
        out[17] = s.acc[1];
        fwrite(out, sizeof out, 1, stdout);
    }
    return 0;
}
'''

FAULTS = [   # file, what is broken, the text, its replacement
    ('fusion', 'the frame turns the wrong way', 'cross(axis, v), -sin(by)', 'cross(axis, v), sin(by)'),
    ('fusion', 'down pushes away', 'cross(m->up, scaled(acc, 1 / pull))', 'cross(scaled(acc, 1 / pull), m->up)'),
    ('fusion', 'shaking is believed', 'if (off >= 0.15) return 0;', ''),
    ('fusion', 'a still controller levels slowly', '? 4.0 : 0.5', '? 0.5 : 0.5'),
    ('fusion', 'a slow one levels quickly', '? 4.0 : 0.5', '? 4.0 : 4.0'),
    ('fusion', 'a gap is integrated', 'dt = USUAL_STEP;\n        bias_gap', 'bias_gap'),
    ('fusion', 'zeros begin a world', 'if (reading || !m->begin)', 'if (1)'),
    ('fusion', 'old states survive a restart', 'm->count_at_begin = m->count;', ''),
    ('fusion', 'stale states are read', 'now - m->last_ns < FRESH_NS', '1'),
    ('fusion', 'a state too many', 'if (n > KEPT) n = KEPT;', 'if (n > KEPT + 1) n = KEPT + 1;'),
    ('fusion', 'dir is turned round', 'world[w][i]', 'world[i][w]'),
    ('fusion', 'a new bias keeps the old world', 'turning, &news)) m->begin = 1;', 'turning, &news)) m->begin = 0;'),
    ('fusion', 'the slant divides by nothing', 'fmax(share, least)', 'share'),
    ('fusion', 'the slant follows shaking', 'if (m->begin || trust > 0) m->real_up', 'm->real_up'),
    ('fusion', 'a change of roll free is not a new world', 'm->slant_free = slant_free;\n        m->begin = 1;', 'm->slant_free = slant_free;'),
    ('fusion', 'nothing is saved', 'bias_tell(&news, m->saves)', 'bias_tell(&news, 0)'),
    ('bias', 'the button press is measured', 'SHAKY_SAMPLES = 125', 'SHAKY_SAMPLES = 25'),
    ('bias', 'a moving controller is measured', 'if (news->spread > HELD_STILL)', 'if (0)'),
    ('bias', 'the measurement never gives up', 'now - b->heard_ns <= SILENCE_NS', '1'),
    ('bias', 'samples do not keep it alive', 'b->heard_ns = now;\n        fresh', 'fresh'),
    ('bias', 'the switch leaves the bias in', '(measured_on ? b->bias[i] : 0)', 'b->bias[i]'),
    ('bias', 'a damaged number counts', 'end != text && !*end &&', 'end != text &&'),
    ('bias', 'a new measurement keeps the learned rest', 'drift_forget(b);   // it was', '// it was'),
    ('bias', 'a hand counts as a table', 'REST_GYRO_RANGE 0.04', 'REST_GYRO_RANGE 0.4'),
    ('bias', 'a trembling table counts as still', 'acc_range < REST_ACC_RANGE &&', ''),
    ('bias', 'a steady turn is learned', '? NEAR_LATER : NEAR_AT_FIRST)', '? 9 : NEAR_AT_FIRST)'),
    ('bias', 'the window runs out', 'if (b->rests == 2 * REST_SAMPLES) b->rests = REST_SAMPLES;', 'if (b->rests == 2 * REST_SAMPLES) b->rests = 0;'),
    ('bias', 'nothing is ever settled', 'return b->settled = 1;', 'return 0;'),
]


def build(cc, folder, name, driver, sources, include):
    main, exe = folder / f'{name}.c', folder / f'{name}.exe'
    main.write_text(driver, encoding='utf-8')
    done = subprocess.run([cc, '-std=gnu11', '-O2', '-march=x86-64-v3', '-Wall', '-Wextra', '-Wno-unused-parameter', '-D_GNU_SOURCE',
                           '-D_CRT_SECURE_NO_WARNINGS', '-D_USE_MATH_DEFINES', '-I', str(include), '-I', str(RUNTIME), str(main),
                           *map(str, sources), '-o', str(exe), *([] if os.name == 'nt' else ['-lm', '-lpthread'])],
                          capture_output=True, text=True)
    if done.returncode:
        raise SystemExit(f'{name} does not compile:\n{done.stderr[:3000]}')
    return exe


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--cc', default=os.environ.get('CC', 'clang'))
    parser.add_argument('--against', type=Path)
    args = parser.parse_args()
    files = {'fusion': RUNTIME / 'motion_fusion.c', 'bias': RUNTIME / 'motion_bias.c'}
    with tempfile.TemporaryDirectory(prefix='totk-motion-') as temp:
        folder = Path(temp)
        subprocess.run([str(build(args.cc, folder, 'checks', CHECKS, files.values(), RUNTIME))], check=True, timeout=60)

        def noticed(number):
            which, what, good, bad = FAULTS[number]
            text = files[which].read_text(encoding='utf-8')
            if text.count(good) != 1:
                return f'fault "{what}": its text is in the source {text.count(good)} times'
            broken = folder / f'broken{number}.c'
            broken.write_text(text.replace(good, bad), encoding='utf-8')
            exe = build(args.cc, folder, f'fault{number}', CHECKS, [broken, *(f for k, f in files.items() if k != which)], RUNTIME)
            return None if subprocess.run([str(exe)], capture_output=True, timeout=60).returncode else f'fault not noticed: {what}'

        with ThreadPoolExecutor(6) as pool:
            missed = [m for m in pool.map(noticed, range(len(FAULTS))) if m]
        if missed:
            raise SystemExit('\n'.join(missed))
        print(f'motion: checks passed, {len(FAULTS)} planted faults noticed')
        if args.against:
            old = build(args.cc, folder, 'old', TRACE, [args.against / 'motion_fusion.c'], args.against)
            new = build(args.cc, folder, 'new', TRACE, files.values(), RUNTIME)
            with ThreadPoolExecutor(6) as pool:
                outs = list(pool.map(lambda job: subprocess.run([str(job[0]), str(job[1])], check=True, capture_output=True, timeout=300).stdout,
                                     [(exe, seed) for seed in range(4, 12) for exe in (old, new)]))
            for i in range(0, len(outs), 2):
                a, b = (struct.unpack(f'<{len(o) // 8}d', o) for o in outs[i:i + 2])
                worst = [max(abs(x - y) for x, y in zip(a[k::18], b[k::18])) for k in range(18)]
                print(f'  {len(a) // 18} states, {400000 * 0.004 / 60:.0f} min: largest difference: count/state {max(worst[:2]):g}, '
                      f'gyro {max(worst[2:5]):.2g}, angle {max(worst[5:8]):.2g}, directions {max(worst[8:17]):.2g}, acceleration {worst[17]:.2g}')


if __name__ == '__main__':
    main()
