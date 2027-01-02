// A PlayStation 5 DualSense: stiff triggers, the color of its light bar and its battery, all through SDL. A PlayStation 4
// controller has the light bar too. Everything is as the controller has it until the player chooses otherwise.
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "gamepad.h"
#include "gamepad_sdl.h"
#include "input.h"

// Sony's public 47-byte DualSense output report payload (as documented in SDL3's testcontroller.c; SDL_SendGamepadEffect
// adds the USB 0x02 or Bluetooth 0x31 framing and checksum). Only trigger effect bits are set here; speaker and audio
// fields remain zero so game audio is never routed to the controller speaker.
typedef struct {
    uint8_t enable_bits1;            // 0x04 right trigger (ZR/R2), 0x08 left trigger (ZL/L2)
    uint8_t enable_bits2;
    uint8_t rumble_right;
    uint8_t rumble_left;
    uint8_t headphone_volume;
    uint8_t speaker_volume;
    uint8_t mic_volume;
    uint8_t audio_enable_bits;
    uint8_t mic_light_mode;
    uint8_t audio_mute_bits;
    uint8_t right_trigger_effect[11];
    uint8_t left_trigger_effect[11];
    uint8_t reserved1[6];
    uint8_t enable_bits3;
    uint8_t reserved2[2];
    uint8_t lightbar_setup;
    uint8_t led_brightness;
    uint8_t player_leds;
    uint8_t led_red;
    uint8_t led_green;
    uint8_t led_blue;
} DualSenseEffect;
_Static_assert(sizeof(DualSenseEffect) == 47, "DualSense output effect payload is 47 bytes");

enum {
    DS_LED_DEFAULT = 0,
    DS_LED_OFF,
    DS_LED_GREEN,
    DS_LED_BLUE,
    DS_LED_GOLD,
    DS_LED_CRIMSON,
    DS_LED_HEARTS,
};

static SDL_Gamepad *g_current;                       // the gamepad played with, if it is a DualSense
static SDL_Gamepad *g_light;                         // the same if it has a light bar: that one or a PlayStation 4 controller
static int applied_strength, applied_led;            // what it was told last; 0 and DS_LED_DEFAULT: nothing yet
static uint8_t applied_color[3];
static uint64_t next_battery_ns, next_hearts_ns;
static int32_t connected, battery_percent = -1, battery_state;   // for any thread; PAD_POWER_*
static int32_t hearts_wanted, hearts_now;            // the light shows Link's hearts; the quarters he has << 16 | his most

// The resistance of the triggers: strength 1..100 configures bow-draw section
// resistance (mode 0x02) on ZR/R2 and lighter continuous resistance (mode 0x01) on ZL/L2; 0 clears both motors.
static void send_triggers(SDL_Gamepad *g, int strength) {
    DualSenseEffect fx = {0};
    fx.enable_bits1 = 0x04 | 0x08;
    if (strength > 0) {
        uint8_t zr_force = (uint8_t)((strength * 255 + 50) / 100);
        uint8_t zl_force = (uint8_t)((strength * 140 + 50) / 100);
        fx.right_trigger_effect[0] = 0x02;   // section resistance (bow draw + release snap)
        fx.right_trigger_effect[1] = 0x20;   // start position
        fx.right_trigger_effect[2] = 0x90;   // end position
        fx.right_trigger_effect[3] = zr_force;
        fx.left_trigger_effect[0] = 0x01;    // continuous resistance (shield feel)
        fx.left_trigger_effect[1] = 0x28;    // start position
        fx.left_trigger_effect[2] = zl_force;
    }
    SDL_SendGamepadEffect(g, &fx, (int)sizeof fx);
}

static int led_mode(void) {
    const char *s = cfg_value("TOTK_DUALSENSE_LED");
    if (!strcasecmp(s, "off")) return DS_LED_OFF;
    if (!strcasecmp(s, "green")) return DS_LED_GREEN;
    if (!strcasecmp(s, "blue")) return DS_LED_BLUE;
    if (!strcasecmp(s, "gold")) return DS_LED_GOLD;
    if (!strcasecmp(s, "crimson")) return DS_LED_CRIMSON;
    if (!strcasecmp(s, "hearts")) return DS_LED_HEARTS;
    return DS_LED_DEFAULT;
}

int input_light_hearts_wanted(void) { return plat_cas32(&hearts_wanted, 0, 0); }

void input_light_hearts(int quarters, int most) {
    plat_xchg32(&hearts_now, most > 0 ? SDL_clamp(quarters, 0, 0x7fff) << 16 | SDL_min(most, 0xffff) : 0);
}

// Green with all hearts, over yellow at half of them to red; the last quarter of them breathes, once a second. Blue while
// there are no hearts to show, as on the title screen. Yellow hearts above the most he can have change nothing.
static void hearts_color(uint64_t now, uint8_t rgb[3]) {
    int32_t hearts = plat_cas32(&hearts_now, 0, 0);
    int most = hearts & 0xffff, part = most ? SDL_min((hearts >> 16) * 100 / most, 100) : 0;
    if (!most) {
        rgb[0] = 0, rgb[1] = 40, rgb[2] = 120;
        return;
    }
    rgb[0] = (uint8_t)(part > 50 ? (100 - part) * 220 / 50 : 220);
    rgb[1] = (uint8_t)(part > 50 ? 180 : part * 180 / 50);
    rgb[2] = 0;
    if (part > 25) return;
    int ms = (int)(now / 1000000 % 1000), bright = 25 + (ms < 500 ? ms : 1000 - ms) * 75 / 500;   // percent
    for (int i = 0; i < 2; i++) rgb[i] = (uint8_t)(rgb[i] * bright / 100);
}

static void light(int led, uint64_t now) {
    static const uint8_t color[][3] = {   // the default is whatever the controller has
        [DS_LED_OFF] = {0, 0, 0}, [DS_LED_GREEN] = {0, 180, 70}, [DS_LED_BLUE] = {30, 144, 255},
        [DS_LED_GOLD] = {255, 190, 20}, [DS_LED_CRIMSON] = {220, 25, 40},
    };
    int changed = led != applied_led;
    applied_led = led;
    if (led == DS_LED_DEFAULT || (!changed && (led != DS_LED_HEARTS || now < next_hearts_ns))) return;
    uint8_t rgb[3];
    if (led == DS_LED_HEARTS) hearts_color(now, rgb), next_hearts_ns = now + 100000000;
    else memcpy(rgb, color[led], sizeof rgb);
    if (!changed && !memcmp(rgb, applied_color, sizeof rgb)) return;
    memcpy(applied_color, rgb, sizeof rgb);
    SDL_SetGamepadLED(g_light, rgb[0], rgb[1], rgb[2]);
}

// Without this the triggers would stay stiff after the game
static void loosen(void) {
    plat_mutex_lock(&gamepads_lock);
    if (g_current && gamepad_current() == g_current && applied_strength > 0) send_triggers(g_current, 0);
    applied_strength = 0;
    plat_mutex_unlock(&gamepads_lock);
}

int dualsense_meet(SDL_Gamepad *g) {
    SDL_GamepadType type = g && !steam_made(g) ? SDL_GetGamepadType(g) : SDL_GAMEPAD_TYPE_UNKNOWN;
    g_current = type == SDL_GAMEPAD_TYPE_PS5 ? g : NULL;
    g_light = g_current || type == SDL_GAMEPAD_TYPE_PS4 ? g : NULL;
    plat_xchg32(&hearts_wanted, 0);
    applied_strength = 0;
    applied_led = DS_LED_DEFAULT;
    next_battery_ns = 0;
    plat_xchg32(&connected, g_current != NULL);
    plat_xchg32(&battery_percent, -1);
    plat_xchg32(&battery_state, PAD_POWER_NONE);
    return g_current != NULL;
}

static void read_battery(void) {
    int percent = -1, state;
    switch (SDL_GetGamepadPowerInfo(g_current, &percent)) {
    case SDL_POWERSTATE_ON_BATTERY: state = PAD_POWER_BATTERY; break;
    case SDL_POWERSTATE_CHARGING: state = PAD_POWER_CHARGING; break;
    case SDL_POWERSTATE_CHARGED: state = PAD_POWER_CHARGED; break;
    default: state = PAD_POWER_NONE, percent = -1; break;
    }
    plat_xchg32(&battery_percent, percent);
    plat_xchg32(&battery_state, state);
}

// Keeps the controller as the settings want it. It is told only what changes, and nothing while the settings are untouched.
void dualsense_tick(void) {
    if (!g_light || gamepad_current() != g_light) return;
    static unsigned version;
    static int known, strength, led;
    if (!known || version != cfg_version()) {
        known = 1;
        version = cfg_version();
        strength = cfg_bool("TOTK_DUALSENSE_TRIGGERS") ? SDL_clamp(cfg_int("TOTK_DUALSENSE_TRIGGER_STRENGTH"), 0, 100) : 0;
        led = led_mode();
    }
    uint64_t now = plat_now_ns();
    plat_xchg32(&hearts_wanted, led == DS_LED_HEARTS);
    light(led, now);
    if (!g_current) return;
    if (now >= next_battery_ns) {
        next_battery_ns = now + 2000000000;
        read_battery();
    }
    int want = input_off_limits() ? 0 : strength;   // loose in the menus
    if (want != applied_strength) {
        static int at_exit;
        if (!at_exit) at_exit = !atexit(loosen);
        send_triggers(g_current, want);
        applied_strength = want;
    }
}

int input_dualsense_connected(void) { return plat_cas32(&connected, 0, 0); }

int input_dualsense_battery(int *percent, int *power_state) {
    int state = plat_cas32(&battery_state, 0, 0);
    if (percent) *percent = plat_cas32(&battery_percent, 0, 0);
    if (power_state) *power_state = state;
    return state != PAD_POWER_NONE;
}
