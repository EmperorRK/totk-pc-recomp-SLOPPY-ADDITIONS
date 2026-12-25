// Settings: the TOTK_* environment variables, with totk.ini next to totk.exe behind them.
#pragma once

#include <stddef.h>

// getenv for a setting: the environment variable when set, else the totk.ini key (the name without "TOTK_", any
// case), else the device profile's default (cfg.c: the Steam Deck), else NULL. Same string semantics as getenv; the pointer stays valid for the process (a value cfg_set replaces
// is kept). A name without the TOTK_ prefix goes to getenv unchanged. Safe from any thread once cfg_init has returned.
const char *cfg_get(const char *name);

// Reads totk.ini once, from mem_init after the address space is claimed and before any setting is read. Logs the file, its key count, unknown keys and environment overrides.
void cfg_init(void);

// Replaces the loaded keys with those of the file at path (tests). 1 when the file was read, 0 when missing.
// Not thread-safe: nothing else may call cfg_get meanwhile.
int cfg_load(const char *path);

// Live settings (the in-game menu). cfg_set stores value as the totk.ini value of name (TOTK_ prefixed), marks it for
// cfg_save and bumps cfg_version. cfg_get returns it unless the environment sets name. Any thread.
void cfg_set(const char *name, const char *value);
// Bumped by every cfg_set. A consumer that keeps a parsed value compares this with the number it last saw (one atomic
// load) and parses again when it changed.
unsigned cfg_version(void);
// The same without the changes a look preset makes by itself (cfg_overlay_set): for a reader that does something slow or
// visible when a setting changes and reads none that presets carry.
unsigned cfg_set_version(void);
// 1 when the environment sets name: cfg_set cannot change what cfg_get returns (the menu greys the setting out).
int cfg_from_env(const char *name);
// 1 when the player set name (the environment or totk.ini), 0 when cfg_get gives a device profile's default or NULL.
int cfg_is_set(const char *name);
// The folder size of w x h's shape (cfg.c SHAPED: the closest aspect ratio within 1%, the first of equal ones; an
// unlisted shape from 4:3 to 32:9 keeps w x h), the one romfs-patches-<w>x<h> the setup writes for it. 0 for 16:9 and
// for a shape without a UI layout (portrait, narrower than 4:3, wider than 32:9).
int cfg_shape_size(unsigned w, unsigned h, unsigned out[2]);
// The size output_res defaults to on this display (its shape, cfg.c screen_default) while the player set no
// output_res, also when the default stays 1920x1080 because that shape lacks the prompts' folder. The generator the game
// starts for missing folders (rom_folders.c romfs_folders_prepare) makes them for this size, so after a prompts change the
// next start takes the display's shape again. 0 when the player set output_res, a device profile is in use or the
// display is 16:9.
int cfg_screen_size(unsigned out[2]);
// The device profile in use: "deck", "ally", "legion_go", "claw" or "desktop" (TOTK_DEVICE_PROFILE, else DMI).
const char *cfg_device_profile(void);
// Recommended graphics preset for this machine (detected handheld DMI or desktop GPU tier + display size).
// Writes a concise device/tier label to label_out (when non-NULL); when apply != 0, applies the preset keys via
// cfg_set() and saves totk.ini. Returns 1 when applied (or label filled), 0 on error.
int cfg_recommended_preset(const char *gpu_name, int mon_w, int mon_h, char *label_out, size_t label_cap, int apply);
// What cfg_recommended_preset would change, without changing it: one "key = value (current)" line per setting whose
// value differs, keys as totk.ini writes them; "" when none does. Returns 1, 0 on error.
int cfg_recommended_preview(const char *gpu_name, int mon_w, int mon_h, char *out, size_t cap);
// Writes the keys cfg_set changed since the last save into totk.ini next to totk.exe (cfg_save_to: the file at path).
// Only those lines change: the last line of a changed key gets the new value, a missing key goes under its section
// (after the commented example line of the key when the section has one; the section is added at the end of the file
// when missing), comments and every other line stay byte for byte. 1 on success or with nothing to write.
int cfg_save(void);
int cfg_save_to(const char *path);

// Reset (the menu's "Reset all settings to defaults"). Removes the active line of each key (names without TOTK_, any
// case) from totk.ini at the next cfg_save and its value from memory, so the consumer's own default applies again; the
// commented example lines stay. Keys the environment sets are skipped. Bumps cfg_version. Returns how many it reset.
int cfg_reset(const char *const *keys, int n);
// 0 when the last cfg_save / cfg_save_to failed to write (the values stay set in memory, the next save tries again).
int cfg_last_save_ok(void);
// Every setting with a value, for a bug report ("Copy system info"): the totk.ini and cfg_set keys (name without
// TOTK_, upper case; from_env 0), then the known TOTK_ variables the environment sets (from_env 1).
void cfg_each_active(void (*cb)(const char *key, const char *value, int from_env, void *ctx), void *ctx);

// What the menu knows about a setting. key: without TOTK_, upper case. def: what the consumer uses when the key is
// unset ("" = no fixed default, the consumer picks per machine). values: "0|1", "mailbox|fifo|immediate", a range
// "0..300", or NULL for free text. live: applies at once; the others are read at start.
// live also carries CFG_LOOK for the picture settings look presets save and switch, and CFG_LOOK_WEATHER for the weather
// among them.
typedef struct { const char *key, *def, *values; int live; } CfgMeta;
enum { CFG_LOOK = 2, CFG_LOOK_WEATHER = 4 };
// The row of key (prefix and case ignored); NULL for a key the menu does not show.
const CfgMeta *cfg_meta(const char *key);
// The i-th row (0-based, table order); NULL past the last.
const CfgMeta *cfg_meta_at(int i);

// The setting's value for consumers: the environment or totk.ini value, else the CfgMeta default. name has the TOTK_
// prefix, like cfg_get; a name without a row is a bug (rt_fatal). A row with an empty default has no fixed value: its
// consumer reads cfg_get and keeps its own "unset" branch. An empty value counts as unset.
const char *cfg_value(const char *name);
// cfg_value parsed. Invalid or non-finite values, and integers outside int's range, give the default's number.
// Finite doubles retain their value, including underflow to zero; consumers apply each setting's range.
// cfg_bool: "0" is false, anything else true.
int cfg_int(const char *name);
double cfg_double(const char *name);
int cfg_bool(const char *name);
// Online co-op is not finished, so only a build made for testing it (tools/build_game.py --online, which
// tools/make_custom_setup.py --online passes on) can use it. In any other, no setting or environment variable turns it
// on: cfg_online is 0 and cfg_get("TOTK_COOP") is NULL.
#ifndef RT_ONLINE
#define RT_ONLINE 0
#endif
// 1 when the menu offers online co-op: such a build, the game's version 1.4.3 and online_tab = 1. Without it the Online
// tab, its keys and its settings are not there; only an explicit TOTK_COOP starts a session.
int cfg_online(void);
// The effects bypass (fx_bypass.c): while on, cfg_value gives every picture effect the value that turns it off, for a
// before/after look. Kept in memory for this run only; the stored values stay. Setting it bumps cfg_version.
int cfg_effects_bypass(void);
void cfg_effects_bypass_set(int on);
// The value without the bypass, a look preset's overlay included: for what is too slow to switch for a moment.
const char *cfg_own_value(const char *name);
int cfg_own_int(const char *name);
double cfg_own_double(const char *name);
int cfg_own_bool(const char *name);

// Values laid over the settings for a while (look_presets.c): cfg_value and the functions above return them; cfg_get,
// cfg_save and totk.ini keep the player's own. value NULL takes one away. passing: a number in the middle of a fade, not
// kept for good. Returns 1 when it changed something; cfg_overlay_commit then tells the readers (cfg_version).
int cfg_overlay_set(const CfgMeta *m, const char *value, int passing);
void cfg_overlay_commit(void);
int cfg_overlaid(const char *name);   // 1 while name shows an overlaid value
// cfg_value, cfg_double and cfg_bool without the overlay: what the menu shows and presets save.
const char *cfg_stored(const char *name);
int cfg_stored_int(const char *name);
double cfg_stored_double(const char *name);
int cfg_stored_bool(const char *name);
int cfg_stored_is_set(const char *name);
// 1 for a setting under the Inventory+ switch (TOTK_INVENTORY_PLUS): it reads as "0" while that switch is off.
int cfg_inventory_member(const char *name);
// The 3D scene upscaler the settings name now: "off", "dlss", "fsr3" or "fsr4" (scene_upscaler; without it dlaa = 1 is
// "dlss").
// The engine in use is the one named at start (vk_dlaa.c vk_upscaler_engine).
const char *cfg_scene_upscaler(void);
// vk_dlaa.c, the 3D scene upscaler (scene_upscaler): the engine picked at start (UPSCALER_*),
// 1 while the settings still name it (the menu switches it off at once), the engine that is running (it
// ran and has not failed; 0 none), and why an engine cannot run here (UPSCALER_MISSING_*, 0 it can).
// UPSCALER_FSR4 is AMD's FSR 4 from its FSR SDK libraries (vk_ffx.c), Windows only (UPSCALER_MISSING_OS elsewhere).
// UPSCALER_TAA is the port's own (vk_taa.c), on every GPU.
enum { UPSCALER_OFF, UPSCALER_DLSS, UPSCALER_FSR3, UPSCALER_FSR4, UPSCALER_TAA };
enum { UPSCALER_MISSING_GPU = 1, UPSCALER_MISSING_DLL, UPSCALER_MISSING_OS };
int vk_upscaler_engine(void);
int vk_upscaler_on(void);
int vk_upscaler_running(void);
int vk_upscaler_missing(int engine);
