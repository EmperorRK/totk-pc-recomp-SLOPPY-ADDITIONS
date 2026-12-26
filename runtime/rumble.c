// What a controller plays of the game's vibration (rumble.h).
#include <math.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "input.h"
#include "platform/platform.h"
#include "rumble.h"

#define MS 1000000ull
enum { HOLD_MS = 250,       // a side nobody updates for this long is silent: the game stopped, or hangs
       RENEW_MS = 50,       // the controller hears the same thing again this often, long before its own 250 ms are over
       APART_MS = 10 };     // and changes no closer together than this; the game sends every few milliseconds

static const RumbleTones still = {0, 160, 0, 320};   // what the game sends for nothing

static PlatMutex lock = PLAT_MUTEX_INIT;   // everything below
static struct { RumbleTones tones; uint64_t at; } sides[2] = {{{0, 160, 0, 320}, 0}, {{0, 160, 0, 320}, 0}};
static int permitted = 1;

// ---- settings (rumble_strength, rumble_curve, rumble_hd), live
static struct { float strength, curve; int hd; unsigned known; } set;

static void settings(void) {
    if (set.known == cfg_version() + 1) return;
    int first = !set.known;
    set.known = cfg_version() + 1;
    set.strength = (float)fmin(fmax(cfg_double("TOTK_RUMBLE_STRENGTH"), 0), 300) / 100;
    set.curve = (float)fmin(fmax(cfg_double("TOTK_RUMBLE_CURVE"), 0.2), 1.5);
    set.hd = cfg_bool("TOTK_RUMBLE_HD");
    if (first)
        rt_log("hid: rumble strength %.0f%%, curve %.2f, triggers %s, HD rumble on Switch controllers %s", set.strength * 100,
               set.curve, cfg_bool("TOTK_RUMBLE_TRIGGERS") ? "on" : "off", set.hd ? "on" : "off");
}

void rumble_settings(void) {
    plat_mutex_lock(&lock);
    settings();
    plat_mutex_unlock(&lock);
}

// ---- a controller with two motors

static float unit(float v) { return v > 0 ? fminf(v, 1) : 0; }   // 0 for what is no number

uint16_t rumble_motor(float amplitude, float curve, float strength) {
    float drive = amplitude > 0 && strength > 0 ? powf(fminf(amplitude, 1), curve) * strength : 0;
    return (uint16_t)lrintf(65535 * unit(drive));
}

// The light motor buzzes high, the heavy one low. A tone up to 160 Hz, the game's usual low one, is all the heavy
// motor's, one from 320 Hz, its usual high one, all the light one's; in between they share it by pitch.
// Two tones on one motor add up as energies do. The motors are not left and right, so the stronger side counts.
static void mix_motors(const RumbleTones now[2], uint16_t out[2]) {
    float most[2] = {0, 0};
    for (int side = 0; side < 2; side++) {
        const float amp[2] = {unit(now[side].amp_low), unit(now[side].amp_high)}, freq[2] = {now[side].freq_low, now[side].freq_high};
        float energy[2] = {0, 0};
        for (int tone = 0; tone < 2; tone++) {
            float light = freq[tone] > 160 ? unit(log2f(freq[tone] / 160)) : 0;
            energy[0] += powf(amp[tone] * (1 - light), 2);
            energy[1] += powf(amp[tone] * light, 2);
        }
        for (int m = 0; m < 2; m++) most[m] = fmaxf(most[m], sqrtf(energy[m]));
    }
    for (int m = 0; m < 2; m++) out[m] = rumble_motor(most[m], set.curve, set.strength);
}

// ---- a Switch controller

const uint8_t rumble_hd_silent[4] = {0x00, 0x01, 0x40, 0x40};

// The Switch HD rumble encoding, written from the table and formulas in dekuNukem's Nintendo_Switch_Reverse_Engineering
// (rumble_data_table.md). Amplitude code k (0..100, 0xC8 / 2 is 1.0, the safe maximum): 2^(k/32) / 8.7 above 0.23,
// 2^(k/16) / 17 from 0.12, and a quarter octave per step below, 0.011823 at k = 2. Frequency code: 32 * log2(f / 10),
// the high band (k - 0x60) * 4 over nine bits (0x004..0x1FC, about 81..1253 Hz), the low band k - 0x40 over seven
// (0x01..0x7F, about 41..626 Hz). The low band's amplitude is (k >> 1) + 0x40 with k's low bit as bit 15, so it lends
// its top bit to the frequency byte, as the high band's frequency lends its ninth bit to the amplitude byte.
static int hd_amp_code(float a) {
    if (!(a > 0)) return 0;
    if (a > 1) a = 1;
    float k = a > 0.23f ? 32 * log2f(8.7f * a) : a > 0.12f ? 16 * log2f(17 * a) : 2 + 4 * log2f(a / 0.011823f);
    int c = (int)lroundf(k);
    return c < 1 ? (a >= 0.005f) : c > 100 ? 100 : c;
}

static int hd_freq_code(float f, int lo, int hi) {
    int c = f > 10 ? (int)lroundf(32 * log2f(f / 10)) : lo;
    return c < lo ? lo : c > hi ? hi : c;
}

void rumble_hd_encode(float amp_low, float freq_low, float amp_high, float freq_high, uint8_t out[4]) {
    int al = hd_amp_code(amp_low), ah = hd_amp_code(amp_high);
    if (!al && !ah) {
        memcpy(out, rumble_hd_silent, 4);
        return;
    }
    int hf = (hd_freq_code(freq_high, 0x61, 0xdf) - 0x60) * 4;
    int lf = hd_freq_code(freq_low, 0x41, 0xbf) - 0x40;
    int lf_amp = (al >> 1) + 0x40 + (al & 1 ? 0x8000 : 0);
    out[0] = (uint8_t)(hf & 0xff);
    out[1] = (uint8_t)(ah * 2 + (hf >> 8 & 1));
    out[2] = (uint8_t)(lf + (lf_amp >> 8 & 0x80));
    out[3] = (uint8_t)(lf_amp & 0xff);
}

// It has the actuators the game was made for. At the usual strength, 130 %, it plays what the Switch would; the curve is
// only there for weak motors. A single Joy-Con has one actuator, which gets the stronger side.
static void mix_hd(const RumbleTones now[2], int single, uint8_t out[8]) {
    float loud[2];
    for (int i = 0; i < 2; i++) loud[i] = unit(now[i].amp_low) + unit(now[i].amp_high);
    for (int i = 0; i < 2; i++) {
        const RumbleTones *t = &now[single ? loud[1] > loud[0] : i];
        float by = set.strength / 1.3f;
        rumble_hd_encode(unit(t->amp_low) * by, t->freq_low, unit(t->amp_high) * by, t->freq_high, out + 4 * i);
    }
}

// ---- sending

// What the controller plays, and since when. All zeros is silence for two motors and nothing a Switch controller is ever
// sent, so one that just began to take HD rumble hears of silence too.
static struct { int hd; uint8_t what[8]; uint64_t at; } playing;

// Whether the controller should be told now.
static int due(const uint8_t what[8], int silent, uint64_t now) {
    int news = memcmp(what, playing.what, 8) != 0;
    if (silent) return news;   // silence comes at once, and once
    return now - playing.at >= (news ? APART_MS : RENEW_MS) * MS;
}

static void send(uint64_t now) {
    RumbleTones t[2];
    uint8_t what[8] = {0};
    settings();
    int hd = set.hd ? input_rumble_hd_ready() : 0;   // 2: a single Joy-Con
    for (int i = 0; i < 2; i++) t[i] = permitted && sides[i].at && now - sides[i].at <= HOLD_MS * MS ? sides[i].tones : still;
    if (playing.hd != !!hd) {
        playing.hd = !!hd;
        memset(playing.what, 0, 8);
    }
    if (hd) {
        mix_hd(t, hd == 2, what);
        int silent = !memcmp(what, rumble_hd_silent, 4) && !memcmp(what + 4, rumble_hd_silent, 4);
        if (!due(what, silent, now)) return;
        static int told;
        if (input_rumble_hd(what) && !silent && !told++)
            rt_log("hid: HD rumble: first report %02x%02x%02x%02x %02x%02x%02x%02x to a %s", what[0], what[1], what[2], what[3],
                   what[4], what[5], what[6], what[7], hd == 2 ? "single Joy-Con" : "Switch Pro Controller");
    } else {
        uint16_t motors[2];
        mix_motors(t, motors);
        memcpy(what, motors, sizeof motors);
        int silent = !motors[0] && !motors[1];
        if (!due(what, silent, now)) return;
        input_rumble(motors[0], motors[1], silent ? 0 : HOLD_MS);
    }
    memcpy(playing.what, what, 8);
    playing.at = now;
}

void rumble_play(int side, RumbleTones t) {
    if (!isfinite(t.amp_low + t.freq_low + t.amp_high + t.freq_high)) t = still;
    static volatile int32_t heard;   // 1: anything, 2: something that can be felt
    int news = t.amp_low > 0.01f || t.amp_high > 0.01f ? 2 : 1;
    if (heard < news && plat_xchg32(&heard, news) < news)
        rt_log("hid: first %svibration from the game: %s %.2f@%.0f Hz %.2f@%.0f Hz", news == 2 ? "non-zero " : "",
               side ? "right" : "left", t.amp_low, t.freq_low, t.amp_high, t.freq_high);
    uint64_t now = kern_now_ns();
    plat_mutex_lock(&lock);
    sides[side].tones = t;
    sides[side].at = now;
    send(now);
    plat_mutex_unlock(&lock);
}

RumbleTones rumble_last(int side) {
    plat_mutex_lock_shared(&lock);
    RumbleTones t = sides[side].tones;
    plat_mutex_unlock_shared(&lock);
    return t;
}

void rumble_permit(int on) {
    plat_mutex_lock(&lock);
    permitted = on;
    send(kern_now_ns());
    plat_mutex_unlock(&lock);
}

int rumble_permitted(void) {
    plat_mutex_lock_shared(&lock);
    int on = permitted;
    plat_mutex_unlock_shared(&lock);
    return on;
}
