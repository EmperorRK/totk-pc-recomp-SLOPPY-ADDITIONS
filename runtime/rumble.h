// The game's vibration on a PC controller (rumble.c). The game sends each side of its controller two tones many times a
// second; a Switch controller plays them as they are, any other one has them mixed for its heavy and its light motor.
// gamepad_rumble.c takes the result to the controller.
#pragma once
#include <stdint.h>

typedef struct { float amp_low, freq_low, amp_high, freq_high; } RumbleTones;   // 0 to 1, and Hz; nn::hid::VibrationValue

// Any thread.
void rumble_play(int side, RumbleTones tones);   // 0 left, 1 right
RumbleTones rumble_last(int side);               // what rumble_play got last
void rumble_permit(int on);                      // nn::hid::PermitVibration: off silences at once
int rumble_permitted(void);
void rumble_settings(void);                      // logs them once, before the first tone

// The two forms of the result.
// A motor's drive for an amplitude: amplitude to the power of the curve, times the strength, at most 65535.
uint16_t rumble_motor(float amplitude, float curve, float strength);
// One side as a Switch controller takes it in its output report. An amplitude above 1 counts as 1, the actuators' limit.
void rumble_hd_encode(float amp_low, float freq_low, float amp_high, float freq_high, uint8_t out[4]);
extern const uint8_t rumble_hd_silent[4];
