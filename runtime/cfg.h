// The settings: what totk.ini next to totk.exe and the TOTK_* environment variables say, and the default of everything else.
//
// A setting has one name. NAME is its row in cfg_table.c, name = value its line in totk.ini (in any case, TOTK_ before it
// allowed, under any [section]), TOTK_NAME its environment variable and what these functions take. The first of these that
// speaks wins: the environment, totk.ini with what the menu changed, this machine (cfg_device.c: a handheld, the screen's
// shape), the table. An empty value counts as none.
//
// Any thread may call any of it without a lock once cfg_init has returned. A text that a function here returns stays valid
// until the program ends, except the number of a look preset that is fading in, which is meant to be parsed at once.
#pragma once

#include <stddef.h>

// ---- the table

// key: in upper case, without TOTK_. def: the default; "": none that holds everywhere, so readers ask cfg_get and decide.
// values: "a|b|c", "low..high", or NULL for any text. live: 0 is read as the game starts; else bit 0, and CFG_LOOK and
// CFG_LOOK_WEATHER for what look presets carry. section: where a new line goes in totk.ini, or NULL.
typedef struct { const char *key, *def, *values; int live; const char *section; } CfgMeta;
enum { CFG_LOOK = 2, CFG_LOOK_WEATHER = 4 };
const CfgMeta *cfg_meta(const char *key);   // with or without TOTK_, in any case; NULL: the menu does not have it
const CfgMeta *cfg_meta_at(int i);          // from 0 in the table's order; NULL past the last

// ---- reading

// The value in effect: a look preset's or the effects bypass's where one covers the setting, else the first that speaks. A
// name without a row in the table ends the program.
const char *cfg_value(const char *name);
int cfg_int(const char *name);         // the default when the text is no whole number that int holds
double cfg_double(const char *name);   // the default when the text is no number, or not a finite one
int cfg_bool(const char *name);        // all but "0" is true

// Without the effects bypass, for what takes too long to switch off for a moment.
const char *cfg_own_value(const char *name);
int cfg_own_int(const char *name);
double cfg_own_double(const char *name);
int cfg_own_bool(const char *name);
// Without a look preset either: what the menu shows, and what presets save.
const char *cfg_stored(const char *name);
int cfg_stored_int(const char *name);
double cfg_stored_double(const char *name);
int cfg_stored_bool(const char *name);
// Without the table: NULL when only its default is left. A name that does not start with TOTK_ is plain getenv.
const char *cfg_get(const char *name);

int cfg_is_set(const char *name);          // 1: the player or a look preset decides it, not a default
int cfg_stored_is_set(const char *name);   // 1: the player does
int cfg_from_env(const char *name);        // 1: the environment does, so cfg_set has no effect on what is read

// These count changes. Whoever keeps a parsed value parses again when the number is another one than last time.
unsigned cfg_version(void);
unsigned cfg_set_version(void);   // leaves out what look presets and the bypass do: for slow readers of what they never touch

// Every setting that has a value, for a problem report: totk.ini's, then those of the environment (from_env 1).
void cfg_each_active(void (*cb)(const char *key, const char *value, int from_env, void *ctx), void *ctx);

// ---- changing and saving

void cfg_init(void);               // once, before anything reads a setting: totk.ini, then the machine
int cfg_load(const char *path);    // for tests: only this file's settings from now on. 0: it cannot be read. No other thread may be reading
void cfg_set(const char *name, const char *value);
// Back to the defaults; keys with or without TOTK_. Leaves alone what the environment sets. Returns how many had a value.
int cfg_reset(const char *const *keys, int n);

// Writes what changed since the last save, and nothing else of the file. A setting's line keeps its place, spelling and line
// end; a new one goes below its commented example in its section, or to the section's end; the line of a reset one goes.
// 1: the file is as it should be. 0: it could not be read or written, and the next save tries again.
int cfg_save(void);
int cfg_save_to(const char *path);
int cfg_last_save_ok(void);

// ---- laid over the settings for a while, never saved

// Look presets (look_presets.c). value NULL takes one away. passing: a step of a fade. Returns whether it is a change, which
// readers hear of at cfg_overlay_commit.
int cfg_overlay_set(const CfgMeta *m, const char *value, int passing);
void cfg_overlay_commit(void);
int cfg_overlaid(const char *name);   // 1: a preset covers it now
// The effects bypass (fx_bypass.c): while it is on, cfg_value has the port's picture effects off, to compare.
int cfg_effects_bypass(void);
void cfg_effects_bypass_set(int on);

// ---- settings with rules of their own

int cfg_inventory_member(const char *name);   // 1: it reads as "0" while inventory_plus is off
// "off", "dlss", "fsr3", "fsr4" or "taa": what scene_upscaler names. Without it, dlaa = 1 of older files means "dlss".
const char *cfg_scene_upscaler(void);
// Online co-op is unfinished. Only a build that asks for it has it (tools/build_game.py --online, also through
// tools/make_custom_setup.py --online). In any other cfg_get("TOTK_COOP") is NULL whatever is set.
#ifndef RT_ONLINE
#define RT_ONLINE 0
#endif
int cfg_online(void);   // 1: the menu shows it: such a build, on 1.4.3, with online_tab = 1. TOTK_COOP itself needs no menu

// ---- this machine (cfg_device.c)

const char *cfg_device_profile(void);   // "deck", "ally", "legion_go", "claw" or "desktop"
// The size that names the UI layout folder for a w x h picture (romfs-patches-<w>x<h>): the first listed size of that
// shape, or w x h itself between 4:3 and 32:9. 0: 16:9, which needs none, or a shape that has no layout.
int cfg_shape_size(unsigned w, unsigned h, unsigned out[2]);
// The size this screen's shape asks for while output_res is not set, also when it is not used yet because the button
// prompts lack that shape: rom_folders.c has them made for it. 0: 16:9, a handheld, or output_res is set.
int cfg_screen_size(unsigned out[2]);
// The settings the menu recommends for this machine, or for this graphics card and screen (0 x 0: unknown). label_out, if
// given, gets a name for the machine. apply: sets and saves them. 0: not saved.
int cfg_recommended_preset(const char *gpu_name, int mon_w, int mon_h, char *label_out, size_t label_cap, int apply);
// What of them differs from now, a line "key = value (now)" for each.
int cfg_recommended_preview(const char *gpu_name, int mon_w, int mon_h, char *out, size_t cap);

// ---- the 3D scene's upscaler (vk_dlaa.c). The engine is the one that scene_upscaler named as the game started.
enum { UPSCALER_OFF, UPSCALER_DLSS, UPSCALER_FSR3, UPSCALER_FSR4, UPSCALER_TAA };   // TAA is the port's own, for every GPU
enum { UPSCALER_MISSING_GPU = 1, UPSCALER_MISSING_DLL, UPSCALER_MISSING_OS };       // FSR 4 (vk_ffx.c) is for Windows only
int vk_upscaler_engine(void);
int vk_upscaler_on(void);               // 1: the settings still ask for it; the menu can switch it off at once
int vk_upscaler_running(void);          // the engine that works now, UPSCALER_OFF for none
int vk_upscaler_missing(int engine);    // why it cannot work here; 0: it can
