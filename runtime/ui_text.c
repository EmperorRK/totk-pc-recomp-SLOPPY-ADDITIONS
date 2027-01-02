// The words of the port (ui_text.h), and the choice of the language they are shown in.
//
// Every language has an array indexed by UiTextId. The English one is here and is complete: whatever another language
// leaves out is shown in English. The others are in ui_text_langs.c and ui_text_langs_*.c, two languages a file, and share
// the macros of ui_text_langs.h. Portugal's Portuguese, at the end of the English array, only has the texts that appear
// inside the game, since the menu does not offer it. A new text needs its id in ui_text.h and an entry in each array.
#include <ctype.h>
#include <stdatomic.h>
#include <string.h>

#include "cfg.h"
#include "ov.h"
#include "platform/platform.h"
#include "ui_text.h"
#include "ui_text_langs.h"
#include "ui_text_user.h"

static const char *const text_en[UI_TEXT_COUNT] = {
    [UI_MENU_GAMEPAD_ONLY] = "Gamepad only",
    [UI_MENU_GAMEPAD_ONLY_DESC] = "Ignore keyboard and mouse input in the game while a controller is connected. F1 and F10 still work.",
    [UI_MENU_TAP_SPRINT] = "Tap to sprint",
    [UI_MENU_TAP_SPRINT_DESC] = "Tap the sprint button and Link keeps sprinting until you let go of the left stick or press it again. "
                                "Holding the button still works.",
    SWKBD("Text entry", "Enter a name", "Horse", "OK", "Cancel", "Controller: A = OK, B = Cancel"),
    // The SDL text entry draws with SDL's ASCII debug font, so these three exist in English only (the other rows fall
    // back to it).
    [UI_SWKBD_SDL_KEYS_HINT] = "Keys: type, Enter OK, Esc cancel",
    // The controller lines: the add and delete buttons' labels, then the case switch's and the cancel button's.
    [UI_SWKBD_SDL_PAD_HINT1] = "Pad: D-pad move  %s add  %s delete",
    [UI_SWKBD_SDL_PAD_HINT2] = "%s upper/lower  Start OK  %s cancel",

    [UI_MENU_TITLE] = "Settings",
    [UI_MENU_GRP_TRANSLATIONS] = "Community translations",
    [UI_MENU_TRANSLATIONS_HOWTO] = "Translate this menu into your language, or correct a translation: export a template, rename it to your language code (pl.txt), fill it in and reload. Post the file in #translations on our Discord and it ships with the next version, with your name in the credits.",
    [UI_MENU_TRANSLATION_BY] = "Translation: %s",
    [UI_MENU_TRANSLATION_ROW_DESC] = "Translated by %s. File: lang/%s",
    [UI_MENU_TRANSLATION_COUNT] = "%d of %d texts",
    [UI_MENU_TRANSLATION_SKIPPED] = "%d lines left out: see the log",
    [UI_MENU_TRANSLATION_EXPORT] = "Export translation template",
    [UI_MENU_TRANSLATION_EXPORT_DESC] = "Writes lang/template-<menu language>.txt next to the game: every menu text in English with the current translation beside it, ready to fill in.",
    [UI_MENU_TRANSLATION_EXPORTED] = "Saved in lang",
    [UI_MENU_TRANSLATION_RELOAD] = "Reload translation files",
    [UI_MENU_TRANSLATION_RELOAD_DESC] = "Reads the lang folder again, so your changes show without a restart.",
    [UI_MENU_TRANSLATION_OPEN] = "Open translation folder",
    [UI_MENU_TRANSLATION_OPEN_DESC] = "Shows the lang folder next to the game in the file manager.",
    // The settings menu (ui/menu_dock.inc)
    [UI_MENU_DOCK_TAB_START] = "Start",
    [UI_MENU_DOCK_PAGE_RAY_TRACING] = "Ray tracing",
    [UI_MENU_DOCK_PAGE_SKY_AND_WEATHER] = "Sky and weather",
    [UI_MENU_DOCK_PAGE_EFFECTS] = "Effects",
    [UI_MENU_DOCK_PAGE_GEAR] = "Gear",
    [UI_MENU_DOCK_PAGE_INVENTORY] = "Inventory",
    [UI_MENU_DOCK_PAGE_HUD] = "HUD",
    [UI_MENU_DOCK_PAGE_MOUSE] = "Mouse",
    [UI_MENU_DOCK_PAGE_WHEELS_AND_MAP] = "Wheels and map",
    [UI_MENU_DOCK_PAGE_LIVE_MAP] = "Live map",
    [UI_MENU_DOCK_PAGE_MENU_LOOK] = "Menu look",
    [UI_MENU_DOCK_GRP_PICTURE] = "Picture",
    [UI_MENU_DOCK_GRP_ON_SCREEN_COUNTER] = "On-screen counter",
    [UI_MENU_DOCK_GRP_BENCHMARK] = "Benchmark",
    [UI_MENU_DOCK_GRP_UPSCALING] = "Upscaling",
    [UI_MENU_DOCK_GRP_SMOOTH_EDGES] = "Smooth edges",
    [UI_MENU_DOCK_GRP_DLSS_FIXES] = "DLSS fixes",
    [UI_MENU_DOCK_GRP_DEPTH_AND_BOUNCE] = "Depth and bounce",
    [UI_MENU_DOCK_GRP_REFLECTIONS] = "Reflections",
    [UI_MENU_DOCK_GRP_RADIANT_ARMOR] = "Radiant armor",
    [UI_MENU_DOCK_GRP_SUN] = "Sun",
    [UI_MENU_DOCK_GRP_GLOW] = "Glow",
    [UI_MENU_DOCK_GRP_LENS_AND_FILM] = "Lens and film",
    [UI_MENU_DOCK_GRP_BASICS] = "Basics",
    [UI_MENU_DOCK_GRP_YOUR_PRESETS] = "Your presets",
    [UI_MENU_DOCK_GRP_COLOR_BALANCE] = "Color balance",
    [UI_MENU_DOCK_GRP_ONE_COLOR_AT_A_TIME] = "One color at a time",
    [UI_MENU_DOCK_GRP_AUTOMATIC_CORRECTION] = "Automatic correction",
    [UI_MENU_DOCK_GRP_OUTPUT] = "Output",
    [UI_MENU_DOCK_GRP_TRAVEL] = "Travel",
    [UI_MENU_DOCK_GRP_MENUS] = "Menus",
    [UI_MENU_DOCK_GRP_LESS_CLUTTER] = "Less clutter",
    [UI_MENU_DOCK_GRP_ITEM_CAMERA] = "Item camera",
    [UI_MENU_DOCK_GRP_CAMERA_POSITION_PER_ARMOR_PART] = "Camera position per armor part",
    [UI_MENU_DOCK_GRP_ON_SCREEN] = "On screen",
    [UI_MENU_DOCK_GRP_POPUPS] = "Popups",
    [UI_MENU_DOCK_GRP_STICKS] = "Sticks",
    [UI_MENU_DOCK_GRP_MOTION] = "Motion",
    [UI_MENU_DOCK_GRP_RUMBLE] = "Rumble",
    [UI_MENU_DOCK_GRP_POINTER] = "Pointer",
    [UI_MENU_DOCK_GRP_ULTRAHAND] = "Ultrahand",
    [UI_MENU_DOCK_GRP_WEAPON_AND_QUICK_MENUS] = "Weapon and quick menus",
    [UI_MENU_DOCK_GRP_MAP] = "Map",
    [UI_MENU_DOCK_GRP_LENS] = "Lens",
    [UI_MENU_DOCK_GRP_FLYING] = "Flying",
    [UI_MENU_DOCK_GRP_FOLLOW_LINK] = "Follow Link",
    [UI_MENU_DOCK_GRP_SLOW_MOTION] = "Slow motion",
    [UI_MENU_DOCK_GRP_BUILT_IN_FIXES] = "Built-in fixes",
    [UI_MENU_DOCK_GRP_DEVICE] = "Device",
    [UI_MENU_DOCK_GRP_TURN_OFF_A_SOUND] = "Turn off a sound",
    [UI_MENU_DOCK_GRP_BACKGROUND_PICTURE] = "Background picture",
    [UI_MENU_DOCK_GRP_YOUR_OWN_COLORS] = "Your own colors",
    [UI_MENU_DOCK_ROW_V_SYNC] = "V-Sync",
    [UI_MENU_DOCK_ROW_UPSCALER] = "Upscaler",
    [UI_MENU_DOCK_ROW_RENDER_SCALE] = "Render scale",
    [UI_MENU_DOCK_ROW_LESS_SMEAR_ON_CHARACTERS] = "Less smear on characters",
    [UI_MENU_DOCK_ROW_SMAA] = "SMAA",
    [UI_MENU_DOCK_ROW_MSAA] = "MSAA",
    [UI_MENU_DOCK_ROW_MSAA_SHADING] = "MSAA shading",
    [UI_MENU_DOCK_ROW_GAME_S_OWN_FXAA] = "Game's own (FXAA)",
    [UI_MENU_DOCK_ROW_DOWNSCALE_FILTER] = "Downscale filter",
    [UI_MENU_DOCK_ROW_SHADOW_DISTANCE] = "Shadow distance",
    [UI_MENU_DOCK_ROW_STRENGTH] = "Strength",
    [UI_MENU_DOCK_ROW_REACH] = "Reach",
    [UI_MENU_DOCK_ROW_RAY_TRACING_LEVEL] = "Ray tracing level",
    [UI_MENU_DOCK_ROW_EXTRA_BLOOM] = "Extra bloom",
    [UI_MENU_DOCK_ROW_THRESHOLD] = "Threshold",
    [UI_MENU_DOCK_ROW_WIDTH] = "Width",
    [UI_MENU_DOCK_ROW_COMPARE_WITH_THE_GAME_S_COLORS] = "Compare with the game's colors",
    [UI_MENU_DOCK_ROW_EXPOSURE] = "Exposure",
    [UI_MENU_DOCK_ROW_TEMPERATURE] = "Temperature",
    [UI_MENU_DOCK_ROW_SHADOW_COLOR] = "Shadow color",
    [UI_MENU_DOCK_ROW_HIGHLIGHT_COLOR] = "Highlight color",
    [UI_MENU_DOCK_ROW_WALKING_SPEED] = "Walking speed",
    [UI_MENU_DOCK_ROW_UNLIMITED_ULTRAHAND_PARTS] = "Unlimited Ultrahand parts",
    [UI_MENU_DOCK_ROW_BIGGER_DREAM_HOME] = "Bigger dream home",
    [UI_MENU_DOCK_ROW_LIGHTBAR_COLOR] = "Lightbar color",
    [UI_MENU_DOCK_ROW_ROLL] = "Roll",
    [UI_MENU_DOCK_ROW_MINIMAP] = "Minimap",
    [UI_MENU_DOCK_ROW_TEMPERATURE_GAUGE] = "Temperature gauge",
    [UI_MENU_DOCK_ROW_NOISE_METER] = "Noise meter",
    [UI_MENU_DOCK_ROW_SENSOR] = "Sensor",
    [UI_MENU_DOCK_ROW_GEAR_ICONS] = "Gear icons",
    [UI_MENU_DOCK_ROW_POWER_ICON] = "Power icon",
    [UI_MENU_DOCK_ROW_POES] = "Poes",
    [UI_MENU_DOCK_ROW_PICKED_UP_ITEMS] = "Picked up items",
    [UI_MENU_DOCK_ROW_ITEM_COUNTER] = "Item counter",
    [UI_MENU_DOCK_ROW_SPARKLE_ON_ITEMS] = "Sparkle on items",
    [UI_MENU_DOCK_ROW_QUEST_HINT_IN_SPEECH_BUBBLES] = "Quest hint in speech bubbles",
    [UI_MENU_DOCK_HIDE] = "Hide",
    [UI_MENU_DOCK_1_SETTING] = "1 setting",
    [UI_MENU_DOCK_D_SETTINGS] = "%d settings",
    [UI_MENU_DOCK_CHANGED] = ", %d changed",
    [UI_MENU_DOCK_COMMON_SETTINGS] = "Common settings",
    [UI_MENU_DOCK_CHANGED_BY_YOU] = "Changed by you",
    [UI_MENU_DOCK_NEW_SETTING] = "New setting",
    [UI_MENU_DOCK_NEW_CHOICES] = "New choices or default",
    [UI_MENU_DOCK_QUIT_DESC] = "Closes the game. Anything since your last save is lost.",
    [UI_MENU_DOCK_QUIT_THE_GAME] = "Quit the game",
    [UI_MENU_DOCK_RESTART_DESC] = "Closes the game and starts it again. Anything since your last save is lost.",
    [UI_MENU_DOCK_RESTART_THE_GAME] = "Restart the game",
    [UI_MENU_DOCK_HINT_TYPE] = "type a value",
    [UI_MENU_DOCK_PAGE_RESET] = "Set this page back to default",
    [UI_MENU_DOCK_PAGE_RESET_DESC] = "Sets what you changed on this page back to its default. The other pages stay as they are.",
    [UI_MENU_DOCK_PAGE_RESET_CONFIRM] = "Settings changed on this page: %d. Set them back to default?",
    [UI_MENU_MOUSE_AIM] = "Mouse speed with the bow drawn",
    [UI_MENU_MOUSE_AIM_DESC] = "How fast the mouse turns the camera while you aim the bow, next to its normal speed. Lower is steadier.",
    [UI_MENU_HWRT_DIST] = "Ray-traced shadow distance",
    [UI_MENU_HWRT_DIST_DESC] = "How far a shadow ray looks for something that blocks the sun. Higher catches the shadows of tall and "
        "distant things and costs more.",
    [UI_MENU_DOCK_HIDDEN] = "Hidden",
    [UI_MENU_DOCK_MORE] = "More",
    [UI_MENU_DOCK_LESS] = "Less",
    [UI_MENU_DOCK_SET_BACK] = "Set back",
    [UI_MENU_DOCK_DEFAULT_S] = "Default: %s",
    [UI_MENU_DOCK_NEEDS_A_RESTART] = "Needs a restart",
    [UI_MENU_DOCK_HINT_PAGE] = "page",
    [UI_MENU_DOCK_HINT_MORE] = "more",
    [UI_MENU_DOCK_HOLD_S] = "hold %s",
    [UI_MENU_DOCK_SEE_THE_GAME] = "see the game",
    [UI_MENU_DOCK_BACK_TO_THE_GAME] = "Back to the game",
    [UI_MENU_DOCK_1_CHANGE_NEEDS_A_RESTART] = "1 change needs a restart",
    [UI_MENU_DOCK_D_CHANGES_NEED_A_RESTART] = "%d changes need a restart",
    [UI_MENU_TAB_SCREEN] = "Screen", [UI_MENU_TAB_COLOR] = "Color", [UI_MENU_TAB_CAMERA] = "Camera",
    [UI_MENU_GROUP_GRAPHICS] = "Graphics", [UI_MENU_GROUP_CAMERA] = "Camera", [UI_MENU_GROUP_SYSTEM] = "System", [UI_MENU_GROUP_EXTRAS] = "Extras",
    [UI_MENU_TAB_LIGHTING] = "Lighting", [UI_MENU_TAB_MATERIALS] = "Materials", [UI_MENU_TAB_AA] = "Anti-aliasing", [UI_MENU_TAB_FREECAM] = "Free camera", [UI_MENU_TAB_GENERAL] = "General",
    [UI_MENU_TAB_GAME] = "Game", [UI_MENU_TAB_MODS] = "Mods", [UI_MENU_TAB_SOUND] = "Sound",
    [UI_MENU_TAB_CONTROLS] = "Controls", [UI_MENU_TAB_KEYBINDS] = "Keybinds", [UI_MENU_TAB_AMIIBO] = "Amiibo", [UI_MENU_TAB_MENU] = "Menu", [UI_MENU_TAB_ADVANCED] = "Advanced",
    [UI_MENU_GO_COLOR] = "Color grading & HDR...", [UI_MENU_GO_COLOR_DESC] = "Opens the Color tab for scene color grading, tonemapping, LUTs and HDR settings.",
    [UI_MENU_GO_CAMERA] = "Free camera...",
    [UI_MENU_GO_CAMERA_DESC] = "Opens the Free camera tab: the free camera, camera paths, hiding the HUD and depth of "
                               "field.",
    [UI_MENU_GO_KEYBINDS] = "Keybinds", [UI_MENU_GO_KEYBINDS_DESC] = "Opens the Keybinds tab for port hotkeys (screenshots, free camera, color bypass, quick save, cursor, walk) and Switch button remapping.",
    [UI_MENU_GROUP_HOTKEYS] = "Port hotkeys", [UI_MENU_GROUP_FIXED_SHORTCUTS] = "Fixed shortcuts",
    [UI_MENU_HOTKEYS_RESET] = "Reset hotkeys to defaults", [UI_MENU_HOTKEYS_RESET_DESC] = "Restores every port hotkey (screenshots, free camera, color bypass, quick save, cursor release and walk) to its default without changing Switch button remapping.",
    [UI_MENU_CG_BYPASS] = "Bypass grade (A/B)", [UI_MENU_CG_BYPASS_DESC] = "Temporarily switches off all custom tonemapping and grading so you can compare against vanilla live. HUD is never graded.",
    [UI_MENU_CG_BYPASS_KEY] = "Bypass grade key", [UI_MENU_CG_BYPASS_KEY_DESC] = "Press this key or mouse button in play or free camera to turn Compare with the game's colors on or off without opening the menu. Delete clears it.",
    [UI_MENU_CG_BYPASS_PAD] = "Bypass grade button", [UI_MENU_CG_BYPASS_PAD_DESC] = "Gamepad button or combo that turns Compare with the game's colors on or off without opening the menu. totk.ini accepts any combo (color_bypass_pad).",
    [UI_CG_BYPASS_ON] = "Color grade: bypassed (vanilla)", [UI_CG_BYPASS_OFF] = "Color grade: active",
    [UI_FIRST_PERSON_ON] = "First-person camera: on", [UI_FIRST_PERSON_OFF] = "First-person camera: off",
    [UI_MENU_CG_RESET] = "Reset profile to game default", [UI_MENU_CG_RESET_DESC] = "Resets the active SDR or HDR color grading controls back to vanilla defaults.",
    [UI_MENU_CG_COPY_HDR] = "Copy SDR grading to HDR", [UI_MENU_CG_COPY_HDR_DESC] = "Copies compatible tone and color settings from the SDR profile into the HDR profile.",
    [UI_MENU_CG_PRESET_DEFAULT] = "Game default", [UI_MENU_CG_PRESET_NEUTRAL] = "Neutral", [UI_MENU_CG_PRESET_PUNCHY] = "Punchy", [UI_MENU_CG_PRESET_FILMIC] = "Filmic", [UI_MENU_CG_PRESET_LULU] = "Lulu Preset", [UI_MENU_CG_PRESET_DAYDREAM] = "Nostalgic Daydream", [UI_MENU_CG_PRESET_CUSTOM] = "Custom",
    [UI_MENU_CG_CURVE] = "Tonemap curve",
    [UI_MENU_CG_CURVE_DESC] = "The curve that maps the scene's brightness to the screen (SDR). Game: the game's own. "
                              "Filmic: a film-like curve with gentler shadows and highlights. AgX: highlights fade "
                              "toward white instead of turning oversaturated.",
    [UI_MENU_CG_CURVE_GAME] = "Game", [UI_MENU_CG_CURVE_FILMIC] = "Filmic", [UI_MENU_CG_CURVE_AGX] = "AgX",
    [UI_MENU_CG_GAME_GRADE] = "Use game's built-in color grade",
    [UI_MENU_CG_GAME_GRADE_DESC] = "The game's own color grade, which sets the saturation by region. Turn it off for "
                                   "a neutral base before your own grading or a LUT.",
    [UI_MENU_CG_EXPOSURE] = "Exposure (scene)", [UI_MENU_CG_EXPOSURE_DESC] = "Linear scene exposure adjustment in EV before the tonemap curve (-2.0 to +2.0 EV).",
    [UI_MENU_CG_SCENE_TEMP] = "Temperature (scene)", [UI_MENU_CG_SCENE_TEMP_DESC] = "Linear scene white-balance temperature before tonemapping (negative = cooler, positive = warmer).",
    [UI_MENU_CG_SCENE_TINT] = "Tint (scene)", [UI_MENU_CG_SCENE_TINT_DESC] = "Linear scene white-balance green/magenta tint before tonemapping.",
    [UI_MENU_CG_BLACK] = "Black point", [UI_MENU_CG_BLACK_DESC] = "Lifts or deepens shadows by setting the input black level in display space.",
    [UI_MENU_CG_WHITE] = "White point", [UI_MENU_CG_WHITE_DESC] = "Adjusts peak white level in display space.",
    [UI_MENU_CG_PIVOT] = "Contrast pivot", [UI_MENU_CG_PIVOT_DESC] = "Midtone anchor point around which contrast expands or compresses.",
    [UI_MENU_CG_SHADOWS] = "Shadows", [UI_MENU_CG_SHADOWS_DESC] = "Smoothly lifts or deepens dark tones without clipping highlights.",
    [UI_MENU_CG_HIGHLIGHTS] = "Highlights", [UI_MENU_CG_HIGHLIGHTS_DESC] = "Smoothly recovers or boosts bright tones without crushing shadows.",
    [UI_MENU_CG_SCURVE] = "S-curve", [UI_MENU_CG_SCURVE_DESC] = "Applies a smooth filmic S-curve contrast roll-off in display space.",
    [UI_MENU_CG_VIBRANCE] = "Vibrance", [UI_MENU_CG_VIBRANCE_DESC] = "Selectively boosts or reduces muted colors while protecting already saturated hues.",
    [UI_MENU_CG_CHROMA] = "Chroma", [UI_MENU_CG_CHROMA_DESC] = "Makes every color more or less intense by the same amount, keeping its hue and brightness (OkLab). Colors pushed past what the screen can show are eased back to its edge without changing hue. 100 % leaves them as they are.",
    [UI_MENU_CG_HUE] = "Hue shift", [UI_MENU_CG_HUE_DESC] = "Rotates scene hues around the neutral axis (-30 to +30 degrees).",
    [UI_MENU_CG_TEMP] = "Temperature (trim)", [UI_MENU_CG_TEMP_DESC] = "Fine warm/cool white-balance trim in display space.",
    [UI_MENU_CG_TINT] = "Tint (trim)", [UI_MENU_CG_TINT_DESC] = "Fine green/magenta tint trim in display space.",
    [UI_MENU_CG_GAIN_R] = "Red gain", [UI_MENU_CG_GAIN_G] = "Green gain", [UI_MENU_CG_GAIN_B] = "Blue gain",
    [UI_MENU_CG_GAIN_DESC] = "Per-channel RGB multiplier (0.80 to 1.20) for fine color balancing.",
    [UI_MENU_CG_MONO] = "Monochrome", [UI_MENU_CG_MONO_DESC] = "Converts the 3D scene to black and white while keeping HUD elements in color.",
    [UI_MENU_CG_LUT] = "3D LUT (.cube)",
    [UI_MENU_CG_LUT_DESC] = "A color lookup table (a 3D .cube file) from the color-luts folder next to totk.ini, "
                            "applied to the 3D scene in SDR. Tables of 2 to 65 points a side are read.",
    [UI_MENU_CG_LUT_STRENGTH] = "LUT strength", [UI_MENU_CG_LUT_STRENGTH_DESC] = "Blends between the un-LUTted graded scene (0%) and full LUT output (100%).",
    [UI_MENU_CG_LUT_INTERP] = "LUT interpolation", [UI_MENU_CG_LUT_INTERP_DESC] = "Tetrahedral interpolation is more accurate along diagonal gradients; trilinear is slightly faster.",
    [UI_MENU_CG_LUT_TETRA] = "Tetrahedral", [UI_MENU_CG_LUT_TRILIN] = "Trilinear",
    [UI_MENU_CG_LUT_RELOAD] = "Reload LUT & folder", [UI_MENU_CG_LUT_RELOAD_DESC] = "Re-scans color-luts/ and reloads the active .cube file from disk immediately.",
    [UI_MENU_CG_CLARITY] = "Clarity",
    [UI_MENU_CG_CLARITY_DESC] = "Local contrast: makes fine detail and textures stand out, before the HUD is drawn. "
                                "SDR only; 0 is off.",
    [UI_MENU_CG_CLARITY_RAD] = "Clarity radius", [UI_MENU_CG_CLARITY_RAD_DESC] = "Sampling radius in pixels for Clarity local contrast (1 to 8).",
    [UI_MENU_CG_CLARITY_TH] = "Clarity threshold", [UI_MENU_CG_CLARITY_TH_DESC] = "Protects smooth gradients and skies from noise amplification (0% to 20%).",
    [UI_MENU_CG_CLARITY_LIMIT] = "Clarity limit",
    [UI_MENU_CG_CLARITY_LIMIT_DESC] = "The most Clarity may brighten or darken a pixel (1% to 18%). Lower keeps strong "
                                      "edges, such as roofs against the sky, free of bright or dark outlines.",
    [UI_MENU_GRP_CG_AUTO] = "Automatic colour correction",
    [UI_MENU_CG_AUTO_BLACK] = "Auto black point",
    [UI_MENU_CG_AUTO_BLACK_DESC] = "Measures the darkest colour of each frame and pulls it toward black: deeper blacks "
                                   "and no colour tint in the shadows. Follows the scene as it changes. SDR only; 0 is off.",
    [UI_MENU_CG_AUTO_WHITE] = "Auto white balance",
    [UI_MENU_CG_AUTO_WHITE_DESC] = "Measures the brightest colour of each frame and makes it neutral white at the same "
                                   "brightness, which removes colour casts from the whole picture. SDR only; 0 is off.",
    [UI_MENU_CG_AUTO_MID] = "Auto midtones",
    [UI_MENU_CG_AUTO_MID_DESC] = "Removes the colour cast left in the midtones of each frame, most at middle grey. "
                                 "SDR only; 0 is off.",
    [UI_MENU_CG_AUTO_TIME] = "Adapt time",
    [UI_MENU_CG_AUTO_TIME_DESC] = "How long, in seconds, the automatic correction takes to follow a change of scene "
                                  "(0.1 to 5). Short follows quickly, long changes gently.",
    [UI_MENU_CG_AUTO_SDR_ONLY] = "The automatic colour correction applies in SDR only.",
    [UI_MENU_GRP_CG_BLOOM] = "Bloom",
    [UI_MENU_CG_BLOOM] = "Bloom",
    [UI_MENU_CG_BLOOM_DESC] = "A soft glow around the bright parts of the picture, added before the HUD is drawn; on top "
                              "of the game's own bloom. SDR only; 0 is off.",
    [UI_MENU_CG_BLOOM_TH] = "Bloom threshold",
    [UI_MENU_CG_BLOOM_TH_DESC] = "How bright a part of the picture must be to glow (0% to 100%). Lower makes more of the "
                                 "picture glow.",
    [UI_MENU_CG_BLOOM_WIDTH] = "Bloom width",
    [UI_MENU_CG_BLOOM_WIDTH_DESC] = "How far the glow spreads, in pixels of a 1080p picture (5 to 60).",
    [UI_MENU_CG_BLOOM_SDR_ONLY] = "The bloom applies in SDR only.",
    [UI_MENU_GRP_CG_FILM] = "Film look",
    [UI_MENU_CG_VIGNETTE] = "Vignette",
    [UI_MENU_CG_VIGNETTE_DESC] = "Darkens the picture toward its corners, as a camera lens does. The HUD stays as it is. "
                                 "SDR only; 0 is off.",
    [UI_MENU_CG_GRAIN] = "Film grain",
    [UI_MENU_CG_GRAIN_DESC] = "Fine moving grain over the picture, strongest in the midtones. The HUD stays clean. "
                              "SDR only; 0 is off.",
    [UI_MENU_CG_CHROMATIC] = "Chromatic aberration",
    [UI_MENU_CG_CHROMATIC_DESC] = "Colour fringes toward the corners of the picture, as through a simple lens; the "
                                  "middle stays sharp. SDR only; 0 is off.",
    [UI_MENU_CG_FILM_SDR_ONLY] = "The film look applies in SDR only.",
    [UI_MENU_GRP_CG_RANGES] = "Colour ranges",
    [UI_MENU_CG_RED_HUE] = "Red hue",
    [UI_MENU_CG_RED_SAT] = "Red saturation",
    [UI_MENU_CG_YELLOW_HUE] = "Yellow hue",
    [UI_MENU_CG_YELLOW_SAT] = "Yellow saturation",
    [UI_MENU_CG_GREEN_HUE] = "Green hue",
    [UI_MENU_CG_GREEN_SAT] = "Green saturation",
    [UI_MENU_CG_CYAN_HUE] = "Cyan hue",
    [UI_MENU_CG_CYAN_SAT] = "Cyan saturation",
    [UI_MENU_CG_BLUE_HUE] = "Blue hue",
    [UI_MENU_CG_BLUE_SAT] = "Blue saturation",
    [UI_MENU_CG_MAGENTA_HUE] = "Magenta hue",
    [UI_MENU_CG_MAGENTA_SAT] = "Magenta saturation",
    [UI_MENU_CG_RANGE_HUE_DESC] =
        "Turns this one colour toward its neighbours and leaves the others: greens at -45 become autumn yellow, "
        "at +45 they turn teal. Brightness stays the same. Most of Hyrule's grass lies between Yellow and Green, "
        "so move both. SDR only; 0 is off.",
    [UI_MENU_CG_RANGE_SAT_DESC] =
        "How strong this one colour is: 0% takes it out, 100% leaves it, 200% doubles it. Turn the others down "
        "to keep a single colour in a grey picture. SDR only.",
    [UI_MENU_CG_RANGES_SDR_ONLY] = "The colour ranges apply in SDR only.",
    [UI_MENU_GRP_CG_SPLIT] = "Split toning and fade",
    [UI_MENU_CG_SPLIT_SH] = "Shadow tint",
    [UI_MENU_CG_SPLIT_SH_DESC] =
        "How strongly the dark parts take the shadow colour below. Pure black stays black. With Monochrome on it "
        "tones the black-and-white picture. SDR only; 0 is off.",
    [UI_MENU_CG_SPLIT_SH_HUE] = "Shadow colour",
    [UI_MENU_CG_SPLIT_HI] = "Highlight tint",
    [UI_MENU_CG_SPLIT_HI_DESC] =
        "How strongly the bright parts take the highlight colour below. SDR only; 0 is off.",
    [UI_MENU_CG_SPLIT_HI_HUE] = "Highlight colour",
    [UI_MENU_CG_SPLIT_HUE_DESC] =
        "The colour of the tint as an angle on the colour wheel: 0 red, 40 warm orange, 60 yellow, 120 green, "
        "180 teal, 220 blue, 300 magenta.",
    [UI_MENU_CG_SPLIT_BAL] = "Tint balance",
    [UI_MENU_CG_SPLIT_BAL_DESC] =
        "Which tint the midtones get: below 0 more of the shadow colour, above 0 more of the highlight colour.",
    [UI_MENU_CG_FADE] = "Fade",
    [UI_MENU_CG_FADE_DESC] =
        "Lifts black to a soft grey and lowers the contrast, like an old print. SDR only; 0 is off.",
    [UI_MENU_CG_SPLIT_SDR_ONLY] = "Split toning and fade apply in SDR only.",
    [UI_LOOK_NOW] = "Look: %s",
    [UI_LOOK_NO_FILES] = "No .cube files in the color-luts folder",
    [UI_MENU_CAM_GUIDES] = "Framing guides",
    [UI_MENU_CAM_GUIDES_DESC] =
        "Thin lines over the picture while the free camera flies, to help place things. They are left out of "
        "photos. X steps through them in flight (Photo buttons below).",
    [UI_MENU_CAM_GUIDES_THIRDS] = "Rule of thirds",
    [UI_MENU_CAM_GUIDES_GOLDEN] = "Golden ratio",
    [UI_MENU_CAM_GUIDES_CROSS] = "Centre cross",
    [UI_MENU_CAM_DOLLY] = "Dolly zoom",
    [UI_MENU_CAM_DOLLY_DESC] =
        "Zooming in flight also moves the camera, so Link keeps his size while the world behind him stretches or "
        "shrinks. Point the camera at him first.",
    [UI_MENU_CAM_SWAY] = "Hand-held sway",
    [UI_MENU_CAM_SWAY_DESC] =
        "Lets the free camera drift a little, as if somebody held it. Works on camera paths too. 0 is off.",
    [UI_MENU_GRP_PHOTOS] = "Photos",
    [UI_MENU_PHOTO_BUTTONS] = "Photo buttons",
    [UI_MENU_PHOTO_BUTTONS_DESC] =
        "While the free camera flies: A takes a photo, Y puts on the next colour look (the files in the "
        "color-luts folder, then none) and X steps through the framing guides. Off leaves the three buttons "
        "without a function there.",
    [UI_MENU_SHOT_SIZE] = "Photo size",
    [UI_MENU_SHOT_SIZE_DESC] =
        "Window saves what the screen shows. Game resolution saves the picture before it is fitted to the "
        "window: with a game resolution above your screen (Graphics, Screen) the photo is larger than the screen. The "
        "port's overlays are never on it.",
    [UI_MENU_SHOT_SIZE_WINDOW] = "Window",
    [UI_MENU_SHOT_SIZE_GAME] = "Game resolution",
    [UI_MENU_SHOT_CROP] = "Photo shape",
    [UI_MENU_SHOT_CROP_DESC] =
        "Cuts photos to this shape from the middle of the picture, for a phone background or a post. While the "
        "free camera flies, the part that is cut off is darkened.",
    [UI_MENU_SHOT_CROP_SQUARE] = "Square 1:1",
    [UI_MENU_SHOT_CROP_4X5] = "Portrait 4:5",
    [UI_MENU_SHOT_CROP_9X16] = "Phone 9:16",
    [UI_MENU_SHOT_CROP_4X3] = "Classic 4:3",
    [UI_MENU_SHOT_CROP_21X9] = "Cinema 21:9",
    [UI_MENU_SHOT_CLIPS] = "Gameplay clips",
    [UI_MENU_SHOT_CLIPS_DESC] = "Keeps recent gameplay video and audio in memory. Tap the screenshot button for a photo or hold it to save an AVI in clips/.",
    [UI_CLIP_SAVED] = "Clip saved in clips/",
    [UI_CLIP_EMPTY] = "No video yet. Try again in a moment.",
    [UI_CLIP_FAILED] = "Could not save the clip",
    [UI_CLIP_BUSY] = "A clip is already being saved",
    [UI_MENU_CLIP_RES] = "Clip resolution",
    [UI_MENU_CLIP_RES_DESC] = "Maximum size of saved clips (aspect ratio kept, never upscaled past the window). Higher sizes use more CPU and memory.",
    [UI_MENU_CLIP_RES_480] = "480p",
    [UI_MENU_CLIP_RES_720] = "720p",
    [UI_MENU_CLIP_RES_1080] = "1080p",
    [UI_MENU_CLIP_FPS] = "Clip frame rate",
    [UI_MENU_CLIP_FPS_DESC] = "Frames per second recorded into clips. Higher rates are smoother but use more CPU and memory.",
    [UI_MENU_CLIP_FPS_15] = "15 fps",
    [UI_MENU_CLIP_FPS_30] = "30 fps",
    [UI_MENU_CLIP_FPS_60] = "60 fps",
    [UI_MENU_CLIP_TIME] = "Clip length",
    [UI_MENU_CLIP_TIME_DESC] = "How many seconds of recent gameplay to keep in memory for each clip (5 to 60 seconds).",
    [UI_MENU_CLIP_QUALITY] = "Clip quality",
    [UI_MENU_CLIP_QUALITY_DESC] = "JPEG image quality of saved clips. Higher quality looks sharper and makes larger files.",
    [UI_MENU_CLIP_QUAL_LOW] = "Low",
    [UI_MENU_CLIP_QUAL_MED] = "Medium",
    [UI_MENU_CLIP_QUAL_HIGH] = "High",
    [UI_MENU_CLIP_AUDIO] = "Clip audio",
    [UI_MENU_CLIP_AUDIO_DESC] = "Include mono game audio in saved clips. Turn off to save video-only clips.",
    [UI_MENU_CLIP_HOLD] = "Clip hold time",
    [UI_MENU_CLIP_HOLD_DESC] = "How long to hold the screenshot button before saving a clip instead of taking a photo.",
    [UI_MENU_CLIP_OPEN] = "Open the clips folder",
    [UI_MENU_CLIP_OPEN_DESC] = "Opens the clips folder beside totk.exe in your file manager.",
    [UI_MENU_SHOT_TIMER] = "Self-timer",
    [UI_MENU_SHOT_TIMER_DESC] =
        "Seconds between pressing the photo button and the photo, with a countdown at the top. Time to lock the "
        "camera and put Link in place.",
    [UI_MENU_SHOT_CLEAN] = "Clean photos",
    [UI_MENU_SHOT_CLEAN_DESC] =
        "Leaves the port's own overlays (the FPS counter, messages, the mods list) out of photos. Inventory+ screens "
        "stay in. The game's HUD is the row below.",
    [UI_MENU_SHOT_HIDE_HUD] = "Hide HUD for the photo",
    [UI_MENU_SHOT_HIDE_HUD_DESC] =
        "Hides hearts, the map and other HUD for the moment a photo is taken, so a screenshot in normal play is "
        "clean too.",
    [UI_MENU_PAD_PHOTO_FULL] = "Full-size Purah Pad photos",
    [UI_MENU_PAD_PHOTO_FULL_DESC] =
        "Also saves each photo you keep in the Purah Pad's album as a picture at the game's resolution, in the "
        "screenshots folder. The album keeps its own small photo. At 4K a picture takes about 33 MB.",
    [UI_MENU_SHOT_OPEN] = "Open the photo folder",
    [UI_MENU_SHOT_OPEN_DESC] =
        "Shows the screenshots folder next to totk.exe, where photos are saved as PNG files.",
    [UI_SCREENSHOT_COUNTDOWN] = "Photo in %.0f",
    [UI_MENU_CAM_ORBIT_SPD] = "Turntable speed",
    [UI_MENU_CAM_ORBIT_SPD_DESC] =
        "In Orbit mode the camera circles Link by itself at this speed, in degrees a second; below 0 the other "
        "way. It keeps turning in Lock View. 0 is off.",
    [UI_MENU_CAM_FOLLOW] = "Travel with Link",
    [UI_MENU_CAM_FOLLOW_DESC] =
        "The free camera moves along with Link and keeps its distance and angle. Use Lock View to ride or run "
        "with the camera beside you.",
    [UI_MENU_CAM_LOOK_AT] = "Keep aiming at Link",
    [UI_MENU_CAM_LOOK_AT_DESC] =
        "The free camera turns by itself so Link stays in the middle of the picture, wherever you fly or he goes.",
    [UI_MENU_CAM_PLAYER_LOOK] = "Look at the camera",
    [UI_MENU_CAM_PLAYER_LOOK_DESC] =
        "The player looks at the free camera: with the eyes, or by turning the head as well, and looks ahead again "
        "when the camera goes behind. The eyes move on characters with movable eyes, such as ZGW's Zelda; Link's own "
        "eyes are painted on and stay as they are.",
    [UI_MENU_CAM_PLAYER_LOOK_EYES] = "Eyes",
    [UI_MENU_CAM_PLAYER_LOOK_HEAD] = "Head and eyes",
    [UI_MENU_CAM_LEVEL] = "Level flight",
    [UI_MENU_CAM_LEVEL_DESC] =
        "Forward and back keep the camera's height even when it looks up or down. The triggers still raise and "
        "lower it.",
    [UI_MENU_GRP_FC_VIEWS] = "Saved views",
    [UI_MENU_CAM_VIEW] = "View",
    [UI_MENU_CAM_VIEW_DESC] =
        "Five places to keep a camera position, angle and zoom, also after you quit. The two rows below use the "
        "one chosen here.",
    [UI_MENU_CAM_VIEW_SET] = "View %d",
    [UI_MENU_CAM_VIEW_EMPTY] = "View %d (empty)",
    [UI_MENU_CAM_VIEW_GO] = "Go to this view",
    [UI_MENU_CAM_VIEW_GO_DESC] =
        "Puts the free camera at the chosen view and turns it on if it is off. A view far from Link shows "
        "distant scenery only, because the game loads the world around him.",
    [UI_MENU_CAM_VIEW_SAVED] = "Saved",
    [UI_MENU_CAM_VIEW_SAVE] = "Save this view",
    [UI_MENU_CAM_VIEW_SAVE_DESC] =
        "Keeps where the free camera is now in the chosen place and replaces what was there. The free camera "
        "must be on.",
    [UI_MENU_DOF_LINK] = "Link",
    [UI_MENU_CG_DEPTH] = "SDR output depth",
    [UI_MENU_CG_DEPTH_DESC] = "The color depth the picture is sent to the screen in (SDR). 10-bit removes banding in "
                              "skies and fog where the display takes it; Automatic uses 10-bit when it can, else "
                              "8-bit.",
    [UI_MENU_CG_DEPTH_AUTO] = "Automatic (10-bit if available)", [UI_MENU_CG_DEPTH_8] = "8-bit", [UI_MENU_CG_DEPTH_10] = "10-bit",
    [UI_MENU_CG_DITHER] = "Output dither",
    [UI_MENU_CG_DITHER_DESC] = "Adds faint noise that hides the last banding in smooth gradients. Ordered is a fixed "
                               "pattern; Triangular is random noise.",
    [UI_MENU_CG_DITHER_OFF] = "Off", [UI_MENU_CG_DITHER_ORD] = "Ordered (Bayer)", [UI_MENU_CG_DITHER_TRI] = "Triangular",
    [UI_MENU_CG_SAVE_PRESET] = "Save user preset",
    [UI_MENU_CG_SAVE_PRESET_DESC] = "Saves the SDR and HDR grading settings as a new file in the color-presets folder "
                                    "next to totk.ini, under the name shown. Color profile lists it from then on.",
    [UI_MENU_CAM_MODE] = "Fly / lock the view",
    [UI_MENU_CAM_MODE_DESC] = "Starts the free camera. After that it switches between Free fly, where you steer the camera, and "
                              "Lock view, where the camera stays and you play on. The view is kept each time.",
    [UI_MENU_CAM_RESET_POSE] = "Reset camera pose", [UI_MENU_CAM_RESET_POSE_DESC] = "Snaps Free Camera back to the current game camera and resets Roll and FOV overrides.",
    [UI_MENU_CAM_ROLL] = "Roll / Dutch angle",
    [UI_MENU_CAM_ROLL_DESC] = "Tilts the horizon, from -180 to +180 degrees. While flying, D-pad left and right (and "
                              "the keys bound to them, 1 and 3) roll the camera too.",
    [UI_MENU_CAM_RESET_ROLL] = "Reset roll to 0 deg", [UI_MENU_CAM_RESET_ROLL_DESC] = "Levels the Free Camera horizon back to 0 degrees.",
    [UI_MENU_CAM_FOV] = "Live FOV override",
    [UI_MENU_CAM_FOV_DESC] = "The free camera's vertical field of view, 15 to 120 degrees; 0 keeps the game's. While "
                             "flying, D-pad up and down (keys 2 and 4) and the mouse wheel zoom too.",
    [UI_MENU_CAM_HIDE_HUD] = "Hide game HUD",
    [UI_MENU_CAM_HIDE_HUD_DESC] = "Hides hearts, the map, icons and text for clean shots; this menu stays visible. In "
                                  "Free Camera: while the free camera is on. Always: all the time. Off: Hide HUD with "
                                  "free camera below decides.",
    [UI_MENU_CAM_SCOPE_OFF] = "Off", [UI_MENU_CAM_SCOPE_FC] = "In Free Camera", [UI_MENU_CAM_SCOPE_ALWAYS] = "Always",
    [UI_MENU_CAM_ORBIT] = "Orbit mode", [UI_MENU_CAM_ORBIT_DESC] = "Orbits around Link (or camera anchor). Right stick/mouse orbits; Left stick Y zooms distance; Left stick X and triggers pan.",
    [UI_MENU_CAM_SMOOTH] = "Smoothing / inertia", [UI_MENU_CAM_SMOOTH_DESC] = "Exponential camera damping (0% instant, up to 95% silky cinematic inertia).",
    [UI_MENU_CAM_MOVE_SPD] = "Move speed scale", [UI_MENU_CAM_MOVE_SPD_DESC] = "Multiplier on Free Camera flight speed (L / R shoulders still halve / double base speed live).",
    [UI_MENU_CAM_TURN_SPD] = "Turn speed scale", [UI_MENU_CAM_TURN_SPD_DESC] = "Multiplier on stick and mouse camera rotation speed.",
    [UI_MENU_CAM_INVERT_Y] = "Invert pitch", [UI_MENU_CAM_INVERT_Y_DESC] = "Inverts vertical look in Free Camera.",
    [UI_MENU_CAM_TIME_SCALE] = "Slow-motion speed",
    [UI_MENU_CAM_TIME_SCALE_DESC] = "Slows the game world down to 15 % or speeds it up to 200 %. While it is slowed, "
                                    "the frame rate is capped so each physics step stays at least 1/240 s.",
    [UI_MENU_CAM_TIME_SCOPE] = "Slow-motion scope", [UI_MENU_CAM_TIME_SCOPE_DESC] = "Applies Slow-motion only while Free Camera is active, or Always during normal play.",
    [UI_MENU_CAM_PATH_ADD] = "Add spline keyframe", [UI_MENU_CAM_PATH_ADD_DESC] = "Records the current Free Camera position, yaw, pitch, roll, and FOV as a Catmull-Rom spline keyframe (max 64).",
    [UI_MENU_CAM_PATH_DEL] = "Remove last keyframe", [UI_MENU_CAM_PATH_DEL_DESC] = "Deletes the most recently added keyframe from the current spline path.",
    [UI_MENU_CAM_PATH_CLR] = "Clear spline path", [UI_MENU_CAM_PATH_CLR_DESC] = "Removes all keyframes from the current camera path.",
    [UI_MENU_CAM_PATH_PLAY] = "Play / Stop spline path", [UI_MENU_CAM_PATH_PLAY_DESC] = "Starts or stops smooth Catmull-Rom playback through the recorded keyframes (needs at least 2 keyframes).",
    [UI_MENU_CAM_PATH_DUR] = "Spline duration", [UI_MENU_CAM_PATH_DUR_DESC] = "Total playback duration of the camera path in seconds.",
    [UI_MENU_CAM_PATH_LOOP] = "Loop spline path", [UI_MENU_CAM_PATH_LOOP_DESC] = "Restarts spline playback from the beginning when it reaches the final keyframe.",
    [UI_MENU_CAM_PATH_EASE] = "Ease in / out", [UI_MENU_CAM_PATH_EASE_DESC] = "Applies smooth cubic acceleration at the start and deceleration at the end of the camera path.",
    [UI_MENU_CAM_PATH_SAVE] = "Save path to file",
    [UI_MENU_CAM_PATH_SAVE_DESC] = "Saves the keyframes as a new file in the freecam-paths folder next to totk.ini, "
                                   "under the name shown. Saved path below loads it back.",
    [UI_MENU_DOF_ENABLE] = "Photo-Mode Depth of Field",
    [UI_MENU_DOF_ENABLE_DESC] = "Blurs what is in front of and behind the focus point, like a camera lens; bright "
                                "spots become round bokeh. In Free Camera: while the free camera is on. Always: all "
                                "the time.",
    [UI_MENU_DOF_STYLE] = "Blur style",
    [UI_MENU_DOF_STYLE_DESC] = "Shape and falloff of the out-of-focus bokeh blur. Changes while the game runs.",
    [UI_MENU_DOF_STYLE_DISC] = "Circular Bokeh",
    [UI_MENU_DOF_STYLE_GAUSSIAN] = "Soft Gaussian",
    [UI_MENU_DOF_STYLE_HEX] = "Hexagonal (6-blade)",
    [UI_MENU_DOF_STYLE_ANAMORPHIC] = "Anamorphic Oval",
    [UI_MENU_DOF_STYLE_RING] = "Soap-Bubble / Swirl",
    [UI_MENU_DOF_MODE] = "Focus mode", [UI_MENU_DOF_MODE_DESC] = "Center Auto-Focus tracks whatever is in the center of the frame; Manual uses the fixed Focus Distance slider; Link keeps the focus on him while the free camera is on.",
    [UI_MENU_DOF_AUTO] = "Center Auto-Focus", [UI_MENU_DOF_MANUAL] = "Manual Distance",
    [UI_MENU_DOF_DIST] = "Focus distance", [UI_MENU_DOF_DIST_DESC] = "Distance to the sharp focal plane in meters (used in Manual focus mode). Type a value and press Enter to set it exactly.",
    [UI_MENU_DOF_MEASURE] = "Measure focus distance",
    [UI_MENU_DOF_MEASURE_DESC] = "Measures the distance from the camera to whatever is in the center of the frame, sets Focus distance to it and switches Focus mode to Manual, so the focus stays locked there while you move the camera. Depth of Field must be showing (with the free camera on, or set to Always). The Lock focus key (F5 by default, Controls, Keybinds) does the same without opening the menu.",
    [UI_MENU_DOF_MEASURE_KEY] = "Lock focus key",
    [UI_MENU_DOF_MEASURE_KEY_DESC] = "A key or mouse button that measures the distance to the center of the frame and "
        "locks the Depth of Field focus there (Manual focus), as Measure focus distance on the Photos page does. "
        "F5 by default; while it is set it presses no other button.",
    [UI_MENU_DOF_MEASURE_PAD] = "Lock focus button",
    [UI_MENU_DOF_MEASURE_PAD_DESC] = "Gamepad button or combo that locks the Depth of Field focus on the center of "
        "the frame, as the key above does; buttons by position joined with +. none by default. Changes while the "
        "game runs.",
    [UI_MENU_DOF_MEASURE_DONE] = "Set to %.1f m", [UI_MENU_DOF_MEASURE_OFF] = "Turn Depth of Field on first",
    [UI_MENU_DOF_RESET_DIST] = "Reset focus distance",
    [UI_MENU_DOF_RESET_DIST_DESC] = "Sets Focus distance back to its default. The focus mode stays as it is.",
    [UI_MENU_DOF_APERTURE] = "Aperture (f-stop)", [UI_MENU_DOF_APERTURE_DESC] = "Simulated lens aperture (f/1.4 very shallow bokeh, f/16 deep focus).",
    [UI_MENU_DOF_BLUR] = "Max blur radius", [UI_MENU_DOF_BLUR_DESC] = "Maximum bokeh disc radius in pixels (scaled automatically to render resolution).",
    [UI_MENU_DOF_NEAR] = "Near-field blur", [UI_MENU_DOF_NEAR_DESC] = "Controls blur strength for foreground objects closer than the focal plane.",
    [UI_MENU_DOF_BOKEH] = "Bokeh highlight gain", [UI_MENU_DOF_BOKEH_DESC] = "Emphasizes bright HDR highlights into glowing circular lens bokeh discs.",
    [UI_MENU_GTAO_Q] = "Ambient occlusion (XeGTAO)",
    [UI_MENU_GTAO_Q_DESC] = "Darkens creases, corners and the ground where things meet it (ambient occlusion, "
                            "XeGTAO), worked out at full resolution. Higher quality takes more samples: smoother "
                            "shading for more GPU time. Applies at once.",
    [UI_MENU_GTAO_OFF] = "Off", [UI_MENU_GTAO_LOW] = "Low", [UI_MENU_GTAO_MED] = "Medium", [UI_MENU_GTAO_HIGH] = "High", [UI_MENU_GTAO_ULTRA] = "Ultra",
    [UI_MENU_GTAO_STR] = "GTAO strength",
    [UI_MENU_GTAO_STR_DESC] = "How dark the ambient occlusion makes creases and contact areas; 100 % is the tuned "
                              "default.",
    [UI_MENU_GTAO_RAD] = "GTAO world radius",
    [UI_MENU_GTAO_RAD_DESC] = "How far around each point, in meters, the ambient occlusion looks for surfaces that "
                              "block light: 0.2 to 4.0 m. Larger darkens wider areas.",
    [UI_MENU_GAME_AO] = "Game's own ambient occlusion",
    [UI_MENU_GAME_AO_DESC] = "How much of the game's own ambient occlusion stays. Worked out at quarter size, it can "
                             "leave dark edges and flicker on far buildings at high resolutions. 0 % turns it off; XeGTAO "
                             "or ray-traced ambient occlusion can take its place. Applies at once.",
    [UI_MENU_SMAA] = "Anti-aliasing (SMAA)",
    [UI_MENU_SMAA_DESC] = "Smooths jagged edges of the 3D scene with SMAA before the HUD is drawn, so text and icons "
                          "stay sharp. High and Ultra also find diagonal edges. Applies at once.",
    [UI_MENU_MSAA] = "Hardware MSAA",
    [UI_MENU_MSAA_DESC] = "Hardware multisample anti-aliasing (2x, 4x, 8x): draws the 3D scene with several samples a "
                          "pixel, for clean geometry edges. The most expensive option on this page. "
                          "Works at native resolution or with supersampling, not while DLSS or FSR upscales. "
                          "Applies at once.",
    [UI_MENU_MSAA_BLOCKED] = "Off while DLSS or FSR upscales the 3D scene: they need it drawn with one sample a pixel.",
    [UI_MENU_MSAA_2X] = "2x", [UI_MENU_MSAA_4X] = "4x", [UI_MENU_MSAA_8X] = "8x",
    [UI_MENU_MSAA_SHADING] = "MSAA shading mode",
    [UI_MENU_MSAA_SHADING_DESC] = "Standard shades each pixel once and smooths only geometry edges. Supersample "
                                  "shades every sample, which also calms foliage, hair and shimmering highlights, at "
                                  "a much higher cost.",
    [UI_MENU_MSAA_STD] = "Standard", [UI_MENU_MSAA_SS] = "Supersample (SSAA)",
    [UI_MENU_DOWNSCALER] = "Downscale filter (SSAA)",
    [UI_MENU_DOWNSCALER_DESC] = "The filter that shrinks the picture when the 3D scene is drawn larger than the "
                                "window (a Render scale above 100 %). Lanczos is the sharpest, Bilinear the "
                                "softest. Applies at once.",
    [UI_MENU_DOWN_BILINEAR] = "Bilinear", [UI_MENU_DOWN_CATMULL] = "Catmull-Rom", [UI_MENU_DOWN_LANCZOS] = "Lanczos-3",
    [UI_MENU_SSR_Q] = "Screen-space reflections (SSR)",
    [UI_MENU_SSR_Q_DESC] = "Reflections in water, glossy floors and wet stone of what is on screen (screen-space "
                           "reflections), drawn before the HUD. Only what the camera sees can be reflected. Higher "
                           "quality is smoother and takes more GPU time. Applies at once.",
    [UI_MENU_SSR_STR] = "SSR strength",
    [UI_MENU_SSR_STR_DESC] = "How strong the screen-space reflections are on water, glossy floors, wet stone and "
                             "metal.",
    [UI_MENU_SSGI_Q] = "Screen-space GI (SSGI)",
    [UI_MENU_SSGI_Q_DESC] = "Light bouncing off nearby surfaces into shaded areas, worked out from what is on screen "
                            "(screen-space global illumination). Higher quality is smoother and takes more GPU time. "
                            "Applies at once.",
    [UI_MENU_SSGI_BOUNCE] = "SSGI bounce intensity",
    [UI_MENU_SSGI_BOUNCE_DESC] = "How much bounced, colored light brightens shaded rock, walls and characters.",
    [UI_MENU_GRP_VFOG] = "Volumetric fog",
    [UI_MENU_GRP_SKYCOLOR] = "Sky color",
    [UI_MENU_GRP_ENVCOLOR] = "Environment color",
    [UI_MENU_VFOG] = "Volumetric fog",
    [UI_MENU_VFOG_DESC] = "Fog that lies over the ground and that light shines into: the sun stands in it in shafts "
                          "and lamps, fires and placed lights glow. The Fog setting is the game's own haze, which stays. 0 turns it "
                          "off.",
    [UI_MENU_VFOG_HEIGHT] = "Fog height",
    [UI_MENU_VFOG_HEIGHT_DESC] = "How far up the fog reaches above the ground the character stands on, in meters. "
                                 "Low values keep it at knee height; high values fill the valley.",
    [UI_MENU_VFOG_START] = "Clear distance",
    [UI_MENU_VFOG_START_DESC] = "How far from the camera the fog begins, in meters. 0 starts it right in front of "
                                "you.",
    [UI_MENU_VFOG_SUN] = "Sunlight in the fog",
    [UI_MENU_VFOG_SUN_DESC] = "How strongly the sun and moon light the fog. Higher makes the shafts stand out; 0 "
                              "leaves only the light of the sky.",
    [UI_MENU_VFOG_LAMPS] = "Lamps in the fog",
    [UI_MENU_VFOG_LAMPS_DESC] = "How strongly the game's own torches, lanterns and fires glow in the fog. The nearest "
                                "ones do; 0 turns their glow off.",
    [UI_MENU_VFOG_TINT] = "Fog tint",
    [UI_MENU_VFOG_TINT_DESC] = "How strongly the fog takes the color below. 0 keeps the color of the light around "
                               "it.",
    [UI_MENU_VFOG_HUE] = "Fog tint: hue",
    [UI_MENU_VFOG_HUE_DESC] = "The color of the tint as a place on the color wheel: 0 red, 60 yellow, 120 green, "
                              "180 cyan, 240 blue, 300 magenta.",
    [UI_MENU_CLOUD_SHADOWS] = "Cloud shadows",
    [UI_MENU_CLOUD_SHADOWS_DESC] = "Shadows of drifting clouds on the land. The game shows them only in clear weather; 0 leaves that as "
                                   "it is. Up to 100 they also show under a cloudy sky; above 100 they are darker and wider "
                                   "in every weather.",
    [UI_MENU_SKY_BRIGHT] = "Sky brightness",
    [UI_MENU_SKY_BRIGHT_DESC] = "How bright the sky and the haze over far land are. The shade on the land follows "
                                "it a little, because the sky lights it. 100 is the game's own.",
    [UI_MENU_SKY_SAT] = "Sky saturation",
    [UI_MENU_SKY_SAT_DESC] = "How strong the colors of the sky and the haze are: 0 makes them gray, 100 is the "
                             "game's own.",
    [UI_MENU_GRP_LAMPS] = "Game lamps",
    [UI_MENU_LAMP_STRENGTH] = "Lamp strength",
    [UI_MENU_LAMP_STRENGTH_DESC] = "How brightly lamps, torches and fires light their surroundings. The flames themselves do not change. 100 is the game's own.",
    [UI_MENU_LAMP_TINT] = "Lamp tint",
    [UI_MENU_LAMP_TINT_DESC] = "At 0% each light keeps its own color. At 100% all use the hue below.",
    [UI_MENU_LAMP_HUE] = "Lamp tint: hue",
    [UI_MENU_SKY_TINT] = "Sky tint",
    [UI_MENU_SKY_TINT_DESC] = "How strongly the sky and the haze take the color below. 0 keeps the game's colors; "
                              "100 makes the whole sky that color.",
    [UI_MENU_SKY_HUE] = "Sky tint: hue",
    [UI_MENU_SKY_HUE_DESC] = "The color of the tint as a place on the color wheel: 0 red, 60 yellow, 120 green, 180 "
                             "cyan, 240 blue, 300 magenta.",
    [UI_MENU_ENV_BRIGHT] = "Environment brightness",
    [UI_MENU_ENV_BRIGHT_DESC] = "How bright sunlight, moonlight and the light in the shade are on the land and "
                                "everything on it. Lamps, fires and glowing things stay as they are. 100 is the "
                                "game's own.",
    [UI_MENU_ENV_SAT] = "Environment saturation",
    [UI_MENU_ENV_SAT_DESC] = "How strong the color of that light is: 0 makes it white, 100 is the game's own, more "
                             "deepens sunsets and blue shade.",
    [UI_MENU_ENV_TINT] = "Environment tint",
    [UI_MENU_ENV_TINT_DESC] = "How strongly that light takes the color below. 0 keeps the game's colors; 100 lights "
                              "the whole land in that color.",
    [UI_MENU_ENV_HUE] = "Environment tint: hue",
    [UI_MENU_ENV_HUE_DESC] = "The color of the tint as a place on the color wheel: 0 red, 60 yellow, 120 green, 180 "
                             "cyan, 240 blue, 300 magenta.",
    [UI_MENU_HWRT] = "Hardware ray tracing (experimental)",
    [UI_MENU_HWRT_DESC] = "Experimental, off by default. Uses the GPU's ray tracing for ambient occlusion, sun shadows or both; "
                          "unlike the screen-space effects these also see objects off screen, and the shadows get "
                          "soft edges. Needs a GPU with Vulkan ray queries.",
    [UI_MENU_HWRT_OFF] = "Off", [UI_MENU_HWRT_RTAO] = "RTAO", [UI_MENU_HWRT_SHADOWS] = "RT Shadows", [UI_MENU_HWRT_BOTH] = "RTAO + Shadows",
    [UI_MENU_HWRT_STR] = "Hardware RT strength",
    [UI_MENU_HWRT_STR_DESC] = "How strong the ray-traced shadows and ambient occlusion are. Applies at once.",
    [UI_MENU_HWRT_SOFT] = "RT shadow softness",
    [UI_MENU_HWRT_SOFT_DESC] = "How soft the edges of ray-traced sun shadows are: 0 % sharp, 100 % soft. Applies at "
                               "once.",
    [UI_MENU_RT_CACHE] = "RT world static cache",
    [UI_MENU_RT_CACHE_DESC] = "Keeps the still terrain and buildings around the camera (in 64 m cells) ready for ray "
                              "tracing, so cliffs and walls behind the camera still cast ray-traced shadows.",
    [UI_MENU_RT_PRESET_DESC] = "Light worked out with the GPU's ray tracing, which also "
                               "sees what is off screen. Low: sun shadows with contact detail, and real shadows for "
                               "placed lights. Medium adds ray-traced ambient occlusion and dims places the sky does "
                               "not reach. High adds light that bounces off sunlit surfaces. Turning it on needs a "
                               "restart; after that the levels switch at once. The rows below fine-tune it; a "
                               "combination that is none of the levels shows as Custom.",
    [UI_MENU_RT_PARTS] = "Shadows and occlusion",
    [UI_MENU_RT_SKY] = "Sky light shadowing",
    [UI_MENU_RT_SKY_DESC] = "How much of its ambient light a place loses when the sky cannot reach it: a cave seen from "
                            "outside, the ground under an overhang. 0 % leaves the ambient light as the game has it. "
                            "Applies at once.",
    [UI_MENU_RT_GI] = "Bounce light",
    [UI_MENU_RT_GI_DESC] = "Light that sunlit ground and walls pass on to what is near them, gathered by light probes "
                           "around the camera. 100 % is the physical amount, which is subtle outdoors; higher values "
                           "exaggerate it. 0 % turns it off. Applies at once.",
    [UI_MENU_RT_AMBIENT] = "Ray-traced ambient light",
    [UI_MENU_RT_AMBIENT_DESC] = "Replaces most of the game's soft light with ray-traced light: each place gets the sky "
                                "it can see and the light around it, and lamps and fires light up their surroundings. "
                                "Characters get it too. Houses and the far distance keep the game's own. Off by default, "
                                "because 8 GB cards can already run short of memory with ray tracing on. Applies at once.",
    [UI_MENU_RT_CHARS] = "Detailed character shadows",
    [UI_MENU_RT_CHARS_DESC] = "Traces the shadows on characters up close and at full resolution: under the chin, between "
                              "arm and body, where clothes meet skin. Replaces the game's coarse shadow on them. "
                              "Applies at once.",
    [UI_MENU_RT_EDGES] = "Smooth shadow edges",
    [UI_MENU_RT_EDGES_DESC] = "The edges of sun and moon shadows come from the rays instead of the game's shadow map, so they "
                              "no longer look like a staircase. Shadows of things the rays do not reach get a softer edge. "
                              "Off by default. Applies at once.",
    [UI_MENU_RT_LIGHTS] = "Placed light shadows",
    [UI_MENU_RT_LIGHTS_DESC] = "Placed lights cast ray-traced shadows that reach all the way to the light, instead of "
                               "the short contact shadows worked out from the picture. Applies at once.",
    [UI_MENU_RT_GAME_LIGHTS] = "Lamp and fire shadows",
    [UI_MENU_RT_GAME_LIGHTS_DESC] = "The game's own lamps, torches and fires cast ray-traced shadows, up to twelve of "
                                    "them near you, and their light no longer shines through floors and walls. Off by "
                                    "default. Applies at once.",
    [UI_MENU_CONTINUE] = "Continue", [UI_MENU_QUIT] = "Quit game",
    [UI_MENU_ON] = "On", [UI_MENU_OFF] = "Off", [UI_MENU_AUTO] = "Automatic", [UI_MENU_DEFAULT_MARK] = "default",
    [UI_MENU_AFTER_RESTART] = "after restart", [UI_MENU_SET_BY_ENV] = "set by environment variable",
    [UI_MENU_SAVE_FAILED] = "could not save settings",
    [UI_MENU_VERSION] = "TOTK: Unbound %s, game %s",

    [UI_MENU_FULLSCREEN] = "Fullscreen",
    [UI_MENU_WINDOW_MODE] = "Window mode",
    [UI_MENU_WINDOW_MODE_DESC] = "Windowed uses the window size below. Borderless fullscreen fills the screen and "
                                 "switches to other windows quickly. Exclusive fullscreen takes over the screen, which "
                                 "can help if borderless stutters or lags; it stays borderless where that is not "
                                 "available. F11 switches between the window and fullscreen.",
    [UI_MENU_WM_WINDOWED] = "Windowed",
    [UI_MENU_WM_BORDERLESS] = "Borderless fullscreen",
    [UI_MENU_WM_EXCLUSIVE] = "Exclusive fullscreen",
    [UI_MENU_WINDOW_SIZE] = "Window size", [UI_MENU_WINDOW_SIZE_DESC] = "Size of the game window when not fullscreen.",
    [UI_MENU_WINDOW_SIZE_CUSTOM] = "Custom",
    [UI_MENU_BORDERLESS_MONITORS] = "Monitors to fill",
    [UI_MENU_BORDERLESS_MONITORS_DESC] = "Stretches the borderless window over several monitors. They are numbered from "
                                         "left to right. To fill them, also pick a game resolution of the window's "
                                         "shape; until then the picture has black bars. With three monitors, HUD width "
                                         "16:9 keeps the HUD on the middle one.",
    [UI_MENU_BORDERLESS_ONE] = "The game's own monitor",
    [UI_MENU_BORDERLESS_ALL] = "All monitors",
    [UI_MENU_BORDERLESS_SOME] = "Monitors",
    [UI_MENU_BORDERLESS_NEEDS_TWO] = "This needs two or more monitors.",
    [UI_MENU_BORDERLESS_NEEDS_MODE] = "Set Window mode to Borderless fullscreen to use this.",
    [UI_MENU_BORDERLESS_WINDOWS_ONLY] = "Only available on Windows.",
    [UI_MENU_BORDERLESS_AREA] = "Monitors of different sizes",
    [UI_MENU_BORDERLESS_AREA_DESC] = "What the window covers when the monitors differ in size or height. The shared part "
                                     "is visible on every monitor and leaves the rest of the larger ones to the "
                                     "desktop. Everything fills them all, but the parts of the picture beyond a "
                                     "smaller monitor's edge cannot be seen.",
    [UI_MENU_BORDERLESS_AREA_SHARED] = "The shared part",
    [UI_MENU_BORDERLESS_AREA_FULL] = "Everything",
    [UI_MENU_PRESENT] = "Presentation",
    [UI_MENU_PRESENT_DESC] = "How finished frames reach the screen. Mailbox: no tearing and little delay; a newer "
                             "frame replaces one still waiting. VSync: no tearing, each frame waits for the screen's "
                             "refresh, with more delay. Adaptive: like VSync, but a late frame is shown at once and "
                             "may tear. Immediate: no waiting, the least delay, with tearing.",
    [UI_MENU_PRESENT_MAILBOX] = "Mailbox", [UI_MENU_PRESENT_VSYNC] = "VSync", [UI_MENU_PRESENT_IMMEDIATE] = "Immediate",
    [UI_MENU_PRESENT_ADAPTIVE] = "Adaptive",
    [UI_MENU_PRESENT_IN_USE] = "in use: %s",
    [UI_MENU_GPU] = "Graphics card",
    [UI_MENU_GPU_DESC] = "The Vulkan device that draws the game. Automatic picks a graphics card over integrated "
                         "graphics.",
    [UI_MENU_GPU_AUTO] = "Automatic",
    [UI_MENU_PERF_OVERLAY] = "Performance overlay",
    [UI_MENU_PERF_OVERLAY_DESC] = "Frame rate in the top right corner. Full adds frame times, GPU/CPU load and waits. "
                                  "Pipeline shows hardware GPU and CPU timings for every graphics option and render/compute "
                                  "call. F10 cycles modes; Shift+F10 switches view; Ctrl+F10 pins delta; Alt+F10 exports CSV.",
    [UI_MENU_PERF_OFF] = "Off", [UI_MENU_PERF_FPS] = "FPS", [UI_MENU_PERF_FULL] = "Full", [UI_MENU_PERF_PIPELINE] = "Pipeline",
    [UI_MENU_PROFILER_VIEW] = "Profiler view",
    [UI_MENU_PROFILER_VIEW_DESC] = "Tables shown in Pipeline overlay mode: per-option GPU cost rollup, every individual "
                                   "render pass / compute call, or both. Shift+F10 cycles this live in game.",
    [UI_MENU_PROF_OPTIONS] = "Options", [UI_MENU_PROF_CALLS] = "Calls", [UI_MENU_PROF_BOTH] = "Both",
    [UI_MENU_PROF_PIN] = "Pin profiler baseline",
    [UI_MENU_PROF_PIN_DESC] = "Snapshots the current GPU pipeline timings so toggling any graphics option shows its exact "
                              "+delta ms impact live (Ctrl+F10). Activate again to clear the baseline.",
    [UI_MENU_PROF_EXPORT] = "Export pipeline CSV",
    [UI_MENU_PROF_EXPORT_DESC] = "Writes a CSV snapshot of every active option and pipeline call timing to logs/ (Alt+F10).",
    [UI_PROF_TOAST_PINNED] = "Profiler baseline pinned (Ctrl+F10 to clear)",
    [UI_PROF_TOAST_CLEARED] = "Profiler baseline cleared",
    [UI_PROF_TOAST_EXPORTED] = "Pipeline CSV exported to logs/",
    [UI_PROF_TOAST_EXPORT_FAIL] = "Pipeline CSV export failed (enable Pipeline overlay first)",
    [UI_MENU_BENCH_RUN] = "Community benchmark",
    [UI_MENU_BENCH_RUN_DESC] = "Records 60 seconds of frame times, 1%/0.1% lows, spikes and peak VRAM and writes "
                               "totk-bench-<date>.txt beside totk.exe (Ctrl+F11). Excludes usernames and paths.",
    [UI_MENU_BENCH_START] = "Run 60 s",
    [UI_MENU_BENCH_STOP] = "Cancel",
    [UI_MENU_BENCH_FLIGHT] = "Flight over",
    [UI_MENU_BENCH_FLIGHT_DESC] = "Where the benchmark flight goes. All flies over each place in turn and writes a report for each.",
    [UI_MENU_BENCH_FLIGHT_ALL] = "All places",
    [UI_MENU_BENCH_LOOP] = "Repeat the flight",
    [UI_MENU_BENCH_LOOP_DESC] = "Starts over after the last place until you stop it.",
    [UI_MENU_BENCH_HIDE] = "Hide the picture",
    [UI_MENU_BENCH_HIDE_DESC] = "Shows a progress bar in place of the game while a benchmark runs, so it gives nothing away. The "
                                "game is drawn all the same, so the result does not change.",
    [UI_MENU_BENCH_MUTE] = "Mute during a benchmark",
    [UI_MENU_BENCH_MUTE_DESC] = "No sound while a benchmark runs.",
    [UI_MENU_BENCH_FLIGHT_RUN] = "Benchmark flight",
    [UI_MENU_BENCH_FLIGHT_RUN_DESC] = "Flies the camera along the same path at 10:00 under a clear sky, so runs can be compared. Each place "
                                      "loads for 20 seconds and is measured for 60. Start it while Link stands on the ground in Hyrule, not "
                                      "in a shrine. He is taken along and put back afterwards. Select it again or press Ctrl+F11 to stop.",
    [UI_MENU_BENCH_FLIGHT_START] = "Start",
    [UI_BENCH_FLIGHT_NEEDS_SAVE] = "Load a save first: the benchmark flight needs Link in the world",
    [UI_BENCH_PLACE_KAKARIKO] = "Kakariko Village",
    [UI_BENCH_PLACE_LANDING] = "Lookout Landing",
    [UI_BENCH_PLACE_FOREST] = "Faron forest",
    [UI_BENCH_TOAST_START] = "Benchmark started (60 s) — stay still at Lookout Landing",
    [UI_BENCH_TOAST_DONE] = "Benchmark saved: totk-bench-*.txt beside totk.exe",
    [UI_BENCH_TOAST_DONE_WARMUP] = "Benchmark saved (shader warm-up detected — re-run after warm-up)",
    [UI_BENCH_TOAST_CANCELLED] = "Benchmark cancelled",
    [UI_BENCH_TOAST_FAIL] = "Benchmark save failed — check folder permissions and totk.log",
    // printf format of the overlay line in FPS mode: the frame rate
    [UI_PERF_LINE_FPS] = "%.0f fps",
    [UI_PERF_LINE_FPS_GEN] = "%.0f fps drawn, %.0f shown",
    [UI_MENU_GRAPHICS] = "Picture",
    [UI_MENU_OUTPUT_RES] = "Game resolution",
    [UI_MENU_OUTPUT_RES_DESC] = "How large the picture and the HUD are drawn. More than 1920 x 1080 costs video "
                                "memory and GPU time. With a wide size (21:9) the camera sees more to the sides and "
                                "the HUD goes to the corners of the screen; with a tall one (16:10, 3:2) the HUD goes "
                                "to the top and bottom edges.",
    [UI_MENU_HUD_WIDTH] = "HUD width",
    [UI_MENU_HUD_WIDTH_DESC] = "Only for screens wider than 16:9: the distance between the left and right parts of "
                               "the HUD. Full uses the whole width, 21:9 and 16:9 keep them inside a centered area of "
                               "that shape. If the layout does not exist yet, it is made in the background and "
                               "appears after a restart.",
    [UI_MENU_HUD_WIDTH_FULL] = "Full screen",
    [UI_MENU_RENDER_SCALE] = "3D render scale",
    [UI_MENU_RENDER_SCALE_DESC] = "How large the 3D scene is drawn, as a part of the game resolution. The game's own "
                                  "FSR brings it to full size. Values over 100 % (supersampling) give smoother edges "
                                  "and cost a lot of GPU time.",
    [UI_MENU_RENDER_SCALE_GAME] = "Game (83 %)",
    [UI_MENU_DYNAMIC_RES] = "Dynamic resolution",
    [UI_MENU_DYNAMIC_RES_DESC] = "The game may shrink the 3D scene to 90 or 80 % when it expects a heavy view. That "
                                 "guess was made for the Switch and knows nothing of your GPU, so wide views shrink "
                                 "on a fast PC too. Off always uses the render scale.",
    [UI_MENU_UPSCALER] = "Scaling to the window",
    [UI_MENU_UPSCALER_DESC] = "What enlarges the picture when the window has more pixels than the game resolution. "
                              "Edges and fine detail stay sharper with FSR than with bilinear.",
    [UI_MENU_UPSCALER_FSR] = "AMD FSR 1", [UI_MENU_UPSCALER_BILINEAR] = "Bilinear",
    [UI_MENU_ASPECT] = "Picture shape",
    [UI_MENU_ASPECT_DESC] = "What happens when the window has another shape than the game resolution, such as a 16:9 "
                            "picture on a 21:9 screen: black bars beside the picture, or the picture stretched to "
                            "fill the window.",
    [UI_MENU_ASPECT_FIT] = "Black bars", [UI_MENU_ASPECT_STRETCH] = "Stretch",
    [UI_MENU_MOVIE_ASPECT] = "Movie shape",
    [UI_MENU_MOVIE_ASPECT_DESC] = "Cutscene movies are 16:9. At a game resolution of another shape they get black "
                                  "bars, or are stretched to fill the picture. Counts from the next movie on.",
    [UI_MENU_MOVIE_ASPECT_KEEP] = "Black bars", [UI_MENU_MOVIE_ASPECT_STRETCH] = "Stretch",
    [UI_MENU_FOV] = "Field of view",
    [UI_MENU_FOV_DESC] = "How wide the camera sees, where 100 % is the game's own view. Works in game versions 1.1.0, "
                         "1.2.1 and 1.4.3.",
    [UI_MENU_VERT_PLUS] = "Keep the 16:9 width",
    [UI_MENU_VERT_PLUS_DESC] = "For screens less wide than 16:9 (4:3, 16:10, Steam Deck): you see as much to the left "
                               "and right as on a 16:9 screen, plus more above and below. Changes nothing at 16:9 "
                               "and wider.",
    [UI_MENU_KEEP_PLAYER_VISIBLE] = "Keep your character visible near the camera",
    [UI_MENU_KEEP_PLAYER_VISIBLE_DESC] = "The game fades your character out when the camera comes close, against a wall or "
        "in a tight space. With this on the character stays visible, and the camera may show the inside of the model. "
        "The Purah Pad camera, the scope and first person still hide the character. Applies after a restart.",
    [UI_MENU_SHADOW_RES] = "Shadow map size",
    [UI_MENU_SHADOW_RES_DESC] = "The size the game draws the sun's shadow map at. The game's own size changes with "
                                "the view, down to about 400 near the ground, so leaf shadows look blocky and jump; a "
                                "fixed size keeps them still and sharper. Above 1024 the shadows cost more GPU time "
                                "and video memory; 256 is coarser than the game's own and is for integrated GPUs "
                                "short of memory bandwidth. Shadow resolution below multiplies this size.",
    [UI_MENU_SHADOW_RES_GAME] = "Game (changes)",
    [UI_MENU_ANISO] = "Texture filtering",
    [UI_MENU_ANISO_DESC] = "Keeps ground, roads and walls sharp when you look along them, where they would turn "
                           "blurry in the distance (anisotropic filtering). Game: the amount the game itself chooses, "
                           "the same as on the Switch.",
    [UI_MENU_ANISO_GAME] = "Game",
    [UI_MENU_LOD_STEADY] = "Steady resolution under load",
    [UI_MENU_LOD_STEADY_DESC] = "Keeps the 3D scene at full size: the game gets no steps for lowering its resolution when the graphics card is busy, the same result as Dynamic resolution off. Model and texture detail stay as they are. After the emulator mod Disable LOD Quality Reduction. Game versions 1.1.0, 1.2.1 and 1.4.3. Leave it off on weak PCs: there this drop keeps the frame rate up.",
    [UI_MENU_SHARPNESS] = "FSR 1 sharpness",
    [UI_MENU_SHARPNESS_DESC] = "Sharpening after AMD FSR 1 scales the picture to the window (Scaling to the window "
                               "above); 0 turns it off. The 3D scene upscalers (Image quality) have their own sharpness.",
    [UI_MENU_COLOR] = "Color",
    [UI_MENU_COLOR_PRESET] = "Color profile",
    [UI_MENU_COLOR_PRESET_DESC] = "Every color preset in one list: the game's own look, the built-in presets and the "
                                  "files in the color-presets folder next to totk.ini, yours included. Picking one sets "
                                  "the sliders below; moving a slider makes it Custom. Lulu Preset and Nostalgic "
                                  "Daydream are for SDR, and Lulu Preset also turns on FXAA and SMAA High. Only the 3D "
                                  "scene changes; the HUD and this menu do not.",
    [UI_MENU_COLOR_DEFAULT] = "Game's own", [UI_MENU_COLOR_VIVID] = "Vivid (OLED)", [UI_MENU_COLOR_CLARITY] = "Clarity",
    [UI_MENU_COLOR_CUSTOM] = "Custom",
    [UI_MENU_COLOR_BRIGHTNESS] = "Brightness", [UI_MENU_COLOR_BRIGHTNESS_DESC] = "Added to every color; 0 leaves it.",
    [UI_MENU_COLOR_CONTRAST] = "Contrast",
    [UI_MENU_COLOR_CONTRAST_DESC] = "Spreads colors away from mid-gray (above 100 %) or towards it; 100 % leaves them.",
    [UI_MENU_COLOR_SATURATION] = "Saturation",
    [UI_MENU_COLOR_SATURATION_DESC] = "Color strength against gray; 100 % leaves it.",
    [UI_MENU_COLOR_GAMMA] = "Gamma",
    [UI_MENU_COLOR_GAMMA_DESC] = "Changes the dark and middle tones: brighter below 1, darker above 1, unchanged at "
                                 "1.",
    [UI_MENU_HDR_GROUP] = "HDR",
    [UI_MENU_HDR] = "HDR output",
    [UI_MENU_HDR_DESC] = "Bright highlights on an HDR display. Needs HDR turned on in Windows (\"Use HDR\") or in a "
                         "Wayland compositor with color management; without it the picture stays SDR. Applies after a "
                         "restart. HDR keeps a grading profile of its own: while this is on, the sliders on the Color "
                         "page change the HDR profile and leave the SDR one as it is.",
    [UI_MENU_HDR_PEAK] = "Peak brightness",
    [UI_MENU_HDR_PEAK_DESC] = "Your display's peak in nits; the brightest highlights stop there.",
    [UI_MENU_HDR_GAME] = "Game brightness",
    [UI_MENU_HDR_GAME_DESC] = "How bright white is in the game's picture, in nits (paper white). The HDR standard is "
                              "203; choose more if your room is bright.",
    [UI_MENU_HDR_UI] = "HUD and menu brightness",
    [UI_MENU_HDR_UI_DESC] = "Nits of the HUD's and this menu's white.",
    [UI_MENU_HDR_HUE] = "Highlight hue correction",
    [UI_MENU_HDR_HUE_DESC] = "Very bright colors (fire, sparks) fade to white as they do in the game's normal SDR "
                             "picture, so they fit the light around them. At 0 they keep their full color.",
    [UI_MENU_SHADOW_SCALE] = "Shadow resolution",
    [UI_MENU_SHADOW_SCALE_DESC] = "Draws the sun's shadow maps this many times larger on each side than the game asks "
                                  "for (960 × 960, or Shadow map size above): sharper shadow edges and leaf shadows, "
                                  "at more GPU time and video memory. It multiplies Shadow map size: 1024 at 2x draws "
                                  "2048. Takes effect at the next start.",
    [UI_MENU_PCSS] = "Soft shadows",
    [UI_MENU_PCSS_DESC] = "Makes sun shadows crisp near the object that casts them and blurrier with distance, as in "
                          "reality (PCSS). 0 is the game's own filter.",
    [UI_MENU_CONTACT_SHADOWS] = "Contact shadows",
    [UI_MENU_CONTACT_SHADOWS_DESC] = "Adds the fine sun shadows that are too small for the shadow maps: around feet, "
                                     "below stones, between grass and in folds. They are worked out on the screen, "
                                     "after the lighting.",
    [UI_MENU_SHADOW_RANGE] = "Shadow cascade range",
    [UI_MENU_SHADOW_RANGE_DESC] = "The game softens shadows in steps, at 20, 40, 80 and 160 m. This pushes the steps "
                                  "outward. The same shadow map then covers more ground, so raise Shadow resolution "
                                  "as well. Used from the next start.",
    [UI_MENU_GRASS_RANGE] = "Grass range",
    [UI_MENU_GRASS_RANGE_DESC] = "The distance from the camera up to which grass grows; the game uses 62.5 m. With "
                                 "more, distant meadows are green already and you no longer see grass appear close to "
                                 "you; with less, there is less grass. The point where single blades appear moves "
                                 "along by the square root of this value (at most 1.35x on 1.2.1). High values cost "
                                 "CPU and GPU time for the distant grass. Used from the next start.",
    [UI_MENU_DRAW_DISTANCE] = "Draw distance",
    [UI_MENU_DRAW_DISTANCE_DESC] = "How far away the game keeps fixed scenery: rocks, trees, ruins, caves and props "
                                   "on the terrain. The higher steps multiply the distances for showing and loading "
                                   "it by 1.20, 1.35 or 1.50, and the middle band of detail grows from 50 to 60, 70 "
                                   "or 80 m. Showing stops at 1000 m at most; loading reaches at least 20 m further "
                                   "and 1050 m at most. Used from the next start.",
    [UI_MENU_DRAW_DISTANCE_SUBTLE] = "Subtle (1.20x)",
    [UI_MENU_DRAW_DISTANCE_BALANCED] = "Balanced (1.35x)",
    [UI_MENU_DRAW_DISTANCE_EXTENDED] = "Extended (1.50x)",
    [UI_MENU_GROUP_REPORT] = "Problem reports",
    [UI_MENU_PROBLEM_REC] = "Problem recorder",
    [UI_MENU_PROBLEM_REC_DESC] = "Keeps the last 20 seconds of the picture (854x480, 15 frames a second) in memory, so "
                                 "a problem report has a video of what went wrong. Costs about 3 ms of one CPU core 15 "
                                 "times a second and about 20 MB of memory; the GPU cost is too small to measure.",
    [UI_MENU_PROBLEM_REPORT] = "Save problem report",
    [UI_MENU_PROBLEM_REPORT_DESC] = "Saves a zip in the reports folder: the video (with the recorder on), a screenshot, "
                                    "the last frame times and inputs, the log, your settings and mods. Your Windows "
                                    "user and computer names are taken out. Attach it to your bug report.",
    [UI_MENU_PROBLEM_REPORT_SAVE] = "Save", [UI_MENU_PROBLEM_REPORT_SAVING] = "Saving...",
    [UI_MENU_OPEN_REPORTS] = "Open reports folder",
    [UI_MENU_OPEN_REPORTS_DESC] = "Shows the folder with the saved problem reports.",
    [UI_MENU_FIXED_REPORT_DESC] = "Saves a problem report: video (with the problem recorder on), screenshot and log in "
                                  "one zip in the reports folder.",
    [UI_REPORT_TOAST_SAVING] = "Saving problem report...",
    [UI_REPORT_TOAST_SAVED] = "Problem report saved in the reports folder beside totk.exe",
    [UI_REPORT_TOAST_SAVED_NO_VIDEO] = "Problem report saved (no video: turn on Problem recorder under F1 > System > Problem reports)",
    [UI_REPORT_TOAST_FAILED] = "Problem report could not be saved: see totk.log",
    [UI_REPORT_TOAST_BUSY] = "A problem report is already being saved",
    [UI_MENU_DLSS_PRESET] = "DLSS model",
    [UI_MENU_DLSS_PRESET_DESC] = "The model DLSS works with. Automatic takes what NVIDIA recommends for the mode: K "
                                 "in DLAA, Quality and Balanced, M in Performance, L in Ultra Performance. K gives "
                                 "the sharpest picture in all modes. J leaves a bit less ghosting behind moving "
                                 "characters but flickers a bit more. Works right away.",
    [UI_MENU_DLSS_PRESET_DEFAULT] = "Automatic", [UI_MENU_DLSS_PRESET_K] = "K (sharpest)",
    [UI_MENU_DLSS_PRESET_J] = "J (less ghosting)",
    [UI_MENU_DLSS_PRESET_M] = "M (steadiest, slower)", [UI_MENU_DLSS_PRESET_L] = "L (for Ultra Performance)",
    [UI_MENU_DLSS_CHARS] = "DLSS character trails",
    [UI_MENU_DLSS_CHARS_DESC] = "DLSS can leave a faint trail behind characters, animals and the things they carry. "
                                "This makes it use less of the earlier frames in those places. The stronger the "
                                "setting, the fewer trails and the rougher those edges. Works right away.",
    [UI_MENU_DLSS_CHARS_OFF] = "Off", [UI_MENU_DLSS_CHARS_LIGHT] = "Light", [UI_MENU_DLSS_CHARS_MEDIUM] = "Medium",
    [UI_MENU_DLSS_CHARS_FULL] = "Full",
    [UI_MENU_DLSS] = "Upscaling mode",
    [UI_MENU_DLSS_DESC] = "The size the 3D scene is drawn at before the upscaler (DLSS or FSR 3.1) brings it to full "
                          "size: Quality 67 %, Balanced 58 %, Performance 50 %, Ultra Performance 33 %. Smaller saves "
                          "GPU time. Native draws it at full size and only smooths the edges. Used in place of the "
                          "Render scale. Works right away.",
    [UI_MENU_DLSS_DLAA] = "Native", [UI_MENU_DLSS_QUALITY] = "Quality", [UI_MENU_DLSS_BALANCED] = "Balanced",
    [UI_MENU_DLSS_PERFORMANCE] = "Performance", [UI_MENU_DLSS_ULTRA] = "Ultra Performance",
    [UI_MENU_FXAA] = "Game anti-aliasing (FXAA)",
    [UI_MENU_FXAA_DESC] = "The game's own FXAA edge smoothing. It blurs fine detail a little. With DLSS in Native "
                          "mode it is not needed; with AMD FSR 3.1 or FSR 4 the port leaves it out whatever this says.",
    [UI_MENU_CEL_SHADING] = "Cel shading",
    [UI_MENU_CEL_SHADING_DESC] = "The game's stylized cel/toon shading on characters, armor, weapons and enemies. "
                                 "Off switches to smooth lighting live without breaking emissions or shadows.",
    [UI_MENU_EYE_LIGHT] = "Eye highlights",
    [UI_MENU_EYE_LIGHT_DESC] = "Gives the eyes of characters a highlight and keeps them from going dull in shade. "
                               "The highlight follows the light around the face: bright by day, faint at night. "
                               "0 turns it off.",
    [UI_MENU_REFLEX] = "Low Latency",
    [UI_MENU_REFLEX_DESC] = "Shortens the time between your input and the picture. On: NVIDIA Reflex "
                            "(VK_NV_low_latency2). On + Boost: also holds the clocks of an NVIDIA GPU up when the CPU "
                            "is the limit. Auto: Reflex on NVIDIA, Anti-Lag 2 (VK_AMD_anti_lag) on AMD. Used after a "
                            "restart.",
    [UI_MENU_REFLEX_AUTO] = "Auto",
    [UI_MENU_REFLEX_OFF] = "Off",
    [UI_MENU_REFLEX_ON] = "On",
    [UI_MENU_REFLEX_BOOST] = "On + Boost",
    [UI_MENU_SCENE_UPSCALER] = "3D scene upscaler",
    [UI_MENU_SCENE_UPSCALER_DESC] = "Uses earlier frames to give the 3D scene smoother edges and less shimmer. In the "
                                    "modes below Native the scene is also drawn smaller and enlarged, which saves "
                                    "GPU time. NVIDIA DLSS: for NVIDIA RTX GPUs, with "
                                    DLSS_FILE
                                    " in the folder of "
                                    EXE_FILE
                                    ". AMD FSR 3.1: for every GPU. AMD FSR 4: on Windows, for the Radeon GPUs AMD "
                                    "supports, with "
                                    FFX_FILES
                                    " in the folder of "
                                    EXE_FILE
                                    ". Off: the game's own scaling and FXAA. The HUD stays as it is, and the upscaler "
                                    "and sharpness above still bring the picture to the window's size. Used after a "
                                    "restart.",
    [UI_MENU_SCENE_UPSCALER_OFF] = "Off", [UI_MENU_SCENE_UPSCALER_DLSS] = "NVIDIA DLSS",
    [UI_MENU_SCENE_UPSCALER_FSR3] = "AMD FSR 3.1", [UI_MENU_SCENE_UPSCALER_FSR4] = "AMD FSR 4",
    [UI_MENU_SCENE_UPSCALER_NO_FSR4_GPU] = "FSR 4: not offered for this GPU",
    [UI_MENU_SCENE_UPSCALER_NO_FSR4_DLL] = "FSR 4: AMD's FSR libraries are missing",
    [UI_MENU_SCENE_UPSCALER_NO_FSR4_OS] = "FSR 4: Windows only",
    [UI_MENU_SCENE_UPSCALER_NO_DLSS_GPU] = "DLSS: needs an NVIDIA RTX GPU",
    [UI_MENU_SCENE_UPSCALER_NO_DLSS_DLL] = "DLSS: " DLSS_FILE " is missing",
    [UI_MENU_FSR_SHARPNESS] = "FSR sharpness",
    [UI_MENU_FSR_SHARPNESS_DESC] = "How much the 3D scene is sharpened once AMD FSR 3.1 or FSR 4 has run. 0 is no "
                                   "sharpening.",

    [UI_MENU_FPS_LIMIT] = "Frame rate limit",
    [UI_MENU_FPS_LIMIT_DESC] = "The most frames per second the game draws: one of the usual rates or the monitor's "
                               "rate. Exact frame rate below takes any rate from 30 to 360. Above 60 is experimental "
                               "and needs Game speed follows the clock (Mods, Built-in fixes; on by default). 240 "
                               "is the most without frame generation.",
    [UI_MENU_FPS_30] = "30 FPS", [UI_MENU_FPS_40] = "40 FPS", [UI_MENU_FPS_45] = "45 FPS",
    [UI_MENU_FPS_60] = "60 FPS",
    [UI_MENU_FPS_72] = "72 FPS",
    [UI_MENU_FPS_80] = "80 FPS",
    [UI_MENU_FPS_90] = "90 FPS", [UI_MENU_FPS_120] = "120 FPS", [UI_MENU_FPS_144] = "144 FPS",
    // the monitor's refresh rate; printf format with the rate in Hz when it is known
    [UI_MENU_FPS_DISPLAY] = "Monitor rate", [UI_MENU_FPS_DISPLAY_HZ] = "Monitor rate (%.0f Hz)",
    // a typed limit that is not in the list; printf format with the rate
    [UI_MENU_FPS_CUSTOM] = "Custom (%d FPS)",
    [UI_MENU_FPS_EXACT] = "Exact frame rate",
    [UI_MENU_FPS_EXACT_DESC] = "Type the frame rate limit you want, from 30 to 360: press A or Enter (or click), type the "
                               "number with the number keys and press Enter; Esc cancels. Left and right change it by "
                               "one. It sets the same limit as Frame rate limit above, which then shows it as Custom.",
    // under a number being typed in (option_rows.cpp opt_number_entry)
    [UI_MENU_MATL_CEL_WARNING] = "Cel shading is currently on. Turn off Cel shading above to see PBR "
                                 "materials.",
    [UI_MENU_MATL_GRP_PREVIEW] = "Preview",
    [UI_MENU_MATL_DEBUG] = "Material colour debug view",
    [UI_MENU_MATL_DEBUG_DESC] = "Paints outfits and skin in one colour per material, so you see which part is cloth, "
                                "leather, metal and so on. A legend at the right edge of the screen names the colours in "
                                "view, and the list below explains all of them. Needs Cel shading off.",
    [UI_MENU_MATL_GRP_COLORS] = "What the colours mean",
    [UI_MENU_MATL_COLORS_NOTE] = "Hair, eyes and parts without a material keep their normal look. Light and shade make a "
                                 "colour a little brighter or darker on the character than in this list.",
    [UI_MENU_MATL_COLOR_DESC] = "Parts in this colour are shaded as this material. Select it to go to its sliders.",
    [UI_MENU_MATL_COLOR_GLOSS_DESC] = "Parts in this colour have no material. Only their gloss was changed: with a slider "
                                      "under Gloss by type of item, with the gloss key or in glossy.txt.",
    [UI_MENU_MATL_LEGEND] = "Materials in view",
    [UI_MENU_MATL_LEGEND_NONE] = "No part in view has a material",
    [UI_MENU_MATL_KIND_GLOSS] = "gloss only",
    [UI_MENU_MATL_LOOK_GLOSS] = "only the gloss was changed",
    [UI_MENU_MATL_LOOK_CLOTH] = "matt, soft light at the edges",
    [UI_MENU_MATL_LOOK_LEATHER] = "satin with a thin polish",
    [UI_MENU_MATL_LOOK_SILK] = "smooth, bright shimmer at the edges",
    [UI_MENU_MATL_LOOK_METAL] = "reflects in its own colour",
    [UI_MENU_MATL_LOOK_FUR] = "no shine, wide soft glow at the edges",
    [UI_MENU_MATL_LOOK_SKIN] = "soft sheen, warm edge in the shade",
    [UI_MENU_MATL_LOOK_THIN_SKIN] = "glows red with the sun behind it",
    [UI_MENU_MATL_LOOK_RUBBER] = "dull, slightly satin",
    [UI_MENU_MATL_LOOK_LATEX] = "mirror gloss, sharp highlight",
    [UI_MENU_MATL_LOOK_PLASTIC] = "smooth, even gloss",
    [UI_MENU_MATL_LOOK_GEM] = "sparkles, strong reflections",
    [UI_MENU_MATL_LOOK_GLASS] = "very smooth, clear reflections",
    [UI_MENU_MATL_LOOK_SCALES] = "glossy, coloured shimmer",
    [UI_MENU_MATL_LOOK_WET] = "darker, with a glossy film of water",
    [UI_MENU_MATL_LOOK_STONE] = "rough and dry, no shine",
    [UI_MENU_MATL_LOOK_BONE] = "smooth and satin, warm light",
    [UI_MENU_MATL_LOOK_EMISSIVE] = "gives light of its own",
    [UI_MENU_MATL_GRP_TYPES] = "Gloss by type of item",
    [UI_MENU_MATL_TYPES_NOTE] = "0% leaves a type as the game has it. Higher is shinier, up to a mirror at 100%; "
                                "below 0% is duller.",
    [UI_MENU_MATL_TYPES_NO_SSR] = "Screen-space reflections are off (Reflections, on the Lighting page): glossy "
                                  "surfaces catch the light but do not mirror their surroundings.",
    [UI_MENU_MATL_TYPE_ARMOR] = "Armor and outfits",
    [UI_MENU_MATL_TYPE_ARMOR_DESC] = "What Link and other characters wear from the armor sets. Works on top of each "
                                     "outfit's own materials and on textures named in glossy.txt; skin, hair and eyes "
                                     "stay as they are.",
    [UI_MENU_MATL_TYPE_WEAPON] = "Weapons, bows and shields",
    [UI_MENU_MATL_TYPE_WEAPON_DESC] = "Held, carried on the back or lying around.",
    [UI_MENU_MATL_TYPE_ENEMY] = "Enemies",
    [UI_MENU_MATL_TYPE_ENEMY_DESC] = "Monsters and bosses, with the armor that is part of their body.",
    [UI_MENU_MATL_TYPE_PEOPLE] = "People and animals",
    [UI_MENU_MATL_TYPE_PEOPLE_DESC] = "The clothes of the people you meet, and animals, horses, fish and insects.",
    [UI_MENU_MATL_TYPE_ITEM] = "Items and materials",
    [UI_MENU_MATL_TYPE_ITEM_DESC] = "Food, monster parts, gems and other things you pick up.",
    [UI_MENU_MATL_TYPE_STONE] = "Environment: stone",
    [UI_MENU_MATL_TYPE_STONE_DESC] = "Rocks, walls, stone floors, pillars, statues and ruins. The ground itself is "
                                     "Environment: ground.",
    [UI_MENU_MATL_TYPE_TERRAIN] = "Environment: ground",
    [UI_MENU_MATL_TYPE_TERRAIN_DESC] = "The terrain: earth, sand, paths, cliffs and cave floors. It is one surface, "
                                       "so all of it changes together.",
    [UI_MENU_MATL_TYPE_WOOD] = "Environment: wood",
    [UI_MENU_MATL_TYPE_WOOD_DESC] = "Planks, beams, tree trunks, crates and other wooden parts.",
    [UI_MENU_MATL_TYPE_METAL] = "Environment: metal",
    [UI_MENU_MATL_TYPE_METAL_DESC] = "Iron, gold and other metal parts of buildings and objects.",
    [UI_MENU_MATL_TYPE_CLOTH] = "Environment: cloth",
    [UI_MENU_MATL_TYPE_CLOTH_DESC] = "Flags, tents, carpets and curtains.",
    [UI_MENU_MATL_TYPE_PLANT] = "Environment: plants",
    [UI_MENU_MATL_TYPE_PLANT_DESC] = "Leaves, bushes, flowers and tree tops.",
    [UI_MENU_MATL_TYPE_OBJECT] = "Other objects",
    [UI_MENU_MATL_TYPE_OBJECT_DESC] = "Furniture, machines, Zonai devices and whatever fits no other type.",
    [UI_MENU_MATL_TYPES_RESET] = "Reset gloss by type",
    [UI_MENU_MATL_TYPES_RESET_DESC] = "Puts every type of item back to 0%, as the game has it. The materials below "
                                      "keep their settings.",
    [UI_MENU_GLOSS_PICK_GRP] = "Glossy surfaces you picked",
    [UI_MENU_GLOSS_PICK_NOTE] = "Point the middle of the screen at a floor, a wall or a piece of an outfit and press the "
                                "gloss key: satin, polished, wet, then back to normal. Set the key on Controls, Keybinds.",
    [UI_MENU_GLOSS_PICK_EMPTY] = "Nothing picked yet.",
    [UI_MENU_GLOSS_PICK_ROW_DESC] = "How glossy this surface is, everywhere the game uses it. It counts instead of the "
                                    "slider of its type above. Remove takes it off the list.",
    [UI_MENU_GLOSS_PICK_REMOVE] = "Remove",
    [UI_MENU_GLOSS_PICK_SATIN] = "Satin",
    [UI_MENU_GLOSS_PICK_POLISHED] = "Polished",
    [UI_MENU_GLOSS_PICK_WET] = "Wet",
    [UI_MENU_GLOSS_PICK_CLEAR] = "Remove all picked surfaces",
    [UI_MENU_GLOSS_PICK_CLEAR_DESC] = "Empties the list: every surface you picked goes back to the game's own look or the "
                                      "slider of its type.",
    [UI_MENU_GLOSS_PICK_UNNAMED] = "this surface",   // stands in the four notes below while its name is not known
    [UI_MENU_GLOSS_PICK_KEY] = "Gloss key",
    [UI_MENU_GLOSS_PICK_KEY_DESC] = "A key or mouse button that makes the surface in the middle of the screen glossy. Each "
                                    "press goes one step on: satin, polished, wet, back to normal. The Cel shading page "
                                    "lists what you picked.",
    [UI_MENU_GLOSS_PICK_PAD] = "Gloss button",
    [UI_MENU_GLOSS_PICK_PAD_DESC] = "Gamepad button or combo that makes the surface in the middle of the screen glossy, like "
                                    "the key above; the buttons go by position, joined with +. None by default.",
    // the gloss key's notes at the top of the picture, %s the surface
    [UI_MENU_GLOSS_PICK_SATIN_ON] = "Satin: %s",
    [UI_MENU_GLOSS_PICK_POLISHED_ON] = "Polished: %s",
    [UI_MENU_GLOSS_PICK_WET_ON] = "Wet: %s",
    [UI_MENU_GLOSS_PICK_OFF] = "Back to normal: %s",
    [UI_MENU_GLOSS_PICK_NOTHING] = "This surface can't be made glossy",
    [UI_MENU_GLOSS_PICK_BODY] = "Skin, hair and eyes have their own settings on the Cel shading page",
    [UI_MENU_GLOSS_PICK_FULL] = "The list of glossy surfaces is full",
    [UI_MENU_MATL_GRP_MATERIAL] = "Material",
    [UI_MENU_MATL_KIND] = "Edit material",
    [UI_MENU_MATL_KIND_DESC] = "Pick a material kind to tune live. Left and right step through materials; click or "
                               "press A to open the full list.",
    [UI_MENU_MATL_MODIFIED] = "modified",
    [UI_MENU_MATL_PROPERTIES] = "%s properties",
    [UI_MENU_MATL_ROUGH] = "Roughness",
    [UI_MENU_MATL_HAIR_ROUGH_DESC] = "Overall matte-to-glossy surface spread of character hair. Higher is softer "
                                     "and more matte.",
    [UI_MENU_MATL_HAIR_STRAND] = "Coloured strand shine",
    [UI_MENU_MATL_HAIR_STRAND_DESC] = "Strength of the hair-coloured anisotropic strand highlight band from the "
                                      "sun and sky. 0 turns off strand highlights completely.",
    [UI_MENU_MATL_HAIR_WHITE] = "White highlight",
    [UI_MENU_MATL_HAIR_WHITE_DESC] = "Strength of the narrow white primary specular streak across the hair "
                                     "strands. Keep low or 0 for matte hair.",
    [UI_MENU_MATL_SHEEN] = "Grazing sheen",
    [UI_MENU_MATL_HAIR_SHEEN_DESC] = "Soft coloured reflection along grazing angles and on the crown. Lower "
                                     "removes plastic sheen on top of the head.",
    [UI_MENU_MATL_HAIR_BACKLIT] = "Backlit scatter",
    [UI_MENU_MATL_HAIR_BACKLIT_DESC] = "Strength of the coloured light scattering through hair when the sun is "
                                       "behind the character.",
    [UI_MENU_MATL_DIFFUSE] = "Diffuse brightness",
    [UI_MENU_MATL_HAIR_DIFFUSE_DESC] = "Overall brightness multiplier on hair diffuse lighting.",
    [UI_MENU_MATL_GLOW] = "Glow / Emissive",
    [UI_MENU_MATL_HAIR_GLOW_DESC] = "Adds self-lit glow to hair (0 is off).",
    [UI_MENU_MATL_ROUGH_DESC] = "Base microsurface roughness (0.02 = mirror smooth, 1.00 = completely matte). On "
                                "mapped skin this shifts the overall gloss while keeping nose and lips oilier than "
                                "cheeks.",
    [UI_MENU_MATL_METALLIC] = "Metallic",
    [UI_MENU_MATL_METALLIC_DESC] = "0 for non-metals (dielectrics), 1 for bare metals whose reflections take the "
                                   "surface colour and diffuse goes dark.",
    [UI_MENU_MATL_F0] = "Reflectance F0",
    [UI_MENU_MATL_F0_DESC] = "Head-on dielectric reflectivity (0.02 matte cloth, 0.04 standard, 0.055 latex, 0.14 "
                             "high-IOR gem).",
    [UI_MENU_MATL_COAT] = "Clearcoat",
    [UI_MENU_MATL_COAT_DESC] = "Second glossy coat layered over the base material (wet water film, latex polish, "
                               "scales, crystal, glass, varnished leather).",
    [UI_MENU_MATL_COAT_ROUGH] = "Clearcoat roughness",
    [UI_MENU_MATL_COAT_ROUGH_DESC] = "Sharpness of the clearcoat highlight (0.04 glass/wet, 0.08 latex, 0.28 satin "
                                     "leather polish).",
    [UI_MENU_MATL_SHEEN_DESC] = "Edge brightness at grazing angles: velvety fuzz on fur and cloth, coloured luster "
                                "on silk and scales, or a crisp rim on latex, glass and wet surfaces.",
    [UI_MENU_MATL_SHEEN_POW] = "Sheen tightness",
    [UI_MENU_MATL_SHEEN_POW_DESC] = "How tightly the sheen hugs the silhouette edge (2.0 wide fur/velvet, 5.0 "
                                    "narrow silk or wet rim).",
    [UI_MENU_MATL_SHEEN_TINT] = "Sheen colour tint",
    [UI_MENU_MATL_SHEEN_TINT_DESC] = "0 gives a neutral white Fresnel rim (latex, glass, wet); 1 tints the sheen "
                                     "with the surface colour (silk, fur, cloth, scales).",
    [UI_MENU_MATL_DIFFUSE_DESC] = "Multiplier on diffuse albedo. Values below 1.0 darken porous or wet surfaces "
                                  "(0.82 wet, 0.92 latex).",
    [UI_MENU_MATL_SSR] = "SSR reflectivity",
    [UI_MENU_MATL_SSR_DESC] = "How strongly Screen-Space Reflections mirror the world on this material when SSR is "
                              "enabled in Lighting.",
    [UI_MENU_MATL_GLOW_DESC] = "Self-lit glow added on top of lighting for glowing runes, gems, or trim.",
    [UI_MENU_MATL_SCATTER] = "Subsurface scatter",
    [UI_MENU_MATL_SCATTER_THIN_DESC] = "Strength of the backlit translucency glow through ears, nose wings and "
                                       "fingers, plus terminator scatter (1.00 is default).",
    [UI_MENU_MATL_SCATTER_DESC] = "Strength of skin-coloured subsurface scattering along the light-to-shadow edge "
                                  "(1.00 is default).",
    [UI_MENU_MATL_WRAP] = "Subsurface wrap",
    [UI_MENU_MATL_WRAP_DESC] = "Subtle warm light wrap past the shadow terminator for translucent organics like "
                               "ivory, bone, or jade.",
    [UI_MENU_MATL_GRP_RESET] = "Reset",
    [UI_MENU_MATL_RESET_ONE] = "Reset %s to defaults",
    [UI_MENU_MATL_RESET] = "Reset",
    [UI_MENU_MATL_AT_DEFAULT] = "Default",
    [UI_MENU_MATL_RESET_ONE_DESC] = "Restores this material's sliders back to their built-in defaults and updates "
                                    "materials.ini.",
    [UI_MENU_MATL_RESET_ALL] = "Reset all materials to defaults",
    [UI_MENU_MATL_RESET_ALL_VALUE] = "Reset all",
    [UI_MENU_MATL_RESET_ALL_DESC] = "Restores every material (including Hair) back to built-in defaults and clears "
                                    "overrides in materials.ini.",
    [UI_MENU_MATL_SAVED_NOTE] = "Changes apply live and save automatically to materials.ini beside totk.ini.",
    [UI_MENU_MATL_KIND_CLOTH] = "cloth",
    [UI_MENU_MATL_KIND_LEATHER] = "leather",
    [UI_MENU_MATL_KIND_SILK] = "silk",
    [UI_MENU_MATL_KIND_METAL] = "metal",
    [UI_MENU_MATL_KIND_FUR] = "fur",
    [UI_MENU_MATL_KIND_SKIN] = "skin",
    [UI_MENU_MATL_KIND_THIN_SKIN] = "thin skin",
    [UI_MENU_MATL_KIND_RUBBER] = "rubber",
    [UI_MENU_MATL_KIND_LATEX] = "latex",
    [UI_MENU_MATL_KIND_PLASTIC] = "plastic",
    [UI_MENU_MATL_KIND_GEM] = "gem",
    [UI_MENU_MATL_KIND_GLASS] = "glass",
    [UI_MENU_MATL_KIND_SCALES] = "scales",
    [UI_MENU_MATL_KIND_WET] = "wet",
    [UI_MENU_MATL_KIND_STONE] = "stone",
    [UI_MENU_MATL_KIND_BONE] = "bone",
    [UI_MENU_MATL_KIND_EMISSIVE] = "emissive",
    [UI_MENU_MATL_KIND_HAIR] = "hair",
    [UI_MENU_ENTRY_HINT] = "type a number, Enter sets it",
    [UI_MENU_ENTRY_NAME_HINT] = "type a name, Enter confirms it",
    [UI_MENU_FRAME_QUEUE] = "Frame queue",
    [UI_MENU_FRAME_QUEUE_DESC] = "Lets the game begin a new frame before the last one is on screen. At the frame rate "
                                 "limit far fewer frames are dropped, and your input can arrive up to one frame "
                                 "later. Works right away.",
    [UI_MENU_FRAME_GEN] = "Frame generation", [UI_MENU_FRAME_GEN_OFF] = "Off", [UI_MENU_FRAME_GEN_FSR3] = "AMD FSR 3",
    [UI_MENU_FRAME_GEN_DESC] = "Puts a computed picture between every two of the game's own. The screen shows twice "
                               "as many, while the game itself runs at half the frame limit and reacts about half a "
                               "frame later. Meant for displays with 120 Hz or more. Cannot be combined with DLSS or "
                               "HDR. Works right away.",
    [UI_MENU_REALTIME] = "Game speed follows the clock",
    [UI_MENU_REALTIME_DESC] = "The game follows the clock: when a frame takes long, the game does not go into slow "
                              "motion.",
    [UI_MENU_GARMENT_MOTION] = "Flowing garments",
    [UI_MENU_GARMENT_MOTION_DESC] = "Loose fabric folds as you move and reacts to wind, rain and water.",
    [UI_MENU_CLOTH_LOOSE] = "Loose cloth",
    [UI_MENU_CLOTH_LOOSE_DESC] = "Capes, hoods, scarves and skirts swing more from less movement, much like on Switch 2. At high values cloth can "
                                 "pass through the body.",
    [UI_MENU_HIGHFPS_FIX] = "High frame rate fixes",
    [UI_MENU_HIGHFPS_FIX_DESC] = "Repairs physics that go wrong at more than 30 frames per second, and things that "
                                 "stay invisible or half see-through at more than 60.",
    [UI_MENU_CLIMB_FIX] = "Climbing speed fix",
    [UI_MENU_CLIMB_FIX_DESC] = "At more than 60 frames per second Link would climb walls and ladders too slowly to "
                               "reach the top. This gives him the full speed back.",
    [UI_MENU_GAME_LANG] = "Game language", [UI_MENU_GAME_LANG_DESC] = "Language of the game's text and voices.",
    [UI_MENU_GAME_LANG_AUTO] = "Automatic",
    [UI_MENU_PTBR_IMPORT] = "Import 1.4.3 Portuguese (Brazil)",
    [UI_MENU_PTBR_IMPORT_DESC] = "Import Mals/USpt from your own 1.4.3 files (USpt.Product.*.sarc.zs, a 1.4.3 "
                                 "romfs.bin, or a 1.4.3 update NSP/XCI) to play game 1.2.1 in Brazilian Portuguese. "
                                 "Mods such as ZGW keep untouched dialogue in Portuguese and overlay their edits in "
                                 "English.",
    [UI_MENU_PTBR_REMOVE] = "Remove 1.4.3 Portuguese (Brazil)",
    [UI_MENU_PTBR_REMOVE_DESC] = "Remove the imported 1.4.3 Brazilian Portuguese text from this 1.2.1 install. "
                                 "Restart to return to English and re-merge .tkcl mods.",
    [UI_MENU_PTBR_INSTALLED] = "Installed",
    [UI_MENU_PTBR_TYPE] = "1.4.3 Portuguese text (.sarc.zs, romfs.bin, .nsp/.xci)",
    [UI_MENU_PTBR_KEYS_TYPE] = "Switch keys (prod.keys)",
    [UI_MENU_PTBR_PICKING] = "Choose your 1.4.3 Portuguese file in the window that opened...",
    [UI_MENU_PTBR_PICKING_KEYS] = "Choose your prod.keys file in the window that opened...",
    [UI_MENU_PTBR_IMPORTING] = "Importing %s (%llu s)...",
    [UI_MENU_PTBR_DONE] = "Imported 1.4.3 Portuguese (Brazil) (%s). Choose Português (Brasil) in Game language above "
                          "and restart.",
    [UI_MENU_PTBR_FAILED] = "Import failed: %s",
    [UI_MENU_OPERATION_MODE] = "Console mode",
    [UI_MENU_OPERATION_MODE_DESC] = "Whether the game thinks it runs docked or handheld.",
    [UI_MENU_MODE_DOCKED] = "Docked", [UI_MENU_MODE_HANDHELD] = "Handheld",
    [UI_MENU_ASSUME_FOCUS] = "Keep running out of focus",
    [UI_MENU_ASSUME_FOCUS_DESC] = "On (the default): the game goes on while you use another window, and ignores the "
                                  "keyboard until you come back. Off: the game pauses when you leave its window, like "
                                  "the Switch does with the Home button. If that happens during loading, the loading "
                                  "can hang for good.",

    [UI_MENU_DURABILITY_NUMBERS] = "Durability numbers",
    [UI_MENU_DURABILITY_NUMBERS_DESC] = "While the weapon, bow or shield quick-select is open, shows the hovered item's "
                                        "remaining uses above the selection frame, hidden while the strip slides. Game "
                                        "versions 1.2.1 and 1.4.3; nothing shows with infinite durability on. Off "
                                        "leaves the strip as it is.",
    [UI_MENU_SLOT_NONE] = "No matching armor",
    [UI_MENU_WARDROBE_OPEN] = "R3   New inventory screens",
    [UI_MENU_POUCH_ARMOR] = "Armor",
    [UI_MENU_POUCH_WEAR] = "Wear",
    [UI_MENU_POUCH_OUTFITS] = "Whole outfits",
    [UI_MENU_POUCH_PIECES] = "Single pieces",
    [UI_MENU_POUCH_FIND] = "Find",
    [UI_MENU_POUCH_TURN] = "Turn",
    [UI_MENU_POUCH_POSE] = "Pose",
    [UI_MENU_POUCH_LOOK] = "Look closer",
    [UI_MENU_POUCH_GAME] = "Game's inventory",
    [UI_MENU_POUCH_BACK] = "Back",
    [UI_MENU_POUCH_DONE] = "Done",
    [UI_MENU_POUCH_CLEAR] = "Show everything",
    [UI_MENU_POUCH_NO_MATCH] = "No matching items",
    [UI_MENU_POUCH_ANY] = "Any effect",
    [UI_MENU_POUCH_TYPE] = "Type to search names",
    [UI_MENU_POUCH_NOTHING] = "Nothing worn",
    [UI_MENU_POUCH_OWN] = "Your own mix",
    [UI_MENU_POUCH_SAVE] = "Hold: save outfit",
    [UI_MENU_POUCH_RENAME] = "Hold: rename",
    [UI_MENU_POUCH_SAVED] = "Saved outfit",
    [UI_MENU_POUCH_NAME] = "Name this outfit",
    [UI_MENU_POUCH_CANCEL] = "Cancel",
    [UI_MENU_POUCH_ERASE] = "Erase",
    [UI_MENU_POUCH_SPACE] = "Space",
    [UI_MENU_POUCH_DELETE] = "Delete outfit",
    [UI_MENU_POUCH_STARS] = "Set bonus from %d stars on each piece",
    [UI_MENU_SPLIT_WITH_LEGS] = "Hidden with these legs",
    [UI_MENU_SPLIT_WITH_TOP] = "Hidden with this top",
    [UI_MENU_SPLIT_SOME_LEGS] = "Hidden with %d of your leg pieces",
    [UI_MENU_SPLIT_SOME_TOPS] = "Hidden with %d of your tops",
    [UI_MENU_SPLIT_ON] = "Hidden on %s",
    [UI_MENU_SPLIT_STAY] = "Stays",
    [UI_MENU_SPLIT_SKIRT] = "skirt",
    [UI_MENU_SPLIT_BELT] = "belt",
    [UI_MENU_SPLIT_SASH] = "sash",
    [UI_MENU_SPLIT_CORSET] = "corset",
    [UI_MENU_SPLIT_HEM] = "jacket hem",
    [UI_MENU_SPLIT_SHIRT_HEM] = "shirt hem",
    [UI_MENU_SPLIT_BELLY] = "belly armor",
    [UI_MENU_SPLIT_WAIST] = "waist armor",
    [UI_MENU_SPLIT_ROPE] = "rope",
    [UI_MENU_SPLIT_POUCHES] = "pouches",
    [UI_MENU_SPLIT_BAG] = "bag",
    [UI_MENU_SPLIT_STRAPS] = "straps",
    [UI_MENU_SPLIT_RIBBONS] = "ribbons",
    [UI_MENU_SPLIT_FRONT] = "front cloth",
    [UI_MENU_SPLIT_LOWER_SUIT] = "lower bodysuit",
    [UI_MENU_SPLIT_DRESS] = "dress",
    [UI_MENU_SPLIT_SUIT] = "suit",
    [UI_MENU_SPLIT_SWEATER] = "sweater",
    [UI_MENU_SPLIT_ROBE] = "lower robe",
    [UI_MENU_SPLIT_LOWER] = "lower part",
    [UI_MENU_SPLIT_TENTACLES] = "tentacles",
    [UI_MENU_SPLIT_BEADS] = "beads",
    [UI_MENU_SPLIT_CHAINS] = "chains",
    [UI_MENU_SPLIT_LAMPS] = "lamps",
    [UI_MENU_SPLIT_COAT] = "coat",
    [UI_MENU_SPLIT_CAPE] = "cape",
    [UI_MENU_SPLIT_CLOAK] = "cloak",
    [UI_MENU_SPLIT_HOOD] = "hood",
    [UI_MENU_SPLIT_SHORT_PIPES] = "short pipes",
    [UI_MENU_SPLIT_LONG_PIPES] = "long pipes",
    [UI_MENU_SPLIT_BOTTOMS] = "bottoms",
    [UI_MENU_SPLIT_BIKINI] = "bikini",
    [UI_MENU_SPLIT_RIM] = "lower rim",
    [UI_MENU_SPLIT_WRAPS] = "wraps",
    [UI_MENU_SPLIT_UPPER] = "upper part",
    [UI_MENU_SPLIT_CHEST] = "chest armor",
    [UI_MENU_SPLIT_SHOULDERS] = "shoulder armor",
    [UI_MENU_SPLIT_SLEEVES] = "sleeves",
    [UI_MENU_SPLIT_GLOVES] = "gloves",
    [UI_MENU_SPLIT_COLLAR] = "collar",
    [UI_MENU_SPLIT_NECKLACE] = "necklace",
    [UI_MENU_SPLIT_ARMBANDS] = "armbands",
    [UI_MENU_SPLIT_BRA] = "bra",
    [UI_MENU_SPLIT_VEST] = "vest",
    [UI_MENU_SPLIT_SHIRT] = "shirt",
    [UI_MENU_SPLIT_SCARF] = "scarf",
    [UI_MENU_SPLIT_JEWELRY] = "jewelry",
    [UI_MENU_SPLIT_WINGS] = "wings",
    [UI_MENU_SPLIT_FUR] = "fur trim",
    [UI_MENU_SPLIT_BACK] = "back plate",
    [UI_MENU_SPLIT_POCKETS] = "pockets",
    [UI_MENU_SPLIT_HELMET] = "helmet",
    [UI_MENU_SPLIT_WREATH] = "wreath",
    [UI_MENU_SPLIT_FLAG] = "flag",
    [UI_MENU_SPLIT_VIOLIN] = "violin",
    [UI_MENU_SPLIT_FLOWERS] = "flowers",
    [UI_MENU_SPLIT_PATCHES] = "patches",
    [UI_MENU_SPLIT_FISHNET] = "fishnet",
    [UI_MENU_WARDROBE_PIN] = "ZL   Pin",
    [UI_MENU_WARDROBE_UNPIN] = "ZL   Unpin",
    [UI_MENU_WARDROBE_PINNED] = "Pinned:",
    [UI_MENU_WARDROBE_PIN_CLEAR] = "Hold ZL   Unpin all",
    [UI_MENU_WARDROBE_PIN_EQUIP] = "ZR   Equip",
    [UI_MENU_WARDROBE_PIN_SAVE] = "Hold ZR   Save as set",
    [UI_MENU_LOOK_TURN] = "Right stick   Turn",
    [UI_MENU_LOOK_MOVE] = "Left stick   Move",
    [UI_MENU_LOOK_ZOOM] = "ZL / ZR   Zoom",
    [UI_MENU_LOOK_WHOLE] = "X   Whole Link",
    [UI_MENU_LOOK_ITEM] = "X   Item",
    [UI_MENU_LOOK_COMPARE] = "Hold Y   What you wear",
    [UI_MENU_LOOK_RESET] = "R3   Reset",
    [UI_MENU_LOOK_KEEP] = "L3   Keep view",
    [UI_MENU_LOOK_BACK] = "B   Undo",
    [UI_MENU_WARDROBE_READ] = "Reading armor...",
    [UI_MENU_WARDROBE_HEAD] = "Head",
    [UI_MENU_WARDROBE_BODY] = "Body",
    [UI_MENU_WARDROBE_LEGS] = "Legs",
    [UI_MENU_ARMOR_BROWSER] = "New inventory screens",
    [UI_MENU_ARMOR_BROWSER_DESC] = "Replaces the pause inventory with full-screen layouts: a fitting room on the Armor tab (up and down pick head, body or legs, X shows whole outfits, Y finds an effect) and matching screens for weapons, bows, shields, materials, food, Zonai devices, key items and System with 3D item previews and in-place holding. R3 goes to the game's own grid and back.",
    [UI_MENU_GRP_INV_LOOK] = "Look of the inventory screens",
    [UI_MENU_INV_THEME] = "Inventory theme",
    [UI_MENU_INV_THEME_DESC] = "The colors of the new inventory screens. Light is dark text on near white. Same as this menu follows the Menu theme, your own menu colors included. Custom uses the three colors below.",
    [UI_MENU_INV_THEME_MENU] = "Same as this menu",
    [UI_MENU_INV_COL_PAGE_DESC] = "What lies behind the lists and the world around Link. A change switches the theme to Custom.",
    [UI_MENU_INV_COL_TEXT_DESC] = "Names, numbers, signs and buttons. Keep it far lighter or far darker than the background.",
    [UI_MENU_INV_COL_ACCENT_DESC] = "Stars, effect levels and the arrows beside Link.",
    [UI_MENU_INV_BG_DESC] = "A picture of your own behind Link and the items on the new inventory screens. Put PNG, JPG, BMP or TGA files in the backgrounds folder next to totk.exe, press Reload list, then pick one here.",
    [UI_MENU_INV_BG_FADE] = "Fade the picture",
    [UI_MENU_INV_BG_FADE_DESC] = "How far the picture fades into the theme's background color. Raise it when the text is hard to read.",
    [UI_MENU_ARMOR_CLEAR_SEARCH] = "Clear search",
    [UI_MENU_ARMOR_FIND] = "Find armor",
    [UI_MENU_ARMOR_FIND_DESC] = "Type a name, series, actor or effect.",
    [UI_MENU_ARMOR_COMPLETE] = "Complete sets only",
    [UI_MENU_ARMOR_COMPLETE_DESC] = "Show series with a recognized head, body and leg piece.",
    [UI_MENU_ARMOR_PIN] = "Favorite",
    [UI_MENU_ARMOR_PIN_DESC] = "Keep this row at the top for this profile.",
    [UI_MENU_ARMOR_LOADING] = "Waiting for armor data. Resume play after loading a save, then reopen Inventory+.",
    [UI_MENU_ARMOR_COUNT] = "%d / %d armor slots used   ·   %d complete series   ·   %d results",
    [UI_MENU_ARMOR_PAGE] = "Page",
    [UI_MENU_ARMOR_PAGE_DESC] = "Use left and right to browse the results.",
    [UI_MENU_ARMOR_EXPAND] = "Expand or collapse this row. Pieces appear in head, body and leg order. A dash means no recognized piece.",
    [UI_MENU_ARMOR_ERROR] = "Could not save armor favorites.",
    [UI_MENU_FUSE_HIDE_WEAPON] = "Hide what is fused to weapons",
    [UI_MENU_FUSE_HIDE_WEAPON_DESC] = "The weapon in Link's hand or on his back keeps its own look; the fused material still "
                                      "gives its power and effects. Magic rods keep showing their gem. Off by default. Game "
                                      "versions 1.2.1 and 1.4.3.",
    [UI_MENU_FUSE_HIDE_SHIELD] = "Hide what is fused to shields",
    [UI_MENU_FUSE_HIDE_SHIELD_DESC] = "Link's shield keeps its own look; what is fused to it still works. Off by default. "
                                      "Game versions 1.2.1 and 1.4.3.",
    [UI_MENU_DOCK_GRP_READOUTS] = "Extra readouts",
    [UI_MENU_TAB_ACTORS] = "Actors",
    [UI_MENU_ACTOR_WATCHER] = "Actor watcher",
    [UI_MENU_ACTOR_WATCHER_DESC] = "A live list of everything the game has loaded around Link, on the Actors page: enemies, people, animals, weapons, items and objects, with their distance and health. Pick one to follow it on the screen, freeze it, hide it, move it or delete it. Off by default. Game versions 1.2.1 and 1.4.3.",
    [UI_MENU_ACTORS_FIND] = "Search by name",
    [UI_MENU_ACTORS_ALL] = "All types",
    [UI_MENU_ACTORS_ENEMIES] = "Enemies",
    [UI_MENU_ACTORS_PEOPLE] = "People",
    [UI_MENU_ACTORS_ANIMALS] = "Animals",
    [UI_MENU_ACTORS_GEAR] = "Weapons and armor",
    [UI_MENU_ACTORS_ITEMS] = "Items",
    [UI_MENU_ACTORS_ZONAI] = "Zonai devices",
    [UI_MENU_ACTORS_OBJECTS] = "Objects",
    [UI_MENU_ACTORS_OTHER] = "Other",
    [UI_MENU_ACTORS_COUNT] = "%d of %d actors",
    [UI_MENU_ACTORS_COL_NAME] = "Name",
    [UI_MENU_ACTORS_COL_DISTANCE] = "Distance",
    [UI_MENU_ACTORS_COL_TYPE] = "Type",
    [UI_MENU_ACTORS_COL_HEALTH] = "Health",
    [UI_MENU_ACTORS_PICK_ONE] = "Pick an actor from the list to follow it on the screen and to change it.",
    [UI_MENU_ACTORS_GONE] = "This actor is no longer loaded.",
    [UI_MENU_ACTORS_PLACE] = "X %.1f  Y %.1f  Z %.1f, %.1f m from Link",
    [UI_MENU_ACTORS_LET_GO] = "Stop following",
    [UI_MENU_ACTORS_IS_LINK] = "Link and the gear he carries cannot be changed here.",
    [UI_MENU_ACTORS_LIFE_SET] = "Set health",
    [UI_MENU_ACTORS_LIFE_FULL] = "Full health",
    [UI_MENU_ACTORS_LIFE_STAGED] = "The health of this boss cannot be changed: its fight goes by stages and could get stuck.",
    [UI_MENU_ACTORS_LIFE_WAITS] = "Happens as soon as the game moves this actor again.",
    [UI_MENU_ACTORS_KILL] = "Kill",
    [UI_MENU_ACTORS_KILL_NOTE] = "It is defeated as in a fight: it falls and leaves its drops.",
    [UI_MENU_ACTORS_KILL_EYE] = "Only destroying its eye defeats this one.",
    [UI_MENU_ACTORS_FREEZE] = "Freeze",
    [UI_MENU_ACTORS_HIDE] = "Hide",
    [UI_MENU_ACTORS_DELETE] = "Delete",
    [UI_MENU_ACTORS_DELETE_NOTE] = "Takes it out of the world. The game may place it again when you come back later.",
    [UI_MENU_ACTORS_MOVE] = "Move to",
    [UI_MENU_ACTORS_MOVE_THERE] = "Move it there",
    [UI_MENU_ACTORS_PLACE_NOW] = "Fill in where it is now",
    [UI_MENU_ACTORS_TO_LINK] = "Bring it to Link",
    [UI_MENU_ENEMY_HEALTH] = "Enemy health",
    [UI_MENU_ENEMY_HEALTH_DESC] = "Shows the health of every enemy near Link above its head, as a bar, as numbers or both. It also shows through walls. Off by default. Game versions 1.2.1 and 1.4.3.",
    [UI_MENU_READOUT_BAR] = "Bar",
    [UI_MENU_READOUT_NUMBER] = "Numbers",
    [UI_MENU_READOUT_BOTH] = "Bar and numbers",
    [UI_MENU_ENEMY_HEALTH_RANGE] = "Enemy health distance",
    [UI_MENU_ENEMY_HEALTH_RANGE_DESC] = "How far from Link an enemy may be for its health to show, in metres.",
    [UI_MENU_DAMAGE_METER] = "Damage per second",
    [UI_MENU_DAMAGE_METER_DESC] = "During a fight, shows how much health enemies near Link lose per second, with the total and the last hit. It goes away five seconds after the last hit. Off by default. Game versions 1.2.1 and 1.4.3.",
    [UI_HUD_DAMAGE_UNIT] = "per second",
    [UI_HUD_DAMAGE_TOTAL] = "%.0f total, last %d",
    [UI_MENU_STAMINA_BAR] = "Stamina bar",
    [UI_MENU_STAMINA_BAR_DESC] = "Always shows Link's stamina at the left of the screen, as a bar, as numbers or both. One full wheel is 100; extra yellow stamina is shown apart. The game's own wheel stays. Off by default. Game versions 1.2.1 and 1.4.3.",
    [UI_MENU_DURABILITY_HUD] = "Durability always visible",
    [UI_MENU_DURABILITY_HUD_DESC] = "Always shows the uses left on the weapon, bow and shield Link carries. Off by default. Game versions 1.2.1 and 1.4.3.",
    [UI_HUD_WEAPON] = "Weapon",
    [UI_HUD_BOW] = "Bow",
    [UI_HUD_SHIELD] = "Shield",
    [UI_MENU_AUTO_ATTACH] = "Auto-attach to arrows",
    [UI_MENU_AUTO_ATTACH_DESC] = "After a shot, puts the material you last attached on the next arrow too. Every arrow "
                                 "still uses one from your pouch. Press A while aiming to take it off or put it on again. "
                                 "Pick another material to switch. It also stops when you run out. Off by default. Game versions 1.2.1 and 1.4.3.",
    [UI_MENU_DURABILITY_MULT] = "Weapon durability",
    [UI_MENU_DURABILITY_MULT_DESC] = "Weapons, bows and shields wear out this many times slower and still break; 1× is the "
                                     "game's wear. Each item keeps its own count: at 1.5× it loses two uses every three "
                                     "hits, at 3× one. Applies at the next hit; the maximum uses stay the game's. Game "
                                     "versions 1.2.1 and 1.4.3; hidden with infinite durability on.",
    [UI_MENU_SWORD_RECHARGE] = "Master Sword recharge",
    [UI_MENU_SWORD_RECHARGE_DESC] = "How many seconds the Master Sword needs to get its energy back after it runs out. "
                                     "600 is the game's ten minutes. Move the slider, or type the exact number of "
                                     "seconds. A shorter time also applies to a recharge that is already running. Game "
                                     "versions 1.2.1 and 1.4.3.",
    [UI_MENU_ARMOR_SETS] = "Armor sets",
    [UI_MENU_FULL_SET_BONUS] = "Set bonus needs",
    [UI_MENU_FULL_SET_BONUS_DESC] = "How far each of the three pieces of a set must be upgraded for its set bonus. The "
                                    "game asks two stars on every piece; one star or no upgrade make it easier. Takes "
                                    "effect when the game starts again.",
    [UI_MENU_FULL_SET_BONUS_GAME] = "2 stars (game)",
    [UI_MENU_FULL_SET_BONUS_STAR1] = "1 star",
    [UI_MENU_FULL_SET_BONUS_ANY] = "No upgrade",
    [UI_MENU_ARMOR_SETS_DESC] = "Saves what Link wears as one of up to 50 sets. Sets 1 to 9 are the quick sets: one "
                                "key puts the next of them on (Controls, Keybinds: Next armor set, Previous "
                                "outfit), with no menu; the others are worn from here. The sets list shows "
                                "each set's defense, its effects and set bonus, and pieces no longer in the inventory. "
                                "A set can go on by itself in the Depths and come off again when Link leaves. Kept "
                                "in the profile folder (armor-sets.txt). Game versions 1.2.1 and 1.4.3.",
    [UI_MENU_ARMOR_PICK] = "Set",
    [UI_MENU_ARMOR_PICK_DESC] = "A: change this set in the rows below. Move it up or down (the top or left face "
                                "button, Ctrl+Up / Ctrl+Down, the arrows): sets 1 to 9 are the quick sets the "
                                "next-set key steps through.",
    [UI_MENU_ARMOR_NEW] = "Save current outfit as a new set",
    [UI_MENU_ARMOR_NEW_DESC] = "Stores the head, body and legs Link wears now in the first empty set.",
    [UI_MENU_ARMOR_FULL] = "All 50 sets are used: clear one to save another.",
    [UI_MENU_ARMOR_QUICK_GROUP] = "Quick sets (next-set key)",
    [UI_MENU_ARMOR_MORE_GROUP] = "More sets",
    [UI_MENU_ARMOR_SELECTED] = "Set %d: %s",
    [UI_MENU_ARMOR_SET_FMT] = "Set %d",
    [UI_MENU_ARMOR_EMPTY] = "empty",
    [UI_MENU_ARMOR_SAVE] = "Save current outfit",
    [UI_MENU_ARMOR_SAVE_DESC] = "Stores the head, body and legs Link wears now in this set, replacing what it held.",
    [UI_MENU_ARMOR_WEAR] = "Wear this set",
    [UI_MENU_ARMOR_WEAR_DESC] = "Puts the set on when the menu closes. A piece no longer in the inventory is left as it is.",
    [UI_MENU_ARMOR_NAME] = "Name",
    [UI_MENU_ARMOR_NAME_DESC] = "A name of your own for the set: type it and press Enter; an empty name goes back to the "
                                "one the pieces give (the body piece's name when all three are of one series).",
    [UI_MENU_ARMOR_AUTO] = "Wear automatically",
    [UI_MENU_ARMOR_AUTO_DESC] = "Puts the set on by itself while that lasts (in the Depths or at night from 21:00 to "
                                "5:00), and the outfit he wore before back on when it ends, unless you changed clothes "
                                "in between. When both apply, the Depths come first.",
    [UI_MENU_ARMOR_AUTO_NEVER] = "Never",
    [UI_MENU_ARMOR_AUTO_DEPTHS] = "In the Depths",
    [UI_MENU_ARMOR_AUTO_COLD] = "In the cold",
    [UI_MENU_ARMOR_AUTO_HOT] = "In the heat",
    [UI_MENU_ARMOR_AUTO_NIGHT] = "At night",
    [UI_MENU_ARMOR_CLEAR] = "Clear this set",
    [UI_MENU_ARMOR_CLEAR_DESC] = "Empties the set: its pieces, name and automatic wearing.",
    [UI_MENU_ARMOR_NEXT_KEY] = "Next armor set",
    [UI_MENU_ARMOR_NEXT_KEY_DESC] = "Puts the next saved armor set on and shows the sets for a moment (Inventory+: Armor).",
    [UI_MENU_ARMOR_PREV_KEY] = "Previous armor set",
    [UI_MENU_ARMOR_PREV_KEY_DESC] = "Puts the saved armor set before this one on: like Next armor set, in reverse order.",
    [UI_MENU_ARMOR_PREV_PAD] = "Previous armor set (controller)",
    [UI_MENU_ARMOR_PREV_PAD_DESC] = "The button combination that puts the previous saved armor set on. The game does not "
                                    "see the buttons while they are held together.",
    [UI_MENU_ARMOR_BACK_KEY] = "Previous outfit",
    [UI_MENU_ARMOR_BACK_KEY_DESC] = "Puts back the outfit Link wore before the last armor set change; pressed again, "
                                    "swaps back.",
    [UI_MENU_ARMOR_NEXT_PAD] = "Next armor set (controller)",
    [UI_MENU_ARMOR_NEXT_PAD_DESC] = "The button combination that puts the next saved armor set on. The game does not "
                                    "see the buttons while they are held together.",
    [UI_MENU_ARMOR_BACK_PAD] = "Previous outfit (controller)",
    [UI_MENU_ARMOR_BACK_PAD_DESC] = "The button combination that puts back the outfit worn before the last armor set "
                                    "change.",
    [UI_MENU_ARMOR_DEFENSE] = "Defense %d",
    [UI_MENU_ARMOR_MISSING] = "not in the inventory",
    [UI_MENU_ARMOR_BONUS] = "Set bonus",
    [UI_MENU_ARMOR_SAVED] = "Outfit saved to set %.0f",
    [UI_MENU_ARMOR_SAVE_NONE] = "No armor worn to save; set %.0f is unchanged",
    [UI_MENU_ARMOR_NONE_SAVED] = "No armor sets saved yet (Inventory+: Armor)",
    [UI_MENU_ARMOR_BACK_NONE] = "No earlier outfit to go back to",
    [UI_MENU_ARMOR_FX_COLD] = "Cold resistance", [UI_MENU_ARMOR_FX_HEAT] = "Heat resistance",
    [UI_MENU_ARMOR_FX_FLAME] = "Flame guard", [UI_MENU_ARMOR_FX_SHOCK] = "Shock resistance",
    [UI_MENU_ARMOR_FX_FREEZE] = "Unfreezable", [UI_MENU_ARMOR_FX_STEALTH] = "Stealth up",
    [UI_MENU_ARMOR_FX_ATTACK] = "Attack up", [UI_MENU_ARMOR_FX_ATTACK_HOT] = "Attack up in the heat",
    [UI_MENU_ARMOR_FX_ATTACK_COLD] = "Attack up in the cold", [UI_MENU_ARMOR_FX_ATTACK_STORM] = "Attack up in storms",
    [UI_MENU_ARMOR_FX_ATTACK_BONE] = "Bone weapon attack up", [UI_MENU_ARMOR_FX_SWIM] = "Swim speed up",
    [UI_MENU_ARMOR_FX_SWIM_DASH] = "Swim dash stamina up", [UI_MENU_ARMOR_FX_CLIMB] = "Climb speed up",
    [UI_MENU_ARMOR_FX_CLIMB_JUMP] = "Climb jump stamina up", [UI_MENU_ARMOR_FX_GLOOM] = "Gloom resistance",
    [UI_MENU_ARMOR_FX_NIGHT_SPEED] = "Night speed up", [UI_MENU_ARMOR_FX_GLOW] = "Glow",
    [UI_MENU_ARMOR_FX_DISGUISE] = "Disguise", [UI_MENU_ARMOR_FX_SLIP] = "Slip resistance",
    [UI_MENU_ARMOR_FX_SAND] = "Sand speed up", [UI_MENU_ARMOR_FX_SNOW] = "Snow speed up",
    [UI_MENU_ARMOR_FX_FALL] = "No fall damage", [UI_MENU_ARMOR_FX_BEAM] = "Master Sword beam up",
    [UI_MENU_ARMOR_FX_CHARGE] = "Charge attack stamina up", [UI_MENU_ARMOR_FX_BATTERY] = "Zonai charge up",
    [UI_MENU_ARMOR_FX_DIVE] = "Diving up", [UI_MENU_ARMOR_FX_SAGE] = "Sage's power up",
    [UI_MENU_ARMOR_FX_RUPEE] = "Rupee padding",
    [UI_MENU_MAP_TRAVEL] = "Travel to map stamps",
    [UI_MENU_MAP_TRAVEL_DESC] = "On the map, hold the left stick click (Left Ctrl) and press A on a stamp or pin to "
                                "fast-travel there, as to a shrine. Link is set down on the ground below it: the top of "
                                "a sky island, the surface, or the Depths floor, by the stamp's map layer. A alone keeps "
                                "the stamp menu. Game version 1.2.1.",
    [UI_MENU_MAP_FOG] = "Fog of war on the map",
    [UI_MENU_MAP_FOG_DESC] = "Darkens the parts of the Purah Pad's map you have never been near, also where a Skyview "
                             "Tower has already revealed them. Going there clears the fog. It follows the Hero's Path "
                             "of the save you play, so places you visited before are clear from the start. Higher is "
                             "darker; 0 is off.",
    [UI_MENU_MAP_ZGW_CHESTS] = "ZGW chests on the map",
    [UI_MENU_MAP_ZGW_CHESTS_DESC] = "Shows a chest on the Purah Pad's map at each of ZGW's own chests you have opened, "
                                    "on the layer it is on. Chests you have not opened stay hidden. Nothing is written "
                                    "to your save.",
    [UI_MENU_MAP_ZGW_CHESTS_NO_LIST] = "Needs the ZGW chest list from the companion: open the companion's Map tab once "
                                       "with your ZGW chosen as its source, then come back here.",
    [UI_MENU_MAP_HINTS] = "Map hints",
    [UI_MENU_MAP_HINTS_DESC] = "Hold D-pad Down on the Purah Pad's map to see what you have not found yet, with a count for "
                               "the region. Areas: a circle around each place. Exact: a dot on it. Only regions whose "
                               "Skyview Tower is active are shown. A short press of D-pad Down still changes the layer.",
    [UI_MENU_MAP_HINTS_NO_LIST] = "Needs the list of places from the companion: open the companion's Map tab once, then "
                                  "come back here.",
    [UI_MENU_MAP_HINTS_OFF] = "Off",
    [UI_MENU_MAP_HINTS_FUZZY] = "Areas",
    [UI_MENU_MAP_HINTS_EXACT] = "Exact",
    [UI_MENU_MAP_HINTS_KOROKS] = "Koroks",
    [UI_MENU_MAP_HINTS_SHRINES] = "Shrines",
    [UI_MENU_MAP_HINTS_CAVES] = "Caves and wells",
    [UI_MENU_MAP_HINTS_BOSSES] = "Mini-bosses",
    [UI_MENU_MAP_HINTS_CHESTS] = "Chests",
    [UI_MENU_MAP_HINTS_KIND_DESC] = "Whether the map hints show these places and count them.",
    [UI_MENU_MAP_HINTS_COMPLETE] = "All found",
    [UI_MENU_SENSOR_KOROKS] = "Sensor: Koroks",
    [UI_MENU_SENSOR_KOROKS_DESC] = "The Purah Pad's sensor reacts to Koroks you have not found yet. Also: to the nearest of "
                                   "them or your own target, whichever is closer. Only: to Koroks and nothing else. The "
                                   "sensor has to be unlocked and switched on in the game.",
    [UI_MENU_SENSOR_KOROKS_ALSO] = "Also",
    [UI_MENU_SENSOR_KOROKS_ONLY] = "Only",
    [UI_MENU_SENSOR_SHRINES] = "Sensor: shrines too",
    [UI_MENU_SENSOR_SHRINES_DESC] = "The Purah Pad's sensor keeps reacting to shrines you have not found yet while it is set "
                                    "to something else.",
    [UI_MENU_QUICK_TRAVEL] = "Quick fast travel",
    [UI_MENU_QUICK_TRAVEL_DESC] = "Shortens the animations of a fast travel: Link leaves and arrives in about a second "
                                  "each instead of about five. The loading in between stays the same.",
    [UI_MENU_MIRROR_WORLD] = "Mirrored world",
    [UI_MENU_MIRROR_WORLD_DESC] = "All of Hyrule is mirrored: what was left is now right, also on the map and the minimap. "
                                  "The sticks, the mouse and motion aiming follow the picture, and texts and menus stay "
                                  "readable. Frame generation pauses while this is on.",
    [UI_MENU_SKIP_BLOOD_MOON] = "Skip the Blood Moon cutscene",
    [UI_MENU_SKIP_BLOOD_MOON_DESC] = "The Blood Moon still brings enemies back, but its cutscene is left out. The "
                                     "screen still goes black while the game reloads the world, as it does after the cutscene.",
    [UI_MENU_QOL_DESCEND] = "Descend",
    [UI_MENU_QOL_DESCEND_DESC] = "While aiming Ascend, click the left stick to aim down instead: under a roof, a "
                                 "floor or the ground, a green marker shows where Link comes out, and A goes there "
                                 "(Depths over a route down to the Depths). Game versions 1.2.1 and 1.4.3. Off is "
                                 "vanilla Ascend. Based on Ultimate Ascend (MIT).",
    [UI_MENU_QOL_DESCEND_BY_MOD] = "Off: the mod %s changes the same game code, so the built-in Descend stays off while "
                                   "that mod is on. Turn the mod off under Mods and restart to use Descend.",
    [UI_MENU_QOL_DESCEND_NO_DATA] = "Off: the built-in Descend could not store its data in the game's code at start "
                                    "(totk.log says why), so it stays off.",
    [UI_MENU_QOL_DESCEND_NO_VERSION] = "Not available: the built-in Descend is built for game versions 1.2.1 and 1.4.3 only.",
    [UI_DESCEND_PROMPT] = "Descend",

    [UI_MENU_COORDS] = "Link coordinates",
    [UI_MENU_COORDS_DESC] = "The live player position (x, y, z) in the top left corner, refreshed five times a second; made for live view support in the updated ZGW companion app map editions. Off hides it.",
    [UI_MENU_COORDS_FEED] = "Coordinates feed",
    [UI_MENU_COORDS_FEED_DESC] = "Writes the live player position (x, y, z) five times a second to live-position.json in the port's local app data folder (TotK Recomp under LocalAppData on Windows), for the updated ZGW companion app map editions' Live tab. Nothing is drawn on screen; leave Link coordinates off for a clean picture. Changes while the game runs.",

    [UI_MENU_LOD_BIAS] = "Texture LOD bias",
    [UI_MENU_LOD_BIAS_DESC] = "Mip bias added on top of the game's own for every texture sampler: negative values pick a sharper (higher-detail) mip, so ground, walls and distant surfaces stay crisp but can shimmer; positive values soften them. Clamped to the GPU's maximum bias. 0 leaves the game's own bias.",
    [UI_MENU_CHOOSE] = "Choose",
    [UI_RES_FALLBACK] = "Resolution: this shape needs its HUD layout; the game draws 16:9 with bars.",

    [UI_MENU_PLAY_TIME] = "Play time",
    [UI_MENU_PLAY_TIME_DESC] = "How long you have played, all sessions together. It counts while the game's window is "
                               "in front and the game is drawing. Stored as playtime.txt in the profile folder, "
                               "beside your saves.",
    [UI_MENU_PLAY_TIME_HM] = "%llu h %02u min", [UI_MENU_PLAY_TIME_SESSION] = "this run: %s",
    [UI_MENU_COOP_CHARACTER] = "Character",
    [UI_MENU_COOP_CHARACTER_DESC] = "Who you play as. The game draws the character in Link's place, with your weapons, "
                                    "armour bonuses and moves working as usual (she keeps her own outfit). A new choice "
                                    "applies when you restart the game. In online co-op the other players see you as her too.",
    [UI_MENU_COOP_CHARACTER_DRESS] = "Zelda (royal dress)",
    [UI_MENU_TAB_ONLINE] = "Online",
    [UI_MENU_COOP_PAGE_ROOM] = "Room",
    [UI_MENU_COOP_PAGE_PLAYERS] = "Players",
    [UI_MENU_COOP_PAGE_YOU] = "You",
    [UI_MENU_COOP_PAGE_VOICE] = "Voice chat",
    [UI_MENU_COOP_PAGE_TOGETHER] = "Playing together",
    [UI_MENU_COOP_PAGE_TRADING] = "Trading",
    [UI_MENU_COOP_PAGE_CONNECTION] = "Connection",
    [UI_MENU_COOP_GRP_IN_ROOM] = "In this room",
    [UI_MENU_COOP_GRP_SPEAKING] = "Your microphone",
    [UI_MENU_COOP_GRP_LISTENING] = "Hearing the others",
    [UI_MENU_COOP_GRP_SHARED] = "Shared by everyone",
    [UI_MENU_COOP_GRP_BETWEEN] = "Between players",
    [UI_MENU_COOP_NOBODY] = "The other players show up here once you are in a room together.",
    [UI_MENU_GRP_COOP_EMOTES] = "Emotes",
    [UI_MENU_COOP_MODE] = "Co-op mode",
    [UI_MENU_COOP_MODE_DESC] = "Off plays normal single player. Host starts a co-op session inside this game for up to 7 "
                               "guests. Join connects to a host or a standalone co-op server. Takes effect at the next start.",
    [UI_MENU_COOP_MODE_OFF] = "Off",
    [UI_MENU_COOP_MODE_HOST] = "Host",
    [UI_MENU_COOP_MODE_JOIN] = "Join",
    [UI_MENU_COOP_BROKER] = "Room broker",
    [UI_MENU_COOP_BROKER_DESC] = "Enter the same trusted broker as your friends (hostname or IPv4, optional :port, default 5580). "
                                 "Hosting publishes a code after restart. Leave blank for direct play. Turn off local-only hosting first.",
    [UI_MENU_COOP_ROOM_CODE] = "Room code",
    [UI_MENU_COOP_ROOM_CODE_DESC] = "Join with a code like HYRULE-4829 instead of the server address. When hosting with a broker, "
                                    "leave blank to generate one or request a code. Share the active code and a strong room password privately.",
    [UI_MENU_COOP_CLEAR_CODE] = "Clear room code",
    [UI_MENU_COOP_CLEAR_CODE_DESC] = "Join by address or let the broker choose a code when hosting. Restart to apply.",
    [UI_MENU_COOP_CLEAR_BROKER] = "Use direct play",
    [UI_MENU_COOP_CLEAR_BROKER_DESC] = "Clear the saved broker and room code. Restart to play by address only.",
    [UI_MENU_GFX_PRESET] = "Graphics preset",
    [UI_MENU_GFX_PRESET_DESC] = "One-click quality tier from Potato (for weak PCs and iGPUs) through Original, High, and Savage, plus a PC Handheld tier. Changing resolution, shadow map size, or draw distance applies after a restart.",
    [UI_MENU_GFX_PRESET_POTATO] = "Potato",
    [UI_MENU_GFX_PRESET_LOW] = "Low",
    [UI_MENU_GFX_PRESET_ORIGINAL] = "Original",
    [UI_MENU_GFX_PRESET_HIGH] = "High",
    [UI_MENU_GFX_PRESET_SAVAGE] = "Savage",
    [UI_MENU_GFX_PRESET_HANDHELD] = "PC Handheld",
    [UI_MENU_GFX_PRESET_CUSTOM] = "Custom",
    [UI_MENU_GFX_PRESET_OWN] = "Your own settings",
    [UI_MENU_GFX_PRESET_PENDING] = "not applied yet",
    [UI_MENU_GFX_PRESET_APPLY] = "Apply this choice",
    [UI_MENU_GFX_PRESET_APPLY_DESC] = "Changes the settings below after you confirm it.",
    [UI_MENU_GFX_PRESET_CONFIRM] = "Apply this graphics preset? It changes (now in brackets):",
    [UI_MENU_GFX_PRESET_KEPT] = "The settings from before your first preset are kept.\nChoose “Your own settings” in the same list to get them back.",
    [UI_MENU_GFX_PRESET_YES] = "Apply",
    [UI_MENU_GFX_PRESET_APPLIED] = "Graphics settings applied",
    [UI_MENU_LOW_RAM] = "Use less RAM",
    [UI_MENU_LOW_RAM_DESC] = "Saves about 0.8 GB of video memory (the PC's own memory on integrated GPUs) by packing decoded ASTC textures as BC3, avoiding shadow pool copies, and capping optional texture heap growth. Applies after a restart.",
    [UI_MENU_DISTANCE_FADE] = "Smooth distance fade-in",
    [UI_MENU_DISTANCE_FADE_DESC] = "Fades newly appearing distant scenery objects in smoothly over about a second instead of popping in abruptly. Useful with higher draw distances. Applies at once.",
    [UI_MENU_GTAO_HALF_RES] = "Half-resolution XeGTAO",
    [UI_MENU_GTAO_HALF_RES_DESC] = "Traces ambient occlusion at half resolution and upsamples with a depth-aware bilateral filter. Uses a little over half of the GPU time with a nearly identical look. Applies at once.",
    [UI_MENU_GRP_COLORBLIND] = "Colour-vision filter",
    [UI_MENU_COLORBLIND_MODE] = "Colour-vision mode",
    [UI_MENU_COLORBLIND_MODE_DESC] = "Daltonization filter for Protanopia, Deuteranopia, or Tritanopia. Applies to the 3D scene and game HUD in both SDR and HDR with no extra pass, leaving the F1 menu and Purah Pad photos untouched. Applies at once.",
    [UI_MENU_CB_OFF] = "Off",
    [UI_MENU_CB_PROTANOPIA] = "Protanopia (red-blind)",
    [UI_MENU_CB_DEUTERANOPIA] = "Deuteranopia (green-blind)",
    [UI_MENU_CB_TRITANOPIA] = "Tritanopia (blue-blind)",
    [UI_MENU_COLORBLIND_STRENGTH] = "Colour-vision strength",
    [UI_MENU_COLORBLIND_STRENGTH_DESC] = "Strength of the colour-vision correction filter, from 10 to 100%. Applies at once.",
    [UI_MENU_DEBAND] = "Debanding",
    [UI_MENU_DEBAND_DESC] = "Smooths colour banding in skies, fog, and gradients while preserving crisp edges. Works in both SDR and HDR. Applies at once.",
    [UI_MENU_GRP_RETRO] = "Retro screen filters",
    [UI_MENU_RETRO_FILTER] = "Screen filter",
    [UI_MENU_RETRO_FILTER_DESC] = "Optional retro display filter over the finished picture: CRT scanlines and phosphor mask, handheld LCD subpixel grid, crisp pixelate mosaic, or red/cyan 3D anaglyph. Applies at once.",
    [UI_MENU_RETRO_CRT] = "CRT",
    [UI_MENU_RETRO_LCD] = "Handheld LCD",
    [UI_MENU_RETRO_PIXELATE] = "Pixelate",
    [UI_MENU_RETRO_ANAGLYPH] = "Red/Cyan 3D Anaglyph",
    [UI_MENU_RETRO_STRENGTH] = "Filter strength",
    [UI_MENU_RETRO_STRENGTH_DESC] = "Intensity of the active retro screen filter, from 0 to 100%. Applies at once.",
    [UI_MENU_FPS_240] = "240 FPS",
    [UI_MENU_FPS_360] = "360 FPS",
    [UI_MENU_FPS_UNCAPPED] = "Uncapped",
    [UI_MENU_FPS_PANIC_KEY] = "30 FPS panic cap key",
    [UI_MENU_FPS_PANIC_KEY_DESC] = "Temporarily caps the frame rate to 30 FPS for finicky physics moments; press again to restore the previous limit. Unbound by default.",
    [UI_MENU_FPS_PANIC_PAD] = "30 FPS panic cap button",
    [UI_MENU_FPS_PANIC_PAD_DESC] = "Gamepad button or combo that temporarily caps the frame rate to 30 FPS and restores the previous limit on a second press.",
    [UI_MENU_SAVE_MANUAL_HISTORY] = "Retain manual saves",
    [UI_MENU_SAVE_MANUAL_HISTORY_DESC] = "Keep a copy of every unique manual save in a -manual-history archive beside the save folder, separate from rotating autosaves. No copy is deleted on its own, and each takes about 3 MB.",
    [UI_MENU_SAVE_HISTORY_PICK] = "Manual save history",
    [UI_MENU_SAVE_HISTORY_PICK_DESC] = "Choose an archived manual checkpoint from the -manual-history folder.",
    [UI_MENU_SAVE_HISTORY_LOAD] = "Load selected checkpoint",
    [UI_MENU_SAVE_HISTORY_LOAD_DESC] = "Load the chosen archived manual checkpoint through the game's normal load screen without overwriting your slots.",
    [UI_MENU_SAVE_HISTORY_EMPTY] = "No archived manual saves yet.",
    [UI_MENU_RTL_TEXT] = "Right-to-left (Arabic / Hebrew) text",
    [UI_MENU_RTL_TEXT_DESC] = "Enable user-supplied Arabic or Hebrew text packs in lang/ar/romfs or lang/he/romfs beside totk.exe and load RTL glyphs for the menu. Restart to apply.",
    [UI_MENU_COOP_HOST] = "Server address",
    [UI_MENU_COOP_HOST_DESC] = "IPv4 address or hostname of the host or co-op server to join (for example 127.0.0.1 or a "
                               "Tailscale address). Takes effect at the next start.",
    [UI_MENU_COOP_LIMIT] = "Player limit",
    [UI_MENU_COOP_LIMIT_DESC] = "How many can play in the room you host, you included. 2 to 4 is recommended. 5 and 6 are experimental: they need more of the host's internet, and everyone's game has more to draw. 7 and 8 are very experimental: expect lower frame rates and more delay, above all in one place and with a 4K texture pack. The host should have this much upload free: 4 Mbit/s for 3 players, 8 for 4, 12 for 5, 16 for 6, 24 for 7 and 32 for 8. The world is loaded around the 3 friends nearest to you; one farther away is a name and a sign on the map. Only the host sets this. Takes effect at the next start.",
    [UI_MENU_COOP_FAR_AREAS] = "Far loaded areas",
    [UI_MENU_COOP_FAR_AREAS_DESC] = "How many far-away friends keep the world loaded around them on this PC (0 to 3, default 3). Lower this to 1 or 0 for less RAM use and fewer streaming stutters, especially with a 4K texture pack or larger groups. Players outside a loaded area still show as a name and map marker until they come near. Takes effect at the next start.",
    [UI_MENU_COOP_PORT] = "Port",
    [UI_MENU_COOP_PORT_DESC] = "The port for hosting or joining a co-op session (default 5578), TCP and UDP. Movement and voice go by UDP where it gets through, which is smoother on a bad connection; without it everything goes by TCP. Takes effect at the next start.",
    [UI_MENU_COOP_PASSWORD] = "Room password",
    [UI_MENU_COOP_PASSWORD_DESC] = "Use a long, unique password to verify both sides of the encrypted connection. Leave empty for an open room. Restart to apply.",
    [UI_MENU_COOP_PASSWORD_CLEAR] = "Clear room password",
    [UI_MENU_COOP_PASSWORD_CLEAR_DESC] = "Remove the saved room password so the session accepts players without one.",
    [UI_MENU_COOP_LOCAL_ONLY] = "Local-only host (127.0.0.1)",
    [UI_MENU_COOP_LOCAL_ONLY_DESC] = "When hosting, listen only on 127.0.0.1 so only games on this PC can connect. Turn "
                                     "off for LAN or VPN play. Takes effect at the next start.",
    [UI_MENU_COOP_COLOR] = "Name color",
    [UI_MENU_COOP_COLOR_DESC] = "The color of your name and map marker in the other games. Pick it below, or enter six hex digits such as 58D5FF.",
    [UI_MENU_COOP_AUTO] = "Use automatic color",
    [UI_MENU_COOP_AUTO_DESC] = "Restore white text and a map marker based on your name.",
    [UI_MENU_COOP_CHAT] = "Room chat",
    [UI_MENU_COOP_CHAT_DESC] = "Enter a message and press Enter to send it to whoever you are talking to.",
    [UI_MENU_COOP_CHAT_KEY] = "Type a message",
    [UI_MENU_COOP_CHAT_KEY_DESC] = "Opens a line to type in while you play. Enter sends, Esc leaves. Works only while another player is in the room.",
    [UI_MENU_COOP_LOCAL_KEY] = "Local chat on/off",
    [UI_MENU_COOP_LOCAL_KEY_DESC] = "Text and voice reach only players within 60 m. Press again to talk to everyone.",
    [UI_MENU_COOP_PRIVATE_KEY] = "Private chat on/off",
    [UI_MENU_COOP_PRIVATE_KEY_DESC] = "Text and voice reach only one player. Each press picks the next player, and after the last one you talk to everyone again.",
    [UI_MENU_COOP_TEAM_KEY] = "Team chat on/off",
    [UI_MENU_COOP_TEAM_KEY_DESC] = "Text and voice reach only your team. Press again to talk to everyone.",
    [UI_MENU_COOP_QUICK_PAD] = "Ready-made messages button",
    [UI_MENU_COOP_QUICK_PAD_DESC] = "Gamepad combo that opens a short list of messages such as Help and Come here: up and down choose, A sends, B leaves. It goes to whoever you are talking to. Works only while another player is in the room.",
    [UI_MENU_COOP_LOCAL_PAD] = "Local chat button",
    [UI_MENU_COOP_PRIVATE_PAD] = "Private chat button",
    [UI_MENU_COOP_TEAM_PAD] = "Team chat button",
    [UI_MENU_COOP_TEAM] = "Team",
    [UI_MENU_COOP_TEAM_DESC] = "Players of the same team cannot hurt each other in duels. Your name and map marker take the team's color, and the team has its own chat.",
    [UI_MENU_COOP_TEAM_NONE] = "No team",
    [UI_MENU_COOP_TEAM_RED] = "Red",
    [UI_MENU_COOP_TEAM_BLUE] = "Blue",
    [UI_MENU_COOP_TEAM_GREEN] = "Green",
    [UI_MENU_COOP_TEAM_YELLOW] = "Yellow",
    [UI_MENU_COOP_MIC] = "Microphone",
    [UI_MENU_COOP_MIC_DESC] = "Voice input while holding Right Ctrl. If this microphone disconnects, transmission stops.",
    [UI_MENU_COOP_OUTPUT] = "Voice output",
    [UI_MENU_COOP_OUTPUT_DESC] = "Where you hear other players. Change game audio separately in Sound.",
    [UI_MENU_COOP_RESCUE] = "Teammate rescue (experimental)",
    [UI_MENU_COOP_RESCUE_DESC] = "Everyone in a player-hosted room must enable this. Stand within 3 m for 3 seconds to revive a fallen teammate within 30 seconds.",
    [UI_MENU_COOP_TRADING] = "Material trading (experimental)",
    [UI_MENU_COOP_TRADING_DESC] = "Everyone who trades must enable this. Offer stackable materials from your pouch, review the offer, and both players confirm before items move. Keep backups until this has been tested in your setup.",
    [UI_MENU_COOP_DUEL] = "Player duels (experimental)",
    [UI_MENU_COOP_DUEL_DESC] = "Other players' melee strikes and arrows hurt and knock back this Link; shields block. When you lose decides whether you can die. Both players must enable it to hit each other.",
    [UI_MENU_COOP_DUEL_END] = "When you lose",
    [UI_MENU_COOP_DUEL_END_DESC] = "What happens when another player takes your last heart. Hearts come back: nobody dies. Respawn: you fall, and stand up on the spot with full hearts. Death screen: you die, and Continue brings you to your last save's place with everything you found. This is your own choice: another player may have picked something else.",
    [UI_MENU_COOP_DUEL_END_HEARTS] = "Hearts come back",
    [UI_MENU_COOP_DUEL_END_RESPAWN] = "Respawn on the spot",
    [UI_MENU_COOP_DUEL_END_GAMEOVER] = "Death screen",
    [UI_COOP_YOU_LOST] = "YOU LOST",
    [UI_MENU_COOP_BUMP] = "Player bumping (experimental)",
    [UI_MENU_COOP_BUMP_DESC] = "Other players' copies block this Link so you can bump into each other. Both players must enable it for mutual bumping.",
    [UI_MENU_COOP_ARROWS] = "Arrows to other players",
    [UI_MENU_COOP_ARROWS_DESC] = "Point to teammates who are out of view, with their name and distance.",
    [UI_MENU_COOP_PROGRESS] = "Shared progress (experimental)",
    [UI_MENU_COOP_PROGRESS_DESC] = "Quests, shrines, Koroks, abilities and map marks done by one player count for all, with their rewards. It changes your save for good: back it up first. Everyone must enable it.",
    [UI_MENU_COOP_PARTY_HUD] = "Party HUD",
    [UI_MENU_COOP_PARTY_HUD_DESC] = "Show teammate hearts, distance and activity. Older players may have no health reading.",
    [UI_MENU_COOP_PING_HUD] = "Ping display",
    [UI_MENU_COOP_PING_HUD_DESC] = "Show every player's ping to the room during play, yours included, with a warning for high ping, lag spikes or a connection that stopped responding. Problems only stays hidden until something is wrong.",
    [UI_MENU_COOP_PING_OFF] = "Off",
    [UI_MENU_COOP_PING_PROBLEMS] = "Problems only",
    [UI_MENU_COOP_PING_ALWAYS] = "Always",
    [UI_MENU_COOP_PROXIMITY] = "Proximity voice",
    [UI_MENU_COOP_PROXIMITY_DESC] = "Fade incoming voices from 10 to 60 metres. Everyone still receives your transmission.",
    [UI_MENU_COOP_MIC_GAIN] = "Microphone gain",
    [UI_MENU_COOP_MIC_GAIN_DESC] = "Manual input gain in percent, applied before auto gain, compression and the limiter.",
    [UI_MENU_COOP_AGC] = "Auto gain",
    [UI_MENU_COOP_AGC_DESC] = "Adjust microphone gain toward a steady speech level. Helps quiet and loud microphones.",
    [UI_MENU_COOP_COMPRESSOR] = "Compressor",
    [UI_MENU_COOP_COMPRESSOR_DESC] = "Reduce loud peaks before the always-on limiter to keep speech even.",
    [UI_MENU_COOP_ACTIVATION] = "Voice activation",
    [UI_MENU_COOP_ACTIVATION_DESC] = "Open your mic during focused gameplay and transmit above the threshold. Off uses Right Ctrl only.",
    [UI_MENU_COOP_THRESHOLD] = "Voice threshold",
    [UI_MENU_COOP_THRESHOLD_DESC] = "Minimum average mic level as a percentage of full scale. Lower values pick up quieter sounds.",
    [UI_MENU_COOP_GATE] = "Background noise gate",
    [UI_MENU_COOP_GATE_DESC] = "Reduce quiet background audio between words. Uses the voice threshold.",
    [UI_MENU_COOP_VOICE] = "Voice chat",
    [UI_MENU_COOP_VOICE_DESC] = "Listen to the room and hold Right Ctrl during gameplay to talk. Use headphones.",
    [UI_MENU_COOP_NAME] = "Player name",
    [UI_MENU_COOP_NAME_DESC] = "Name shown above your character to the other players in the session.",
    [UI_CHAR_RESTART] = "Your character changes when you restart the game",
    [UI_MENU_MODS_BUILTIN] = "Built into the port", [UI_MENU_MODS_INSTALLED] = "Installed mods",
    [UI_MENU_MODS_NONE] = "There are no mods here yet. Give each mod a folder of its own inside the mods folder, with "
                          "the mod's romfs folder in it, then restart the game. A merged export from TKMM can go "
                          "there as well.",
    [UI_MENU_MODS_OPEN] = "Open mods folder",
    [UI_MENU_MODS_OVERLAY] = "Mods list at start",
    [UI_MENU_MODS_OVERLAY_DESC] = "From the start through the title screen until 10 seconds into the game, the top right "
                                  "corner lists the mods in use, with the files each one serves, and the switched-on "
                                  "mods the game could not use. Off hides it.",
    [UI_MODS_OVERLAY_TITLE] = "Mods in use: %d", [UI_MODS_OVERLAY_NONE] = "No mods in use",
    [UI_MODS_OVERLAY_OFF] = "%s: not used, see Mods in the menu", [UI_MODS_OVERLAY_FILES] = "%u files",
    [UI_MODS_OVERLAY_MORE] = "+%d more",
    [UI_MENU_MODS_OPEN_DESC] = "Opens the folder where the game looks for mods, and makes it first if there is none.",
    [UI_MENU_MODS_ROW_DESC] = "Game files it replaces: %u. New files it adds: %u.",
    [UI_MENU_MODS_OVERRIDDEN] = "%u of its files come from %s, which is higher in the list.",
    [UI_MENU_MODS_MOVE_HINT] = "To move it up: Ctrl+Up or the top face button. To move it down: Ctrl+Down or the left "
                               "face button. If two mods change the same file, game data or code, the one higher in "
                               "the list is used. Takes a restart.",
    [UI_MENU_MODS_EMPTY] = "This folder has no romfs, exefs or cheats files.",
    [UI_MENU_MODS_SUBSDK] = "This mod comes with game code of its own (a subsdk plugin or a replaced main), which the "
                            "port cannot load, so all of the mod is off. To use the rest of it, turn on \"Use ... "
                            "without its code\" below.",
    [UI_MENU_MODS_EXEFS_LATER] = "This mod changes the game's code (exefs). That is built in at the next start, which "
                                 "takes a few minutes; the mod is off as a whole until then.",
    [UI_MENU_MODS_CHEATS] = "Cheats: %d. Switch them under Game, Cheats.",
    [UI_MENU_MODS_CHEATS_FILE] = "This mod has cheats for your game version, in cheats\\%s. They are read when the "
                                 "game starts.",
    [UI_MENU_MODS_BAD_NAME] = "Please rename this folder: its name has a | in it, and the mod list needs that sign to "
                              "separate names.",
    [UI_MENU_MODS_PARTS_LATER] = "TKMM exported this mod in parts (RomfsLiteEX). The game joins them the next time it "
                                 "starts, with a rebuild of a few minutes if the mod has code; it stays off until then.",
    [UI_MENU_MODS_PACKED] = "This is a packed archive (.zip, .7z or .rar), which the game cannot read. Unpack it into "
                            "a folder of its own in the mods folder, so that romfs sits directly in that folder "
                            "(mods\\ModName\\romfs), then move the archive out of the mods folder and restart the game. A TKMM .tkcl file "
                            "is the exception: it goes into mods as it is.",
    [UI_MENU_MODS_MERGE_LATER] = "This .tkcl mod archive is not merged yet, or the mod list changed. The game merges "
                                 "it when it starts next (with a rebuild of a few minutes); until then it stays off.",
    [UI_MENU_MODS_OTHER_VERSION] = "%u of its files are named for another game version, and the game only reads those "
                                   "when something asks for them by that name. If you see no effect, look for the "
                                   "mod in a version for your game.",
    [UI_MENU_MODS_UNUSED] = "not used",
    [UI_MENU_MODS_FPS60] = "60 FPS patch",
    [UI_MENU_MODS_FPS60_DESC] = "The port's own patch that lets the game run above 30 frames per second, at the "
                                "Frame rate limit. Opens Performance, where the limit is set.",
    [UI_MENU_MODS_RES] = "Resolution patch",
    [UI_MENU_MODS_RES_DESC] = "Built into the port: makes resolutions higher than 1080p possible. Choose one on the "
                              "Screen tab, under Game resolution.",
    [UI_MENU_MODS_QUICKMENU] = "Quick menu fix",
    [UI_MENU_MODS_QUICKMENU_DESC] = "Built into the port: at 60 FPS the weapon, shield and material menus would get a "
                                    "black background. This prevents it.",

    [UI_MENU_VOLUME] = "Volume", [UI_MENU_VOLUME_DESC] = "Master volume of the game. Above 100%, loud sounds may distort.",
    [UI_MENU_VOLUME_MUSIC] = "Music volume", [UI_MENU_VOLUME_MUSIC_DESC] = "Volume of background music.",
    [UI_MENU_VOLUME_SFX] = "SFX volume", [UI_MENU_VOLUME_SFX_DESC] = "Volume of sound effects.",
    [UI_MENU_VOLUME_VOICE] = "Voice volume", [UI_MENU_VOLUME_VOICE_DESC] = "Volume of character voices.",
    [UI_MENU_MUTE_PICKUP_CHIME] = "Mute pickup chime",
    [UI_MENU_MUTE_PICKUP_CHIME_DESC] = "Silences the chime when Link picks up an item, a weapon or a small key. The sound of "
                                       "Link putting it away stays, and rupees, ore and Zonai charges keep their sounds. "
                                       "Applies after a restart.",
    [UI_MENU_MUTE_TALK_CUE] = "Mute talk cue",
    [UI_MENU_MUTE_TALK_CUE_DESC] = "Silences the cue when you press A to talk to someone. The click when you choose a "
                                   "reply has its own switch (Mute dialogue clicks). Applies after a restart.",
    [UI_MENU_MUTE_ACTION_CUE] = "Mute action cue",
    [UI_MENU_MUTE_ACTION_CUE_DESC] = "Silences the cue when you press A to open, examine, take, sit, pray and the other "
                                     "A-button actions except talking. A door's or chest's own sound stays. Applies "
                                     "after a restart.",
    [UI_MENU_MUTE_POUCH_FULL_CUE] = "Mute pouch-full cue",
    [UI_MENU_MUTE_POUCH_FULL_CUE_DESC] = "Silences the refusal sound when an item cannot be picked up because that "
                                         "pouch is full, also the weapon, bow and shield pouches. The message still "
                                         "shows. Applies after a restart.",
    [UI_MENU_TEXT_SPEED] = "Dialogue text speed",
    [UI_MENU_TEXT_SPEED_DESC] = "How fast the words appear when someone speaks. Instant shows each page at once; you still turn the "
                                "pages yourself. Applies at once.",
    [UI_MENU_TEXT_SPEED_GAME] = "Game's own", [UI_MENU_TEXT_SPEED_2X] = "2x", [UI_MENU_TEXT_SPEED_4X] = "4x",
    [UI_MENU_TEXT_SPEED_INSTANT] = "Instant",
    [UI_MENU_HIDE_DIALOGUE_HINT] = "Hide quest hint in speech bubbles",
    [UI_MENU_HIDE_DIALOGUE_HINT_DESC] = "Hide the red quest icon and its shadow in NPC speech bubbles. Text, map markers "
                                       "and quest notifications stay visible. Restart to apply.",
    [UI_MENU_GRP_HUD_ELEMENTS] = "HUD elements",
    [UI_MENU_HUD_HIDE_CLOCK] = "Hide clock",
    [UI_MENU_HUD_HIDE_CLOCK_DESC] = "Hide the time of day in the bottom-right corner. Restart to apply.",
    [UI_MENU_HUD_HIDE_WEATHER] = "Hide weather",
    [UI_MENU_HUD_HIDE_WEATHER_DESC] = "Hide the weather forecast icons next to the clock. Restart to apply.",
    [UI_MENU_HUD_HIDE_MINIMAP] = "Hide minimap",
    [UI_MENU_HUD_HIDE_MINIMAP_DESC] = "Hide the minimap in the bottom-right corner. The full map, the sensor, the noise meter and the temperature gauge stay. Restart to apply.",
    [UI_MENU_HUD_HIDE_NOISE] = "Hide noise meter",
    [UI_MENU_HUD_HIDE_NOISE_DESC] = "Hide the sound gauge that shows how much noise Link makes. Restart to apply.",
    [UI_MENU_HUD_HIDE_SENSOR] = "Hide sensor",
    [UI_MENU_HUD_HIDE_SENSOR_DESC] = "Hide the Purah Pad sensor icon and its pulse. Restart to apply.",
    [UI_MENU_HUD_HIDE_HEARTS] = "Hide hearts",
    [UI_MENU_HUD_HIDE_HEARTS_DESC] = "Hide the heart gauge in the top-left corner. The stamina wheel stays. Restart to apply.",
    [UI_MENU_HUD_HIDE_TEMPERATURE] = "Hide temperature gauge",
    [UI_MENU_HUD_HIDE_TEMPERATURE_DESC] = "Hide the temperature gauge. Restart to apply.",
    [UI_MENU_HUD_HIDE_GEAR] = "Hide weapon, shield and material icons",
    [UI_MENU_HUD_HIDE_GEAR_DESC] = "Hide the d-pad icons for the weapon, shield and material in the top-left corner. The d-pad menus still open. Restart to apply.",
    [UI_MENU_HUD_HIDE_ABILITY] = "Hide power icon",
    [UI_MENU_HUD_HIDE_ABILITY_DESC] = "Hide the current ability (power) icon by the L button in the top-left corner. The ability wheel still opens. Restart to apply.",
    [UI_MENU_GRP_PICKUP_POPUPS] = "Pickup popups",
    [UI_MENU_HIDE_RUPEE_POPUP] = "Hide rupee popup",
    [UI_MENU_HIDE_RUPEE_POPUP_DESC] = "The rupee counter no longer pops up in the top-right corner when your rupees "
                                      "change. You still get the rupees, and the small name line stays "
                                      "(Picked up items hides that). Applies at once.",
    [UI_MENU_HIDE_POE_POPUP] = "Hide Poe popup",
    [UI_MENU_HIDE_POE_POPUP_DESC] = "The Poe counter no longer pops up in the top-right corner when your Poes change. "
                                    "You still get the Poes, and the small name line stays "
                                    "(Picked up items hides that). Applies at once.",
    [UI_MENU_HUD_HIDE_PICKUP] = "Hide item pickup popup",
    [UI_MENU_HUD_HIDE_PICKUP_DESC] = "Hide the item name and picture shown after picking something up. The window for "
                                     "an item you find for the first time stays. Restart to apply.",
    [UI_MENU_HUD_HIDE_COUNTER] = "Hide all counters",
    [UI_MENU_HUD_HIDE_COUNTER_DESC] = "Hide the top-right counter for everything: rupees, Poes, Korok seeds, keys, "
                                      "points and minigame scores, also in shops. To hide only rupees or Poes, use "
                                      "the switches above. Restart to apply.",
    [UI_MENU_HIDE_ITEM_SPARKLE] = "Hide item sparkle",
    [UI_MENU_HIDE_ITEM_SPARKLE_DESC] = "Removes the sparkle on items lying on the ground. The items stay where they are "
                                       "and can still be picked up. Applies after a restart.",
    [UI_MENU_FAST_QUICK_MENU] = "Faster quick menus",
    [UI_MENU_FAST_QUICK_MENU_DESC] = "The d-pad menus for weapons, bows, shields and materials open without their "
                                     "opening animation. They and the ability wheel close as soon as you let go of the "
                                     "d-pad. Applies after a restart.",
    [UI_MENU_TAB_TEXPACKS] = "Texture packs",
    [UI_MENU_TP_HD_GROUP] = "4K Texture Pack (HDPacks)",
    [UI_MENU_TP_HD_ON] = "Installed as \"%s\" and on. Requests %llu MiB for textures.",
    [UI_MENU_TP_HD_OFF] = "Installed as \"%s\", switched off. Switch it on below.",
    [UI_MENU_TP_HD_MISSING] = "Full v1.0 pack not detected. Get it on Nexus Mods with a free account, then import the "
                              "file you downloaded here.",
    [UI_MENU_TP_GET] = "Get it on Nexus Mods",
    [UI_MENU_TP_GET_DESC] = "Opens the pack's download page in your browser. Download its main file (the full 4K "
                            "texture pack, about 6.5 GB), then choose Import a downloaded pack. The pack is made by "
                            "HDPacks; the port does not download or ship it.",
    [UI_MENU_TP_IMPORT] = "Import a downloaded pack",
    [UI_MENU_TP_IMPORT_DESC] = "Choose the pack's archive (.zip, .7z or .rar). It is unpacked into the mods folder as a "
                               "mod of its own. Allow about 8.1 GiB of free space for the full 4K pack. "
                               "Your other mods stay as they are. The pack loads at the next start.",
    [UI_MENU_TP_TYPE] = "Texture pack archive",
    [UI_MENU_TP_PICKING] = "Choosing a file...",
    [UI_MENU_TP_UNPACKING] = "Unpacking %s... %llu s",
    [UI_MENU_TP_DONE] = "Imported as \"%s\": restart the game to load it",
    [UI_MENU_TP_FAILED] = "Import failed: %s",
    [UI_MENU_TP_SCALE] = "Make a 1440p copy",
    [UI_MENU_TP_SCALE_DESC] = "For 1440p and smaller screens: writes a second copy of the pack into the mods folder in "
                              "which every texture over 1440 pixels is half as wide and high. Its smaller levels are "
                              "the 4K pack's own, so nothing is blurred twice. Textures take about 45% less video "
                              "memory. Files that stay the same are hard links to the 4K pack's, so the copy needs "
                              "about 0.8 GiB of free space. When it is done the 4K pack is switched off and the copy "
                              "loads at the next start; the 4K pack itself is not changed.",
    [UI_MENU_TP_SCALING] = "Making the 1440p copy... %llu of %llu files",
    [UI_MENU_TP_SCALE_DONE] = "Made \"%s\" and switched the 4K pack off: restart the game to load it",
    [UI_MENU_TP_SCALE_FAILED] = "The 1440p copy failed: %s",
    [UI_MENU_TP_SCALE_HAVE] = "1440p copy installed as \"%s\". Switch between it and the 4K pack under Installed "
                              "texture packs; keep one of them on.",
    [UI_MENU_TP_INSTALLED_GROUP] = "Installed texture packs",
    [UI_MENU_TP_NONE] = "No pack found. A texture pack contains TexToGo textures and a heap table that "
                        "grows the texture heap, as packs made for the emulators' 8 GB memory option have.",
    [UI_MENU_TP_PACK_DESC] = "Its heap table requests %llu MiB more for textures. The game's memory grows by that much, a little more with ZGW. Other mods keep any textures they replace. Switching it applies at the next start. Mods, Installed mods has its load order and conflicts.",
    [UI_MENU_TP_OVERRIDDEN] = "Other mods took %u of this pack's files at startup: an ordinary mod's files win over a texture pack's whatever the load order. A or a click opens the pack on Mods, which names the mods that took them.",
    [UI_MENU_TP_MEMORY_GROUP] = "Memory",
    [UI_MENU_TP_HEAP] = "Extra texture heap",
    [UI_MENU_TP_HEAP_DESC] = "0 uses the largest increase requested by an enabled pack. Set a higher value to reserve more space for textures. The game takes this much extra PC memory, a little more with ZGW, even when textures do not fill it. Return to 0 when you no longer need it.",
    [UI_MENU_TP_MEMORY_NOTE] = "A 4K pack takes about 6 GB more PC memory and much more video memory. Texture compression keeps its textures at a quarter of the video memory.",
    [UI_MENU_TP_HEAP_OK] = "At this start the texture heap got all %llu MiB asked for.",
    [UI_MENU_TP_HEAP_SHORT] = "At this start the texture heap got %llu of the %llu MiB asked for: %llu MiB short. "
                              "Textures that do not fit make the game start its Blood Moon again and again.",
    [UI_MENU_TP_HEAP_USE] = "Textures now use %llu of %llu MiB of texture memory, %llu MiB at most so far.",
    [UI_MENU_TP_SHORT_BUDGET] = "The resolution, shadow map and grass range leave no more room. Lower one of them "
                                "and restart.",
    [UI_MENU_TP_SHORT_SLIDER] = "Extra texture heap is above 0, and its limit also cut the pack's own request. "
                                "Set it to 0 and restart.",
    [UI_MENU_TP_SHORT_POOL32] = "With TOTK_POOL64_PATCH=0 the game keeps all texture memory under "
                                "4 GiB (3072 MiB with ZGW, 3584 MiB without).",
    [UI_MENU_TP_SHORT_LIMIT] = "This is the most extra texture memory the game can use at this start.",
    [UI_MENU_TP_SHORT_MEMORY] = "This PC could not spare the rest of Extra texture heap at this start; packs still got all they ask for. Lower the slider, or close other programs and restart.",
    [UI_MENU_TP_LOW_MEMORY] = "This PC has little memory left for the enabled texture packs. If the game stutters or closes, close other programs or turn a pack off.",
    [UI_MENU_MUTE_DIALOGUE_CUE] = "Mute dialogue clicks",
    [UI_MENU_MUTE_DIALOGUE_CUE_DESC] = "Silences the click when you press A to go on to the next line of a conversation "
                                       "and the sound when you choose a reply. Applies after a restart.",
    [UI_MENU_MUTE_HEART_REFILL] = "Mute heart refill sounds",
    [UI_MENU_MUTE_HEART_REFILL_DESC] = "Silences the sound of hearts filling up, extra hearts and broken hearts coming "
                                       "back. Applies after a restart.",
    [UI_MENU_MUTE_HEART_LOSS] = "Mute heart loss sounds",
    [UI_MENU_MUTE_HEART_LOSS_DESC] = "Silences the sound of hearts broken by gloom. The low-health alarm stays. Applies "
                                     "after a restart.",
    [UI_MENU_AUDIO_CHANNELS] = "Speakers",
    [UI_MENU_AUDIO_CHANNELS_DESC] = "Sound for two speakers or for 5.1 surround. Automatic uses 5.1 if Windows is set "
                                    "up for six speakers or more. Used after a restart.",
    [UI_MENU_CHANNELS_AUTO] = "Automatic", [UI_MENU_CHANNELS_STEREO] = "Stereo", [UI_MENU_CHANNELS_51] = "5.1 surround",
    [UI_MENU_AUDIO_DEVICE] = "Output device",
    [UI_MENU_AUDIO_DEVICE_DESC] = "The device you hear the game on. System default is whatever Windows uses. If you "
                                  "unplug the chosen device, the sound moves to the system default and returns when "
                                  "the device does. Works right away.",
    [UI_MENU_AUDIO_DEVICE_DEFAULT] = "System default",

    [UI_MENU_MOTION] = "Motion controls", [UI_MENU_MOTION_DESC] = "Aiming with the controller's gyroscope.",
    [UI_MENU_GYRO_CALIBRATION] = "Gyro bias calibration",
    [UI_MENU_GYRO_CALIBRATION_DESC] = "Takes the drift of a controller at rest out of its motion data. Measure the "
                                      "drift with the calibrate row below. Turning this off keeps the measured "
                                      "values.",
    [UI_MENU_GYRO_CALIBRATE] = "Calibrate gyro",
    [UI_MENU_GYRO_CALIBRATE_DESC] = "Finds out how much the gyroscope drifts at rest, and corrects it. Lay the "
                                    "controller down, or keep it still, for two seconds.",
    [UI_MENU_GYRO_CALIBRATE_WAIT] = "Calibrating...",
    [UI_MENU_GYRO_CALIBRATED] = "%s, calibrated",
    [UI_MENU_GYRO_CALIBRATE_FAILED] = "Calibration failed",
    [UI_MENU_GYRO_CALIBRATE_MOVED] = "Controller moved: hold it still and try again",
    [UI_MENU_GYRO_AUTO_BIAS] = "Gyro drift learning at rest",
    [UI_MENU_GYRO_AUTO_BIAS_DESC] = "Each time the controller lies still on a table, the port measures what drift is "
                                    "left and corrects it. Try this if your bow aim still slides slowly after "
                                    "calibrating. It learns nothing while you hold the controller. Experimental.",
    [UI_MENU_GYRO_ROLL_FREE] = "Upright aim on a tilted handheld",
    [UI_MENU_GYRO_ROLL_FREE_DESC] = "Tilting the screen up or down aims up or down even when the device is rolled, with "
                                    "one grip held lower. Turning still turns the aim sideways. For handhelds; a "
                                    "controller held level aims the same either way.",
    [UI_MENU_RUMBLE_STRENGTH] = "Vibration strength",
    [UI_MENU_RUMBLE_STRENGTH_DESC] = "How strong the controller vibrates.",
    [UI_MENU_RUMBLE_CURVE] = "Vibration curve",
    [UI_MENU_RUMBLE_CURVE_DESC] = "Shapes the vibration: below 1 makes weak vibration stronger, so light effects are "
                                  "felt; 1 follows the game as it is; above 1 keeps weak vibration faint.",
    [UI_MENU_RUMBLE_TRIGGERS] = "Trigger vibration (Xbox)",
    [UI_MENU_RUMBLE_TRIGGERS_DESC] = "Vibrates the triggers of an Xbox controller too.",
    [UI_MENU_RUMBLE_HD] = "HD rumble (Switch controllers)",
    [UI_MENU_RUMBLE_HD_DESC] = "A Switch Pro Controller or Joy-Con plays the game's own vibration, as on the Switch. Off: the same rumble as other controllers.",
    [UI_MENU_GROUP_DUALSENSE] = "DualSense (PS5)",
    [UI_MENU_DUALSENSE_BATTERY] = "DualSense battery",
    [UI_MENU_DUALSENSE_BATTERY_DESC] = "Battery charge reported by a connected PlayStation 5 DualSense controller.",
    [UI_MENU_DUALSENSE_NOT_CONNECTED] = "Not connected",
    [UI_MENU_DUALSENSE_BATTERY_UNKNOWN] = "Connected (unknown)",
    [UI_MENU_DUALSENSE_BATTERY_PCT] = "%d%%",
    [UI_MENU_DUALSENSE_BATTERY_CHARGING] = "%d%% (charging)",
    [UI_MENU_DUALSENSE_BATTERY_CHARGED] = "%d%% (charged)",
    [UI_MENU_DUALSENSE_TRIGGERS] = "Adaptive triggers",
    [UI_MENU_DUALSENSE_TRIGGERS_DESC] = "Opt-in DualSense trigger resistance: ZR gives bow-draw tension with a release "
                                        "snap and ZL gives lighter shield resistance whenever those triggers are "
                                        "pressed (not gated on equipped gear). Clears while this menu is open. No "
                                        "effect on Xbox, Switch or other controllers.",
    [UI_MENU_DUALSENSE_TRIGGER_STRENGTH] = "Adaptive trigger strength",
    [UI_MENU_DUALSENSE_TRIGGER_STRENGTH_DESC] = "Scales the DualSense adaptive trigger resistance (0 to 100%).",
    [UI_MENU_DUALSENSE_LED] = "Lightbar colour",
    [UI_MENU_DUALSENSE_LED_DESC] = "Sets the DualSense lightbar LED colour. Default leaves the controller LED "
                                   "untouched; Off turns it off. No effect on other controllers.",
    [UI_MENU_DUALSENSE_LED_DEFAULT] = "Default",
    [UI_MENU_DUALSENSE_LED_OFF] = "Off",
    [UI_MENU_DUALSENSE_LED_GREEN] = "Green",
    [UI_MENU_DUALSENSE_LED_BLUE] = "Blue",
    [UI_MENU_DUALSENSE_LED_GOLD] = "Gold",
    [UI_MENU_DUALSENSE_LED_CRIMSON] = "Crimson",
    [UI_MENU_PAD_LAYOUT] = "Button layout",
    [UI_MENU_PAD_LAYOUT_DESC] = "Which button is A. Nintendo: the right one, as on a Switch. Xbox: the bottom one, as "
                                "labelled on an Xbox controller (cross on a PlayStation controller). Western: A on "
                                "the bottom one as with Xbox, but X and Y where a Switch has them, so attack stays "
                                "on the left button (X on Xbox, square on PlayStation) and jump on the top one. "
                                "Automatic picks Nintendo for controllers with Nintendo labels and Xbox for the "
                                "others. Which controller the game's prompts show is set under Button prompts.",
    [UI_MENU_PAD_LAYOUT_AUTO] = "Automatic", [UI_MENU_PAD_LAYOUT_NINTENDO] = "Nintendo (A right)",
    [UI_MENU_PAD_LAYOUT_XBOX] = "Xbox (A bottom)", [UI_MENU_PAD_LAYOUT_WESTERN] = "Western (A bottom, attack left)",
    [UI_MENU_PAD_LAYOUT_IN_USE] = "in use: %s",
    [UI_MENU_PAD_LAYOUT_BINDS_DESC] =
        "Moves the face buttons as a whole. Nintendo (A right): each action on the button in its Switch place, so on a "
        "PlayStation controller attack (Y) is □, jump (X) △, A ○ and B ×. Xbox (A bottom): A on the bottom button (×), "
        "attack on the top one (△). Western (A bottom, attack left): A on × and B on ○, attack on □ and jump on △. "
        "Buttons remapped below move with the layout. The game's prompts follow the layout from "
        "the next start with Button prompts (Controls, Controller) set to Xbox or PlayStation; a remapped button keeps the "
        "prompt of its Switch button.",
    [UI_MENU_PROMPTS] = "Button prompts",
    [UI_MENU_PROMPTS_DESC] = "The buttons you see in the game's hints. Nintendo: as the game has them. Xbox: LB, RB, "
                             "LT, RT, View, Menu, a d-pad cross and A, B, X, Y, by the label of the button that the "
                             "layout above uses (with Nintendo (A right) the right button says B, so a hint for A "
                             "shows B). PlayStation: L1, R1, L2, R2, Share, Options and the shapes ○ × △ □, on the "
                             "button that the layout above uses. PC: the mouse for the camera, and the default keys "
                             "and mouse buttons (E, Space, Shift, left click...). The hints are files of the game, "
                             "read when it starts: a change needs a restart, and a button you change in Controls "
                             "still shows its old hint.",
    [UI_MENU_PROMPTS_NINTENDO] = "Nintendo", [UI_MENU_PROMPTS_XBOX] = "Xbox",
    [UI_MENU_PROMPTS_PLAYSTATION] = "PlayStation", [UI_MENU_PROMPTS_PC] = "PC",
    [UI_MENU_PROMPTS_MISSING] = "prompt files missing: run the setup again",
    [UI_MENU_PROMPTS_FAILED] = "prompt files damaged: run the setup again",
    [UI_MENU_PROMPTS_RESTART] = "prompts change after restart",
    [UI_MENU_PROMPTS_OFF_SHAPE] = "off at this game resolution (no layout made for it)",
    [UI_MENU_OUTPUT_RES_NO_LAYOUT] = "no layout made for this shape: run the setup again",
    [UI_MENU_OUTPUT_RES_PREPARING] = "layout being made in the background; used at the next start",
    [UI_MENU_PROMPTS_PREPARING] = "prompt files being made in the background; used at the next start",
    [UI_MENU_PREPARE_RETRY] = "Try again",
    [UI_MENU_PREPARE_RETRY_DESC] = "Files for the interface layout or the button hints are missing. This runs the "
                                   "setup's tools once more to make them, while you play on. The game uses them from "
                                   "its next start.",
    [UI_MENU_SHAPE_PREPARE_FAILED] = "the setup's tools did not start: run the setup again",
    [UI_MENU_PROMPTS_OFF_MODS] = "off: a RomFS mod replaces their files",
    [UI_MENU_PROMPTS_OFF_PATCHES] = "off while TOTK_ROMFS_PATCHES is set",
    [UI_MENU_PROMPTS_MODS_MAKING] = "fitted to your mods: on after a restart",
    [UI_MENU_RESTART] = "Restart now",
    [UI_MENU_RESTART_DESC] = "Ends the game and opens it again, with the new button hints. You lose what you did "
                             "since your last save.",
    [UI_MENU_RESTART_CONFIRM] = "Restart the game now? Progress since your last save is lost.",
    [UI_MENU_RESTART_YES] = "Restart",
    [UI_MENU_RESTART_SAVING] = "The game is saving: Restart is possible in a moment.",
    [UI_MENU_GROUP_STICKS] = "Analog sticks",
    [UI_MENU_LSTICK_DEADZONE] = "Left stick dead zone", [UI_MENU_RSTICK_DEADZONE] = "Right stick dead zone",
    [UI_MENU_STICK_DEADZONE_DESC] = "The part of a stick's movement near the middle that the game ignores. If Link or "
                                    "the camera moves without you, make it larger: leave the stick alone, look at "
                                    "\"stick now\" and choose a few percent more.",
    [UI_MENU_STICK_DEADZONE_NOW] = "stick now: %.0f %%",
    [UI_MENU_MOUSE_MODE] = "Mouse camera",
    [UI_MENU_MOUSE_MODE_DESC] = "Direct: moving the mouse turns the camera by the same amount, as you know it from PC "
                                "games, without a dead zone or curve. Stick emulation: the mouse moves the right "
                                "stick.",
    [UI_MENU_MOUSE_STICK] = "Stick emulation",
    [UI_MENU_MOUSE_DIRECT] = "Direct",
    [UI_MENU_MENU_CURSOR] = "Mouse in the game's menus",
    [UI_MENU_MENU_CURSOR_DESC] = "Use the mouse in the game's menus (title, inventory, shops, dialogue choices): "
                                 "pointing at an item selects it, left click is yes, right click is back. The pointer "
                                 "is there only if you last used the mouse or a key; with a gamepad the menus stay "
                                 "as they are (game 1.4.3).",
    [UI_MENU_MAP_CLICK] = "Left click on the map",
    [UI_MENU_MAP_CLICK_DESC] = "Left click on the Purah Pad's map counts as A at the map's cursor, and not as the "
                               "button it stands for elsewhere (normally Y). Mouse in the game's menus must be on "
                               "(game 1.4.3).",
    [UI_MENU_DIALOGUE_CLICK] = "Clicks in dialogue",
    [UI_MENU_DIALOGUE_CLICK_DESC] = "During a conversation left click is B, which goes on with the text or shows all "
                                    "of it at once, and right click is A. Elsewhere they keep their own buttons "
                                    "(normally Y, which would open the dialogue log here, and ZL). You still choose "
                                    "an answer by pointing and left click (game 1.4.3).",
    [UI_MENU_POINTER_IMAGE] = "Game pointer",
    [UI_MENU_POINTER_IMAGE_DESC] = "Shows a golden arrowhead instead of the Windows arrow, in a size that fits your "
                                   "screen, wherever the mouse is free: in the game's menus, in this menu and after "
                                   "Esc.",
    [UI_MENU_CURSOR_KEY] = "Cursor key",
    [UI_MENU_CURSOR_KEY_DESC] = "Frees the mouse cursor without opening this menu: press it again, or click in the game window, to capture the mouse again. The game keeps the keyboard and the gamepad while the cursor is free, and the mouse camera and mouse buttons stop. A key or mouse button; while it is set it presses no binding, and Delete leaves it without a key. F9 by default.",
    [UI_GAME_EXIT] = "Exit to Desktop",
    [UI_GAME_EXIT_CONFIRM] = "Exit to the desktop?\nProgress since your last save will be lost.",
    [UI_GAME_EXIT_CONFIRM_TITLE] = "Exit to the desktop?",
    [UI_GAME_EXIT_YES] = "Exit",
    [UI_MENU_EXIT_BUTTONS] = "Exit to Desktop in the game's menus",
    [UI_MENU_EXIT_BUTTONS_DESC] = "Adds Exit to Desktop to the game's own menus: on the System tab of the pause menu, "
                                  "above To Title Screen, and at the bottom of the title menu, in the place of "
                                  "Nintendo Switch 2 Edition on a Switch 2 that lacks the upgrade pack. You are asked "
                                  "before the game closes, and lose what you did since the last save, the same as "
                                  "with Quit game. Only in game version 1.4.3.",
    [UI_GAME_EXIT_CLOSING] = "Closing the game...",
    [UI_MENU_QUICKSAVE] = "Quick save and load",
    [UI_MENU_QUICKSAVE_DESC] = "One key saves the game at once and another loads that save (set under Controls, Keybinds: F6 and F7 by default, as in Half-Life), with no menu on the screen. Keyboard and mouse keys only, game 1.4.3 only. Quick save asks the game for one of its own autosaves, so it replaces the oldest autosave (the manual save stays), keeps a copy of it as the quick save (the quicksave folder of the profile) and shows \"Game saved\" at the top of the picture. Quick load holds the picture on \"Loading the quick save\" while it goes through the game's load list out of sight, and the game loads the quick save (about 5 s). Where the game would not make an autosave itself (a cutscene, a dialogue), nothing is saved and the line says so.",
    [UI_MENU_TAB_DISPLAY] = "Display",
    [UI_MENU_TAB_PERFORMANCE] = "Performance",
    [UI_MENU_TAB_IMAGE] = "Image quality",
    [UI_MENU_TAB_COLOR_HDR] = "Color & HDR",
    [UI_MENU_TAB_GAMEPLAY] = "Gameplay & saves",
    [UI_MENU_TAB_CAMERA_PHOTO] = "Camera & photo",
    [UI_MENU_GROUP_PLAY] = "Play",
    [UI_MENU_GROUP_CONTENT] = "Content",
    [UI_MENU_GRP_WINDOW] = "Window",
    [UI_MENU_GRP_OUTPUT] = "Output and scaling",
    [UI_MENU_GRP_RELATED] = "Set on other pages",
    [UI_MENU_GRP_FRAMERATE] = "Frame rate",
    [UI_MENU_GRP_OVERLAY] = "Overlay and profiler",
    [UI_MENU_GRP_UPSCALING] = "Scene upscaling",
    [UI_MENU_GRP_TEXTURES] = "Textures and distance",
    [UI_MENU_GRP_HDR] = "HDR output",
    [UI_MENU_GRP_GAMEPLAY] = "Gameplay",
    [UI_MENU_GRP_SAVES] = "Saves",
    [UI_MENU_GRP_CONTROLLER] = "Controller",
    [UI_MENU_GRP_MOTION] = "Motion and rumble",
    [UI_MENU_GRP_MOUSE] = "Mouse and pointer",
    [UI_MENU_GRP_SOUND_OUT] = "Output",
    [UI_MENU_GRP_MIX] = "Mix",
    [UI_MENU_GRP_CUES] = "Interface cues",
    [UI_MENU_GRP_INTEGRATIONS] = "Integrations",
    [UI_MENU_LINK_FPS] = "Frame rate limit",
    [UI_MENU_LINK_FPS_DESC] = "The highest frame rate the game runs at. Opens Performance, where it is set; Back returns here.",
    [UI_MENU_LINK_HDR] = "HDR output",
    [UI_MENU_LINK_HDR_DESC] = "Sends the picture as HDR10 to an HDR display. Opens Color & HDR, where it and its brightness are set; Back returns here.",
    [UI_MENU_LINK_UPSCALING] = "Render scale and upscaling",
    [UI_MENU_LINK_UPSCALING_DESC] = "What the 3D scene is rendered at and which upscaler (DLSS, FSR) brings it to the output resolution. Opens Image quality; Back returns here.",
    [UI_MENU_DEVICE_PRESET_PREVIEW] = "Selecting it sets (now in brackets):",
    [UI_MENU_DEVICE_PRESET_SAME] = "Every setting it covers already has its value.",
    [UI_MENU_HUD_KEY_LINK] = "Hide HUD key",
    [UI_MENU_HUD_KEY_LINK_DESC] = "The key that shows or hides the HUD by hand, whatever the two rows above say. Opens Keybinds, where it is set.",
    [UI_MENU_SECTIONS] = "Jump to section",
    [UI_MENU_SECTIONS_DESC] = "The headings of this page. A or a click lists them and moves the cursor to the one chosen; left and right go to the previous or next heading.",
    [UI_MENU_CHANGED_MARK] = "changed",
    [UI_MENU_RESTART_NEEDED] = "restart to apply",
    [UI_MENU_SEARCH_HINT] = "Find a setting (Ctrl+F)",
    [UI_MENU_SEARCH_NONE] = "No setting matches. Some rows only show once the setting above them is on: search for that one.",
    [UI_MENU_SEARCH_PAGE_DESC] = "Opens this page at its top.",
    [UI_MENU_NAV_HINT] = "Q / E or LB / RB: pages    Esc or B: back",
    [UI_MENU_MODS_CONFIGURE] = "Configure options",
    [UI_MENU_MODS_CONFIGURE_DESC] = "The options its author offers (TKMM). A or right lists them under this row, A or left folds them again. A group whose options say Chosen or Choose one takes exactly one of them; the others are switches. Changes apply after a restart.",
    [UI_MENU_MODS_OPTION_COUNT] = "%d options",
    [UI_MENU_MODS_CUSTOMISED] = "changed from the author's defaults",
    [UI_MENU_MODS_CHOSEN] = "Chosen",
    [UI_MENU_MODS_NOT_CHOSEN] = "Choose one",
    [UI_MENU_MODS_RESTORE_DEFAULTS] = "Restore author defaults",
    [UI_MENU_MODS_RESTORE_DEFAULTS_DESC] = "Puts this mod's options back to the choices its author marked as default. A or a click only. Applies after a restart.",
    [UI_MENU_TP_VIEW_CONFLICT] = "Files taken by other mods",
    [UI_MENU_QUICKSAVE_V143] = "Needs game 1.4.3: this game version has no quick save.",
    [UI_MENU_QUICKSAVE_KEYS] = "Quick save / load keys",
    [UI_MENU_QUICKSAVE_KEYS_DESC] = "The keys quick save and quick load listen to. Opens Keybinds on the quick save key, where both are changed.",
    [UI_MENU_QUICKSAVE_KEY] = "Quick save key",
    [UI_MENU_QUICKLOAD_KEY] = "Quick load key",
    [UI_MENU_QUICKSAVE_KEY_DESC] = "The key for quick save or quick load; without a change F6 and F7, known from "
                                   "Half-Life. Choose the cell, then press a key or a mouse button. Delete removes "
                                   "the key. With quick save on, these keys have no other use, and a note warns you "
                                   "if a binding shares one. In totk.ini they are quicksave_key and quickload_key, "
                                   "with the same key names as the bindings.",
    [UI_QS_SAVED] = "Game saved",
    [UI_QS_LOADING] = "Loading the quick save",
    [UI_QS_NOT_NOW] = "Quick save is not possible right now",
    [UI_QS_NONE] = "There is no quick save yet (the quick save key makes one)",
    [UI_QS_FAILED] = "Quick save failed: see totk.log",
    [UI_QS_LOAD_FAILED] = "Quick load failed: see totk.log",
    [UI_MENU_SCREENSHOT_PAD] = "Screenshot button",
    [UI_MENU_SCREENSHOT_PAD_DESC] = "Gamepad buttons pressed together that save the next presented frame into the "
        "screenshots folder next to totk.exe. Home by default; the capture button (a Switch Pro Controller's Capture, "
        "Share on an Xbox Series pad, the DualSense's mute button) suits a Pro Controller, and any buttons by position "
        "joined with + work (capture, l+r); none turns it off. Unlike the free camera's combo, the buttons keep their "
        "own function.",
    [UI_MENU_SCREENSHOT_KEY] = "Screenshot key",
    [UI_MENU_SCREENSHOT_KEY_DESC] = "A key or mouse button that saves the next presented frame, as the button row "
        "does: a key name of the bindings, or none (the default). While it is set it presses no binding. Select the "
        "cell and press the key; Delete leaves it without one. totk.ini takes any key name (screenshot_key).",
    [UI_SCREENSHOT_SAVED] = "Screenshot saved",
    [UI_SCREENSHOT_FAILED] = "Could not save the screenshot: see totk.log",
    [UI_MENU_MOUSE_SENS] = "Mouse camera sensitivity",
    [UI_MENU_MOUSE_SENS_DESC] = "How fast the mouse turns the camera. At 0 (Off) the mouse no longer turns it; Mouse capture "
        "set to Off also frees the cursor.",
    [UI_MENU_WALK_KEY] = "Walk key",
    [UI_MENU_WALK_KEY_DESC] = "While you hold this key, the keyboard moves the sticks only part of the way and Link "
                              "walks. Set how far with Walking speed (Game, Quality of life). Has no "
                              "effect on the mouse or a controller.",
    [UI_MENU_WALK_KEY_TAKEN] = "also %s",
    [UI_MENU_WALK_SCALE] = "Walk scale",
    [UI_MENU_WALK_SCALE_DESC] = "How far the keyboard moves the sticks while you hold the walk key. At full Link "
                                "runs, at half he walks.",
    [UI_MENU_FREECAM] = "Free camera",
    [UI_MENU_FREECAM_DESC] = "Allows you to leave Link with the camera and fly around, with a key or button "
                             "combination from below. While this is off, which is the default, the game's camera is "
                             "untouched. Used after a restart. For game versions 1.2.1 and 1.4.3.",
    [UI_MENU_FREECAM_OFF_NOTE] = "Turn on Free camera under Camera, then restart",
    [UI_MENU_FREECAM_PAD] = "Free camera combo",
    [UI_MENU_FREECAM_PAD_DESC] = "Tap to start flying the camera. Tap again to lock the view where it is and play as Link; "
        "another tap flies on from the same view. Hold for half a second to go back to the normal camera. While it "
        "flies the game gets no input: the left stick flies along the view and sideways, the triggers up and down, the right stick "
        "turns, and each press of L or R halves or doubles the speed. Locked, Link walks where the left stick points "
        "on screen. Game versions 1.2.1 and 1.4.3.",
    [UI_MENU_FREECAM_PAD_V143] = "Game versions 1.2.1 and 1.4.3 only",
    [UI_MENU_FREECAM_KEY] = "Free camera key",
    [UI_MENU_FREECAM_KEY_DESC] = "A key that does the same: tap to fly, tap to lock the view or fly on, hold for half "
                                 "a second to go back to the normal camera. While it flies: W A S D fly along the "
                                 "view and sideways, the keys bound to ZR and ZL (X and Z by default) up and down, "
                                 "the mouse and the arrow keys turn, and the keys bound to L and R (Q and R) halve or "
                                 "double the speed. Game versions 1.2.1 and 1.4.3. The keys bound to D-pad left and "
                                 "right (1 and 3) roll the view; those bound to D-pad up and down (2 and 4) and the "
                                 "mouse wheel zoom.",
    [UI_MENU_FREECAM_EXIT_PAD] = "Leave free camera combo",
    [UI_MENU_FREECAM_EXIT_PAD_DESC] = "Goes straight back to the normal camera, flying or locked. Useful when your free camera button "
        "cannot be held. Off by default.",
    [UI_MENU_FREECAM_EXIT_KEY] = "Leave free camera key",
    [UI_MENU_FREECAM_EXIT_KEY_DESC] = "A key that does the same. Off by default.",
    [UI_MENU_CAM_LEAVE] = "Leave the free camera",
    [UI_MENU_CAM_LEAVE_DESC] = "Goes back to the normal camera. In play, hold the free camera button for half a second.",
    [UI_FREECAM_HINT_FLY] = "Free camera: tap again to lock the view, hold to leave",
    [UI_FREECAM_HINT_LOCK] = "View locked: tap to fly on, hold to leave",
    [UI_FREECAM_HINT_LOCK_CYCLE] = "View locked: tap again to leave the free camera",
    [UI_MENU_FREECAM_CYCLE] = "Free camera button also leaves",
    [UI_MENU_FREECAM_CYCLE_DESC] = "Each tap of the free camera button or key takes the next step: fly, lock the view, back to "
        "the normal camera. Off, a tap on a locked view flies on instead. Holding the button always leaves.",
    [UI_MENU_FREECAM_WARP_PAD] = "Teleport to camera combo",
    [UI_MENU_FREECAM_WARP_PAD_DESC] = "While the free camera flies, gamepad buttons pressed together that put Link where the camera "
        "is and give him back the controls. He keeps the camera's height and falls from there; a far "
        "place may still be loading when he arrives. Default: both triggers held and the bottom face "
        "button pressed.",
    [UI_MENU_FREECAM_WARP_KEY] = "Teleport to camera key",
    [UI_MENU_FREECAM_WARP_KEY_DESC] = "A key that does the same while the free camera flies: Link goes to where the camera is and "
        "the free camera switches off. T by default.",
    [UI_MENU_FREECAM_SLOW_PAD] = "Slow camera button",
    [UI_MENU_FREECAM_SLOW_PAD_DESC] = "Hold it while the free camera flies to move, turn, roll and zoom at a fifth of the "
        "speed, for exact framing. L and R still halve and double the flight speed itself. Default: the left stick's "
        "click.",
    [UI_MENU_FREECAM_SLOW_KEY] = "Slow camera key",
    [UI_MENU_FREECAM_SLOW_KEY_DESC] = "A key that does the same while you hold it, for the mouse as well. Left Shift by "
        "default.",
    [UI_FREECAM_SPEED] = "Camera speed: %.4g m/s",
    [UI_MENU_FREECAM_BACK_PAD] = "Camera back to Link combo",
    [UI_MENU_FREECAM_BACK_PAD_DESC] = "While the free camera flies: the view jumps back to Link and you fly on from there. Zoom and "
        "roll stay. Default: both triggers held and the left face button pressed.",
    [UI_MENU_FREECAM_BACK_KEY] = "Camera back to Link key",
    [UI_MENU_FREECAM_BACK_KEY_DESC] = "A key that does the same while the free camera flies. H by default.",
    [UI_MENU_FREECAM_UNDO_PAD] = "Undo teleport combo",
    [UI_MENU_FREECAM_UNDO_PAD_DESC] = "While the free camera flies: puts Link back where he stood before the last Teleport to camera. "
        "It works once per teleport, until he travels or a place loads. Default: both triggers held and "
        "the right face button pressed.",
    [UI_MENU_FREECAM_UNDO_KEY] = "Undo teleport key",
    [UI_MENU_FREECAM_UNDO_KEY_DESC] = "A key that does the same, with the free camera on or off. U by default.",
    [UI_MENU_FREECAM_PATH_ADD_PAD] = "Add path keyframe combo",
    [UI_MENU_FREECAM_PATH_ADD_PAD_DESC] = "While the free camera flies: adds the current view to the camera path, as Add spline keyframe "
        "does. Default: both triggers held and D-pad up pressed.",
    [UI_MENU_FREECAM_PATH_ADD_KEY] = "Add path keyframe key",
    [UI_MENU_FREECAM_PATH_ADD_KEY_DESC] = "A key that does the same while the free camera flies. K by default.",
    [UI_MENU_FREECAM_PATH_PLAY_PAD] = "Play / stop path combo",
    [UI_MENU_FREECAM_PATH_PLAY_PAD_DESC] = "While the free camera flies: plays the camera path, or stops it where it is. Default: both "
        "triggers held and the top face button pressed.",
    [UI_MENU_FREECAM_PATH_PLAY_KEY] = "Play / stop path key",
    [UI_MENU_FREECAM_PATH_PLAY_KEY_DESC] = "A key that does the same while the free camera flies. P by default.",
    [UI_MENU_FREECAM_VIEW_NEXT_PAD] = "Next saved view combo",
    [UI_MENU_FREECAM_VIEW_NEXT_PAD_DESC] = "While the free camera flies: goes to your next saved view, one after the other. Default: both "
        "triggers held and D-pad right pressed.",
    [UI_MENU_FREECAM_VIEW_NEXT_KEY] = "Next saved view key",
    [UI_MENU_FREECAM_VIEW_NEXT_KEY_DESC] = "A key that does the same while the free camera flies. V by default.",
    [UI_MENU_FREECAM_VIEW_SAVE_PAD] = "Save view combo",
    [UI_MENU_FREECAM_VIEW_SAVE_PAD_DESC] = "While the free camera flies: saves the current view in the first empty slot. It never replaces "
        "a view; do that on the Free camera page. Default: both triggers held and D-pad down pressed.",
    [UI_MENU_FREECAM_VIEW_SAVE_KEY] = "Save view key",
    [UI_MENU_FREECAM_VIEW_SAVE_KEY_DESC] = "A key that does the same while the free camera flies. B by default.",
    [UI_MENU_CAM_WARP_UNDO] = "Undo teleport",
    [UI_MENU_CAM_WARP_UNDO_DESC] = "Puts Link back where he stood before the last Teleport to camera. It works once per teleport, "
        "until he travels or a place loads.",
    [UI_MENU_CAM_PATH_EVEN] = "Even speed",
    [UI_MENU_CAM_PATH_EVEN_DESC] = "On: the camera keeps one speed along the whole path, however far apart the keyframes are, and "
        "slows down only for sharp turns and fast zooms. Two keyframes in the same spot make a pause. "
        "Off: every stretch between two keyframes takes the same time.",
    [UI_FREECAM_UNDONE] = "Link is back where he was",
    [UI_FREECAM_UNDO_NONE] = "No teleport to undo",
    [UI_FREECAM_KEY_ADDED] = "Keyframe %.0f added",
    [UI_FREECAM_PATH_FULL] = "The path is full: 64 keyframes",
    [UI_FREECAM_PATH_SHORT] = "Add at least two keyframes first",
    [UI_FREECAM_VIEW_NOW] = "View %.0f",
    [UI_FREECAM_VIEW_NONE] = "No saved views yet",
    [UI_FREECAM_VIEW_KEPT] = "Saved as view %.0f",
    [UI_FREECAM_VIEW_FULL] = "All five views are in use. Replace one on the Free camera page.",
    [UI_MENU_FREECAM_LOCK_PAD] = "Lock on to a character combo",
    [UI_MENU_FREECAM_LOCK_PAD_DESC] = "While the free camera flies: locks on to the character in the middle of the picture, as Lock "
        "on to a character does. Press it again to go back to Link. Default: both triggers held and "
        "D-pad left pressed.",
    [UI_MENU_FREECAM_LOCK_KEY] = "Lock on to a character key",
    [UI_MENU_FREECAM_LOCK_KEY_DESC] = "A key that does the same while the free camera flies. L by default.",
    [UI_MENU_FREECAM_FLIGHT_REC_PAD] = "Record flight combo",
    [UI_MENU_FREECAM_FLIGHT_REC_PAD_DESC] = "While the free camera flies: starts recording the flight, and ends it when pressed again. "
        "Default: both triggers held and the right stick clicked.",
    [UI_MENU_FREECAM_FLIGHT_REC_KEY] = "Record flight key",
    [UI_MENU_FREECAM_FLIGHT_REC_KEY_DESC] = "A key that does the same while the free camera flies. O by default.",
    [UI_MENU_FREECAM_FLIGHT_PLAY_PAD] = "Replay flight combo",
    [UI_MENU_FREECAM_FLIGHT_PLAY_PAD_DESC] = "While the free camera flies: plays the recorded flight, or stops it where it is. Default: both "
        "triggers held and the left stick clicked.",
    [UI_MENU_FREECAM_FLIGHT_PLAY_KEY] = "Replay flight key",
    [UI_MENU_FREECAM_FLIGHT_PLAY_KEY_DESC] = "A key that does the same while the free camera flies. I by default.",
    [UI_MENU_CAM_LOCK] = "Lock on to a character",
    [UI_MENU_CAM_LOCK_DESC] = "Point the free camera at a person, enemy, animal or horse and press this. Follow, aim, orbit, "
        "dolly zoom and automatic focus then work on that character instead of Link; with follow and "
        "orbit off, the camera aims at it. Press it again to go back to Link. It ends when the "
        "character is gone or the free camera switches off.",
    [UI_MENU_CAM_AIM_HEIGHT] = "Aim height",
    [UI_MENU_CAM_AIM_HEIGHT_DESC] = "Moves the point the camera aims at, orbits and focuses on up or down, for Link and for a "
        "character you locked on to.",
    [UI_MENU_CAM_WALLS] = "Stop at walls and ground",
    [UI_MENU_CAM_WALLS_DESC] = "On: the free camera slides along walls, ground and objects instead of flying through them. It "
        "only knows what the game has loaded around Link, so far away from him it still flies through. "
        "Camera paths, saved views and recorded flights ignore it, and water never stops it.",
    [UI_MENU_CAM_READOUT] = "Flight readout",
    [UI_MENU_CAM_READOUT_DESC] = "Shows the speed, field of view, tilt, height and distance to Link or to the character you "
        "locked on to while the free camera flies. It hides while a path or a flight plays and is never "
        "in a screenshot.",
    [UI_MENU_GRP_FLIGHT] = "Recorded flight",
    [UI_MENU_FLIGHT_STAT] = "Flight",
    [UI_MENU_FLIGHT_STAT_NONE] = "None recorded",
    [UI_MENU_FLIGHT_STAT_LEN] = "%.1f s",
    [UI_MENU_FLIGHT_STAT_DESC] = "The last flight you recorded. It is kept in freecam-flight.txt next to the game until you "
        "record another one.",
    [UI_MENU_FLIGHT_REC] = "Record a flight",
    [UI_MENU_FLIGHT_REC_DESC] = "Records every move of the free camera as you fly it, up to five minutes. Press it again to "
        "stop. It replaces the last flight; standing still at the start and the end is cut off.",
    [UI_MENU_FLIGHT_PLAY] = "Replay the flight",
    [UI_MENU_FLIGHT_PLAY_DESC] = "The camera flies the recorded flight again, at the same place and speed. Press it again to "
        "stop it there.",
    [UI_MENU_FLIGHT_ON] = "Recording",
    [UI_MENU_FLIGHT_PLAYING] = "Playing",
    [UI_MENU_CAM_FLIGHT_SMOOTH] = "Smooth the replay",
    [UI_MENU_CAM_FLIGHT_SMOOTH_DESC] = "Evens out shaky steering in the replay: the higher, the softer the turns. 0 plays the flight "
        "exactly as you flew it. The recording itself stays as it is.",
    [UI_FREECAM_LOCKED] = "Locked on: %s",
    [UI_FREECAM_LOCK_LINK] = "Back to Link",
    [UI_FREECAM_LOCK_NONE] = "No character in the middle of the picture",
    [UI_FREECAM_LOCK_GONE] = "The character is gone, back to Link",
    [UI_FREECAM_FLIGHT_REC] = "Recording the flight",
    [UI_FREECAM_FLIGHT_DONE] = "Flight recorded: %.1f s",
    [UI_FREECAM_FLIGHT_EMPTY] = "The camera did not move, nothing recorded",
    [UI_FREECAM_FLIGHT_NONE] = "No recorded flight yet",
    [UI_FREECAM_NEEDED] = "Switch the free camera on first",
    [UI_READOUT_SPEED] = "Speed %.4g m/s",
    [UI_READOUT_FOV] = "Field of view %.0f°",
    [UI_READOUT_TILT] = "Tilt %+.0f°",
    [UI_READOUT_HEIGHT] = "Height %.0f m",
    [UI_READOUT_LINK] = "Link %.1f m",
    [UI_MENU_HUD_TOGGLE_AUTO] = "Hide HUD with free camera",
    [UI_MENU_HUD_TOGGLE_AUTO_DESC] = "On: the HUD hides while the free camera is on and comes back when it leaves. "
                                     "Off leaves the HUD alone. The hide / show HUD hotkey works either way, and Hide "
                                     "game HUD above overrides this when it is not Off.",
    [UI_MENU_HUD_TOGGLE_KEY] = "Hide / show HUD key",
    [UI_MENU_HUD_TOGGLE_KEY_DESC] = "A key or mouse button that hides or shows the game HUD (hearts, minimap, "
        "icons) for a clean screenshot, in play and in the free camera, with or without the free camera itself. "
        "F12 by default; while it is set it presses no other button. The F1 menu stays visible.",
    [UI_MENU_HUD_TOGGLE_PAD] = "Hide / show HUD button",
    [UI_MENU_HUD_TOGGLE_PAD_DESC] = "Gamepad button or combo that hides or shows the game HUD, as the key above "
        "does; buttons by position joined with +, Home (guide) included. none by default, so only the key toggles. "
        "Changes while the game runs.",
    [UI_MENU_FIRST_PERSON_KEY] = "First-person camera key",
    [UI_MENU_FIRST_PERSON_KEY_DESC] = "A key or mouse button that turns the first-person camera (Camera, Game camera) on or "
        "off, in play. None by default; while it is set it presses no other button. Game 1.2.1 and 1.4.3.",
    [UI_MENU_TAB_POSES] = "Poses",
    [UI_MENU_ANIM_GRP_PLAY] = "Animation",
    [UI_MENU_ANIM_KIND] = "Kind",
    [UI_MENU_ANIM_KIND_DESC] = "Shows only the animations whose name starts with this word: Nml for everyday moves, Sword, Bow, Climb, Eat and so on.",
    [UI_MENU_ANIM_KIND_ALL] = "All",
    [UI_MENU_ANIM_FIND] = "Find an animation",
    [UI_MENU_ANIM_FIND_DESC] = "Type part of a name, such as wait or sword, to shorten the list below. Choose a kind to see all of it again.",
    [UI_MENU_ANIM_PICK] = "Animation",
    [UI_MENU_ANIM_PICK_DESC] = "Link's own animations, read from your game and its mods. Pick one from the list to play it, or step left and right through them while one plays. You still control him: he slides along if you move.",
    [UI_MENU_ANIM_PLAY] = "Play",
    [UI_MENU_ANIM_PLAY_DESC] = "Plays the animation chosen above from its start.",
    [UI_MENU_ANIM_STOP] = "Stop",
    [UI_MENU_ANIM_STOP_DESC] = "Link goes back to the game's own animation.",
    [UI_MENU_ANIM_LOOP] = "Repeat",
    [UI_MENU_ANIM_LOOP_DESC] = "On: the animation plays over and over until you stop it. Off: it plays once, then Link goes back to the game's own.",
    [UI_MENU_ANIM_SPEED] = "Speed",
    [UI_MENU_ANIM_SPEED_DESC] = "How fast the animation plays. 100 % is the game's own speed.",
    [UI_MENU_ANIM_PAUSE] = "Pause",
    [UI_MENU_ANIM_PAUSE_DESC] = "Holds the pose Link is in now, for a photo. The world goes on.",
    [UI_MENU_ANIM_FRAME] = "Frame",
    [UI_MENU_ANIM_FRAME_DESC] = "Goes to one moment of the animation and pauses there. Step left and right to find the best pose.",
    [UI_MENU_ANIM_FACE] = "Expression",
    [UI_MENU_ANIM_FACE_DESC] = "Holds one of Link's expressions, on its own or with an animation. Pick The game's own to release it.",
    [UI_MENU_ANIM_FACE_GAME] = "The game's own",
    [UI_MENU_ANIM_FAVORITE] = "Save as favorite",
    [UI_MENU_ANIM_FAVORITE_DESC] = "Saves the animation chosen above. The favorite animation key and button (Keybinds) play it and stop it again.",
    [UI_MENU_ANIM_NO_IDLE] = "No idle fidgeting",
    [UI_MENU_ANIM_NO_IDLE_DESC] = "Link stands still instead of yawning, stretching or shaking his hand when you leave him alone. He still breathes.",
    [UI_MENU_ANIM_KEY] = "Favorite animation key",
    [UI_MENU_ANIM_KEY_DESC] = "A key or mouse button that plays your favorite animation (Camera, Poses), or stops the one that plays. None by default; while it is set it presses no other button.",
    [UI_MENU_ANIM_PAD] = "Favorite animation button",
    [UI_MENU_ANIM_PAD_DESC] = "Gamepad combo that plays your favorite animation or stops the one that plays, as the key does. The game does not see the combo's buttons while they are held together. Off by default.",
    [UI_MENU_ANIM_NO_SAVE] = "Load a save to see the animations",
    [UI_MENU_ANIM_NOTHING_PLAYS] = "No animation plays",
    [UI_MENU_ANIM_NOT_FOUND] = "No animation has this in its name",
    [UI_ANIM_NO_FAVORITE] = "No favorite animation yet: pick one under Camera, Poses",
    [UI_MENU_RAGDOLL_KEY] = "Ragdoll key",
    [UI_MENU_RAGDOLL_KEY_DESC] = "A key or mouse button that makes Link go limp and tumble. It does no damage by itself, "
        "and he gets up on his own. None by default; while it is set it presses no other button. Game 1.2.1 and 1.4.3.",
    [UI_MENU_GRP_ZGW_POSES] = "ZGW poses",
    [UI_MENU_ZGW_POSE_FAVORITE] = "Favorite pose",
    [UI_MENU_ZGW_POSE_FAVORITE_DESC] = "Adds the ZGW pose your character holds now to your favorites, or takes it out. Step through the poses with the "
                                       "next pose key or button (Keybinds). With favorites, they and the poses when left alone "
                                       "use only those; without, all of ZGW's poses.",
    [UI_MENU_ZGW_POSE_NONE] = "She holds no ZGW pose now. Press the next pose key or button first (Keybinds).",
    [UI_MENU_ZGW_POSE_CLEAR] = "Forget the favorite poses",
    [UI_MENU_ZGW_POSE_CLEAR_DESC] = "Empties the list, so all of ZGW's poses are used again.",
    [UI_MENU_ZGW_POSE_KEY] = "Next ZGW pose key",
    [UI_MENU_ZGW_POSE_KEY_DESC] = "A key or mouse button that steps through your favorite ZGW poses, or through all of them without favorites (Camera, "
                                  "Poses). Your character holds the pose whenever she stands still; after the last one she stands as in the "
                                  "game again. None by default; while it is set it presses no other button.",
    [UI_MENU_ZGW_POSE_PAD] = "Next ZGW pose button",
    [UI_MENU_ZGW_POSE_PAD_DESC] = "Gamepad combo that steps through the ZGW poses, as the key does. The game does not see the combo's buttons "
                                  "while they are held together. Off by default.",
    [UI_MENU_HOOD_KEY] = "Hood up / down key",
    [UI_MENU_HOOD_KEY_DESC] = "A key or mouse button that lowers or raises the Hylian Hood, in play, as Cece in Hateno Village "
        "does. None by default. Game 1.2.1 and 1.4.3.",
    [UI_MENU_HOOD_PAD] = "Hood up / down button",
    [UI_MENU_HOOD_PAD_DESC] = "Gamepad combo that lowers or raises the Hylian Hood, as the key does. The game does not see "
        "the combo's buttons while they are held together. Off by default.",
    [UI_MENU_HOOD_NONE] = "Only the Hylian Hood can be lowered",
    [UI_MENU_PAUSE_KEY] = "Pause the world key",
    [UI_MENU_PAUSE_KEY_DESC] = "A key or mouse button that freezes the world: Link, enemies, physics, weather, effects and "
        "sound. The free camera and this menu keep working. Press it again to go on. Off by default.",
    [UI_MENU_PAUSE_PAD] = "Pause the world button",
    [UI_MENU_PAUSE_PAD_DESC] = "Gamepad buttons pressed together that freeze the world, as the key does. The game does not "
        "see them. Off by default.",
    [UI_MENU_PAUSE_NOW] = "Pause the world",
    [UI_MENU_PAUSE_NOW_DESC] = "Freezes Link, enemies, physics, weather, effects and sound where they are. The free camera "
        "and this menu keep working. Press it again to go on. It ends by itself when a place loads. A key and a gamepad "
        "button for it are on the Keybinds page.",
    [UI_MENU_FREECAM_PAUSE] = "Pause the world with free camera",
    [UI_MENU_FREECAM_PAUSE_DESC] = "On: the world pauses when the free camera starts to fly and goes on when you lock the "
        "view or leave. Pause the world, here or with its key or button, lets it go on earlier.",
    [UI_PAUSE_ON] = "World paused", [UI_PAUSE_OFF] = "World running",
    [UI_PAUSE_NOT_NOW] = "The world cannot be paused right now",
    [UI_MENU_GRP_MENU_CAM] = "Camera while this menu is open",
    [UI_MENU_MENU_CAM] = "Show Link beside the menu",
    [UI_MENU_MENU_CAM_DESC] = "While this menu is open in play, the camera moves in front of Link and back when you close "
        "it. Off by default.",
    [UI_MENU_MENU_CAM_SIDE] = "Sideways",
    [UI_MENU_MENU_CAM_SIDE_DESC] = "How far Link stands right of the middle; below 0 he stands left of it.",
    [UI_MENU_MENU_CAM_HEIGHT] = "Camera height",
    [UI_MENU_MENU_CAM_HEIGHT_DESC] = "Moves the camera up or down from Link's chest.",
    [UI_MENU_MENU_CAM_DISTANCE] = "Distance",
    [UI_MENU_MENU_CAM_DISTANCE_DESC] = "How far the camera is in front of Link; below 0 it is behind him. It comes nearer "
        "when a wall is in the way.",
    [UI_MENU_MENU_CAM_FOV] = "Field of view",
    [UI_MENU_MENU_CAM_FOV_DESC] = "How wide this camera sees. A small angle brings Link closer without bending the picture.",
    [UI_MENU_MENU_CAM_BLUR] = "Background blur",
    [UI_MENU_MENU_CAM_BLUR_DESC] = "Blurs what is behind Link while this camera shows him. 0 is off.",
    [UI_MENU_MENU_CAM_HUD] = "Hide the game's HUD",
    [UI_MENU_MENU_CAM_HUD_DESC] = "Hides hearts, the map and icons while this camera shows Link.",
    [UI_MENU_GRP_TELEPORT] = "Teleport", [UI_MENU_GRP_TP_PLACES] = "Your places",
    [UI_TELEPORT_NOT_NOW] = "Link cannot teleport right now",
    [UI_MENU_TP_PLACE] = "Place",
    [UI_MENU_TP_PLACE_DESC] = "Your saved places. Choosing one fills in the three numbers below. They are in teleports.txt "
        "next to the game, one line each, so you can edit or share the list.",
    [UI_MENU_TP_EAST] = "East / west",
    [UI_MENU_TP_EAST_DESC] = "The first number under the minimap. Type it in, with a minus for the west.",
    [UI_MENU_TP_NORTH] = "North / south",
    [UI_MENU_TP_NORTH_DESC] = "The second number under the minimap. Type it in, with a minus for the south.",
    [UI_MENU_TP_HEIGHT] = "Height",
    [UI_MENU_TP_HEIGHT_DESC] = "The third number under the minimap. Link lands on the floor nearest to this height. Sky "
        "islands are above 600, the Depths below 0.",
    [UI_MENU_TP_GO] = "Teleport",
    [UI_MENU_TP_GO_DESC] = "Takes Link to the three numbers above: at once when it is near, with a loading screen when it is "
        "far.",
    [UI_MENU_TP_BACK] = "Go back",
    [UI_MENU_TP_BACK_DESC] = "Takes Link back to where he was before the last teleport from this page.",
    [UI_MENU_TP_SAVE] = "Save this spot",
    [UI_MENU_TP_SAVE_DESC] = "Adds the spot where Link stands to your places.",
    [UI_MENU_TP_NAME] = "Name",
    [UI_MENU_TP_NAME_DESC] = "The chosen place's name. Press Enter or A, type a new one and press Enter.",
    [UI_MENU_TP_DELETE] = "Delete this place",
    [UI_MENU_TP_DELETE_DESC] = "Takes the chosen place off your list.",
    [UI_MENU_GRP_ACTOR_PATHS] = "Actors on a path",
    [UI_MENU_ACTOR_WHO] = "Actor",
    [UI_MENU_ACTOR_WHO_DESC] = "Who gets the path: the actor you spawned last (Cheats), Link, or the creature or person nearest "
        "to the middle of the free camera's picture.",
    [UI_MENU_ACTOR_SPAWNED] = "The last spawned one",
    [UI_MENU_ACTOR_CENTRE] = "In the middle of the picture",
    [UI_MENU_ACTOR_GROUND] = "Stay on the ground",
    [UI_MENU_ACTOR_GROUND_DESC] = "On: the actor travels on the floor below the path. Off: at the path's own height.",
    [UI_MENU_ACTOR_WALK] = "Walk along",
    [UI_MENU_ACTOR_WALK_DESC] = "On: the actor walks or runs in step with the path's speed. Off: they glide in the pose they have. "
        "Actors without a walking animation always glide.",
    [UI_MENU_ACTOR_GIVE] = "Give this path to the actor",
    [UI_MENU_ACTOR_GIVE_DESC] = "The actor keeps a copy of the camera path as it is now and travels along it whenever a "
        "camera path plays. Then clear the path and record the camera's own. Up to 8 actors.",
    [UI_MENU_ACTOR_PLAY] = "Play / stop the actors",
    [UI_MENU_ACTOR_PLAY_DESC] = "Lets the actors travel along their paths without the camera.",
    [UI_MENU_ACTOR_FORGET] = "Forget the actors' paths",
    [UI_MENU_ACTOR_FORGET_DESC] = "The actors stay where they are and are the game's again.",
    [UI_ACTOR_PATH_GIVEN] = "The actor has the path",
    [UI_ACTOR_PATH_NOBODY] = "No such actor here",
    [UI_ACTOR_PATH_FULL] = "8 actors have a path already",
    [UI_MENU_GRP_KEYFRAME] = "Keyframe",
    [UI_MENU_GRP_WHOLE_PATH] = "The whole path",
    [UI_MENU_GRP_PATH_FILES] = "Saved paths",
    [UI_MENU_PATH_TOTAL] = "%d keyframes, %.1f s",
    [UI_MENU_PATH_PAUSE] = "Pause the path",
    [UI_MENU_PATH_PAUSE_DESC] = "Stops the camera where it is on the path, and lets it go on from there.",
    [UI_MENU_PATH_PAUSED] = "Paused",
    [UI_MENU_PATH_RUNNING] = "Playing",
    [UI_MENU_PATH_AT] = "Position",
    [UI_MENU_PATH_AT_DESC] = "Puts the camera at any second of the path. While the path plays it goes on from there.",
    [UI_MENU_PATH_END] = "At the end",
    [UI_MENU_PATH_END_DESC] = "What the camera does after the last keyframe. Fly on: it is yours to fly again. Hold the last "
        "frame: it stands still until you stop the path. Back to the game: the free camera switches off.",
    [UI_MENU_PATH_END_FLY] = "Fly on",
    [UI_MENU_PATH_END_HOLD] = "Hold the last frame",
    [UI_MENU_PATH_END_GAME] = "Back to the game",
    [UI_MENU_PATH_LOCK] = "Keep looking at",
    [UI_MENU_PATH_LOCK_DESC] = "While the path plays, the camera keeps aiming at the path's root point or at Link instead of "
        "where the keyframes looked.",
    [UI_MENU_PATH_LOCK_ROOT] = "Root point",
    [UI_MENU_PATH_LOCK_LINK] = "Link",
    [UI_MENU_PATH_DRAW] = "Draw the path",
    [UI_MENU_PATH_DRAW_DESC] = "Shows the path as a line in the world while the free camera is on, with its numbered keyframes "
        "and a blue diamond at the root point. It is hidden while the path plays, and never in a "
        "screenshot.",
    [UI_MENU_PATH_BAR] = "Timeline bar",
    [UI_MENU_PATH_BAR_DESC] = "Shows the path's time, its keyframes and where the camera is on it at the bottom of the "
        "picture while the free camera is on.",
    [UI_MENU_KEY] = "Keyframe",
    [UI_MENU_KEY_DESC] = "The keyframe the rows below work on. Choosing one from the list takes the camera there.",
    [UI_MENU_KEY_ITEM] = "%d, at %.1f s",
    [UI_MENU_KEY_GO] = "Go to this keyframe",
    [UI_MENU_KEY_GO_DESC] = "Takes the camera to this keyframe's view.",
    [UI_MENU_KEY_PLAY] = "Play to the next keyframe",
    [UI_MENU_KEY_PLAY_DESC] = "Plays only the stretch from this keyframe to the next one.",
    [UI_MENU_KEY_FROM] = "Play from here",
    [UI_MENU_KEY_FROM_DESC] = "Plays the path from this keyframe to the end.",
    [UI_MENU_KEY_TIME] = "Time to the next keyframe",
    [UI_MENU_KEY_TIME_DESC] = "How long the camera takes from this keyframe to the next one. At 0 the length of the whole "
        "path decides.",
    [UI_MENU_KEY_TIME_OWN] = "Automatic (%.1f s)",
    [UI_MENU_KEY_CURVE] = "Movement to the next keyframe",
    [UI_MENU_KEY_CURVE_DESC] = "Smooth: flows through the keyframes without a stop. Even: one speed. Slow start, slow stop and "
        "slow start and stop ease the way. Stay, then cut: the camera waits here and jumps to the next "
        "keyframe.",
    [UI_MENU_KEY_SMOOTH] = "Smooth",
    [UI_MENU_KEY_LINEAR] = "Even",
    [UI_MENU_KEY_EASE_IN] = "Slow start",
    [UI_MENU_KEY_EASE_OUT] = "Slow stop",
    [UI_MENU_KEY_EASE_BOTH] = "Slow start and stop",
    [UI_MENU_KEY_HOLD] = "Stay, then cut",
    [UI_MENU_KEY_SET] = "Replace with the current view",
    [UI_MENU_KEY_SET_DESC] = "This keyframe takes the camera's view as it is now. Its time and movement stay.",
    [UI_MENU_KEY_INSERT] = "Insert the current view after it",
    [UI_MENU_KEY_INSERT_DESC] = "Adds the camera's view as a new keyframe between this one and the next.",
    [UI_MENU_KEY_UP] = "Move earlier",
    [UI_MENU_KEY_UP_DESC] = "Swaps this keyframe with the one before it.",
    [UI_MENU_KEY_DOWN] = "Move later",
    [UI_MENU_KEY_DOWN_DESC] = "Swaps this keyframe with the one after it.",
    [UI_MENU_KEY_DEL] = "Remove this keyframe",
    [UI_MENU_KEY_DEL_DESC] = "Takes this keyframe out of the path.",
    [UI_MENU_PATH_MOVE_DESC] = "Moves the whole path, keyframes and root point, by this many meters.",
    [UI_MENU_PATH_TURN] = "Turn",
    [UI_MENU_PATH_TURN_DESC] = "Turns the whole path about its root point. Without one it turns about its middle.",
    [UI_MENU_PATH_BRING] = "Bring the path here",
    [UI_MENU_PATH_BRING_DESC] = "Moves and turns the whole path so that it starts at the camera and in the direction it looks.",
    [UI_MENU_PATH_ROOT_LINK] = "Root point at Link",
    [UI_MENU_PATH_ROOT_LINK_DESC] = "Sets the point the path turns about, and can keep looking at, to where Link is now.",
    [UI_MENU_PATH_ROOT_SET] = "Set",
    [UI_MENU_PATH_ROOT_CAM] = "Root point at the camera",
    [UI_MENU_PATH_ROOT_CAM_DESC] = "Sets that point to where the camera is now.",
    [UI_MENU_RAGDOLL_PAD] = "Ragdoll button",
    [UI_MENU_RAGDOLL_PAD_DESC] = "Gamepad combo that makes Link go limp and tumble, as the key does. The game does not "
        "see the combo's buttons while they are held together. Off by default.",
    [UI_MENU_FIRST_PERSON_PAD] = "First-person camera button",
    [UI_MENU_FIRST_PERSON_PAD_DESC] = "Gamepad combo that turns the first-person camera on or off, as the key above "
        "does. The game does not see the combo's buttons while they are held together. Off by default.",
    [UI_MENU_GROUP_GAMEPLAY_TWEAKS] = "Gameplay tweaks",
    [UI_MENU_GAMEPLAY_TWEAKS_ENABLED] = "Gameplay tweaks",
    [UI_MENU_GAMEPLAY_TWEAKS_ENABLED_DESC] = "Use the mouse wheel for more: switch weapons and items, zoom the map "
                                             "smoothly, turn what Ultrahand holds, and move it nearer or further "
                                             "away.",
    [UI_MENU_GAMEPLAY_ULTRAHAND_ROTATE] = "Ultrahand wheel rotation",
    [UI_MENU_GAMEPLAY_ULTRAHAND_ROTATE_DESC] = "Turn objects held by Ultrahand directly with the mouse wheel.",
    [UI_MENU_GAMEPLAY_ULTRAHAND_C_AXIS] = "Ultrahand C rotation axis",
    [UI_MENU_GAMEPLAY_ULTRAHAND_C_AXIS_DESC] = "With C held down, the wheel turns the object around its other axis.",
    [UI_MENU_GAMEPLAY_ROTATION_SENSITIVITY] = "Ultrahand rotation sensitivity",
    [UI_MENU_GAMEPLAY_ROTATION_SENSITIVITY_DESC] = "How fast the mouse wheel turns held objects.",
    [UI_MENU_GAMEPLAY_ULTRAHAND_DISTANCE] = "Ultrahand wheel distance",
    [UI_MENU_GAMEPLAY_ULTRAHAND_DISTANCE_DESC] = "Right-click + mouse wheel pushes or pulls held objects.",
    [UI_MENU_GAMEPLAY_DISTANCE_SENSITIVITY] = "Ultrahand distance sensitivity",
    [UI_MENU_GAMEPLAY_DISTANCE_SENSITIVITY_DESC] = "How fast the mouse wheel changes object distance.",
    [UI_MENU_GAMEPLAY_WEAPON_WHEEL] = "Weapon wheel selection",
    [UI_MENU_GAMEPLAY_WEAPON_WHEEL_DESC] = "Scroll mouse wheel in free roam to switch weapons. Confirm with E.",
    [UI_MENU_GAMEPLAY_WEAPON_SENSITIVITY] = "Weapon wheel sensitivity",
    [UI_MENU_GAMEPLAY_WEAPON_SENSITIVITY_DESC] = "Scroll steps needed to advance to the next weapon.",
    [UI_MENU_GAMEPLAY_ITEM_WHEEL] = "Quick menu wheel selection",
    [UI_MENU_GAMEPLAY_ITEM_WHEEL_DESC] = "In an open quick-selection menu, the mouse wheel goes through the items.",
    [UI_MENU_GAMEPLAY_ITEM_SENSITIVITY] = "Quick menu wheel sensitivity",
    [UI_MENU_GAMEPLAY_ITEM_SENSITIVITY_DESC] = "How far you turn the wheel for the next item in a quick-selection "
                                               "menu.",
    [UI_MENU_GAMEPLAY_ITEM_AD] = "Quick menu A / D navigation",
    [UI_MENU_GAMEPLAY_ITEM_AD_DESC] = "Press A / D to navigate left and right in quick-selection menus.",
    [UI_MENU_GAMEPLAY_MAP_ZOOM] = "Smooth map zoom",
    [UI_MENU_GAMEPLAY_MAP_ZOOM_DESC] = "Smooth inertial zoom on the Purah Pad map using the mouse wheel.",
    [UI_MENU_GAMEPLAY_MAP_ZOOM_SENSITIVITY] = "Map zoom sensitivity",
    [UI_MENU_GAMEPLAY_MAP_ZOOM_SENSITIVITY_DESC] = "How fast the mouse wheel zooms the map.",
    [UI_MENU_STICK_SENS] = "Stick camera speed",
    [UI_MENU_STICK_SENS_DESC] = "Makes the camera turn faster or slower with the right stick, its highest speed as "
                                "well. It works on top of the camera sensitivity (five steps) in the game's options. "
                                "The mouse has a setting of its own.",

    [UI_BINDS_HELP] = "Choose a cell, press A or Enter, and then press the key, mouse button or controller button you "
                      "want. X or Delete empties the cell. If a key is taken already, it moves to the new cell; a "
                      "controller button trades places with the old one. The second controller cell adds another button "
                      "for the same action, such as a back paddle, and the first one keeps working.",
    [UI_BINDS_COL_KEY1] = "Key 1", [UI_BINDS_COL_KEY2] = "Key 2", [UI_BINDS_COL_PAD] = "Controller",
    [UI_BINDS_GROUP_BUTTONS] = "Buttons", [UI_BINDS_GROUP_MOVE] = "Movement", [UI_BINDS_GROUP_CAMERA] = "Camera",
    [UI_BINDS_PRESS_KEY] = "Press a key or mouse button for %s",
    [UI_BINDS_PRESS_PAD] = "Press a controller button for %s",
    [UI_BINDS_CANCEL_HINT] = "Esc cancels, or wait %d s",
    [UI_BINDS_TAKEN] = "%s was taken from %s", [UI_BINDS_SWAPPED] = "%s swapped with %s",
    [UI_BINDS_RESET] = "Reset all buttons",
    [UI_BINDS_RESET_DESC] = "Restores all default keys and controller buttons. Controller buttons you moved ignore "
                            "the button layout above; after this reset they follow it again.",
    [UI_BIND_A] = "A", [UI_BIND_B] = "B", [UI_BIND_X] = "X", [UI_BIND_Y] = "Y",
    [UI_BIND_LCLICK] = "Left stick click", [UI_BIND_RCLICK] = "Right stick click", [UI_BIND_L] = "L",
    [UI_BIND_R] = "R", [UI_BIND_ZL] = "ZL", [UI_BIND_ZR] = "ZR", [UI_BIND_PLUS] = "Plus", [UI_BIND_MINUS] = "Minus",
    [UI_BIND_LEFT] = "D-pad left", [UI_BIND_UP] = "D-pad up", [UI_BIND_RIGHT] = "D-pad right",
    [UI_BIND_DOWN] = "D-pad down",
    [UI_BIND_LSTICK_LEFT] = "Move left", [UI_BIND_LSTICK_UP] = "Move forward", [UI_BIND_LSTICK_RIGHT] = "Move right",
    [UI_BIND_LSTICK_DOWN] = "Move back",
    [UI_BIND_RSTICK_LEFT] = "Camera left", [UI_BIND_RSTICK_UP] = "Camera up", [UI_BIND_RSTICK_RIGHT] = "Camera right",
    [UI_BIND_RSTICK_DOWN] = "Camera down",
    [UI_BIND_DESC_A] = "Interact, pick up, talk.", [UI_BIND_DESC_B] = "Run, cancel, go back.",
    [UI_BIND_DESC_X] = "Jump.", [UI_BIND_DESC_Y] = "Attack.", [UI_BIND_DESC_LCLICK] = "Crouch.",
    [UI_BIND_DESC_RCLICK] = "First-person view.", [UI_BIND_DESC_L] = "Abilities.",
    [UI_BIND_DESC_R] = "Throw a weapon.", [UI_BIND_DESC_ZL] = "Shield, lock on.", [UI_BIND_DESC_ZR] = "Bow.",
    [UI_BIND_DESC_PLUS] = "Menu, inventory.", [UI_BIND_DESC_MINUS] = "Map.",
    [UI_BIND_DESC_DPAD] = "Quick-select.",
    [UI_BIND_DESC_MOVE] = "Walks and runs, like the left stick, which also keeps working on a controller.",
    [UI_BIND_DESC_CAMERA] = "Looks around, like the right stick. The mouse and a controller's right stick also keep "
                            "working.",
    [UI_BIND_SHAKE] = "Shake the camera stick",
    [UI_BIND_DESC_SHAKE] = "Shakes what Ultrahand holds, so that a fused part comes off, by moving the right stick "
                           "quickly from side to side. Goes on for as long as you hold the key.",
    [UI_KEY_SPACE] = "Space", [UI_KEY_TAB] = "Tab", [UI_KEY_LSHIFT] = "Left Shift", [UI_KEY_LCTRL] = "Left Ctrl",
    [UI_KEY_UP] = "Up arrow", [UI_KEY_DOWN] = "Down arrow", [UI_KEY_LEFT] = "Left arrow",
    [UI_KEY_RIGHT] = "Right arrow",
    [UI_KEY_MOUSE_L] = "Left mouse", [UI_KEY_MOUSE_R] = "Right mouse", [UI_KEY_MOUSE_M] = "Middle mouse",
    [UI_KEY_MOUSE_X1] = "Mouse 4", [UI_KEY_MOUSE_X2] = "Mouse 5",
    [UI_KEY_ENTER] = "Enter", [UI_KEY_BACKSPACE] = "Backspace", [UI_KEY_RSHIFT] = "Right Shift",
    [UI_KEY_RCTRL] = "Right Ctrl", [UI_KEY_LALT] = "Alt", [UI_KEY_CAPSLOCK] = "Caps Lock", [UI_KEY_INSERT] = "Insert",
    [UI_KEY_DELETE] = "Delete", [UI_KEY_HOME] = "Home", [UI_KEY_END] = "End", [UI_KEY_PAGEUP] = "Page Up",
    [UI_KEY_PAGEDOWN] = "Page Down", [UI_KEY_NUM_FMT] = "Num %s",
    [UI_PAD_SOUTH] = "Bottom button", [UI_PAD_EAST] = "Right button", [UI_PAD_WEST] = "Left button",
    [UI_PAD_NORTH] = "Top button", [UI_PAD_LSTICK] = "Left stick", [UI_PAD_RSTICK] = "Right stick",
    [UI_PAD_L] = "Left bumper", [UI_PAD_R] = "Right bumper", [UI_PAD_START] = "Start", [UI_PAD_BACK] = "Back",
    [UI_PAD_DPAD_LEFT] = "D-pad left", [UI_PAD_DPAD_UP] = "D-pad up", [UI_PAD_DPAD_RIGHT] = "D-pad right",
    [UI_PAD_DPAD_DOWN] = "D-pad down", [UI_PAD_ZL] = "Left trigger", [UI_PAD_ZR] = "Right trigger",
    [UI_PAD_LPADDLE1] = "Left back button", [UI_PAD_RPADDLE1] = "Right back button",
    [UI_PAD_LPADDLE2] = "Left back button 2", [UI_PAD_RPADDLE2] = "Right back button 2",
    [UI_PAD_TOUCHPAD] = "Touchpad click", [UI_PAD_CAPTURE] = "Capture button", [UI_PAD_GUIDE] = "Home / Guide",
    [UI_PAD_CROSS] = "Cross", [UI_PAD_CIRCLE] = "Circle", [UI_PAD_SQUARE] = "Square", [UI_PAD_TRIANGLE] = "Triangle",

    [UI_MENU_AMIIBO_DIR] = "Amiibo folder",
    [UI_MENU_AMIIBO_OPEN] = "Open",
    [UI_MENU_AMIIBO_DEFAULT_DIR] = "Default folder",
    [UI_MENU_AMIIBO_REFRESH] = "Refresh",
    [UI_MENU_AMIIBO_PICK] = "Amiibo dumps (540-byte .bin or .nfc files):",
    [UI_MENU_AMIIBO_NO_DIR] = "Cannot open the folder %s",
    [UI_MENU_AMIIBO_READER] = "NFC reader",
    [UI_MENU_AMIIBO_STATE] = "Reader:",
    [UI_MENU_AMIIBO_STATE_IDLE] = "ready",
    [UI_MENU_AMIIBO_STATE_SEARCHING] = "the game is waiting for an amiibo",
    [UI_MENU_AMIIBO_STATE_FOUND] = "amiibo on the reader",
    [UI_MENU_AMIIBO_STATE_MOUNTED] = "the game is reading the amiibo",
    [UI_MENU_AMIIBO_STATE_OFF] = "off",
    [UI_MENU_AMIIBO_FILE] = "Selected file:",
    [UI_MENU_AMIIBO_NO_FILE] = "(no file selected)",
    [UI_MENU_AMIIBO_TAP] = "Tap the amiibo",
    [UI_MENU_AMIIBO_REMOVE] = "Lift the amiibo",
    [UI_MENU_AMIIBO_AUTO_REMOVE] = "Lift the amiibo by itself after a tap",
    [UI_MENU_AMIIBO_HOLD] = "Time on the reader",
    [UI_MENU_AMIIBO_SECONDS] = "%.1f s",
    [UI_MENU_AMIIBO_TAG] = "Amiibo on the reader:",
    [UI_MENU_AMIIBO_NO_TAG] = "No amiibo on the reader.",
    [UI_MENU_AMIIBO_TAG_FILE] = "File: %s",
    [UI_MENU_AMIIBO_TAG_ID] = "Character %s, series %02x, number %04x, type %02x",
    [UI_MENU_AMIIBO_TAG_UID] = "UID: %s",
    [UI_MENU_AMIIBO_READY] = "Ready",
    [UI_MENU_AMIIBO_TAPPED] = "Tapped: %s",
    [UI_MENU_AMIIBO_LOAD_FAILED] = "Not an amiibo dump (540-byte NTAG215): %s",
    [UI_MENU_AMIIBO_REMOVED] = "Amiibo lifted",
    [UI_MENU_AMIIBO_STATUS] = "Status: %s",
    [UI_MENU_TAB_AUTOBUILD] = "Autobuild",
    [UI_MENU_AB_IMPORT] = "Add a shared build",
    [UI_MENU_AB_IMPORT_HELP] = "Copy a share code (AUTOBUILD1:...) or a .txt build export and press Paste: the build becomes "
                               "the newest card in Autobuild's History. Save the game to keep it.",
    [UI_MENU_AB_PASTE] = "Paste code from clipboard",
    [UI_MENU_AB_DIR] = "Build files folder (.cai, .txt)",
    [UI_MENU_AB_OPEN] = "Choose folder",
    [UI_MENU_AB_DEFAULT_DIR] = "Default folder",
    [UI_MENU_AB_REFRESH] = "Refresh",
    [UI_MENU_AB_NO_DIR] = "The folder %s does not exist yet. Saving a build as a file makes it.",
    [UI_MENU_AB_NO_FILES] = "No .cai or .txt files in this folder.",
    [UI_MENU_AB_ADD_FILE] = "Add the selected file",
    [UI_MENU_AB_HISTORY] = "Your Autobuild history",
    [UI_MENU_AB_READ] = "Read history",
    [UI_MENU_AB_HISTORY_EMPTY] = "Nothing read yet. Load a save, stand in the world and press Read history.",
    [UI_MENU_AB_PARTS] = "%d parts",
    [UI_MENU_AB_FAVOURITE] = "favourite",
    [UI_MENU_AB_COPY] = "Copy share code",
    [UI_MENU_AB_SAVE] = "Save as .cai file",
    [UI_MENU_AB_NOTE] = "A code holds only part names and their places. A build with a part this game does not have, "
                        "or with a character, is refused.",
    [UI_MENU_AB_ST_IDLE] = "Ready",
    [UI_MENU_AB_ST_BUSY] = "Working...",
    [UI_MENU_AB_ST_IMPORTED] = "Added as the newest card in History: %s",
    [UI_MENU_AB_ST_EXPORTED] = "The share code is on the clipboard",
    [UI_MENU_AB_ST_EXPORTED_FILE] = "The share code is on the clipboard and saved as %s",
    [UI_MENU_AB_ST_LISTED] = "History read",
    [UI_MENU_AB_ST_INPUT] = "Not a build",
    [UI_MENU_AB_ST_PARTS] = "Refused: %s is missing from this game or is a character",
    [UI_MENU_AB_ST_NO_SAVE] = "Load a save and stand in the world first",
    [UI_MENU_AB_ST_EMPTY] = "Your history has no build yet: build something with Autobuild once, then try again",
    [UI_MENU_AB_ST_ALL_FAVS] = "History is full and every card is a favourite: unmark one in Autobuild first",
    [UI_MENU_AB_ST_NEEDS_SAVE] = "History is full: save the game once, then try again",
    [UI_MENU_AB_ST_WRITE] = "Nothing was changed",
    [UI_MENU_MENU_LANG] = "Menu language", [UI_MENU_MENU_LANG_DESC] = "Language of this menu and the overlay.",
    [UI_MENU_MENU_LANG_AUTO] = "Automatic",
    [UI_MENU_DISCORD_RPC] = "Discord Rich Presence",
    [UI_MENU_DISCORD_RPC_DESC] = "Your friends on Discord see \"Playing TOTK: Unbound\" and for how long, while the "
                                 "game is open. To use another Discord application, set discord_app_id and "
                                 "discord_image in totk.ini.",
    [UI_MENU_TAB_COMPANION] = "Companion",
    [UI_MENU_GROUP_COMPANION] = "Companion",
    [UI_MENU_COMPANION_OPEN] = "Open the Companion",
    [UI_MENU_COMPANION_OPEN_DESC] = "Opens the TotK Companion in its own window beside the game: your saves and "
                                    "backups, mods, the map and bug reports. It keeps running when the game closes, "
                                    "and it remembers where you put its window, also on a second monitor.",
    [UI_MENU_COMPANION_NO_KIT] = "needs an install made by the setup",
    [UI_MENU_COMPANION_REPORT] = "Report a problem",
    [UI_MENU_COMPANION_REPORT_DESC] = "Opens the companion's Report a problem page: it packs the game's last logs, the "
                                      "mod reports and your settings into one zip on your Desktop, to attach to a bug "
                                      "report. It holds no saves, game files or keys, and your user name and folders "
                                      "are replaced; the page shows every file before it is written.",
    [UI_MENU_GRP_COMPANION_APP] = "Companion app",
    [UI_MENU_GRP_COMPANION_MAP] = "Interactive map",
    [UI_MENU_GRP_COMPANION_TOOLS] = "Tools",
    [UI_MENU_GRP_COMPANION_SUPPORT] = "Support",
    [UI_MENU_COMPANION_STATUS] = "Connection status",
    [UI_MENU_COMPANION_STATUS_DESC] = "Shows whether the TotK Companion is running and whether the live map "
                                      "coordinates feed is enabled.",
    [UI_MENU_COMPANION_STATUS_CONNECTED] = "Connected",
    [UI_MENU_COMPANION_STATUS_RUNNING] = "Running",
    [UI_MENU_COMPANION_STATUS_NOT_RUNNING] = "Not running",
    [UI_MENU_COMPANION_STATUS_UNAVAILABLE] = "Unavailable",
    [UI_MENU_COMPANION_MAP] = "Open map",
    [UI_MENU_COMPANION_MAP_DESC] = "Opens the interactive Compendium map in the Companion. Enable Coordinates feed "
                                   "(Live map) to follow Link live.",
    [UI_MENU_COMPANION_SAVES] = "Manage saves",
    [UI_MENU_COMPANION_SAVES_DESC] = "Opens the Companion's Saves page to inspect, back up, import or export your "
                                     "save files.",
    [UI_MENU_COMPANION_MODS] = "Manage mods",
    [UI_MENU_COMPANION_MODS_DESC] = "Opens the Companion's Mods page to browse, download and manage mods.",
    [UI_MENU_COMPANION_WIKI] = "Open wiki",
    [UI_MENU_COMPANION_WIKI_DESC] = "Opens the ZGW wiki page in the Companion (or lets you point it at your ZGW app "
                                    "if it has not been copied yet).",
    [UI_MENU_GRP_QOL_EXPLORATION] = "Exploration",
    [UI_MENU_GRP_QOL_BUILDING] = "Building",
    [UI_MENU_GRP_QOL_EQUIPMENT] = "Equipment",
    [UI_MENU_GRP_QOL_CONVENIENCE] = "Convenience",
    [UI_MENU_GRP_QOL_VISUAL_CLUTTER] = "Visual clutter",
    [UI_MENU_GROUP_UPDATES] = "Updates",
    [UI_MENU_AUTO_UPDATE] = "Automatic updates",
    [UI_MENU_AUTO_UPDATE_DESC] = "Each start asks GitHub for a newer release of this port and downloads its small update "
                                 "in the background; a toast says when it is ready. The start after that installs it: "
                                 "the setup window rebuilds the game (seconds when only the port's code changed, a few "
                                 "minutes otherwise) and starts it again. Saves, settings and mods are kept. Off: "
                                 "nothing is checked unless you press Check for updates.",
    [UI_MENU_UPDATE_STATUS] = "Status",
    [UI_MENU_UPDATE_STATUS_DESC] = "What the last check or download found. The check asks GitHub for the latest "
                                   "release and sends nothing about you or your game. The download is checked against "
                                   "the size and SHA-256 GitHub lists for it.",
    [UI_MENU_UPDATE_NEVER] = "Not checked yet",
    [UI_MENU_UPDATE_CHECKING] = "Checking...",
    [UI_MENU_UPDATE_CURRENT] = "Up to date (%s)",
    [UI_MENU_UPDATE_AVAILABLE] = "%s available",
    [UI_MENU_UPDATE_DOWNLOADING] = "Downloading %s: %d %%",
    [UI_MENU_UPDATE_STAGING] = "Preparing %s",
    [UI_MENU_UPDATE_READY] = "%s ready to install",
    [UI_MENU_UPDATE_INSTALLING] = "Installing %s",
    [UI_MENU_UPDATE_FAILED] = "Check failed",
    [UI_MENU_UPDATE_FULL_ONLY] = "needs the full setup download",
    [UI_MENU_UPDATE_UNSUPPORTED] = "Updating from the game needs an install made by the setup (its build-kit folder). "
                                   "Update a source build with git, and the Linux AppImage by replacing it.",
    [UI_MENU_UPDATE_CHECK] = "Check for updates",
    [UI_MENU_UPDATE_CHECK_DESC] = "Asks GitHub now whether a newer release exists. Nothing is downloaded.",
    [UI_MENU_UPDATE_DOWNLOAD] = "Download update",
    [UI_MENU_UPDATE_DOWNLOAD_DESC] = "Downloads the release's small update in the background while you play and "
                                     "prepares it next to the game. Install now appears when it is ready.",
    [UI_MENU_UPDATE_INSTALL] = "Install now",
    [UI_MENU_UPDATE_INSTALL_DESC] = "Closes the game; the setup window installs the update (seconds when only the "
                                    "port's code changed, a few minutes otherwise) and starts the game again. Saves, "
                                    "settings and mods are kept.",
    [UI_MENU_UPDATE_PAGE] = "Open the release page",
    [UI_MENU_UPDATE_PAGE_DESC] = "This release has no small update for this install: its page on GitHub has the full "
                                 "setup download. Unpack it into a new folder and pick this install folder in it.",
    [UI_MENU_UPDATE_BUSY] = "working, wait for it to finish",
    [UI_MENU_UPDATE_CONFIRM] = "Install the update now? The game closes, the setup installs the update and starts the "
                               "game again. Progress since your last save is lost.",
    [UI_MENU_UPDATE_YES] = "Install",
    [UI_MENU_UPDATE_READY_TOAST] = "Update downloaded: it installs at the next start",
    [UI_MENU_UPDATE_NO_KIT] = "needs an install made by the setup",
    [UI_MENU_UPDATE_LAUNCHER] = "RecompLauncher keeps the game up to date: it installs every new release itself.",
    [UI_MENU_UPDATE_LAUNCHER_SHORT] = "RecompLauncher updates the game",
    [UI_MENU_UPDATE_NOTES] = "What's new",
    [UI_MENU_UPDATE_NOTES_DESC] = "The changes of every release since the one you had, newest first. A or a click opens the latest release's page on GitHub; the mouse wheel scrolls this text.",
    [UI_MENU_UPDATE_DONE_TOAST] = "Game updated: What's new under Updates (F1, General) lists the changes",

    [UI_MENU_GROUP_SCHED] = "Scheduling", [UI_MENU_GROUP_SHADERS] = "Shaders and pipelines",
    [UI_MENU_GROUP_TEXMEM] = "Textures and memory", [UI_MENU_GROUP_FIXES] = "Render fixes",
    [UI_MENU_GROUP_VULKAN] = "Vulkan", [UI_MENU_GROUP_DIAG] = "Diagnostics",
    [UI_MENU_ASYNC_PREEMPT] = "Virtual core preemption",
    [UI_MENU_ASYNC_PREEMPT_DESC] = "Lets a game thread interrupt another one on the same virtual core.",
    [UI_MENU_PREEMPT_OFF] = "Off", [UI_MENU_PREEMPT_ON] = "On", [UI_MENU_PREEMPT_INHERIT] = "Inheritance only",
    [UI_MENU_REPLAY_ASYNC] = "GPU frame prep on its own thread",
    [UI_MENU_REPLAY_ASYNC_DESC] = "Takes the work of preparing frames for the GPU off the game's thread and gives it "
                                  "a thread of its own. Input can arrive up to one frame later.",
    [UI_MENU_REPLAY_WORKERS] = "GPU frame prep threads",
    [UI_MENU_REPLAY_WORKERS_DESC] = "Lets several threads prepare a large frame for the GPU together. This helps if "
                                    "your CPU holds the frame rate back and has at least 8 logical processors. Off "
                                    "uses a single thread.",
    [UI_MENU_REPLAY_WORKERS_NOW] = "now: %s",
    [UI_MENU_TIMER_1MS] = "1 ms Windows timer",
    [UI_MENU_TIMER_1MS_DESC] = "Asks the system for a timer that is exact to 1 ms, so that frames come more evenly.",
    [UI_MENU_SYNC_AHEAD] = "One frame ahead of the GPU",
    [UI_MENU_SYNC_AHEAD_DESC] = "The game does not wait for the graphics card to finish a frame before it works on "
                                "the next. You get a higher frame rate, and your input arrives one frame later.",
    [UI_MENU_HOST_CHECKPOINT] = "Quick core hand-over",
    [UI_MENU_HOST_CHECKPOINT_DESC] = "When a more important game thread is waiting, the running one hands over its "
                                     "virtual core on its way out of the port's own code, and not only at its next "
                                     "system call.",
    [UI_MENU_PIPE_WAIT] = "Waiting draw handling",
    [UI_MENU_PIPE_WAIT_DESC] = "Default: draws that wait have a worker reserved for them. Old (draw): the way it was "
                               "planned before.",
    [UI_MENU_PIPE_WAIT_DEFAULT] = "Default", [UI_MENU_PIPE_WAIT_DRAW] = "Old (draw)",
    [UI_MENU_PIPE_SKIP] = "Draws skipped while a pipeline builds",
    [UI_MENU_PIPE_SKIP_DESC] = "Which draws are dropped instead of waiting for their pipeline.",
    [UI_MENU_PIPE_SKIP_STRICT] = "Strict", [UI_MENU_PIPE_SKIP_ANY] = "Any",
    [UI_MENU_PIPE_SKIP_FULLSCREEN] = "Fullscreen passes",
    [UI_MENU_LIB_PREBUILD] = "Stage library prebuild",
    [UI_MENU_LIB_PREBUILD_DESC] = "Builds shader stage libraries ahead of time in the background.",
    [UI_MENU_LIB_PREBUILD_THREADS] = "Stage library prebuild threads",
    [UI_MENU_LIB_PREBUILD_THREADS_DESC] = "How many threads do this work. Automatic decides by your CPU.",
    [UI_MENU_PIPE_PREBUILD] = "Pipeline prebuild",
    [UI_MENU_PIPE_PREBUILD_DESC] = "Builds known pipelines ahead of time.",
    [UI_MENU_PREWARM_XLATE] = "Translator prewarm",
    [UI_MENU_PREWARM_XLATE_DESC] = "How many threads translate the shaders the port already knows when the game "
                                   "starts. Automatic: half of your CPU's threads, 16 at most.",
    [UI_MENU_GPL] = "Graphics pipeline library",
    [UI_MENU_GPL_DESC] = "Builds pipelines from parts, with Vulkan's pipeline library extension. Switch it off if "
                         "your driver has trouble with that.",
    [UI_MENU_ASTC] = "ASTC texture decoding",
    [UI_MENU_ASTC_DESC] = "Where the game's compressed ASTC textures are decoded. Automatic: by the GPU itself when "
                          "it reads ASTC, else by a GPU shader. GPU shader: always the shader. Native: like "
                          "Automatic, and the log says when the GPU cannot. CPU: on the processor, the slowest.",
    [UI_MENU_ASTC_AUTO] = "Automatic", [UI_MENU_ASTC_GPU] = "GPU shader", [UI_MENU_ASTC_NATIVE] = "Native",
    [UI_MENU_ASTC_CPU] = "CPU",
    [UI_MENU_MEMORY] = "GPU memory mode",
    [UI_MENU_MEMORY_DESC] = "How the GPU reaches the game's memory. Automatic: Mirror with a graphics card, Import "
                            "with integrated graphics. Import: the GPU reads the game's memory directly. Mirror: the "
                            "GPU works on copies in video memory, much faster on a graphics card. Verify: Mirror that "
                            "also checks the copies against the game's memory, for testing.",
    [UI_MENU_MEMORY_AUTO] = "Automatic", [UI_MENU_MEMORY_IMPORT] = "Import", [UI_MENU_MEMORY_MIRROR] = "Mirror",
    [UI_MENU_MEMORY_VERIFY] = "Verify",
    [UI_MENU_TEX_ALIAS] = "Texture aliasing", [UI_MENU_TEX_ALIAS_DESC] = "When the game makes a texture in memory that "
                                                                         "another one still uses, the new one begins with "
                                                                         "what is there, not empty.",
    [UI_MENU_TEX_VRAM_PRESSURE] = "Texture memory limit", [UI_MENU_TEX_VRAM_PRESSURE_DESC] = "When video memory is fuller than this, textures "
                                                                                             "the game has let go of are removed; they are "
                                                                                             "loaded again if needed. 0 never removes them.",
    [UI_MENU_ASTC_BC] = "Compress ASTC to BC3", [UI_MENU_ASTC_BC_DESC] = "Packs textures from the GPU decoder again as "
                                                                         "BC3, so they take a quarter of the video memory "
                                                                         "and look a bit blockier. Auto turns this on if "
                                                                         "the GPU has 4 GB or less.",
    [UI_MENU_LOD_GUARD] = "LOD guard", [UI_MENU_LOD_GUARD_DESC] = "Makes the GPU wait until the game has finished "
                                                                  "updating its level-of-detail data. Without it, "
                                                                  "things can flash in a wrong place or the distance "
                                                                  "can look flat for one frame.",
    [UI_MENU_FIX_C0] = "Constant buffer fix",
    [UI_MENU_FIX_C0_DESC] = "Shaders can ask the driver for a few values in constant bank c0: point size, base "
                            "instance, dispatch size and storage sizes. On gives the real values, off gives zeros.",
    [UI_MENU_FIX_ZERO] = "Zero new GPU memory",
    [UI_MENU_FIX_ZERO_DESC] = "New GPU memory pools start zero-filled, as Switch memory does.",
    [UI_MENU_DLAA_EFFECTS_AFTER] = "Particles after DLAA",
    [UI_MENU_DLAA_EFFECTS_AFTER_DESC] = "In the Native upscaling mode (DLAA), dust and other particles are drawn over "
                                        "the picture DLSS has already smoothed, as the game draws them without DLSS: "
                                        "small particles in fog (shrines) no longer vanish or leave trails. The fog "
                                        "and the clouds still go through DLSS, so distant edges against the sky stay "
                                        "clean. Off: DLSS also processes the particles. Native mode only; the other "
                                        "modes always process them. Applies at once.",
    [UI_MENU_DLSS_FIXED_EXPOSURE] = "Fixed DLSS exposure",
    [UI_MENU_DLSS_FIXED_EXPOSURE_DESC] = "DLSS normally guesses the exposure of every frame. In dark places such as "
                                         "the Depths, wide foggy areas could then flash brighter or darker while the "
                                         "camera moves. On, it uses the game's brightness without guessing. Off, it "
                                         "guesses again. Works right away.",
    [UI_MENU_SHADER_MEMO] = "Shader memo",
    [UI_MENU_SHADER_MEMO_DESC] = "Saves CPU time per draw: the shaders a draw uses are remembered until the game "
                                 "changes them. Turn it off only to test whether it causes a graphics problem.",
    [UI_MENU_TEX_MEMO] = "Texture binding memo",
    [UI_MENU_TEX_MEMO_DESC] = "Saves CPU time per draw: texture bindings are remembered between draws. Turn it off "
                              "only to test whether it causes a graphics problem.",
    [UI_MENU_DESC_TEMPLATE] = "Descriptor templates",
    [UI_MENU_DESC_TEMPLATE_DESC] = "Saves CPU time per draw: resource bindings reach the driver in a layout prepared "
                                   "ahead (Vulkan descriptor templates). Turn it off only to test whether it causes a "
                                   "graphics problem.",
    [UI_MENU_SPLIT_DRAWS] = "Early GPU submission",
    [UI_MENU_SPLIT_DRAWS_DESC] = "Sends the GPU its work in pieces of about this many draws, cut between passes, so "
                                 "that it can begin sooner. 0 sends it all at once.",
    [UI_MENU_VK_VALIDATION] = "Validation layer",
    [UI_MENU_VK_VALIDATION_DESC] = "Checks every Vulkan call and slows the game down a lot.",
    [UI_MENU_VK_VALIDATION_MISSING] = "The validation layer is not installed.",
    [UI_MENU_VK_DYN_VERTEX] = "Dynamic vertex state",
    [UI_MENU_VK_DYN_VERTEX_DESC] = "Dynamic vertex input always on or always off. If you leave it, your GPU decides.",
    [UI_MENU_VK_DYN_A2C] = "Dynamic alpha to coverage",
    [UI_MENU_VK_DYN_A2C_DESC] = "Dynamic alpha to coverage always on or always off. If you leave it, it is on, except "
                                "where a driver draws it wrong: AMD's for RDNA 2 and older (black characters) and "
                                "Intel's on Windows for integrated GPUs (colored noise on leaves).",
    [UI_MENU_VK_SUBGROUP_PIN] = "Pin subgroup size",
    [UI_MENU_VK_SUBGROUP_PIN_DESC] = "Runs the shaders 32 lanes wide, the width of the Switch's GPU, where the driver "
                                     "allows it. Off runs them at your GPU's own width. Leave it on unless you are "
                                     "testing.",
    [UI_MENU_TRACE] = "Performance log",
    [UI_MENU_TRACE_DESC] = "Adds frame timing lines (CPU, GPU and waiting time) to totk.log in the log folder, for "
                           "performance reports.",
    [UI_MENU_FLIGHT] = "Flight recorder",
    [UI_MENU_FLIGHT_DESC] = "Keeps a short history and saves it when a frame freezes.",
    [UI_MENU_FLIGHT_SPIKE_MS] = "Freeze threshold (ms)",
    [UI_MENU_FLIGHT_SPIKE_MS_DESC] = "Frame time that counts as a freeze.",
    [UI_MENU_PASS_CRUMBS] = "GPU pass marks",
    [UI_MENU_PASS_CRUMBS_DESC] = "Writes to the log which render pass the GPU was in when it crashed. Automatic does "
                                 "this on AMD only; On also does it on NVIDIA and costs a little speed.",
    [UI_MENU_INPUT_RECORD] = "Input recording",
    [UI_MENU_INPUT_RECORD_DESC] = "Writes your inputs to a file for bug reports.",
    [UI_MENU_OPEN_LOG] = "Open log folder", [UI_MENU_OPEN_LOG_DESC] = "Shows the folder with the log files.",
    [UI_MENU_COPY_INFO] = "Copy system info",
    [UI_MENU_COPY_INFO_DESC] = "Copies GPU, driver, CPU, RAM and changed settings to the clipboard.",
    [UI_MENU_COPY_INFO_DONE] = "Copied", [UI_MENU_ACTION_FAILED] = "did not work",
    [UI_MENU_RESET] = "Reset all settings to defaults", [UI_MENU_RESET_DESC] = "Applies to every page, the key and button bindings included. Bigger dream home stays as it is, because a house with more than 15 rooms needs it: only its own row changes it.",
    [UI_MENU_RESET_CONFIRM] = "Reset every setting to its default?", [UI_MENU_RESET_YES] = "Reset",
    [UI_MENU_RESET_NO] = "Cancel",

    [UI_MENU_OV_FPS] = "%.0f FPS", [UI_MENU_OV_FRAME_MS] = "%.1f ms", [UI_MENU_OV_GAME_PCT] = "game %.0f%%",
    [UI_MENU_OV_MAX_MS] = "max %.1f ms",
    [UI_MENU_OV_FPS_LABEL] = "FPS", [UI_MENU_OV_FRAME_LABEL] = "Frame", [UI_MENU_OV_FMT_FPS] = "%.0f",
    [UI_MENU_OV_LOW1] = "1%% low %.0f", [UI_MENU_OV_LOW01] = "0.1%% low %.0f",
    [UI_MENU_OV_GPU] = "GPU", [UI_MENU_OV_CPU] = "CPU", [UI_MENU_OV_RAM] = "RAM", [UI_MENU_OV_VRAM] = "VRAM",
    [UI_MENU_OV_TEMP] = "Temperature", [UI_MENU_OV_POWER] = "Power", [UI_MENU_OV_CLOCK] = "Clock",
    [UI_MENU_OV_NONE] = "-",
    [UI_MENU_OV_REPLAY] = "GPU frame prep", [UI_MENU_OV_GPU_TIME] = "GPU busy per frame",
    [UI_MENU_OV_PIPE_WAIT] = "Pipeline waits",
    [UI_MENU_OV_SHADER_WAIT] = "Shader waits", [UI_MENU_OV_TEX_UPLOADS] = "Texture uploads",
    [UI_MENU_OV_FMT_PCT] = "%.0f%%", [UI_MENU_OV_FMT_TEMP] = "%.0f °C", [UI_MENU_OV_FMT_POWER] = "%.0f W",
    [UI_MENU_OV_FMT_MHZ] = "%.0f MHz", [UI_MENU_OV_FMT_GB] = "%.1f GB", [UI_MENU_OV_FMT_GB_OF] = "/ %.1f GB",
    [UI_MENU_OV_GAME_GB] = "game %.1f GB", [UI_MENU_OV_FMT_MS] = "%.2f ms", [UI_MENU_OV_PER_FRAME] = "%.1f per frame",
    [UI_MENU_OV_WINDOW] = "Window", [UI_MENU_OV_OUTPUT] = "Game image", [UI_MENU_OV_SCENE] = "3D scene",
    [UI_MENU_OV_UPSCALER] = "3D upscaler",
    [UI_MENU_OV_SCALING] = "Scaling", [UI_MENU_OV_LIMIT] = "Frame limit", [UI_MENU_OV_PRESENT] = "Presentation", [UI_MENU_OV_SHOWN] = "Shown",
    [UI_MENU_OV_FMT_SIZE] = "%ux%u", [UI_MENU_OV_FMT_SCENE] = "%ux%u, %.0f%%",
    [UI_MENU_OV_FMT_FSR] = "AMD FSR 1, sharpness %d%%", [UI_MENU_OV_SCALE_NONE] = "none (1:1)",
    [UI_MENU_OV_SCALE_BILINEAR] = "bilinear",
    [UI_MENU_OV_SCALE_DOWN] = "bilinear (FSR only enlarges)",
    [UI_MENU_TAB_CHEATS] = "Cheats",
    [UI_MENU_TAB_QOL] = "Quality of life",
    [UI_MENU_DREAM_HOME] = "Bigger dream home",
    [UI_MENU_DREAM_HOME_DESC] = "Your house in Tarrey Town holds 32 rooms instead of 15, and the shop there stocks 99 of most "
                                "rooms. Restart required. Keep this on once you have more than 15 rooms: with it off, the "
                                "game drops the rest. Leave Unlimited Ultrahand parts on for large builds.",
    [UI_MENU_DREAM_HOME_REFUSED] = "Off for this start: a mod changes the same game code or the save data of the house, so it "
                                   "keeps the game's 15 rooms. Turn that mod off before you load a house with more rooms.",
    [UI_MENU_POUCH_SLOTS] = "Room for 100 weapons, bows and shields",
    [UI_MENU_POUCH_SLOTS_DESC] = "80 more places for weapons and shields and 86 more for bows than you have now, up to 100 "
                                 "each. Restart required. While a save has items in the extra places it must not be loaded "
                                 "on a Switch, in an emulator or in an older version of this game: they would lose those "
                                 "items. A copy of your save from before is kept in the save backups. Off: items in the "
                                 "extra places stay, but no new ones fit there.",
    [UI_MENU_POUCH_SLOTS_REFUSED] = "Off for this start: a mod changes the same game code or save data, so you keep the "
                                    "game's own number of places.",
    [UI_MENU_QOL_ULTRAHAND] = "Ultrahand part unlimited",
    [UI_MENU_QOL_ULTRAHAND_DESC] = "Ultrahand keeps taking parts past 21; the cap is gone (128 parts). Off is vanilla, where a 22nd part is refused. Builds past ~40 are untested.",
    [UI_MENU_QOL_DROPPED_ITEMS] = "More dropped items",
    [UI_MENU_QOL_DROPPED_ITEMS_DESC] = "Up to 63 materials and 63 weapons, bows and shields you dropped stay on the ground, and up to 63 pieces of loot "
                                      "and 31 weapons from enemies. When very many items and enemies are around you, the oldest still vanish. Off is the "
                                      "game's limits of 21, 21, 20 and 15.",
    [UI_MENU_QOL_FREE_AUTOBUILD] = "Free Autobuild",
    [UI_MENU_QOL_FREE_AUTOBUILD_DESC] = "Autobuild supplies missing parts with zero Zonaite cost, even when you have 0 Zonaite. Off restores normal Zonaite costs. Unrelated purchases are unchanged.",
    [UI_MENU_QOL_AUTOBUILD_LOOK] = "Normal colors on Autobuild parts",
    [UI_MENU_QOL_AUTOBUILD_LOOK_DESC] = "Parts Autobuild makes from Zonaite show their own colors instead of green; the glue "
                                        "between them stays green. You can no longer tell them from real parts, and they "
                                        "still vanish like Zonaite copies. "
                                        "Applies to the next thing you build. Off by default. Game versions 1.2.1 and 1.4.3.",
    [UI_MENU_QOL_GLUE_HIDE] = "Hide Ultrahand glue",
    [UI_MENU_QOL_GLUE_HIDE_DESC] = "The green glue between the parts of a build is not drawn, so it looks like one piece. "
                                   "The parts hold and come apart as before. Off by default. Game versions 1.2.1 and 1.4.3.",
    [UI_MENU_QOL_GLUE_SHOW] = "Show glue while using Ultrahand",
    [UI_MENU_QOL_GLUE_SHOW_DESC] = "The glue comes back while Ultrahand is active, so you can see how parts are joined, and "
                                   "goes again when you put it away. Off hides it all the time.",
    [UI_MENU_CHEATS_NONE] = "There are no cheats for your game version. Cheats come with mods, as an Atmosphere cheat "
                            "file named after the game's build: mods\\<mod>\\cheats\\%s. They are read when the game "
                            "starts. If a cheat changes the game's code, the game is built again at that start, "
                            "which takes a few minutes.",
    [UI_MENU_CHEATS_MOD] = "%s: %d cheats",
    [UI_MENU_CHEAT_CODE_DESC] = "Changes the game's code. Switches at once.",
    [UI_MENU_CHEAT_KEY_DESC] = "Changes the game's code while you hold %s. Switches at once.",
    [UI_MENU_CHEAT_DATA_DESC] = "Writes the game's memory every frame while it is on.",
    [UI_MENU_CHEAT_MASTER] = "always on",
    [UI_MENU_CHEAT_MASTER_DESC] = "The file's master code: it is always on.",
    [UI_MENU_CHEAT_RESTORE] = "not needed",
    [UI_MENU_CHEAT_RESTORE_DESC] = "You do not need this one: it puts the game's own code back, which also happens "
                                   "when you switch a cheat off.",
    [UI_MENU_CHEAT_REBUILD] = "after the rebuild",
    [UI_MENU_CHEAT_REBUILD_DESC] = "This cheat changes the game's code, and the game was built before you added or "
                                   "edited it. It is built in at the next start (a few minutes), or now with Rebuild "
                                   "the game now.",
    [UI_MENU_CHEAT_UNSUPPORTED] = "not supported",
    [UI_MENU_CHEAT_UNSUPPORTED_DESC] = "This cheat cannot be used with this version of the game:",
    [UI_LW_STAGE_START] = "Getting ready",
    [UI_LW_STAGE_GPU] = "Starting the graphics",
    [UI_LW_STAGE_FILES] = "Loading game files",
    [UI_LW_STAGE_MODS] = "Checking installed mods",
    [UI_LW_STAGE_MOD_MERGE] = "Merging mods",
    [UI_LW_STAGE_SHADERS] = "Preparing shaders",
    [UI_LW_STAGE_PIPELINES] = "Building pipelines",
    [UI_LW_STAGE_GAME] = "Starting game",
    [UI_LW_STALL_MSG] = "Still in %s (%d:%02d without progress)",
    [UI_LW_OPEN_LOG] = "Open log",
    [UI_LW_SAVE_REPORT] = "Save stall report",
    [UI_LW_REPORT_SAVED] = "Report saved",
    [UI_LW_FAILED] = "The game stopped",
    [UI_LW_FAILED_HINT] = "You find the reason in the log below. Copy it if you want to report the problem, and close "
                          "this window.",
    [UI_LW_VERSION] = "v%s · game %s",
    [UI_LW_COUNT] = "%s of %s",
    [UI_LW_LEFT_ITEMS] = "%s left",
    [UI_LW_LEFT_SEC] = "about %d s left",
    [UI_LW_LEFT_MIN] = "about %d min left",
    [UI_LW_LEFT_FEW] = "a few seconds left",
    [UI_LW_ALSO] = "Also: %s",
    [UI_LW_GAME_SEC] = "The game starts in about %d s",
    [UI_LW_GAME_MIN] = "The game starts in about %d min",
    [UI_LW_GAME_SOON] = "The game starts any moment now",
    [UI_LW_ELAPSED] = "Elapsed %d:%02d",
    [UI_LW_DETAILS] = "Details",
    [UI_LW_HIDE] = "Hide details",
    [UI_LW_COPY] = "Copy log",
    [UI_LW_COPIED] = "Copied",
    [UI_LW_CLOSE] = "Close and quit the game",
    [UI_LW_THOUSANDS] = ",",
    [UI_MENU_CHEATS_REBUILD] = "Rebuild the game now",
    [UI_MENU_CHEATS_REBUILD_DESC] = "There are cheats that change the game's code but are not part of it yet: you "
                                    "added or edited them, or the last rebuild was canceled or failed. This closes "
                                    "the game, lets the setup build them in (a few minutes) and opens the game again. "
                                    "You lose what you did since your last save.",
    [UI_MENU_MODS_EXEFS_UNSUPPORTED] = "The port cannot apply this mod's changes to the game's code (exefs), so all "
                                       "of the mod is off. To use the rest of it, turn on \"Use ... without its "
                                       "code\" below. %s",
    [UI_MENU_MODS_EXEFS_OTHER] = "Its code patches (exefs) are made for another game version.",
    [UI_MENU_MODS_EXEFS_ON] = "Code patches in use: %d files.",
    [UI_MENU_MODS_REPLACES_BUILTIN] = "%d files with code patches are in use. As long as this mod is on, they take "
                                      "the place of the port's own patch %s.",
    [UI_MENU_MODS_CODE_SKIPPED] = "The mod is used without its own game code (%s), which the port does not load. If "
                                  "the game acts strangely, switch the mod off.",
    [UI_MENU_MODS_PLUGIN_ON] = "Its plugin runs: %d hooks into the game code.",
    [UI_MENU_MODS_PLUGIN_REFUSED] = "Its plugin %s cannot run in the port: %s.",
    [UI_MENU_MODS_PLUGIN_STAYS_OFF] = "All of the mod is off. To use the rest of it, turn on \"Use ... without its "
                                      "code\" below.",
    [UI_MENU_MODS_PLUGIN_OFF] = "The plugin did not start the way it did in the build (%s), so it is off until the "
                                "game has been built again, at the next start.",
    [UI_MENU_MODS_WITHOUT_CODE] = "Use %s without its code",
    [UI_MENU_MODS_WITHOUT_CODE_DESC] = "The mod above comes with code the port cannot use: a subsdk plugin, a "
                                       "replaced main, or code patches (exefs) that do not fit. Off: nothing of the "
                                       "mod is used. On: everything else in it is used, such as its RomFS files, its "
                                       "cheats and the code patches that do fit. Those files may count on the code "
                                       "that is missing, so switch this off if the game acts strangely. Used from the "
                                       "next start.",
    [UI_MENU_MODS_WITHOUT_CODE_ALL] = "On for every mod: mods_without_code = 1 in totk.ini.",
    [UI_MENU_MODS_PATCH] = "Patch: %s",
    [UI_MENU_MODS_PATCH_DESC] = "A fix the setup made from your own copy of the mod above. It loads directly above that "
                                "mod, whatever the order. Applies at the next start.",
    [UI_MENU_MODS_POSE_WHEEL] = "ZGW poses on the ability wheel",
    [UI_MENU_MODS_POSE_WHEEL_DESC] = "The Map slot of the ability wheel (hold L) becomes ZGW and opens ZGW's pose menu. "
                                     "There, A picks and B leaves. The map still opens with Minus. Applies at once.",
    [UI_MENU_MODS_POSE_PLAY] = "ZGW poses in normal play",
    [UI_MENU_MODS_POSE_PLAY_DESC] = "Your character holds the body pose you picked in ZGW's pose menu whenever you stand still, "
                                    "not only in the selfie camera. Pick the pose again to stop. Applies at once.",
    [UI_MENU_MODS_FACE_PLAY] = "ZGW expressions in normal play",
    [UI_MENU_MODS_FACE_PLAY_DESC] = "Your character keeps the expression you picked in ZGW's pose menu, not only in the selfie "
                                    "camera. It stays in conversations and cutscenes too. Pick it again to stop. Applies at once.",
    [UI_MENU_MODS_IDLE_POSES] = "Poses when left alone",
    [UI_MENU_MODS_IDLE_POSES_DESC] = "Leave your character standing for 20 seconds and she takes one of ZGW's poses, then another "
                                     "one now and then. Any button or step ends it. With favorite poses (Camera, Poses) she uses "
                                     "only those. Applies at once.",
    [UI_MENU_MODS_AUTO_GEAR] = "Gear hides by itself",
    [UI_MENU_MODS_AUTO_GEAR_DESC] = "Weapon, bow, shield, sheaths, pouch and battery disappear while you explore. They return when you draw "
                                    "something or an enemy comes within 20 metres, and hide again 5 seconds after that. What you hide in "
                                    "ZGW's own menu stays hidden. Only the look changes. Applies at once.",
    [UI_MENU_MODS_AUTO_HOOD] = "Hood follows the weather",
    [UI_MENU_MODS_AUTO_HOOD_DESC] = "The Hylian Hood goes up in rain, snow and cold, and down when that is over. In between, the hood key "
                                    "(Keybinds) still moves it. Other headgear stays as it is. Applies at once.",
    [UI_MENU_MODS_ZORA_WATERFALL] = "Zora Royal Sash climbs waterfalls",
    [UI_MENU_MODS_ZORA_WATERFALL_DESC] = "Lets ZGW's Zora Royal Sash swim up waterfalls like the Zora Armor, across every upgrade rank. "
                                         "Applies at the next start.",
    [UI_MENU_MODS_NEW_CLOTHES] = "People notice the Princess' New Clothes",
    [UI_MENU_MODS_NEW_CLOTHES_DESC] = "People react to ZGW's Princess' New Clothes as if you wore nothing, in passing and in "
                                      "conversations. The set keeps its defense, effects and set bonus. Applies at once.",
    [UI_MENU_MODS_MASKS] = "Take masks off",
    [UI_MENU_MODS_MASKS_DESC] = "Headgear of ZGW whose mask can be left out, so that the face and the hair show. Each one has its own "
                                "switch, all off by default. The number says how many are on.",
    [UI_MENU_MODS_NO_MASK] = "%s without the mask",
    [UI_MENU_MODS_NO_MASK_DESC] = "Zelda wears this headgear without its mask, at every upgrade level. Its defense and effects stay, "
                                  "and its picture in the inventory still shows the mask. Applies at the next start.",
    [UI_MENU_ZGW_MIMICS] = "Chest mimics",
    [UI_MENU_ZGW_MIMICS_DESC] = "How many of ZGW's treasure chests turn out to be monsters. Fewer takes out about half. More also turns "
                                "some plain crates and barrels in the same areas into mimics; real chests are never touched. Off takes out all of them. "
                                "Applies at the next start.",
    [UI_MENU_ZGW_MIMICS_NORMAL] = "As in ZGW",
    [UI_MENU_ZGW_MIMICS_FEWER] = "Fewer",
    [UI_MENU_ZGW_MIMICS_MORE] = "More",
    [UI_MENU_ZGW_PAGE] = "ZGW patches",
    [UI_MENU_ZGW_PAGE_DESC] = "ZGW's patches and choices: Zelda's right arm, poses and expressions, gear and hood, world and look.",
    [UI_MENU_ZGW_NONE] = "ZGW is not in the mods folder.",
    [UI_MENU_ZGW_GRP_ARM] = "Zelda's right arm",
    [UI_MENU_ZGW_ARM] = "Right arm",
    [UI_MENU_ZGW_ARM_DESC] = "Off keeps the Zonai arm the game gives her. The others give Zelda her own right arm like her left one, with ZGW's nails and dyes: plain, with the Zonai rings, with ZGW's markings, or with both. Takes effect at the next start.",
    [UI_MENU_ZGW_ARM_PLAIN] = "Plain",
    [UI_MENU_ZGW_ARM_RINGS] = "With rings",
    [UI_MENU_ZGW_ARM_TATTOOS] = "With markings",
    [UI_MENU_ZGW_ARM_BOTH] = "Rings and markings",
    [UI_MENU_ZGW_ARM_MISSING] = "Setup has not made the arm for this ZGW yet: run Setup once. If it still does not appear, Setup's log says why.",
    [UI_MENU_ZGW_GRP_POSES] = "Poses and expressions",
    [UI_MENU_ZGW_GRP_GEAR] = "Gear and hood",
    [UI_MENU_ZGW_GRP_WORLD] = "World and look",
    [UI_MENU_MODS_PATCH_STALE] = "The mod's files changed since the setup made this patch. Run the setup again to "
                                 "make it for the new files.",
    [UI_MENU_MODS_PATCH_CEL_OFF] = "Made by the setup from your own copy of the mod above, for Cel shading off "
                                   "(Graphics, Cel shading). It is used only when the game starts with Cel shading off, so "
                                   "switching Cel shading takes it in or out at the next start.",
    [UI_MENU_CEL_SHADING_PATCH_RESTART] = "ZGW's Zelda changes apply after restart",
    [UI_MENU_MODS_EXEFS_SKIPPED] = "%u of its files with code patches (exefs) do not work here. The mod is used "
                                   "without them. %s",
    [UI_MENU_MODS_OVERRIDES_FILES] = "%u of its files replace those of %s, which is lower in the list.",
    [UI_MENU_MODS_DATA_OVERRIDDEN] = "%u bytes of what it changes in the game data are taken from %s instead, because "
                                     "that mod is higher in the list.",
    [UI_MENU_MODS_OVERRIDES_DATA] = "%u bytes of what it changes in the game data are used instead of those from %s, "
                                    "because that mod is lower in the list.",
    [UI_MENU_MODS_CODE_OVERRIDDEN] = "At %u places in the code the patches of %s are used instead, because that mod "
                                     "is higher in the list.",
    [UI_MENU_MODS_OVERRIDES_CODE] = "It overrides %u code patch sites of %s, which is lower in the list.",
    [UI_MENU_NATIVE_GROUP] = "Native cheats",
    [UI_MENU_NATIVE_UNAVAILABLE] = "not in this build",
    [UI_MENU_NATIVE_UNAVAILABLE_DESC] = "This game version's build carries no code site for this switch, so it cannot be turned on.",
    [UI_MENU_NATIVE_ARROWS] = "Infinite arrows",
    [UI_MENU_NATIVE_ARROWS_DESC] = "Arrows are not used up while this is on. Takes effect at once; turn it off and a shot counts again.",
    [UI_MENU_NATIVE_HEALTH] = "Infinite health",
    [UI_MENU_NATIVE_HEALTH_DESC] = "Damage still lands, but the health bar refills at once while this is on. Turn it off and damage sticks.",
    [UI_MENU_NATIVE_DURABILITY] = "Infinite durability",
    [UI_MENU_NATIVE_DURABILITY_DESC] = "Weapons and shields do not wear out while this is on. Fire still destroys them. Turn it off and they wear normally.",
    [UI_MENU_NATIVE_STAMINA] = "Infinite stamina",
    [UI_MENU_NATIVE_STAMINA_DESC] = "Sprinting, climbing, swimming and charging use no stamina while this is on. Turn it off and the wheel drains again.",
    [UI_MENU_NATIVE_ZONAI] = "Infinite Zonai devices",
    [UI_MENU_NATIVE_ZONAI_DESC] = "Zonai devices are not used up while this is on. Turn it off and a use takes one again.",
    [UI_MENU_NATIVE_FOOD] = "Infinite food",
    [UI_MENU_NATIVE_FOOD_DESC] = "Food is not used up while this is on. Turn it off and eating takes an item again.",
    [UI_MENU_NATIVE_SHOPPING] = "Free shopping",
    [UI_MENU_NATIVE_SHOPPING_DESC] = "Purchases cost nothing while this is on. Turn it off and the normal prices return.",
    [UI_MENU_NATIVE_BATTERY] = "Infinite battery",
    [UI_MENU_NATIVE_BATTERY_DESC] = "The Zonai battery does not drain while this is on. Turn it off and it drains again.",
    [UI_MENU_NATIVE_TIMESTOP] = "Time stop", [UI_MENU_NATIVE_TIMESTOP_DESC] = "Stops the world clock: time stands still while this is on. Turn it off and time runs again.",
    [UI_MENU_NATIVE_FALL] = "No fall damage", [UI_MENU_NATIVE_FALL_DESC] = "Falls never hurt or knock you down while this is on. Turn it off and falling hurts again.",
    [UI_MENU_NATIVE_STEALTH] = "Stealth mode", [UI_MENU_NATIVE_STEALTH_DESC] = "Enemies do not notice you while this is on. Turn it off and they see you again.",
    [UI_MENU_NATIVE_AMIIBO] = "Unlimited amiibo", [UI_MENU_NATIVE_AMIIBO_DESC] = "Each amiibo can be scanned again on the same day while this is on, instead of once a day. Turn it off and the daily limit returns.",
    [UI_MENU_NATIVE_GLIDER] = "Glider speed",
    [UI_MENU_NATIVE_PICKUP] = "Item pickup multiplier", [UI_MENU_NATIVE_PICKUP_DESC] = "Picks up several of an item at once: 2x, 4x or 8x.",
    [UI_MENU_NATIVE_AMIIBO_DROPS] = "Amiibo rare drops", [UI_MENU_NATIVE_AMIIBO_DROPS_DESC] = "Guaranteed: every amiibo scan gives its rare drop (a paraglider fabric, armour or a weapon). Fabrics only: the rare drop is always a paraglider fabric you do not have yet; when you have its fabric, the amiibo gives its usual large drop instead.",
    [UI_MENU_NATIVE_HORSE_STAMINA] = "Infinite horse stamina", [UI_MENU_NATIVE_HORSE_STAMINA_DESC] = "Horse spurs never deplete when galloping. Switch off to restore normal horse stamina.",
    [UI_MENU_NATIVE_TEMPERATURE] = "Comfortable temperature", [UI_MENU_NATIVE_TEMPERATURE_DESC] = "Keeps Link in the comfortable temperature band regardless of heat or cold.",
    [UI_MENU_NATIVE_GLOOM] = "Ignore gloom effects", [UI_MENU_NATIVE_GLOOM_DESC] = "Stops gloom from reducing Link's maximum hearts.",
    [UI_MENU_NATIVE_SAGE_CD] = "Instant sage skills", [UI_MENU_NATIVE_SAGE_CD_DESC] = "Removes cooldowns on Sage companion abilities so they are always ready.",
    [UI_MENU_NATIVE_WEAPON_CHARGE] = "Faster weapon charge", [UI_MENU_NATIVE_WEAPON_CHARGE_DESC] = "Speeds up charged melee attacks.",
    [UI_MENU_NATIVE_BOW_CHARGE] = "Faster bow charge", [UI_MENU_NATIVE_BOW_CHARGE_DESC] = "Speeds up bow draw speed.",
    [UI_MENU_NATIVE_QUICKFIRE] = "Quickfire bow", [UI_MENU_NATIVE_QUICKFIRE_DESC] = "Removes the delay between consecutive bow shots.",
    [UI_MENU_NATIVE_SWORD_BEAM] = "Master Sword beam upgrade", [UI_MENU_NATIVE_SWORD_BEAM_DESC] = "Doubles Master Sword beam damage.",
    [UI_MENU_NATIVE_NO_SLIP] = "No climbing slip", [UI_MENU_NATIVE_NO_SLIP_DESC] = "Prevents Link from slipping while climbing in rain or on wet surfaces.",

    [UI_MENU_NATIVE_DIVE_BOOST] = "Dive boost", [UI_MENU_NATIVE_DIVE_BOOST_DESC] = "Increases skydive speed.",
    [UI_MENU_NATIVE_JUMP_HIGHER] = "Jump higher", [UI_MENU_NATIVE_JUMP_HIGHER_DESC] = "Increases Link's jump height.",
    [UI_MENU_NATIVE_ALWAYS_RUN] = "Default movement is running", [UI_MENU_NATIVE_ALWAYS_RUN_DESC] = "Makes Link run by default instead of walking.",
    [UI_MENU_NATIVE_ZONAI_DURATION] = "Infinite Zonai duration", [UI_MENU_NATIVE_ZONAI_DURATION_DESC] = "Prevents placed Zonai devices from blinking and despawning over time.",
    [UI_MENU_NATIVE_BUFF_TIMER] = "Infinite food buff timer", [UI_MENU_NATIVE_BUFF_TIMER_DESC] = "Keeps active meal and elixir buff timers topped up.",
    [UI_MENU_NATIVE_FREE_UPGRADES] = "Free armor and horse upgrades", [UI_MENU_NATIVE_FREE_UPGRADES_DESC] = "Ignores material requirements at Great Fairies and Malanya.",
    [UI_MENU_NATIVE_SHOW_SHRINES] = "Show all shrines and caves", [UI_MENU_NATIVE_SHOW_SHRINES_DESC] = "Displays all shrine and cave icons on the map.",
    [UI_MENU_NATIVE_SHOW_KOROKS] = "Show all Korok seeds", [UI_MENU_NATIVE_SHOW_KOROKS_DESC] = "Displays all Korok seed locations when zoomed in on the map.",
    [UI_MENU_NATIVE_ZONAI_LIMIT] = "Remove Zonai spawn limit", [UI_MENU_NATIVE_ZONAI_LIMIT_DESC] = "Removes the 21-device world spawn limit for Zonai devices.",
    [UI_MENU_NATIVE_BLOOD_MOON] = "Instant Blood Moon", [UI_MENU_NATIVE_BLOOD_MOON_DESC] = "Triggers a Blood Moon on the next world check. Turn off again after it fires.",
    [UI_MENU_NATIVE_SHIELD_SURF] = "Zero shield-surf friction", [UI_MENU_NATIVE_SHIELD_SURF_DESC] = "Shield surfing loses no speed to friction, with every shield, modded ones included. Slopes, collisions and other forces still act on you.",
    [UI_MENU_NATIVE_MASK] = "Majora's Mask everywhere", [UI_MENU_NATIVE_MASK_DESC] = "Monsters that would fall for Majora's Mask see you and leave you alone, as if you wore it. Hit one and it fights back. Bosses still attack.",
    [UI_MENU_CHEAT_ANIMALS] = "Animals ignore Link", [UI_MENU_CHEAT_ANIMALS_DESC] = "Birds, deer, boar, fish, blupees and other wildlife do not notice you, so they do not run away. Farm animals and dogs ignore you too. Hits, fire and blasts still scare them; bears, wolves, horses and cuccos act as usual.",
    [UI_MENU_NATIVE_FAIRIES] = "Infinite fairies", [UI_MENU_NATIVE_FAIRIES_DESC] = "A fairy that saves Link stays in your pouch.",
    [UI_MENU_NATIVE_NO_FAIRY] = "Fairies do not save Link", [UI_MENU_NATIVE_NO_FAIRY_DESC] = "Link is defeated when his hearts run out, even with fairies in your pouch. The fairies stay there.",
    [UI_MENU_NATIVE_ARROW_MATERIALS] = "Infinite arrow materials", [UI_MENU_NATIVE_ARROW_MATERIALS_DESC] = "A material you put on an arrow is not taken from your pouch. You need at least one of it. Works with Auto-attach to arrows.",
    [UI_MENU_LINK_GROUP] = "Link and enemies",
    [UI_MENU_LINK_NO_SAVE] = "Load a save first.",
    [UI_MENU_LINK_DEALT] = "Damage dealt",
    [UI_MENU_LINK_DEALT_DESC] = "Multiplies the damage Link deals. Attack meals and armour bonuses still count. 1x is the game's own damage.",
    [UI_MENU_LINK_TAKEN] = "Damage taken",
    [UI_MENU_LINK_TAKEN_DESC] = "Multiplies the damage Link takes. At 0x nothing hurts him, though hits still knock him back. 1x is the game's own damage.",
    [UI_MENU_LINK_REGEN] = "Slow healing",
    [UI_MENU_LINK_REGEN_DESC] = "Link heals by himself out of combat: this many quarter hearts a second. Hearts broken by gloom stay broken. 0 is off.",
    [UI_MENU_LINK_REGEN_DELAY] = "Healing starts after",
    [UI_MENU_LINK_REGEN_DELAY_DESC] = "How long after the last hit, by Link or by an enemy, the slow healing starts.",
    [UI_MENU_LINK_HEARTS] = "Hearts now",
    [UI_MENU_LINK_HEARTS_DESC] = "Sets Link's hearts, in quarters. Hearts broken by gloom cannot be filled this way.",
    [UI_MENU_LINK_MAX_HEARTS] = "Heart containers",
    [UI_MENU_LINK_MAX_HEARTS_DESC] = "Sets how many hearts Link has at most, from 3 to 40. This is saved with your game. The change does not give Lights of Blessing back or take them.",
    [UI_MENU_LINK_STAMINA] = "Stamina now",
    [UI_MENU_LINK_STAMINA_DESC] = "Sets how full Link's stamina is, in wheels.",
    [UI_MENU_LINK_MAX_STAMINA] = "Stamina wheels",
    [UI_MENU_LINK_MAX_STAMINA_DESC] = "Sets how much stamina Link has at most, from 1 to 3 wheels in steps of a fifth. This is saved with your game.",
    [UI_MENU_LINK_HEAL] = "Heal Link",
    [UI_MENU_LINK_HEAL_DESC] = "Fills Link's hearts and stamina. Hearts broken by gloom stay broken.",
    [UI_MENU_LINK_KILL] = "Defeat Link",
    [UI_MENU_LINK_KILL_DESC] = "Link loses all his hearts at once, as if hit. A fairy can still help him unless fairies are turned off below.",
    [UI_MENU_LINK_ENEMIES] = "Defeat all enemies nearby",
    [UI_MENU_LINK_ENEMIES_DESC] = "Defeats every enemy that is loaded around Link; they leave their usual items. Story bosses, Phantom Ganon and the dragons are left alone, because their fights go in steps.",
    [UI_MENU_LINK_DROP] = "Copies of dropped items",
    [UI_MENU_LINK_DROP_DESC] = "When you drop a material Link holds, or a weapon, bow or shield from the inventory, this many extra copies appear in front of him. Copied weapons are new and keep what is fused to them, but not their bonus. 0 is off.",
    [UI_MENU_NATIVE_ATTACK_SPEED] = "Attack speed", [UI_MENU_NATIVE_ATTACK_SPEED_DESC] = "Multiplies melee attack animation speed (1.5x or 2x).",
    [UI_MENU_NATIVE_DAY_LENGTH] = "Day length", [UI_MENU_NATIVE_DAY_LENGTH_DESC] = "How long a day lasts. 2x to 4x slow the world clock; 1/2 to 1/30 speed it up, so at 1/30 a day passes in under a minute. Ignored while Time stop is on.",
    [UI_MENU_MOVE_GROUP] = "Movement",
    [UI_MENU_MOVE_RUN] = "Running speed",
    [UI_MENU_MOVE_RUN_DESC] = "How fast Link sprints; 1× is the game's speed. Speed meals and armor still add to it.",
    [UI_MENU_MOVE_WALK] = "Walking speed",
    [UI_MENU_MOVE_WALK_DESC] = "How fast Link moves on foot without sprinting; 1× is the game's speed.",
    [UI_MENU_MOVE_CLIMB] = "Climbing speed",
    [UI_MENU_MOVE_CLIMB_DESC] = "How fast Link climbs walls and ladders; 1× is the game's speed.",
    [UI_MENU_MOVE_SWIM] = "Swimming speed",
    [UI_MENU_MOVE_SWIM_DESC] = "How fast Link swims, the dash included; 1× is the game's speed.",
    [UI_MENU_MOVE_GLIDER_DESC] = "How fast the paraglider flies forward; 1× is the game's speed.",
    [UI_MENU_MOON_JUMP] = "Moon jump",
    [UI_MENU_MOON_JUMP_DESC] = "Hold this button and Link rises into the air; let go and he falls. The button keeps its own "
                               "action too: X is the jump, so holding it after a jump carries on upward.",
    [UI_MENU_MOON_JUMP_SPEED] = "Moon jump speed",
    [UI_MENU_MOON_JUMP_SPEED_DESC] = "How fast Link rises during a moon jump, in meters per second.",
    [UI_MENU_GRAVITY_LINK] = "Link's gravity",
    [UI_MENU_GRAVITY_LINK_DESC] = "How hard Link is pulled down; 1× is the game's gravity. A jump stays as high, but "
                                  "lower values make it slow and floating.",
    [UI_MENU_GRAVITY_WORLD] = "World gravity",
    [UI_MENU_GRAVITY_WORLD_DESC] = "How hard everything is pulled down: enemies, objects and Link; 1× is the game's "
                                   "gravity. Below 1× Link moves as in the Water Temple.",
    [UI_MENU_GLIDER_FLOAT] = "Glider keeps its height",
    [UI_MENU_GLIDER_FLOAT_DESC] = "The paraglider no longer sinks: it flies level until you put it away or run out of "
                                  "stamina.",
    [UI_MENU_LINK_SIZE] = "Link's size",
    [UI_MENU_LINK_SIZE_DESC] = "Makes Link smaller or larger; 1× is his own size. Very large sizes do not fit through "
                               "doors and caves.",
    [UI_MENU_STAMINA_GROUP] = "Stamina",
    [UI_MENU_STAMINA_ALL] = "Infinite stamina is on, so nothing here applies.",
    [UI_MENU_STAMINA_DRAIN] = "Stamina use",
    [UI_MENU_STAMINA_DRAIN_DESC] = "How much stamina every action costs; 1× is the game's cost, 0× makes all of them free.",
    [UI_MENU_STAMINA_RECOVERY] = "Stamina recovery",
    [UI_MENU_STAMINA_RECOVERY_DESC] = "How fast the wheel fills up again; 1× is the game's speed, 0× stops it.",
    [UI_MENU_STAMINA_SPRINT] = "Free sprinting",
    [UI_MENU_STAMINA_SPRINT_DESC] = "Sprinting uses no stamina; other actions still do.",
    [UI_MENU_STAMINA_GLIDE] = "Free gliding",
    [UI_MENU_STAMINA_GLIDE_DESC] = "The paraglider uses no stamina; other actions still do.",
    [UI_MENU_STAMINA_CLIMB] = "Free climbing",
    [UI_MENU_STAMINA_CLIMB_DESC] = "Climbing and jumping up a wall use no stamina; other actions still do.",
    [UI_MENU_STAMINA_SWIM] = "Free swimming",
    [UI_MENU_STAMINA_SWIM_DESC] = "Swimming and the swim dash use no stamina; other actions still do.",
    [UI_MENU_WORLD_GROUP] = "World",
    [UI_MENU_WORLD_TIME] = "Time of day",
    [UI_MENU_WORLD_TIME_DESC] = "Sets the hour and keeps it there: the sun, moon and light stay put until you pick Game clock again. Hold current time stops the clock where it is now.",
    [UI_MENU_WORLD_TIME_GAME] = "Game clock", [UI_MENU_WORLD_TIME_HOLD] = "Hold current time",
    [UI_MENU_WORLD_WEATHER] = "Weather",
    [UI_MENU_WORLD_WEATHER_DESC] = "Forces one weather wherever you go, until you pick Game weather again. Some story events bring their own weather while they play.",
    [UI_MENU_WORLD_WEATHER_GAME] = "Game weather", [UI_MENU_WORLD_WEATHER_CLEAR] = "Clear",
    [UI_MENU_WORLD_WEATHER_CLOUDY] = "Cloudy", [UI_MENU_WORLD_WEATHER_RAIN] = "Rain",
    [UI_MENU_WORLD_WEATHER_HEAVY_RAIN] = "Heavy rain", [UI_MENU_WORLD_WEATHER_SNOW] = "Snow",
    [UI_MENU_WORLD_WEATHER_HEAVY_SNOW] = "Heavy snow", [UI_MENU_WORLD_WEATHER_THUNDERSTORM] = "Thunderstorm",
    [UI_MENU_WORLD_WEATHER_THUNDER_RAIN] = "Thunder and rain", [UI_MENU_WORLD_WEATHER_SUNSHOWER] = "Sunshower",
    [UI_MENU_WORLD_BLOOD_SKY] = "Blood Moon sky",
    [UI_MENU_WORLD_BLOOD_SKY_DESC] = "Tints the sky the Blood Moon's red, as on the night before one rises. Only the look changes: no Blood Moon happens and no enemies return. 0 % turns it off.",
    [UI_MENU_WORLD_TIME_MIN] = "Minutes",
    [UI_MENU_WORLD_TIME_MIN_DESC] = "The minutes past the hour picked in Time of day.",
    [UI_MENU_WORLD_CLOUDS] = "Cloud pattern",
    [UI_MENU_WORLD_CLOUDS_DESC] = "Swaps the clouds for another of the patterns they are made from. 0 leaves them to the game.",
    [UI_MENU_WEATHER_RAIN_FREQ] = "Rain frequency",
    [UI_MENU_WEATHER_RAIN_FREQ_DESC] = "How often it rains. Weather still changes as usual, and dry regions stay dry. Where it is cold enough, rain falls as snow, so this changes snow too. Thunderstorms have their own setting.",
    [UI_MENU_WEATHER_THUNDER_FREQ] = "Thunderstorm frequency",
    [UI_MENU_WEATHER_THUNDER_FREQ_DESC] = "How often thunderstorms come. Regions that never have them stay without.",
    [UI_MENU_WEATHER_RAIN_INTENSITY] = "Rain intensity",
    [UI_MENU_WEATHER_RAIN_INTENSITY_DESC] = "Makes all rain light or heavy. Thunderstorms keep their own rain.",
    [UI_MENU_WEATHER_FREQ_NORMAL] = "Normal", [UI_MENU_WEATHER_FREQ_LESS] = "Less",
    [UI_MENU_WEATHER_FREQ_MORE] = "More", [UI_MENU_WEATHER_FREQ_NEVER] = "Never",
    [UI_MENU_WEATHER_FREQ_ALWAYS] = "Always", [UI_MENU_WEATHER_RAIN_LIGHT] = "Light",
    [UI_MENU_WEATHER_RAIN_HEAVY] = "Heavy",
    [UI_MENU_WORLD_CLIMATE] = "Climate",
    [UI_MENU_WORLD_CLIMATE_DESC] = "Gives the whole world one region's climate: its temperature, wind, sky and the weather it tends to have. "
                                   "Cold and heat hurt as they do in that region. A weather picked above still wins. Dark woods turns the "
                                   "sky black and the land dark, day and night.",
    [UI_MENU_WORLD_CLIMATE_GAME] = "Game climate",
    [UI_MENU_WORLD_CLIMATE_HYRULE_FIELD] = "Hyrule Field",
    [UI_MENU_WORLD_CLIMATE_NORTH_HYRULE] = "North Hyrule",
    [UI_MENU_WORLD_CLIMATE_HEBRA] = "Hebra",
    [UI_MENU_WORLD_CLIMATE_TABANTA] = "Tabanta",
    [UI_MENU_WORLD_CLIMATE_SNOWFIELD] = "Snowfield",
    [UI_MENU_WORLD_CLIMATE_GERUDO_DESERT] = "Gerudo Desert",
    [UI_MENU_WORLD_CLIMATE_GERUDO_HIGHLANDS] = "Gerudo Highlands",
    [UI_MENU_WORLD_CLIMATE_GERUDO_SNOW] = "Gerudo Highlands, snow",
    [UI_MENU_WORLD_CLIMATE_ELDIN] = "Eldin",
    [UI_MENU_WORLD_CLIMATE_DEATH_MOUNTAIN] = "Death Mountain",
    [UI_MENU_WORLD_CLIMATE_AKKALA] = "Akkala",
    [UI_MENU_WORLD_CLIMATE_LANAYRU] = "Lanayru",
    [UI_MENU_WORLD_CLIMATE_HATENO] = "Hateno",
    [UI_MENU_WORLD_CLIMATE_FARON] = "Faron",
    [UI_MENU_WORLD_CLIMATE_SOUTH_NECLUDA] = "South Necluda",
    [UI_MENU_WORLD_CLIMATE_DARK_WOODS] = "Dark woods (black sky)",
    [UI_MENU_WORLD_CLIMATE_LOST_WOODS] = "Lost Woods",
    [UI_MENU_WORLD_CLIMATE_KOROK_FOREST] = "Korok Forest",
    [UI_MENU_WORLD_CLIMATE_SKY_ISLANDS] = "Sky islands",
    [UI_MENU_WORLD_CLIMATE_HEBRA_SKY] = "Hebra sky",
    [UI_MENU_WORLD_CLIMATE_GERUDO_SKY] = "Gerudo sky",
    [UI_MENU_WORLD_CLIMATE_DEPTHS] = "Depths",
    [UI_MENU_CAM_SPEED_X] = "Camera speed left and right",
    [UI_MENU_CAM_SPEED_X_DESC] = "Multiplies how fast the camera turns left and right, with the stick and with the mouse. Applies at once.",
    [UI_MENU_CAM_SPEED_Y] = "Camera speed up and down",
    [UI_MENU_CAM_SPEED_Y_DESC] = "Multiplies how fast the camera turns up and down, with the stick and with the mouse. Applies at once.",
    [UI_MENU_MAP_CURSOR_SPEED] = "Map cursor speed",
    [UI_MENU_MAP_CURSOR_SPEED_DESC] = "How fast the stick moves the cursor over the Purah Pad map. Applies at once.",
    [UI_MENU_LENS_FLARE] = "Lens flare strength",
    [UI_MENU_LENS_FLARE_DESC] = "How bright the sun's lens flare is: 100 % is the game's own, 0 % is none. Applies at once.",
    [UI_MENU_MENU_FPS] = "Frame limit in menus",
    [UI_MENU_MENU_FPS_DESC] = "A lower frame limit while the inventory, the map or another of the game's menus is open, to save power.",
    [UI_MENU_CUTSCENE_FPS] = "Frame limit in cutscenes",
    [UI_MENU_CUTSCENE_FPS_DESC] = "A lower frame limit while a cutscene plays, for example 30 as on the Switch. It starts about a "
                                  "second into the scene.",
    [UI_MENU_FPS_SAME] = "Same as in play",
    [UI_MENU_SPAWN_GROUP] = "Spawn",
    [UI_MENU_SPAWN_CATEGORY] = "Category",
    [UI_MENU_SPAWN_CATEGORY_DESC] = "The kind of actor the Actor row lists. The names are the game's own, from your game files.",
    [UI_MENU_SPAWN_ACTOR] = "Actor",
    [UI_MENU_SPAWN_ACTOR_DESC] = "What Spawn makes. Press A to pick from the whole list.",
    [UI_MENU_SPAWN_NAME] = "Actor name",
    [UI_MENU_SPAWN_NAME_DESC] = "Type an actor's internal name (such as Enemy_Lynel_Dark), or its shown name when that is one word, and press Enter to spawn it with the settings above. Shift gives capitals and, with minus, the underscore. A name the list does not know is spawned as typed: actors outside the list can do nothing, misbehave or crash the game.",
    [UI_MENU_SPAWN_COUNT] = "How many",
    [UI_MENU_SPAWN_COUNT_DESC] = "How many actors one spawn makes, in rows of ten. Many strong enemies at once slow the game down.",
    [UI_MENU_SPAWN_DISTANCE] = "Distance",
    [UI_MENU_SPAWN_DISTANCE_DESC] = "How far in front of Link or the free camera the actors appear, in metres.",
    [UI_MENU_SPAWN_WEAPON] = "Weapon",
    [UI_MENU_SPAWN_WEAPON_DESC] = "The weapon a spawned enemy holds. Not every enemy can hold every kind (a Lizalfos uses no shield).",
    [UI_MENU_SPAWN_SHIELD] = "Shield",
    [UI_MENU_SPAWN_SHIELD_DESC] = "The shield a spawned enemy carries.",
    [UI_MENU_SPAWN_BOW] = "Bow",
    [UI_MENU_SPAWN_BOW_DESC] = "The bow a spawned enemy carries.",
    [UI_MENU_SPAWN_FUSE] = "Fuse",
    [UI_MENU_SPAWN_FUSE_DESC] = "A material or weapon fused onto the spawned weapon, or onto the weapon a spawned enemy holds.",
    [UI_MENU_SPAWN_GO] = "Spawn now",
    [UI_MENU_SPAWN_GO_DESC] = "Makes the chosen actor with these settings. The spawn-again key (Keybinds, Insert by default) repeats the last spawn in play.",
    [UI_MENU_SPAWN_REMOVE] = "Take away spawned actors",
    [UI_MENU_SPAWN_REMOVE_DESC] = "Removes every actor the spawner made that is still in the world. Actors that were picked up, defeated or unloaded are already gone.",
    [UI_MENU_SPAWN_NONE] = "None",
    [UI_MENU_SPAWN_ALIVE] = "%d spawned actors in the world",
    [UI_MENU_SPAWN_ST_MADE] = "Last: made %s x%d",
    [UI_MENU_SPAWN_ST_REFUSED] = "Last: the game did not make %s (code %d)",
    [UI_MENU_SPAWN_ST_NO_SAVE] = "Last: load a save first, then spawn %s",
    [UI_MENU_SPAWN_ST_REMOVED] = "Last: took away %d actors",
    [UI_MENU_SPAWN_ST_NO_MANAGER] = "Last: the game cannot make %s right now",
    [UI_MENU_SPAWN_GIVE] = "Add to inventory",
    [UI_MENU_SPAWN_GIVE_DESC] = "Puts the chosen piece of armor straight into your inventory. The rows for number, distance and gear do not apply to armor. A piece you already carry is not added twice.",
    [UI_MENU_SPAWN_ST_GIVEN] = "Last: put %s in your inventory",
    [UI_MENU_SPAWN_ST_HAVE] = "Last: you already have %s",
    [UI_MENU_SPAWN_ST_FULL] = "Last: no room in your inventory for %s",
    [UI_MENU_SPAWN_NO_LIST] = "The game's text could not be read, so there is no list. Typed actor names still work.",
    [UI_MENU_SPAWN_UNAVAILABLE] = "Not available on this game version",
    [UI_MENU_SPAWN_CAT_ENEMIES] = "Enemies",
    [UI_MENU_SPAWN_CAT_WEAPONS] = "Weapons",
    [UI_MENU_SPAWN_CAT_BOWS] = "Bows and arrows",
    [UI_MENU_SPAWN_CAT_SHIELDS] = "Shields",
    [UI_MENU_SPAWN_CAT_FOOD] = "Roasted and frozen food",
    [UI_MENU_SPAWN_CAT_MATERIALS] = "Materials",
    [UI_MENU_SPAWN_CAT_ZONAI] = "Zonai devices",
    [UI_MENU_SPAWN_CAT_ANIMALS] = "Animals and horses",
    [UI_MENU_SPAWN_CAT_ARMOR] = "Armor",
    [UI_MENU_SPAWN_CAT_OBJECTS] = "Objects",
    [UI_MENU_SPAWN_CAT_MODS] = "Other actors from mods",
    [UI_MENU_SPAWN_SIZE] = "Size",
    [UI_MENU_SPAWN_SIZE_DESC] = "How big the actors are, against their usual size. Very large or very small ones can move oddly or get stuck.",
    [UI_MENU_SPAWN_PLACE] = "Where",
    [UI_MENU_SPAWN_PLACE_DESC] = "In front of Link, in front of the free camera where it looks (in front of Link while it is off), or at map coordinates you type. A place far from Link is not loaded, so the actors fall or vanish there.",
    [UI_MENU_SPAWN_PLACE_LINK] = "In front of Link",
    [UI_MENU_SPAWN_PLACE_CAMERA] = "At the free camera",
    [UI_MENU_SPAWN_PLACE_SPOT] = "At coordinates",
    [UI_MENU_SPAWN_SPOT] = "Coordinates",
    [UI_MENU_SPAWN_SPOT_DESC] = "Type the three numbers the game's map shows, with spaces between them: east, north, height.",
    [UI_MENU_SPAWN_SPOT_LINK] = "Use Link's position",
    [UI_MENU_SPAWN_SPOT_LINK_DESC] = "Fills in the coordinates of the place where Link stands now.",
    [UI_MENU_SPAWN_OFF_RIGHT] = "Move right",
    [UI_MENU_SPAWN_OFF_RIGHT_DESC] = "Shifts the spawn to the right, or to the left below 0. At coordinates: east and west.",
    [UI_MENU_SPAWN_OFF_UP] = "Move up",
    [UI_MENU_SPAWN_OFF_UP_DESC] = "Shifts the spawn up, or down below 0.",
    [UI_MENU_SPAWN_OFF_FORWARD] = "Move forward",
    [UI_MENU_SPAWN_OFF_FORWARD_DESC] = "Shifts the spawn further away, or closer below 0. At coordinates: north and south.",
    [UI_MENU_SPAWN_HEALTH] = "Health",
    [UI_MENU_SPAWN_HEALTH_DESC] = "The health of a spawned enemy or animal. 0 leaves it its own.",
    [UI_MENU_SPAWN_DROP] = "Drops",
    [UI_MENU_SPAWN_DROP_DESC] = "What a spawned enemy leaves behind when it is defeated, in place of its usual loot.",
    [UI_MENU_SPAWN_VALUE] = "Custom value",
    [UI_MENU_SPAWN_VALUE_DESC] = "Type a value the game's own placed actors can carry, as Name=Value (such as Drop__DropTable=NoDrop), and press Enter. true or false, a whole number, a number with a point or a name. Name= takes it out again. A value the actor does not know does nothing; a wrong one can misbehave or crash the game.",
    [UI_MENU_SPAWN_VALUE_BAD] = "That is not a value: type Name=Value, up to 12 of them.",
    [UI_MENU_SPAWN_VALUES_CLEAR] = "Clear custom values",
    [UI_MENU_SPAWN_VALUES_CLEAR_DESC] = "Takes out all the custom values listed above.",
    [UI_MENU_SPAWN_OTHER] = "%s (not in the list)",
    [UI_MENU_SPAWN_SETUPS] = "Saved spawn setups",
    [UI_MENU_SPAWN_SETUP_LOAD] = "Load a setup",
    [UI_MENU_SPAWN_SETUP_LOAD_DESC] = "Fills in the rows of the Spawn group from a saved setup. Spawn now then makes it.",
    [UI_MENU_SPAWN_SETUP_SAVE] = "Save this setup",
    [UI_MENU_SPAWN_SETUP_SAVE_DESC] = "Keeps everything chosen in the Spawn group as a small text file in the spawns folder of your profile.",
    [UI_MENU_SPAWN_SETUP_NAME] = "Save under a name",
    [UI_MENU_SPAWN_SETUP_NAME_DESC] = "Type a name and press Enter to save the setup under it. A setup of the same name is replaced.",
    [UI_MENU_SPAWN_SETUP_DELETE] = "Delete the setup",
    [UI_MENU_SPAWN_SETUP_DELETE_DESC] = "Deletes the setup shown under Load a setup.",
    [UI_MENU_SPAWN_SETUP_LOADED] = "Loaded %s",
    [UI_MENU_SPAWN_SETUP_PARTLY] = "Loaded %s, without the gear this game does not have now",
    [UI_MENU_SPAWN_SETUP_BAD] = "%s is damaged at line %d, so nothing was loaded",
    [UI_MENU_SPAWN_SETUP_SAVED] = "Saved %s",
    [UI_MENU_SPAWN_SETUP_NOT_SAVED] = "%s could not be saved",
    [UI_MENU_SPAWN_SETUP_DELETED] = "Deleted %s",
    [UI_MENU_RANDOM_GROUP] = "Randomizer",
    [UI_MENU_RANDOM_NOTE] = "Works on the overworld and the Depths from the next start. Use a save you do not mind losing.",
    [UI_MENU_RANDOM_ENEMIES] = "Random enemies",
    [UI_MENU_RANDOM_ENEMIES_DESC] = "Each ordinary enemy becomes another ordinary one, and flying ones another flyer. Camps stay camps. Story and quest enemies, shrines and dungeons keep their own.",
    [UI_MENU_RANDOM_BOSSES] = "Random bosses",
    [UI_MENU_RANDOM_BOSSES_DESC] = "Each roaming Hinox, Talus, Frox and Lynel becomes another of them. Story bosses keep their places.",
    [UI_MENU_RANDOM_ITEMS] = "Random items",
    [UI_MENU_RANDOM_ITEMS_DESC] = "Mushrooms, plants and fruit in the wild become others, and so do the ores, arrows, rupees and monster parts in chests and crates. One-off treasures stay where they are.",
    [UI_MENU_RANDOM_WEAPONS] = "Random weapons",
    [UI_MENU_RANDOM_WEAPONS_DESC] = "Weapons, bows and shields lying around, in chests and in enemies' hands become others of the same kind. Rare ones stay where they are.",
    [UI_MENU_RANDOM_SIZES] = "Random sizes",
    [UI_MENU_RANDOM_SIZES_DESC] = "Enemies, bosses, mushrooms, plants and fruit get a random size, from half to double.",
    [UI_MENU_RANDOM_SEED] = "Seed",
    [UI_MENU_RANDOM_SEED_DESC] = "The number the changes are drawn from. The same number gives the same world at every start; another one gives another world.",
    [UI_MENU_SPAWN_AGAIN_KEY] = "Spawn again",
    [UI_MENU_SPAWN_AGAIN_KEY_DESC] = "The key that spawns the actor spawner's last setup again (Cheats, Spawn).",
    [UI_MENU_SPAWN_AGAIN_PAD] = "Spawn again",
    [UI_MENU_SPAWN_AGAIN_PAD_DESC] = "The gamepad combo that spawns the actor spawner's last setup again (Cheats, Spawn).",
    [UI_MENU_GRP_SHADOWS] = "Shadows",
    [UI_MENU_GRP_AO] = "Ambient occlusion",
    [UI_MENU_GRP_SSR] = "Screen-space reflections",
    [UI_MENU_GRP_SSGI] = "Screen-space global illumination",
    [UI_MENU_GRP_ATMOS] = "Atmosphere",
    [UI_MENU_SUN_SHAFTS] = "Sun rays",
    [UI_MENU_SUN_SHAFTS_DESC] = "Rays of sunlight in the air around the sun, with darker streaks behind trees, cliffs "
                                "and clouds. They take their color from the sky. 0 turns them off.",
    [UI_MENU_GRP_WET] = "Rain on surfaces",
    [UI_MENU_WET] = "Wet surfaces",
    [UI_MENU_WET_DESC] = "In the rain, ground, stone and grass turn darker and glossier, and they dry slowly after it. "
                         "Places under a roof and caves stay dry. 0 % is the game's own look.",
    [UI_MENU_WET_PUDDLES] = "Puddles",
    [UI_MENU_WET_PUDDLES_DESC] = "How much of the level ground turns into puddles that mirror what stands around them. "
                                 "They fill while it rains and shrink afterwards. 0 % leaves them out.",
    [UI_MENU_WET_ALWAYS] = "Always wet",
    [UI_MENU_WET_ALWAYS_DESC] = "Keeps the world at least this wet in any weather, for photos. 0 % leaves it to the rain.",
    [UI_MENU_GRP_WATER] = "Water",
    [UI_MENU_WATER_WAVES] = "Finer waves",
    [UI_MENU_WATER_WAVES_DESC] = "Adds small waves of several sizes to the sea, lakes and rivers. Reflections and the "
                                 "view of the bed move with them. 0 % is the game's own water.",
    [UI_MENU_WATER_CLARITY] = "Clear water",
    [UI_MENU_WATER_CLARITY_DESC] = "Lets you see deeper into the water, down to the bed. 0 % is the game's own water.",
    [UI_MENU_WATER_TINT] = "Water tint",
    [UI_MENU_WATER_TINT_DESC] = "How strongly the color below tints the water. Deep water takes more of it than shallow "
                                "water. 0 % keeps the game's color.",
    [UI_MENU_WATER_TINT_COLOR] = "Water tint: color",
    [UI_MENU_WATER_TINT_COLOR_DESC] = "The color the water is tinted with.",
    [UI_MENU_WATER_TURQUOISE] = "Turquoise", [UI_MENU_WATER_BROWN] = "Brown",
    [UI_MENU_WATER_CAUSTICS] = "Light on the bed",
    [UI_MENU_WATER_CAUSTICS_DESC] = "Moving bands of sunlight on the bed of shallow water, as waves gather the light. "
                                    "Only where the sun reaches the water. 0 % turns them off.",
    [UI_MENU_WATER_FOAM] = "Shore foam",
    [UI_MENU_WATER_FOAM_DESC] = "Foam where the water meets the shore, and around rocks, posts and legs standing in it. "
                                "0 % turns it off.",
    [UI_MENU_WATER_GLOW] = "Light through waves",
    [UI_MENU_WATER_GLOW_DESC] = "Waves between you and the sun glow as the light shines through them. Strongest with a "
                                "low sun, and only where the sun reaches the water. 0 % turns it off.",
    [UI_MENU_WATER_RAIN] = "Raindrops on water",
    [UI_MENU_WATER_RAIN_DESC] = "Rings around raindrops on the water near you while it rains, not under bridges and "
                                "roofs. 0 % turns them off.",
    [UI_MENU_LIGHT_BEAMS] = "Light beams",
    [UI_MENU_LIGHT_BEAMS_DESC] = "Beams of sunlight in the air under trees, past cliffs and through openings, made "
                                 "from the game's own shadows. They show whichever way you look, unlike Sun rays, "
                                 "which need the sun in view. 0 turns them off.",
    [UI_MENU_GRP_WLIGHT] = "Placed lights",
    [UI_MENU_WLIGHT] = "Placed lights",
    [UI_MENU_WLIGHT_DESC] = "Lets you set down up to 32 lights in the world. They stay where you put them, also "
                            "after a restart. Press the Place light key (F3 by default, Controls, Keybinds) to set one "
                            "above the character; press it again while standing at a light to take that one away. "
                            "With the free camera on, the light goes where the camera is. When all 32 are placed, "
                            "a new one replaces the oldest.",
    [UI_MENU_WLIGHT_COLOR] = "Light color",
    [UI_MENU_WLIGHT_COLOR_DESC] = "The light's color. Type #RRGGBB here, or use the color field and the three rows "
                                  "below.",
    [UI_MENU_WLIGHT_RED] = "Red", [UI_MENU_WLIGHT_GREEN] = "Green", [UI_MENU_WLIGHT_BLUE] = "Blue",
    [UI_MENU_WLIGHT_PURPLE] = "Purple",
    [UI_MENU_WLIGHT_BRIGHT] = "Light brightness",
    [UI_MENU_WLIGHT_BRIGHT_DESC] = "At 100 the ground under a light placed above the character is about as bright as "
                                   "in sunlight.",
    [UI_MENU_WLIGHT_RADIUS] = "Light reach",
    [UI_MENU_WLIGHT_RADIUS_DESC] = "How far the light shines, in meters.",
    [UI_MENU_WLIGHT_SHADOWS] = "Light shadows",
    [UI_MENU_WLIGHT_SHADOWS_DESC] = "The light casts short shadows behind what is on screen, such as the character, "
                                    "grass and rocks. Things outside the picture cast none. With hardware ray tracing "
                                    "on, the four nearest lights cast full shadows.",
    [UI_MENU_WLIGHT_PLACE] = "Place a light here",
    [UI_MENU_WLIGHT_PLACE_DESC] = "Sets a light above the character, or at the free camera while that is on. It is "
                                  "selected at once, so the rows below change it.",
    [UI_MENU_WLIGHT_CLEAR] = "Remove all placed lights",
    [UI_MENU_WLIGHT_CLEAR_DESC] = "Takes away every light you placed.",
    [UI_MENU_WLIGHT_COUNT] = "%d of 32 placed",
    [UI_MENU_WLIGHT_PICK] = "Light to change",
    [UI_MENU_WLIGHT_PICK_DESC] = "The placed light the rows below change, while you watch. It blinks when you choose it. "
                                 "Next light: the rows set what the next light you place looks like, and the placed "
                                 "ones stay as they are.",
    [UI_MENU_WLIGHT_NEXT] = "Next light",
    [UI_MENU_WLIGHT_NAME_LAMP] = "%d: lamp, %.0f m away",
    [UI_MENU_WLIGHT_NAME_SPOT] = "%d: spotlight, %.0f m away",
    [UI_MENU_WLIGHT_GRP_BEAM] = "Direction",
    [UI_MENU_WLIGHT_GRP_PLACE] = "Position",
    [UI_MENU_WLIGHT_SHAPE] = "Light shape",
    [UI_MENU_WLIGHT_SHAPE_DESC] = "A lamp shines all around. A spotlight shines one way, in a beam you can aim.",
    [UI_MENU_WLIGHT_LAMP] = "Lamp",
    [UI_MENU_WLIGHT_SPOT] = "Spotlight",
    [UI_MENU_WLIGHT_AIM] = "New spotlights point",
    [UI_MENU_WLIGHT_AIM_DESC] = "Where a spotlight points when you place it. With the free camera, fly to the spot, "
                                "look at what you want lit and place the light.",
    [UI_MENU_WLIGHT_AIM_CAMERA] = "Where the camera looks",
    [UI_MENU_WLIGHT_AIM_DOWN] = "Straight down",
    [UI_MENU_WLIGHT_AIM_CHARACTER] = "At the character",
    [UI_MENU_WLIGHT_AIM_KEEP] = "As set above",
    [UI_MENU_WLIGHT_POINT_CAMERA] = "Point where the camera looks",
    [UI_MENU_WLIGHT_POINT_CAMERA_DESC] = "Turns the beam to the way the camera looks now.",
    [UI_MENU_WLIGHT_POINT_CHARACTER] = "Point at the character",
    [UI_MENU_WLIGHT_POINT_CHARACTER_DESC] = "Turns the beam of the selected light to where the character stands now.",
    [UI_MENU_WLIGHT_FOLLOW] = "Follow the character",
    [UI_MENU_WLIGHT_FOLLOW_DESC] = "The beam stays on the character as they move, like a stage light. The compass "
                                   "direction and the tilt below do nothing while this is on.",
    [UI_MENU_WLIGHT_HEADING] = "Compass direction",
    [UI_MENU_WLIGHT_HEADING_DESC] = "The way the beam points on the map: 0 north, 90 east, 180 south, 270 west.",
    [UI_MENU_WLIGHT_TILT] = "Light tilt",
    [UI_MENU_WLIGHT_TILT_DESC] = "-90 points the beam straight down, 0 level, 90 straight up.",
    [UI_MENU_WLIGHT_CONE] = "Beam width",
    [UI_MENU_WLIGHT_CONE_DESC] = "The angle of the beam from edge to edge. 20 is a torch, 60 a stage light, 120 a wide "
                                 "flood.",
    [UI_MENU_WLIGHT_SOFTNESS] = "Beam edge softness",
    [UI_MENU_WLIGHT_SOFTNESS_DESC] = "0 cuts the beam off in a sharp circle, 100 fades it from the middle out.",
    [UI_MENU_WLIGHT_GLOW] = "Show the light itself",
    [UI_MENU_WLIGHT_GLOW_DESC] = "Shows a small glowing ball where the light is. Off, only what it lights is seen.",
    [UI_MENU_WLIGHT_FIELD] = "Color field",
    [UI_MENU_WLIGHT_FIELD_DESC] = "Click or drag to choose a color. Left to right changes the hue, up and down the "
                                  "lightness.",
    [UI_MENU_WLIGHT_LIGHTNESS] = "Color lightness",
    [UI_MENU_WLIGHT_LIGHTNESS_DESC] = "Darker colors give less light. The hue and vividness stay the same.",
    [UI_MENU_WLIGHT_VIVID] = "Color vividness",
    [UI_MENU_WLIGHT_VIVID_DESC] = "From white light to the strongest color at this lightness and hue.",
    [UI_MENU_WLIGHT_HUE] = "Color hue",
    [UI_MENU_WLIGHT_HUE_DESC] = "Around the color wheel: 30 red, 110 yellow, 145 green, 200 cyan, 265 blue, 330 pink.",
    [UI_MENU_WLIGHT_SIDE] = "Move left or right",
    [UI_MENU_WLIGHT_SIDE_DESC] = "Moves the selected light sideways as the camera sees it, in meters from where it was "
                                 "when you chose it.",
    [UI_MENU_WLIGHT_HEIGHT] = "Move up or down",
    [UI_MENU_WLIGHT_HEIGHT_DESC] = "Raises or lowers the selected light, in meters from where it was when you chose it.",
    [UI_MENU_WLIGHT_AHEAD] = "Move closer or away",
    [UI_MENU_WLIGHT_AHEAD_DESC] = "Moves the selected light toward the camera (below 0) or away from it (above 0), in "
                                  "meters from where it was when you chose it.",
    [UI_MENU_WLIGHT_HERE] = "Bring the light here",
    [UI_MENU_WLIGHT_HERE_DESC] = "Moves the selected light above the character, or to the free camera while that is on.",
    [UI_MENU_WLIGHT_COPY] = "Copy the light",
    [UI_MENU_WLIGHT_COPY_DESC] = "Places a second light with the same look one meter beside this one and selects it.",
    [UI_MENU_WLIGHT_REMOVE] = "Remove this light",
    [UI_MENU_WLIGHT_REMOVE_DESC] = "Takes the selected light away.",
    [UI_MENU_WLIGHT_KEY] = "Place light key",
    [UI_MENU_WLIGHT_KEY_DESC] = "A key or mouse button that sets a light down above the character (at the free "
        "camera while that is on), or takes away the light standing there (Graphics, Placed lights). F3 by "
        "default; while it is set it presses no other button.",
    [UI_MENU_WLIGHT_PAD] = "Place light button",
    [UI_MENU_WLIGHT_PAD_DESC] = "Gamepad button or combo that sets down or takes away a placed light, as the key "
        "above does; buttons by position joined with +. none by default. Changes while the game runs.",
    [UI_MENU_WLIGHT_PLACED] = "Light placed (%.0f of 32)", [UI_MENU_WLIGHT_REMOVED] = "Light removed (%.0f left)",
    [UI_MENU_GRP_PARTICLES] = "Particles",
    [UI_MENU_GRP_PART_AIR] = "In the air",
    [UI_MENU_GRP_PART_RAIN] = "In the rain",
    [UI_MENU_PART_WHEN] = "When they show",
    [UI_MENU_PART_WHEN_DESC] =
        "Automatic follows the time, the weather and the place: fireflies on dry nights, butterflies on dry days, "
        "leaves where trees grow, embers around Death Mountain, snow while it snows, water while it rains. Nothing "
        "falls or flies in caves, in houses and in the Depths. Always shows whatever has an amount below, everywhere.",
    [UI_MENU_PART_AUTO] = "Automatic",
    [UI_MENU_PART_ALWAYS] = "Always",
    [UI_MENU_PART_FIREFLIES] = "Fireflies",
    [UI_MENU_PART_FIREFLIES_DESC] = 
        "Small glowing insects that drift over the ground at night and blink. 100 is a warm summer night; 0 turns "
        "them off.",
    [UI_MENU_PART_BUTTERFLIES] = "Butterflies",
    [UI_MENU_PART_BUTTERFLIES_DESC] = "Butterflies in a few colors that flutter about by day. 0 turns them off.",
    [UI_MENU_PART_LEAVES] = "Falling leaves",
    [UI_MENU_PART_LEAVES_DESC] = "Leaves that tumble down and blow with the wind. 0 turns them off.",
    [UI_MENU_PART_ASH] = "Ash and embers",
    [UI_MENU_PART_ASH_DESC] = "Flakes of ash and glowing embers in the air. 0 turns them off.",
    [UI_MENU_PART_SNOW] = "Snowflakes",
    [UI_MENU_PART_SNOW_DESC] = "Snow around the camera, on top of the snow the game draws itself. 0 turns it off.",
    [UI_MENU_RAIN_LENS] = "Drops on the lens",
    [UI_MENU_RAIN_LENS_DESC] = 
        "Beads of water on the camera lens while it rains, and drops that run down it. They dry when the rain stops"
        " or you take shelter. 0 turns them off.",
    [UI_MENU_RAIN_DRIPS] = "Dripping edges",
    [UI_MENU_RAIN_DRIPS_DESC] = 
        "Water that drips from the edges of roofs, rocks, branches and characters while it rains and for a while "
        "after. 0 turns it off.",
    [UI_MENU_GRP_EMITTER] = "Placed particles",
    [UI_MENU_EMITTER] = "Placed particles",
    [UI_MENU_EMITTER_DESC] = 
        "Lets you set down up to 32 spots in the world that give off particles, at any time and in any weather. "
        "They stay where you put them, also after a restart. Use the button below or the Place particles key "
        "(Controls, Keybinds). When all 32 are placed, a new one replaces the oldest.",
    [UI_MENU_EMITTER_KIND] = "New spot: particles",
    [UI_MENU_EMITTER_KIND_DESC] = "What the next spot you place gives off. Spots already placed keep theirs.",
    [UI_MENU_EMITTER_EMBERS] = "Embers",
    [UI_MENU_EMITTER_SPARKLES] = "Sparkles",
    [UI_MENU_EMITTER_FIREWORKS] = "Fireworks",
    [UI_MENU_EMITTER_AMOUNT] = "New spot: amount",
    [UI_MENU_EMITTER_AMOUNT_DESC] = 
        "How many particles the next spot you place gives off. Spots already placed keep theirs.",
    [UI_MENU_EMITTER_RADIUS] = "New spot: reach",
    [UI_MENU_EMITTER_RADIUS_DESC] = 
        "How far the particles of the next spot you place spread, in meters. Spots already placed keep theirs.",
    [UI_MENU_EMITTER_PLACE] = "Place or remove a spot here",
    [UI_MENU_EMITTER_PLACE_DESC] = 
        "Does what the Place particles key does: sets a spot down at the character's feet (at the free camera while"
        " that is on), or takes away the spot that is there.",
    [UI_MENU_EMITTER_CLEAR] = "Remove all placed particles",
    [UI_MENU_EMITTER_CLEAR_DESC] = "Takes away every spot you placed.",
    [UI_MENU_EMITTER_COUNT] = "%d of 32 placed",
    [UI_MENU_EMITTER_KEY] = "Place particles key",
    [UI_MENU_EMITTER_KEY_DESC] = 
        "A key or mouse button that sets down a spot that gives off particles, or takes away the one that is there,"
        " while Placed particles is on (Graphics, Particles). None by default; while it is set it presses no other "
        "button.",
    [UI_MENU_EMITTER_PAD] = "Place particles button",
    [UI_MENU_EMITTER_PAD_DESC] = 
        "Gamepad button or combo that sets down or takes away a particle spot, as the key above does; buttons by "
        "position joined with +. none by default. Changes while the game runs.",
    [UI_MENU_EMITTER_PLACED] = "Particles placed (%.0f of 32)",
    [UI_MENU_EMITTER_REMOVED] = "Particles removed (%.0f left)",
    [UI_MENU_MOTION_BLUR] = "Motion blur",
    [UI_MENU_MOTION_BLUR_DESC] = "Blurs the world along the camera's movement when you turn or run, as a film camera "
                                 "does. Link and other characters stay sharp. 50 is a film camera's look; 0 turns "
                                 "it off.",
    [UI_MENU_GRP_SCENERY] = "Fog, light and bloom",
    [UI_MENU_SCENERY_NOTE] = "The settings below change the game's own fog, light and cloud tables when the game starts. "
                             "Restart to apply. 100 % is the game's own look; a palette mod stays and these apply on "
                             "top.",
    [UI_MENU_SCENERY_FOG] = "Fog",
    [UI_MENU_SCENERY_FOG_DESC] = "How thick the game's fog is: the haze over the land, cave fog and the murk under "
                                 "water. 0 removes it and you see to the horizon; above 100 % the distance fades "
                                 "sooner. Changes at once.",
    [UI_MENU_SCENERY_SKY_FOG] = "Fog seen from the sky",
    [UI_MENU_SCENERY_SKY_FOG_DESC] = "How much fog hides the surface when you look down from the sky islands. Restart "
                                     "required.",
    [UI_MENU_SCENERY_CAVE_FOG] = "Cave fog",
    [UI_MENU_SCENERY_CAVE_FOG_DESC] = "How thick the fog in caves is. 0 removes it. Restart required.",
    [UI_MENU_SCENERY_INDOOR_FOG] = "Indoor fog",
    [UI_MENU_SCENERY_INDOOR_FOG_DESC] = "The haze inside houses and other rooms. Off clears it. Restart required.",
    [UI_MENU_HIDE_LENS_FLARE] = "Hide lens flare",
    [UI_MENU_HIDE_LENS_FLARE_DESC] = "Removes the lens flare: the coloured spots, rings and glare the sun draws across the "
                                     "picture when the camera faces it. The game turns it off the same way in some "
                                     "cutscenes. Applies at once.",
    [UI_MENU_SCENERY_BLOOM] = "Bloom",
    [UI_MENU_SCENERY_BLOOM_DESC] = "The glow around bright light and sky. 0 turns it off. Restart required.",
    [UI_MENU_SCENERY_DAY_LIGHT] = "Daylight",
    [UI_MENU_SCENERY_DAY_LIGHT_DESC] = "How bright the sun and sky light the land from sunrise to sunset. Restart "
                                       "required.",
    [UI_MENU_SCENERY_NIGHT_LIGHT] = "Night light",
    [UI_MENU_SCENERY_NIGHT_LIGHT_DESC] = "How bright the moon and sky light the land at night. Lower values give darker "
                                         "nights; the fog darkens with them. Restart required.",
    [UI_MENU_SCENERY_CAVE_LIGHT] = "Cave light",
    [UI_MENU_SCENERY_CAVE_LIGHT_DESC] = "How bright caves are. Lower values make them darker, with darker fog. Restart "
                                        "required.",
    [UI_MENU_SCENERY_GLOW] = "Radiant armor glow",
    [UI_MENU_SCENERY_GLOW_DESC] = "How brightly the Radiant set lights the area around Link. Restart required.",
    [UI_MENU_SCENERY_GLOW_REACH] = "Radiant armor reach",
    [UI_MENU_SCENERY_GLOW_REACH_DESC] = "How far the Radiant set's light reaches around Link: 200 % lights twice as far. "
                                        "Restart required.",
    [UI_MENU_GRP_CLOUDS] = "Clouds",
    [UI_MENU_SCENERY_CLOUD_DENSITY] = "Cloud cover",
    [UI_MENU_SCENERY_CLOUD_DENSITY_DESC] = "How much of the sky the clouds cover. Restart required.",
    [UI_MENU_SCENERY_CLOUD_OPACITY] = "Cloud opacity",
    [UI_MENU_SCENERY_CLOUD_OPACITY_DESC] = "How solid the clouds look. 0 removes them. Restart required.",
    [UI_MENU_SCENERY_CLOUD_SIZE] = "Cloud size",
    [UI_MENU_SCENERY_CLOUD_SIZE_DESC] = "How big each cloud is. Restart required.",
    [UI_MENU_SCENERY_CLOUD_SPEED] = "Cloud speed",
    [UI_MENU_SCENERY_CLOUD_SPEED_DESC] = "How fast the clouds drift. 0 stops them. Restart required.",
    [UI_MENU_SCENERY_CLOUD_HIGH] = "Higher clouds",
    [UI_MENU_SCENERY_CLOUD_HIGH_DESC] = "Raises the cloud layer higher above the land. Restart required.",
    [UI_MENU_SCENERY_SKY_BIOMES] = "Sky biomes",
    [UI_MENU_SCENERY_SKY_BIOMES_DESC] = "Gives each sky island the climate of the land below it, with that land's "
                                        "weather and light, as the Hebra and Gerudo skies already have. Off: most sky "
                                        "islands share one climate. Restart required.",
    [UI_MENU_GRP_HWRT] = "Hardware ray tracing",
    [UI_MENU_GRP_STYLE] = "Style",
    [UI_MENU_GRP_AA] = "Anti-aliasing",
    [UI_MENU_GRP_SUPERSAMPLING] = "Supersampling",
    [UI_MENU_GRP_CG_STATUS] = "Status",
    [UI_MENU_GRP_CG_PRESETS] = "Presets",
    [UI_MENU_GRP_CG_TONEMAP] = "Tone curve",
    [UI_MENU_GRP_CG_TONE] = "Tone",
    [UI_MENU_GRP_CG_COLOR] = "Color",
    [UI_MENU_GRP_CG_LUT] = "3D LUT (.cube)",
    [UI_MENU_GRP_CG_CLARITY] = "Clarity",
    [UI_MENU_GRP_CG_OUTPUT] = "Output and HDR",
    [UI_MENU_GRP_GAME_CAMERA] = "Game camera",
    [UI_MENU_GRP_FC_STATUS] = "Free camera",
    [UI_MENU_GRP_FC_LENS] = "Lens and framing",
    [UI_MENU_GRP_FC_FLIGHT] = "Flight",
    [UI_MENU_GRP_FC_TIME] = "Time scale",
    [UI_MENU_GRP_FC_PATHS] = "Camera paths",
    [UI_MENU_GRP_FC_DOF] = "Depth of field",
    [UI_MENU_GRP_RUNNING] = "Running",
    [UI_MENU_GRP_LANGUAGE] = "Language",
    [UI_MENU_GRP_PRESENCE] = "Presence",
    [UI_MENU_GRP_BUILD] = "Build",
    [UI_MENU_KEYBINDS_NOTE] = "Set under Controls, Keybinds",
    [UI_MENU_WINDOW_SIZE_FULLSCREEN] = "Fullscreen is on, so the window size is not used; set Window mode to "
                                       "Windowed to pick one.",
    [UI_MENU_WINDOW_SIZE_TYPED] = "Custom window size",
    [UI_MENU_WINDOW_SIZE_TYPED_DESC] = "Type any window size as width x height, such as 2560x1080, and press Enter: "
                                       "from 640x360 to 7680x4320.",
    [UI_MENU_OUTPUT_RES_TYPED] = "Custom game resolution",
    [UI_MENU_OUTPUT_RES_TYPED_DESC] = "Type any game resolution as width x height, such as 3440x1440, and press "
                                      "Enter: from 1280x720 to 7680x4320 (odd numbers are rounded down to even ones). "
                                      "Any shape from 4:3 to 48:9 gets a HUD layout of its own. Applies after a "
                                      "restart.",
    [UI_MENU_RENDER_SCALE_EXACT] = "Exact 3D render scale",
    [UI_MENU_RENDER_SCALE_EXACT_DESC] = "Any Render scale from 25 to 400 %: type it with the keyboard, or step it "
                                        "with left and right. Applies after a restart.",
    [UI_MENU_ENTRY_BAD] = "Not a size in range: nothing was changed.",
    [UI_MENU_PROF_PINNED] = "Pinned (A clears it)",
    [UI_MENU_PROF_NOT_PINNED] = "Not pinned",
    [UI_MENU_PROF_EXPORT_NOW] = "Export now",
    [UI_MENU_AA_COST] = "MSAA costs the most",
    [UI_MENU_AA_COST_VALUE] = "4x: 8.5 ms, 56 % of the added effects",
    [UI_MENU_AA_COST_DESC] = "MSAA draws every pass of the 3D scene with several samples a pixel instead of smoothing "
                             "the finished picture, so it costs far more than the other options here. Measured at "
                             "3840 × 2160 on an RTX 4090, 4x took 8.5 ms of a 20.7 ms frame, 56 % of all the effects "
                             "the port adds, and 8x with Supersample shading dropped the same scene from 52.3 to 33.6 "
                             "fps. SMAA and FXAA are one pass each over the finished picture and cost a fraction of "
                             "that. 4x Standard is the clean setting; 8x leaves dots on hair and leaf edges.",
    [UI_MENU_CG_ST_GRADE] = "Scene grade",
    [UI_MENU_CG_ST_GRADE_DESC] = "Color grading changes only the 3D scene, before the HUD is drawn over it. The HUD "
                                 "and this menu keep their colors.",
    [UI_MENU_CG_ST_WAITING] = "Waiting for the 3D scene",
    [UI_MENU_CG_ST_ON] = "On",
    [UI_MENU_CG_ST_NEXT] = "On from the next scene",
    [UI_MENU_CG_ST_HUD] = "HUD not graded",
    [UI_MENU_CG_ST_OUT] = "Profile and output",
    [UI_MENU_CG_ST_OUT_DESC] = "SDR and HDR keep grading profiles of their own: the sliders change the one shown "
                               "here. Under it, the format the picture goes to the screen in now.",
    [UI_MENU_CG_BYPASS_HOTKEY] = "Bypass grade hotkey",
    [UI_MENU_CG_BYPASS_HOTKEY_DESC] = "Opens the Keybinds tab, where a key or a gamepad button turns the grade off "
                                      "and on while you play, to compare.",
    [UI_MENU_CG_HDR_NOTE] = "In HDR the picture goes through the HDR tone mapper; the exposure "
                            "and white balance below apply before it.",
    [UI_MENU_CG_LUT_NONE] = "None",
    [UI_MENU_CG_LUT_INFO] = "Loaded LUT",
    [UI_MENU_CG_LUT_INFO_DESC] = "The grid size and input range of the LUT in use.",
    [UI_MENU_CG_LUT_INFO_VALUE] = "%d points a side (range %.2f to %.2f)",
    [UI_MENU_CG_LUT_NONE_LOADED] = "None (put .cube files in the color-luts folder)",
    [UI_MENU_CG_LUT_ERROR] = "Error: %s",
    [UI_MENU_CG_LUT_SDR_ONLY] = "3D LUTs apply in SDR only.",
    [UI_MENU_CG_CLARITY_SDR_ONLY] = "Clarity applies in SDR only.",
    [UI_MENU_GO_FREECAM_VALUE] = "Its own tab",
    [UI_MENU_GO_FREECAM_DESC] = "The free camera, its lens and flight settings, slow motion, camera paths and depth "
                                "of field are on the Free camera tab. A opens it.",
    [UI_MENU_FC_ST_OFF] = "Off",
    [UI_MENU_FC_ST_FLY] = "Free fly",
    [UI_MENU_FC_ST_LOCK] = "Lock view",
    [UI_MENU_FC_ST_ORBIT] = " (orbit)",
    [UI_MENU_FC_STATE] = "Camera state",
    [UI_MENU_FC_STATE_DESC] = "While flying, this row shows position, yaw, pitch, roll, field of view and speed. "
                              "Move with the left stick or WASD and look with the right stick or mouse. ZR raises "
                              "the camera and ZL lowers it. L halves the speed and R doubles it. Use the D-pad "
                              "to roll left or right and zoom in or out. Available on game versions 1.2.1 and 1.4.3.",
    [UI_MENU_FC_CONTROLS] = "Move with the left stick or WASD. Look with the right stick or mouse.",
    [UI_MENU_FC_HOTKEY] = "Free camera hotkey",
    [UI_MENU_FC_HOTKEY_DESC] = "Opens the Keybinds tab, where you set the gamepad combo or key that starts, locks and "
                               "leaves the free camera.",
    [UI_MENU_FC_PATH] = "Camera path",
    [UI_MENU_FC_PATH_DESC] = "A smooth curve through the keyframes you add; Play path flies the camera along it.",
    [UI_MENU_FC_PATH_PLAYING] = "Playing (%d keyframes, %.0f%%)",
    [UI_MENU_FC_PATH_KEYS] = "%d of 64 keyframes",
    [UI_MENU_FC_PATH_NOTE] = "Saved in the freecam-paths folder",
    [UI_MENU_FC_PATH_LOAD] = "Saved path",
    [UI_MENU_FC_PATH_LOAD_DESC] = "Loads a camera path saved with Save path to file, replacing the keyframes. A opens "
                                  "the list; pick one to load it.",
    [UI_MENU_VERSION_LABEL] = "Version",
    [UI_MENU_VERSION_NOTE] = "Copy system info has the rest",
    [UI_MENU_VERSION_DESC] = "The port build and the game update in use. Copy system info (System, Problem reports) "
                             "puts them with the GPU, driver and Vulkan details for a bug report.",
    [UI_MENU_FIXED_MENU] = "Settings menu",
    [UI_MENU_FIXED_MENU_DESC] = "Opens and closes this menu. The keys are fixed; the gamepad combo follows the "
                                "buttons bound to Minus and Plus.",
    [UI_MENU_FIXED_OVERLAY_DESC] = "Steps the performance overlay through Off, FPS, Full and Pipeline. F10 is fixed; "
                                   "the gamepad combo follows the buttons bound to L3 and R3.",
    [UI_MENU_FIXED_FULLSCREEN_DESC] = "Switches borderless fullscreen on and off and saves it in totk.ini. A fixed "
                                      "key.",
    [UI_MENU_FIXED_FLIGHT_DESC] = "Writes the flight recorder's last frames to the log folder, while the flight "
                                  "recorder is on (System, Advanced). A fixed key.",
    [UI_MENU_QUIT_CONFIRM] = "Close the game? Progress since the last save is lost.",
    [UI_MENU_GRP_MENU_BG] = "Menu background",
    [UI_MENU_MENU_BG] = "Background image",
    [UI_MENU_MENU_BG_DESC] = "A picture of your own behind this menu while it is open. Put PNG, JPG, BMP or TGA files in the backgrounds folder next to totk.exe (the menu makes the folder), press Reload list, then pick one here. Off shows the game behind the menu as before. Applies at once.",
    [UI_MENU_MENU_BG_OFF] = "Off",
    [UI_MENU_MENU_BG_FIT] = "Fit",
    [UI_MENU_MENU_BG_FIT_DESC] = "Cover fills the screen and cuts off what overhangs; Contain shows the whole picture with black bars; Stretch fills the screen and distorts the picture when its shape differs.",
    [UI_MENU_MENU_BG_COVER] = "Cover",
    [UI_MENU_MENU_BG_CONTAIN] = "Contain",
    [UI_MENU_MENU_BG_STRETCH] = "Stretch",
    [UI_MENU_MENU_BG_DIM] = "Darken",
    [UI_MENU_MENU_BG_DIM_DESC] = "How much the picture is darkened so the menu text stays readable, in percent.",
    [UI_MENU_MENU_BG_BLUR] = "Blur",
    [UI_MENU_MENU_BG_BLUR_DESC] = "How soft the picture is, in pixels at 1080p. 0 keeps it sharp. A change loads the picture again, which takes a moment for a large photo.",
    [UI_MENU_MENU_BG_RELOAD] = "Reload list",
    [UI_MENU_MENU_BG_RELOAD_DESC] = "Reads the backgrounds folder again, for pictures added while the game runs.",
    [UI_MENU_MENU_BG_EMPTY] = "No pictures in the backgrounds folder yet",
    [UI_MENU_THEME] = "Menu theme",
    [UI_MENU_THEME_DESC] = "Colour palette for the F1 settings menu. Default (black pyramid: charcoal stone on royal blue with gold accents), Zonai (deep slate with emerald and gold), Sheikah (midnight navy with cyan and amber), Blood Moon (obsidian with crimson and warm ivory), Light (warm parchment with dark ink), Ryan Keijzer (the channel logo: outline black and hair brown with the logo's teal), or Custom (your own colours from the rows below). Applies at once.",
    [UI_MENU_THEME_DEFAULT] = "Default",
    [UI_MENU_THEME_ZONAI] = "Zonai",
    [UI_MENU_THEME_SHEIKAH] = "Sheikah",
    [UI_MENU_THEME_BLOOD_MOON] = "Blood Moon",
    [UI_MENU_THEME_LIGHT] = "Light",
    [UI_MENU_THEME_RK] = "Ryan Keijzer",
    [UI_MENU_THEME_CUSTOM] = "Custom",
    [UI_MENU_GRP_MENU_COLORS] = "Menu colours",
    [UI_MENU_COL_NOTE] = "Edit any colour to paint the menu your own: the theme switches to Custom and totk.ini keeps the colours. The built-in themes keep their own palettes; Custom brings yours back.",
    [UI_MENU_COL_BACKGROUND] = "Background",
    [UI_MENU_COL_BACKGROUND_DESC] = "The menu window and its popups.",
    [UI_MENU_COL_PANEL] = "Panel",
    [UI_MENU_COL_PANEL_DESC] = "Buttons, input frames and tabs at rest.",
    [UI_MENU_COL_PANEL_HOVER] = "Panel (hover)",
    [UI_MENU_COL_PANEL_HOVER_DESC] = "The same controls while the pointer or cursor is over them.",
    [UI_MENU_COL_PANEL_ACTIVE] = "Panel (active)",
    [UI_MENU_COL_PANEL_ACTIVE_DESC] = "The same controls while held, and the selected tab.",
    [UI_MENU_COL_HEADER] = "Header",
    [UI_MENU_COL_HEADER_DESC] = "Selected list entries and expanding headers.",
    [UI_MENU_COL_TEXT] = "Text",
    [UI_MENU_COL_TEXT_DESC] = "Normal menu text.",
    [UI_MENU_COL_TEXT_MUTED] = "Text (muted)",
    [UI_MENU_COL_TEXT_MUTED_DESC] = "Notes and values under their labels, and disabled rows.",
    [UI_MENU_COL_ACCENT] = "Accent",
    [UI_MENU_COL_ACCENT_DESC] = "The focus highlight: the cursor bar, the selected tab's line and the divider.",
    [UI_MENU_COL_SEPARATOR] = "Separator",
    [UI_MENU_COL_SEPARATOR_DESC] = "The line between the rows and the description, and box outlines.",
    [UI_MENU_COL_WARN] = "Warning",
    [UI_MENU_COL_WARN_DESC] = "Warning paragraphs on the pages.",
    [UI_MENU_MENU_PRESET_SAVE] = "Save colour preset",
    [UI_MENU_MENU_PRESET_SAVE_DESC] = "Writes the ten colours above as a new file in the menu-presets folder next to totk.exe.",
    [UI_MENU_MENU_PRESET_LOAD] = "Load colour preset",
    [UI_MENU_MENU_PRESET_LOAD_DESC] = "Applies a preset saved here or put in the menu-presets folder; the theme switches to Custom.",
    [UI_MENU_MENU_PRESET_DELETE] = "Delete colour preset",
    [UI_MENU_MENU_PRESET_DELETE_DESC] = "Removes the selected preset's file from the menu-presets folder.",
    [UI_MENU_MENU_PRESET_NONE] = "No colour presets yet",
    [UI_MENU_MENU_PRESET_BAD] = "The preset could not be read",
    [UI_MENU_GRP_MENU_FONT] = "Menu font",
    [UI_MENU_MENU_FONT] = "Menu font",
    [UI_MENU_MENU_FONT_DESC] = "The font that draws the menu. Copy .ttf or .otf files into the fonts folder next to totk.exe and pick one here; one the game cannot read falls back to the built-in font. Applies at once.",
    [UI_MENU_FONT_BUILTIN] = "Built-in (Roboto)",
    [UI_MENU_FONT_MISSING] = "That file is not in the fonts folder",
    [UI_MENU_FONT_EMPTY] = "No .ttf or .otf files in the fonts folder yet",
    [UI_MENU_BG_MUTE] = "Mute in the background",
    [UI_MENU_BG_MUTE_DESC] = "On (the default), the sound fades out while another window is in front or the game is "
        "minimised, and fades back in when you return.",
    [UI_MENU_BG_FPS] = "Frame rate in the background",
    [UI_MENU_BG_FPS_DESC] = "A lower frame limit while another window is in front or the game is minimised, to save power "
        "and keep the desktop responsive. At 10 FPS the game also runs slower until you return. Off "
        "keeps the normal limit.",
    [UI_MENU_BG_FPS_OFF] = "Off",
    [UI_MENU_SAVE_BACKUPS] = "Save commit backups",
    [UI_MENU_SAVE_BACKUPS_DESC] = "Automatic copies of previous saves kept in profile/save-backup (1 to 50; default 3). "
                                  "Older commit backups past this limit are deleted; boot, manual and safety snapshots stay.",
    [UI_MENU_SAVE_BOOT_BACKUPS] = "Save boot snapshots",
    [UI_MENU_SAVE_BOOT_BACKUPS_DESC] = "Automatic save snapshots taken on startup when your save changed since the newest "
                                       "snapshot (0 to 50; default 10). Set to 0 to turn boot snapshots off.",
    [UI_MENU_DEVICE_PRESET] = "Recommended for this PC",
    [UI_MENU_DEVICE_PRESET_DESC] = "One-click reset to the tested resolution, upscaler, shadow and frame-rate preset for this "
                                   "handheld or desktop GPU tier. You can still change every setting freely afterwards.",
    [UI_MENU_DEVICE_PRESET_APPLIED] = "Applied recommended preset for this PC",
    [UI_MENU_GRP_FIRST_PERSON] = "First person",
    [UI_MENU_FIRST_PERSON] = "First-person camera",
    [UI_MENU_FIRST_PERSON_DESC] = "Mounts the camera on Link's head bone while roaming, riding, climbing, swimming, gliding "
                                  "or locking on. Automatically yields to the game camera for bow aiming, Purah Pad scope, "
                                  "dialogue, menus, cutscenes and Free Camera.",
    [UI_MENU_FIRST_PERSON_FOV] = "First-person FOV",
    [UI_MENU_FIRST_PERSON_FOV_DESC] = "Vertical field of view in degrees while First-person camera is active (45 to 115; 0 "
                                      "keeps the game's own FOV).",
    [UI_MENU_FIRST_PERSON_HEIGHT] = "Eye height offset",
    [UI_MENU_FIRST_PERSON_HEIGHT_DESC] = "Vertical offset in centimetres from Link's Head bone (-40 to +40 cm; default 8 cm).",
    [UI_MENU_FIRST_PERSON_FORWARD] = "Eye forward offset",
    [UI_MENU_FIRST_PERSON_FORWARD_DESC] = "Forward offset in centimetres along the horizontal view direction (-25 to +40 cm; default 10 cm). "
                                          "Looking down moves the eye up to 15 cm further forward so the view clears the chest.",
    [UI_MENU_FIRST_PERSON_HIDE] = "Hide Link in first person",
    [UI_MENU_FIRST_PERSON_HIDE_DESC] = "Uses the engine's camera-proximity hide so Link's head, hair and gear do not clip "
                                       "into the view.",
    [UI_MENU_FIRST_PERSON_VIEW] = "View direction",
    [UI_MENU_FIRST_PERSON_VIEW_DESC] = "Where the first-person view points. Camera: you aim it with the mouse or right stick. "
                                       "Link's facing: the same, but while Link moves the view turns toward the way he "
                                       "faces. Head: locked to Link's head, turning, nodding and tilting with it; the mouse "
                                       "and stick then only steer Link.",
    [UI_MENU_FIRST_PERSON_VIEW_CAMERA] = "Camera",
    [UI_MENU_FIRST_PERSON_VIEW_FACING] = "Link's facing",
    [UI_MENU_FIRST_PERSON_VIEW_HEAD] = "Head",
    [UI_MENU_FIRST_PERSON_FOLLOW_MS] = "Follow smoothing",
    [UI_MENU_FIRST_PERSON_FOLLOW_MS_DESC] = "How gently the view catches up, in milliseconds. Lower turns faster.",
    [UI_MENU_GRP_INV_CAM] = "Inventory camera",
    [UI_MENU_INV_CAM] = "Inventory camera",
    [UI_MENU_INV_CAM_DESC] = "Frames Link in the inventory by the item under the cursor: a weapon in his right hand, a "
                             "bow or shield in his left, armour on his body. Press L3 (Left Ctrl) for Look mode: the "
                             "panels go, and you turn, tilt, zoom and move the view with the sticks and ZL / ZR, or with "
                             "the mouse. Off: the game's own camera.",
    [UI_MENU_INV_CAM_TRANSITION] = "Camera glide time",
    [UI_MENU_INV_CAM_TRANSITION_DESC] = "How long the camera takes to glide from one shot to the next, in milliseconds "
                                        "(0 cuts at once; default 350).",
    [UI_MENU_INV_CAM_HOVER_DELAY] = "Show item after",
    [UI_MENU_INV_CAM_HOVER_DELAY_DESC] = "Seconds an item stays under the cursor before the camera shows it by itself "
                                         "(default 10; 0 shows it only when you ask for it in Look mode).",
    [UI_MENU_INV_CAM_AUTO] = "Show items at once",
    [UI_MENU_INV_CAM_AUTO_DESC] = "The camera moves to each item as soon as the cursor reaches it, without waiting.",
    [UI_MENU_INV_CAM_HEAD_ZOOM] = "Head armor zoom",
    [UI_MENU_INV_CAM_BODY_ZOOM] = "Body armor zoom",
    [UI_MENU_INV_CAM_LEGS_ZOOM] = "Leg armor zoom",
    [UI_MENU_INV_CAM_ZOOM_DESC] = "The camera frames each armor piece by its own size. Higher moves closer, lower "
                                  "moves back (default 100 %).",
    [UI_MENU_INV_CAM_HEAD_HEIGHT] = "Head armor height",
    [UI_MENU_INV_CAM_BODY_HEIGHT] = "Body armor height",
    [UI_MENU_INV_CAM_LEGS_HEIGHT] = "Leg armor height",
    [UI_MENU_INV_CAM_HEIGHT_DESC] = "Points the camera higher or lower than the middle of the piece, in centimetres "
                                    "(default 0).",
    [UI_MENU_ARMOR_PREVIEW] = "Try on armor",
    [UI_MENU_ARMOR_PREVIEW_DESC] = "On the armor tab, Link in the inventory shows the piece under the cursor before you "
                                   "equip it. The new armor screen does this by itself. ZL pins the piece, so it "
                                   "stays on while you try others; hold ZL to unpin all. ZR equips all pinned pieces; hold ZR to save them as an armor set. "
                                   "Moving on or closing the inventory brings your own outfit back. Nothing is equipped until you choose it.",
    [UI_MENU_GRP_ARMOR_LOOK] = "Armor look",
    [UI_MENU_ARMOR_LOOK] = "Show other armor",
    [UI_MENU_ARMOR_LOOK_DESC] = "Link shows the pieces you pick here and keeps the defense, effects and set bonus of the "
                                "armor he wears. The inventory still shows the armor he wears, and your save is not "
                                "changed. Off by default. Game versions 1.2.1 and 1.4.3.",
    [UI_MENU_ARMOR_LOOK_PICK_DESC] = "The piece Link shows here, from the armor you own. A costume that covers the whole body "
                                     "hides the other two picks.",
    [UI_MENU_ARMOR_LOOK_WORN] = "What Link wears",
    [UI_MENU_ARMOR_LOOK_BARE] = "Nothing",
    [UI_MENU_ARMOR_LOOK_DYE_HEAD] = "Head dye",
    [UI_MENU_ARMOR_LOOK_DYE_BODY] = "Body dye",
    [UI_MENU_ARMOR_LOOK_DYE_LEGS] = "Legs dye",
    [UI_MENU_ARMOR_LOOK_DYE_DESC] = "The color of the piece shown. It costs nothing, and the piece in your inventory keeps its own.",
    [UI_MENU_ARMOR_DELETE] = "Allow removing armor",
    [UI_MENU_ARMOR_DELETE_DESC] = "Adds a Remove choice to each piece in the armor list below, for armor you do not want to "
                                  "keep. A removed piece is gone for good, and the game may not offer it again. Off by "
                                  "default. Game versions 1.2.1 and 1.4.3.",
    [UI_MENU_ARMOR_DELETE_ROW] = "Remove",
    [UI_MENU_ARMOR_DELETE_ROW_DESC] = "Takes this one piece out of your inventory for good. Choose it twice to confirm. "
                                      "Load an earlier save to get it back.",
    [UI_MENU_ARMOR_DELETE_SURE] = "Remove for good?",
    [UI_MENU_ARMOR_DELETE_WORN] = "Link wears this piece",
    [UI_MENU_GRP_DYE] = "Dye outfit",
    [UI_MENU_DYE_ALL] = "Whole outfit",
    [UI_MENU_DYE_HEAD] = "Head",
    [UI_MENU_DYE_BODY] = "Body",
    [UI_MENU_DYE_LEGS] = "Legs",
    [UI_MENU_DYE_DESC] = "Dyes the clothes Link is wearing, at once and for free. No dye shop or materials needed. The dye "
                         "is saved with your game like one from the shop. Default takes it off.",
    [UI_MENU_DYE_MIXED] = "Mixed",
    [UI_MENU_DYE_NOTHING] = "Nothing worn here",
    [UI_MENU_DYE_CANNOT] = "This piece cannot be dyed",
    [UI_MENU_DYE_0] = "Default",
    [UI_MENU_DYE_1] = "Blue",
    [UI_MENU_DYE_2] = "Red",
    [UI_MENU_DYE_3] = "Yellow",
    [UI_MENU_DYE_4] = "White",
    [UI_MENU_DYE_5] = "Black",
    [UI_MENU_DYE_6] = "Purple",
    [UI_MENU_DYE_7] = "Green",
    [UI_MENU_DYE_8] = "Light blue",
    [UI_MENU_DYE_9] = "Navy",
    [UI_MENU_DYE_10] = "Orange",
    [UI_MENU_DYE_11] = "Pink",
    [UI_MENU_DYE_12] = "Crimson",
    [UI_MENU_DYE_13] = "Light yellow",
    [UI_MENU_DYE_14] = "Brown",
    [UI_MENU_DYE_15] = "Gray",
    [UI_MENU_GRP_ZGW_COLORS] = "ZGW colors",
    [UI_MENU_ZGWC_SCOPE] = "Change for",
    [UI_MENU_ZGWC_SCOPE_DESC] = "All outfits changes the colors every outfit shares. This outfit only gives the clothes "
                                "worn now colors of their own.",
    [UI_MENU_ZGWC_SCOPE_ALL] = "All outfits",
    [UI_MENU_ZGWC_SCOPE_OWN] = "This outfit only",
    [UI_MENU_ZGWC_SKIN] = "Skin",
    [UI_MENU_ZGWC_HAIR] = "Hair",
    [UI_MENU_ZGWC_EYES] = "Eyes",
    [UI_MENU_ZGWC_NAILS] = "Nails",
    [UI_MENU_ZGWC_DESC] = "The same colors as ZGW's Advanced Customisation in the dye shop, and saved in the same place.",
    [UI_MENU_ZGWC_SHARED] = "Use the shared colors",
    [UI_MENU_ZGWC_SHARED_DESC] = "The clothes worn now go back to the colors all outfits share.",
    [UI_MENU_GRP_UI_LAYOUT] = "Inventory layout",
    [UI_MENU_UI_LAYOUT] = "Layout",
    [UI_MENU_UI_LAYOUT_DESC] = "Where the inventory's panels are and how big. Pick one of your saved layouts, or the game's own. It changes at once.",
    [UI_MENU_UI_LAYOUT_GAME] = "Game's own",
    [UI_MENU_UI_LAYOUT_EDIT] = "Edit with the mouse",
    [UI_MENU_UI_LAYOUT_EDIT_DESC] = "Move and stretch the inventory's panels with the mouse, then save them as a layout. Open the inventory first, then this menu.",
    [UI_MENU_LE_TITLE] = "Edit layout",
    [UI_MENU_LE_HINT] = "Drag a panel to move it. Drag an edge or corner to stretch it; hold Shift to keep its shape.",
    [UI_MENU_LE_NO_MENU] = "The inventory is not open. Press Done, open it, then start the editor again.",
    [UI_MENU_LE_NAME] = "Name",
    [UI_MENU_LE_SAVE] = "Save",
    [UI_MENU_LE_UNDO] = "Undo",
    [UI_MENU_LE_RESET] = "Reset panel",
    [UI_MENU_LE_RESET_ALL] = "Reset all",
    [UI_MENU_LE_DELETE] = "Delete layout",
    [UI_MENU_LE_DELETE_ASK] = "Delete the layout \"%s\"?",
    [UI_MENU_LE_DONE] = "Done",
    [UI_MENU_LE_REPLACE_ASK] = "There is already a layout \"%s\". Replace it?",
    [UI_MENU_LE_REPLACE] = "Replace",
    [UI_MENU_LE_UNSAVED] = "This layout has unsaved changes.",
    [UI_MENU_LE_DISCARD] = "Discard changes",
    [UI_MENU_LE_KEEP] = "Keep editing",
    [UI_MENU_LE_SAVED] = "Saved as \"%s\".",
    [UI_MENU_LE_BAD_NAME] = "Use letters A to Z, digits, spaces, - and _ in the name.",
    [UI_MENU_LE_FAILED] = "The layout could not be written to disk.",
    [UI_MENU_LE_P_ITEMS] = "Items and tabs",
    [UI_MENU_LE_P_INFO] = "Description",
    [UI_MENU_LE_P_HEARTS] = "Hearts",
    [UI_MENU_LE_P_STAMINA] = "Stamina",
    [UI_MENU_LE_P_ENERGY] = "Energy cells",
    [UI_MENU_LE_P_RUPEES] = "Rupees",
    [UI_MENU_LE_P_COUNT] = "Amount held",
    [UI_MENU_LE_P_ROTATE] = "Rotate hint",
    [UI_MENU_LE_P_SORT] = "Sort menu",
    [UI_MENU_LE_P_ACTIONS] = "Item menu",
    [UI_MENU_TAB_INVENTORY] = "Inventory+",
    [UI_MENU_INVENTORY_PLUS] = "Inventory+",
    [UI_MENU_INVENTORY_PLUS_DESC] = "Every inventory option of the port in one place. Off: all of them are off and the "
                                    "inventory is the game's own; each option keeps its own setting for when this is "
                                    "on again. The fast quick menu, the full set bonus and the full-pouch sound follow "
                                    "at the next start.",
    [UI_MENU_GRP_QUICK_SELECT] = "Quick-select menus",
    [UI_MENU_GRP_ARMOR] = "Armor",
    [UI_MENU_MOUSE_CAMERA] = "Mouse capture",
    [UI_MENU_MOUSE_CAMERA_DESC] = "On (the default): the mouse turns the camera and the game keeps the cursor inside its "
        "window. Off: no mouse camera, and the cursor always stays free for other programs, such as a companion app "
        "beside the game. Automatic: the cursor is free while you play with a gamepad; a key press or a click in the "
        "window brings the mouse camera back (the click does not reach the game).",
    [UI_MENU_FX_BYPASS] = "Compare without effects",
    [UI_MENU_FX_BYPASS_DESC] = "Shows the game without any of the port's picture effects: color, lighting, shadows, "
        "reflections, ray tracing, blur, smoothing and the no-cel look. Your settings stay as they are and come back "
        "when you turn this off. It is never saved. Resolution, upscaling, HDR and options that need a restart are not "
        "touched.",
    [UI_MENU_FX_BYPASS_KEY] = "Compare without effects key",
    [UI_MENU_FX_BYPASS_KEY_DESC] = "Press this key or mouse button in play or free camera to switch every picture "
        "effect of the port off, and again to bring them back. Delete clears it.",
    [UI_MENU_FX_BYPASS_PAD] = "Compare without effects button",
    [UI_MENU_FX_BYPASS_PAD_DESC] = "Gamepad button or combo that switches every picture effect of the port off and "
        "back on. totk.ini accepts any combo (effects_bypass_pad).",
    [UI_FX_BYPASS_ON] = "Effects: off (the game's own picture)", [UI_FX_BYPASS_OFF] = "Effects: back on",
    [UI_MENU_SCENE_SHARPEN] = "Sharpening",
    [UI_MENU_SCENE_SHARPEN_DESC] = "Sharpens the 3D picture before the HUD is drawn, at every resolution and "
        "also with DLSS, FSR or TAA. Edges that already have full contrast are left alone, so there are no "
        "halos. The game's own FXAA runs after it and softens it a little. 0 = off; 30 to 60 suits DLSS and "
        "TAA.",
    [UI_MENU_DOCK_GRP_PAINT] = "Paint",
    [UI_MENU_WATERCOLOR] = "Watercolor",
    [UI_MENU_WATERCOLOR_DESC] = "Makes the 3D picture look painted: small detail runs together into washes of "
        "color while outlines stay. The number is the brush size; 0 = off, 4 to 6 is a clear watercolor. The "
        "HUD is not painted.",
    [UI_MENU_WATERCOLOR_EDGES] = "Edge sharpness",
    [UI_MENU_WATERCOLOR_EDGES_DESC] = "How hard the edges of the brush strokes are: low blends them softly, "
        "high leaves clear edges between patches of color.",
    [UI_MENU_DOCK_GRP_DEPTH] = "Depth",
    [UI_MENU_DEPTH_COLOR] = "Color only in focus",
    [UI_MENU_DEPTH_COLOR_DESC] = "Keeps color around the focus distance and turns everything nearer and "
        "farther black and white. The focus is the one of Depth of field (Camera page: middle of the picture, "
        "a set distance or Link), also while Depth of field is off. The number is how gray the rest gets; 0 = "
        "off.",
    [UI_MENU_DEPTH_COLOR_RANGE] = "Kept range",
    [UI_MENU_DEPTH_COLOR_RANGE_DESC] = "How many meters in front of and behind the focus keep their full "
        "color.",
    [UI_MENU_DEPTH_COLOR_BLEND] = "Soft edge",
    [UI_MENU_DEPTH_COLOR_BLEND_DESC] = "Over how many meters color fades out past the kept range. 0 = a hard "
        "edge.",
    [UI_MENU_DEPTH_COLOR_DARKEN] = "Darken the rest",
    [UI_MENU_DEPTH_COLOR_DARKEN_DESC] = "Also darkens what lost its color. 100 % makes it black.",
    [UI_MENU_DEPTH_FOG] = "Distance fog",
    [UI_MENU_DEPTH_FOG_DESC] = "Covers the picture with one color from a distance on, more with every meter. "
        "For a green screen turn on Hard cutoff and set 100 %. This is drawn over the finished picture and is "
        "not the game's own fog, which has its own slider under Sky and weather. 0 = off.",
    [UI_MENU_DEPTH_FOG_START] = "Fog starts at",
    [UI_MENU_DEPTH_FOG_START_DESC] = "The distance from the camera, in meters, where the fog begins or the "
        "hard cutoff lies.",
    [UI_MENU_DEPTH_FOG_END] = "Full fog at",
    [UI_MENU_DEPTH_FOG_END_DESC] = "The distance, in meters, where the fog is at its strongest. Hard cutoff "
        "does not use it.",
    [UI_MENU_DEPTH_FOG_CUTOFF] = "Hard cutoff",
    [UI_MENU_DEPTH_FOG_CUTOFF_DESC] = "Everything past the start gets the fog's full strength at once, with "
        "nothing in between: a green screen to cut out Link or an object later.",
    [UI_MENU_DEPTH_FOG_FOCUS] = "Count from the focus",
    [UI_MENU_DEPTH_FOG_FOCUS_DESC] = "Fog starts at and Full fog at count from the focus distance instead of "
        "the camera, so the cutoff stays behind what is in focus while the camera or Link moves.",
    [UI_MENU_DEPTH_FOG_COLOR] = "Fog color",
    [UI_MENU_DEPTH_FOG_COLOR_DESC] = "The color of the distance fog and of the hard cutoff. Type six digits, "
        "for example 00B140 for a common chroma key green.",
    [UI_MENU_DEPTH_FOG_GREEN] = "Set up a green screen",
    [UI_MENU_DEPTH_FOG_GREEN_DESC] = "Sets Distance fog to 100 %, Hard cutoff on, counting from the focus "
        "with a start of 2 m, and the color to key green.",
    [UI_MENU_DEPTH_VIEW] = "Depth view",
    [UI_MENU_DEPTH_VIEW_DESC] = "Helps to set the distances. Distances: near is white, far is black. Ranges: "
        "green is where color is kept, red is where the fog reaches. Turn it off when you are done.",
    [UI_MENU_DEPTH_VIEW_DISTANCE] = "Distances",
    [UI_MENU_DEPTH_VIEW_RANGES] = "Ranges",
    [UI_MENU_AUTO_EXPOSURE] = "Adaptive exposure",
    [UI_MENU_AUTO_EXPOSURE_DESC] = "The picture adapts to the light like an eye: it gets darker in glaring "
        "places and brighter in dark ones. Works in SDR and HDR. The number is how far it adapts; 0 = off, 30 "
        "to 50 keeps night looking like night.",
    [UI_MENU_AUTO_EXPOSURE_TIME] = "Time to adapt",
    [UI_MENU_AUTO_EXPOSURE_TIME_DESC] = "How many seconds the picture takes to get used to a change of light.",
    [UI_MENU_AUTO_EXPOSURE_DARKEN] = "Darkest",
    [UI_MENU_AUTO_EXPOSURE_DARKEN_DESC] = "The most the picture is darkened, in stops: 1 stop is half the "
        "light. 0 = never darker.",
    [UI_MENU_AUTO_EXPOSURE_BRIGHTEN] = "Brightest",
    [UI_MENU_AUTO_EXPOSURE_BRIGHTEN_DESC] = "The most the picture is brightened, in stops: 1 stop is twice "
        "the light. 0 = never brighter.",
    [UI_MENU_MOTION_BLUR_OBJECTS] = "Blur moving objects",
    [UI_MENU_MOTION_BLUR_OBJECTS_DESC] = "Also blurs what moves by itself: a swinging sword, a running enemy, "
        "Link's arms, a rolling boulder. Off, only the camera's movement blurs and characters stay sharp. "
        "Without DLSS, FSR or TAA the moving objects are drawn once more to know their motion, which costs a "
        "little.",
    [UI_MENU_SCENE_UPSCALER_TAA] = "TAA (built in)",
    [UI_MENU_TAB_ACHIEVEMENTS] = "Achievements",
    [UI_MENU_ACH_ON] = "Achievements",
    [UI_MENU_ACH_ON_DESC] = "Unlock achievements while you play. Each save profile has its own. What a loaded save has already reached is unlocked too, without a pop-up for each. Off by default. Game versions 1.2.1 and 1.4.3.",
    [UI_MENU_ACH_SOUND] = "Chime",
    [UI_MENU_ACH_SOUND_DESC] = "A short chime with each pop-up.",
    [UI_MENU_ACH_PAUSE] = "Pause with cheats on",
    [UI_MENU_ACH_PAUSE_DESC] = "While a cheat is on, nothing unlocks. What you reach then stays locked until you reach it again without cheats, from an earlier save. Spawned actors count as a cheat.",
    [UI_MENU_ACH_REPORT] = "Report to RecompLauncher",
    [UI_MENU_ACH_REPORT_DESC] = "Tells RecompLauncher which achievements you unlock, when it started the game. It gets their names, the port's version, that a save was loaded and whether a cheat was used, nothing else. RecompLauncher may send them to its website.",
    [UI_MENU_ACH_REWARDS] = "Amiibo rewards",
    [UI_MENU_ACH_REWARDS_DESC] = "35 achievements put amiibo items into your inventory: outfits, weapons and paraglider fabrics, each once per playthrough. No amiibo is needed. Without room, the item comes in a chest in front of you. What you have already had is not given again.",
    [UI_MENU_ACH_REWARD] = "Reward: %s",
    [UI_MENU_ACH_REWARD_MANY] = "Rewards for what you had already reached: %d",
    [UI_MENU_ACH_REWARD_WHERE] = "They are in your inventory",
    [UI_MENU_ACH_CHEST] = "No room for your reward",
    [UI_MENU_ACH_CHEST_WHERE] = "It is in the chest in front of you",
    [UI_MENU_ACH_TOTAL] = "Unlocked",
    [UI_MENU_ACH_TOTAL_DESC] = "How many achievements are unlocked. The rows below show how far the running game is.",
    [UI_MENU_ACH_OF] = "%d of %d",
    [UI_MENU_ACH_PAUSED] = "paused: a cheat is on",
    [UI_MENU_ACH_RESET] = "Lock them all again",
    [UI_MENU_ACH_RESET_DESC] = "Starts over. What the running game has reached is unlocked again at once, so do it on the title screen to start over with a new game.",
    [UI_MENU_ACH_RESET_SURE] = "Press again to lock all",
    [UI_MENU_ACH_HELD] = "reached with a cheat",
    [UI_MENU_ACH_GRP_STORY] = "Story",
    [UI_MENU_ACH_GRP_LIGHT] = "Shrines, Lightroots and towers",
    [UI_MENU_ACH_GRP_EXPLORE] = "Exploration",
    [UI_MENU_ACH_GRP_COMBAT] = "Combat",
    [UI_MENU_ACH_GRP_COLLECT] = "Collection",
    [UI_MENU_ACH_UNLOCKED] = "Achievement unlocked",
    [UI_MENU_ACH_FOUND] = "Achievements unlocked from this save: %d",
    [UI_MENU_ACH_FOUND_WHERE] = "F1 > Game > Achievements shows them",
    [UI_MENU_ACH_REPORTED] = "Achievements go to RecompLauncher",
    [UI_MENU_ACH_REPORTED_WHERE] = "Turn it off in F1 > Game > Achievements",
    [UI_MENU_ACH_ULTRAHAND] = "Hand of Rauru",
    [UI_MENU_ACH_ULTRAHAND_DESC] = "Get the Ultrahand ability on the Great Sky Island.",
    [UI_MENU_ACH_RECALL] = "Echoes of Time",
    [UI_MENU_ACH_RECALL_DESC] = "Get the Recall ability at the Temple of Time.",
    [UI_MENU_ACH_PARAGLIDER] = "Leap into Hyrule",
    [UI_MENU_ACH_PARAGLIDER_DESC] = "Get the paraglider from Purah at Lookout Landing.",
    [UI_MENU_ACH_AUTOBUILD] = "Zonai Architect",
    [UI_MENU_ACH_AUTOBUILD_DESC] = "Get the Autobuild ability in the Great Abandoned Central Mine.",
    [UI_MENU_ACH_PURAH_UPGRADES] = "Fully Equipped Pad",
    [UI_MENU_ACH_PURAH_UPGRADES_DESC] = "Get the Camera, Autobuild and the Travel Medallion.",
    [UI_MENU_ACH_TEMPLE_WIND] = "Wings of the Storm",
    [UI_MENU_ACH_TEMPLE_WIND_DESC] = "Clear the Wind Temple and receive the vow of Tulin, Sage of Wind.",
    [UI_MENU_ACH_TEMPLE_FIRE] = "Heart of the Mountain",
    [UI_MENU_ACH_TEMPLE_FIRE_DESC] = "Clear the Fire Temple and receive the vow of Yunobo, Sage of Fire.",
    [UI_MENU_ACH_TEMPLE_WATER] = "Tide of Zora's Domain",
    [UI_MENU_ACH_TEMPLE_WATER_DESC] = "Clear the Water Temple and receive the vow of Sidon, Sage of Water.",
    [UI_MENU_ACH_TEMPLE_LIGHTNING] = "Thunder over the Desert",
    [UI_MENU_ACH_TEMPLE_LIGHTNING_DESC] = "Clear the Lightning Temple and receive the vow of Riju, Sage of Lightning.",
    [UI_MENU_ACH_TEMPLE_SPIRIT] = "Awakened Construct",
    [UI_MENU_ACH_TEMPLE_SPIRIT_DESC] = "Clear the Spirit Temple and receive the vow of Mineru, Sage of Spirit.",
    [UI_MENU_ACH_ALL_SAGES] = "Five Sages United",
    [UI_MENU_ACH_ALL_SAGES_DESC] = "Receive the vows of all five Sages.",
    [UI_MENU_ACH_SOLEMN_VOWS] = "Solemn Oaths",
    [UI_MENU_ACH_SOLEMN_VOWS_DESC] = "Strengthen the vows of all five Sages with Sage's Wills.",
    [UI_MENU_ACH_DRAGON_TEARS] = "Tears of the Dragon",
    [UI_MENU_ACH_DRAGON_TEARS_DESC] = "Watch all 12 memories of the Dragon's Tears.",
    [UI_MENU_ACH_MASTER_SWORD] = "The Blade That Returned",
    [UI_MENU_ACH_MASTER_SWORD_DESC] = "Take back the Master Sword.",
    [UI_MENU_ACH_DEMON_KING] = "The End of the Demon King",
    [UI_MENU_ACH_DEMON_KING_DESC] = "Defeat Ganondorf and finish the main story.",
    [UI_MENU_ACH_SHRINE_4] = "Light of Blessing",
    [UI_MENU_ACH_SHRINE_4_DESC] = "Complete 4 shrines.",
    [UI_MENU_ACH_SHRINE_25] = "Shrine Seeker",
    [UI_MENU_ACH_SHRINE_25_DESC] = "Complete 25 shrines.",
    [UI_MENU_ACH_SHRINE_75] = "Shrine Veteran",
    [UI_MENU_ACH_SHRINE_75_DESC] = "Complete 75 shrines.",
    [UI_MENU_ACH_SHRINE_152] = "Ancient Hero's Heir",
    [UI_MENU_ACH_SHRINE_152_DESC] = "Complete all 152 shrines.",
    [UI_MENU_ACH_LIGHTROOT_10] = "Into the Depths",
    [UI_MENU_ACH_LIGHTROOT_10_DESC] = "Activate 10 Lightroots.",
    [UI_MENU_ACH_LIGHTROOT_60] = "Depths Pathfinder",
    [UI_MENU_ACH_LIGHTROOT_60_DESC] = "Activate 60 Lightroots.",
    [UI_MENU_ACH_LIGHTROOT_120] = "Dispelling the Darkness",
    [UI_MENU_ACH_LIGHTROOT_120_DESC] = "Activate all 120 Lightroots.",
    [UI_MENU_ACH_SKYVIEW_TOWERS] = "Cartographer of Hyrule",
    [UI_MENU_ACH_SKYVIEW_TOWERS_DESC] = "Activate all 15 Skyview Towers.",
    [UI_MENU_ACH_KOROK_10] = "Yahaha!",
    [UI_MENU_ACH_KOROK_10_DESC] = "Earn 10 Korok Seeds.",
    [UI_MENU_ACH_KOROK_100] = "Forest Friend",
    [UI_MENU_ACH_KOROK_100_DESC] = "Earn 100 Korok Seeds.",
    [UI_MENU_ACH_KOROK_441] = "Full Satchel",
    [UI_MENU_ACH_KOROK_441_DESC] = "Earn 441 Korok Seeds, enough for every inventory slot.",
    [UI_MENU_ACH_KOROK_1000] = "Hestu's Pride",
    [UI_MENU_ACH_KOROK_1000_DESC] = "Earn all 1,000 Korok Seeds. Not needed for Legend of the Kingdom.",
    [UI_MENU_ACH_GREAT_FAIRIES] = "Encore",
    [UI_MENU_ACH_GREAT_FAIRIES_DESC] = "Bring all 4 Great Fairies out of their buds.",
    [UI_MENU_ACH_STABLES_ALL] = "Well-Traveled Rider",
    [UI_MENU_ACH_STABLES_ALL_DESC] = "Visit all 15 stables.",
    [UI_MENU_ACH_WELLS_ALL] = "All's Well",
    [UI_MENU_ACH_WELLS_ALL_DESC] = "Discover all 58 wells.",
    [UI_MENU_ACH_BUBBUL_25] = "Spelunker",
    [UI_MENU_ACH_BUBBUL_25_DESC] = "Collect 25 Bubbul Gems.",
    [UI_MENU_ACH_BUBBUL_147] = "The Bubbulfrogs' Friend",
    [UI_MENU_ACH_BUBBUL_147_DESC] = "Collect all 147 Bubbul Gems.",
    [UI_MENU_ACH_GAZETTE_ALL] = "Front-Page Reporter",
    [UI_MENU_ACH_GAZETTE_ALL_DESC] = "Finish every investigation for the Lucky Clover Gazette.",
    [UI_MENU_ACH_EARTHWAKE] = "Stolen Technique",
    [UI_MENU_ACH_EARTHWAKE_DESC] = "Learn the Earthwake technique from the Yiga Clan.",
    [UI_MENU_ACH_FLUX_CONSTRUCT] = "Construct Dismantler",
    [UI_MENU_ACH_FLUX_CONSTRUCT_DESC] = "Defeat a Flux Construct.",
    [UI_MENU_ACH_FROX_SLAYER] = "Bigger Fish",
    [UI_MENU_ACH_FROX_SLAYER_DESC] = "Defeat a Frox in the Depths.",
    [UI_MENU_ACH_GLEEOK_FIRST] = "Three-Headed Terror",
    [UI_MENU_ACH_GLEEOK_FIRST_DESC] = "Defeat a Gleeok.",
    [UI_MENU_ACH_KING_GLEEOK] = "Regicide",
    [UI_MENU_ACH_KING_GLEEOK_DESC] = "Defeat a King Gleeok.",
    [UI_MENU_ACH_LYNEL_HUNTER] = "Mane of the Beast",
    [UI_MENU_ACH_LYNEL_HUNTER_DESC] = "Defeat 5 Lynels.",
    [UI_MENU_ACH_PHANTOM_GANON] = "Gloom Banisher",
    [UI_MENU_ACH_PHANTOM_GANON_DESC] = "Defeat Phantom Ganon.",
    [UI_MENU_ACH_KOHGA_FINAL] = "Farewell, Master Kohga",
    [UI_MENU_ACH_KOHGA_FINAL_DESC] = "Defeat Master Kohga for the last time.",
    [UI_MENU_ACH_DEPTHS_REMATCH] = "Echoes in the Dark",
    [UI_MENU_ACH_DEPTHS_REMATCH_DESC] = "Win 4 rematches against temple bosses in the Depths.",
    [UI_MENU_ACH_TALUS_HINOX_MOLDUGA] = "Giant Slayer",
    [UI_MENU_ACH_TALUS_HINOX_MOLDUGA_DESC] = "Defeat 20 Taluses, Hinoxes and Moldugas in all.",
    [UI_MENU_ACH_MONSTER_MEDALS] = "Pride of the Monster-Control Crew",
    [UI_MENU_ACH_MONSTER_MEDALS_DESC] = "Earn all 6 monster medals. Not needed for Legend of the Kingdom.",
    [UI_MENU_ACH_HYLIAN_SHIELD] = "The Legendary Shield",
    [UI_MENU_ACH_HYLIAN_SHIELD_DESC] = "Get the Hylian Shield.",
    [UI_MENU_ACH_HEARTS_20] = "Heart of a Hero",
    [UI_MENU_ACH_HEARTS_20_DESC] = "Have 20 hearts.",
    [UI_MENU_ACH_STAMINA_MAX] = "Boundless Endurance",
    [UI_MENU_ACH_STAMINA_MAX_DESC] = "Fill the third stamina wheel: 15 fifths of a wheel.",
    [UI_MENU_ACH_BATTERY_MAX] = "Full Charge",
    [UI_MENU_ACH_BATTERY_MAX_DESC] = "Get all 48 Energy Wells.",
    [UI_MENU_ACH_COMPENDIUM_100] = "Field Researcher",
    [UI_MENU_ACH_COMPENDIUM_100_DESC] = "Register 100 entries in the Hyrule Compendium.",
    [UI_MENU_ACH_COMPENDIUM_ALL] = "Master Naturalist",
    [UI_MENU_ACH_COMPENDIUM_ALL_DESC] = "Register all 509 entries in the Hyrule Compendium.",
    [UI_MENU_ACH_RECIPES_50] = "Hyrule's Finest Chef",
    [UI_MENU_ACH_RECIPES_50_DESC] = "Cook 50 different recipes.",
    [UI_MENU_ACH_ARMOR_50] = "Royal Wardrobe",
    [UI_MENU_ACH_ARMOR_50_DESC] = "Own 50 different pieces of armor.",
    [UI_MENU_ACH_LEGEND_OF_KINGDOM] = "Legend of the Kingdom",
    [UI_MENU_ACH_LEGEND_OF_KINGDOM_DESC] = "Unlock every other achievement except the two that say otherwise.",
    [UI_MENU_TAB_OUTFITS] = "Outfits",
    [UI_MENU_GRP_OUTFIT_SHARE] = "Share your outfit",
    [UI_MENU_GRP_OUTFIT_GET] = "Get an outfit",
    [UI_MENU_GRP_OUTFIT_CARDS] = "Outfit cards",
    [UI_MENU_OUTFIT_NAME] = "Name",
    [UI_MENU_OUTFIT_NAME_DESC] = "What the outfit is called on its card and in its code. Left alone, it takes the name of a piece.",
    [UI_MENU_OUTFIT_CREATOR] = "Creator",
    [UI_MENU_OUTFIT_CREATOR_DESC] = "Your name on the outfits you share. Empty: none. It is remembered for the next ones.",
    [UI_MENU_OUTFIT_NOTE] = "Note",
    [UI_MENU_OUTFIT_NOTE_DESC] = "A line that goes with the outfit.",
    [UI_MENU_OUTFIT_DYES] = "Include the dyes",
    [UI_MENU_OUTFIT_DYES_DESC] = "The code and the card carry each piece's dye. Whoever loads them can still leave the dyes out.",
    [UI_MENU_OUTFIT_COLORS] = "Include skin, hair, eyes and nails",
    [UI_MENU_OUTFIT_COLORS_DESC] = "The code and the card carry ZGW's body colors. Whoever loads them can still leave the colors out.",
    [UI_MENU_OUTFIT_MAKE] = "Make an outfit card",
    [UI_MENU_OUTFIT_MAKE_DESC] = "Takes a portrait of Link and writes the outfit into the bottom edge of the picture. Others load the outfit from the picture alone. Taken with the inventory open, the card shows the pieces you are trying on. Do not crop the bottom edge or the sides.",
    [UI_MENU_OUTFIT_CODE] = "Copy its code",
    [UI_MENU_OUTFIT_CODE_DESC] = "Puts the outfit on the clipboard as a line of text to paste into any chat.",
    [UI_MENU_OUTFIT_PICK_CODE_DESC] = "Puts this outfit on the clipboard as a line of text, with everything it came with.",
    [UI_MENU_OUTFIT_SET_CODE_DESC] = "Puts this set on the clipboard as a line of text to paste into any chat. A set has no dyes; Game, Outfits shares those too.",
    [UI_MENU_OUTFIT_PASTE] = "Paste from the clipboard",
    [UI_MENU_OUTFIT_PASTE_DESC] = "Reads an outfit you copied: a code, also inside a longer message, a card's file, or a card's picture from Discord with Copy image.",
    [UI_MENU_OUTFIT_FILE] = "Open a card",
    [UI_MENU_OUTFIT_FILE_DESC] = "Pick a card's picture you downloaded. It joins the cards below.",
    [UI_MENU_OUTFIT_FOLDER] = "Open the outfits folder",
    [UI_MENU_OUTFIT_FOLDER_DESC] = "The outfits folder next to totk.exe. Every card put there shows below.",
    [UI_MENU_OUTFIT_READ] = "Outfit loaded",
    [UI_MENU_OUTFIT_NONE_FOUND] = "No outfit found. A cropped card cannot be read.",
    [UI_MENU_OUTFIT_CARD_MADE] = "Outfit card saved",
    [UI_MENU_OUTFIT_CODE_COPIED] = "The outfit's code is on the clipboard",
    [UI_MENU_OUTFIT_COPIED] = "The card is on the clipboard: paste it with Ctrl+V",
    [UI_MENU_OUTFIT_DRAG] = "Drag the card from the folder into the chat",
    [UI_MENU_OUTFIT_TRY_READY] = "Open the inventory's armor tab to see it on Link",
    [UI_MENU_OUTFIT_LEFT_OUT] = "%.0f of the outfit's pieces are not in the inventory",
    [UI_MENU_OUTFIT_BY] = "by %s",
    [UI_MENU_OUTFIT_NOT_HERE] = "not in this game",
    [UI_MENU_OUTFIT_NEEDS_ZGW] = "This outfit has pieces of ZGW that this game does not have.",
    [UI_MENU_OUTFIT_NEEDS_MOD] = "This outfit has pieces of a mod or a game version that this game does not have.",
    [UI_MENU_OUTFIT_NEEDS_PLUS] = "Turn on Inventory+ to share the outfit Link wears.",
    [UI_MENU_OUTFIT_NEEDS_SAVE] = "Load a save first",
    [UI_MENU_OUTFIT_NEEDS_TRY] = "Needs Try on armor (Game, Inventory)",
    [UI_MENU_OUTFIT_NEEDS_SETS] = "Needs Armor sets (Game, Gear)",
    [UI_MENU_OUTFIT_USE_DYES] = "Use its dyes",
    [UI_MENU_OUTFIT_USE_DYES_DESC] = "Wearing the outfit also dyes your pieces like it. Off: they keep their own dyes.",
    [UI_MENU_OUTFIT_USE_COLORS] = "Use its skin, hair, eyes and nails",
    [UI_MENU_OUTFIT_USE_COLORS_DESC] = "Wearing the outfit also gives it these ZGW colors, for this outfit only.",
    [UI_MENU_OUTFIT_TRY] = "Try it on",
    [UI_MENU_OUTFIT_TRY_DESC] = "The inventory's Link shows the outfit, pieces you do not have included. There ZR puts the pieces you have on.",
    [UI_MENU_OUTFIT_WEAR] = "Put it on",
    [UI_MENU_OUTFIT_WEAR_DESC] = "Puts on the pieces you have. The others stay as they are.",
    [UI_MENU_OUTFIT_SET] = "Save as an armor set",
    [UI_MENU_OUTFIT_SET_DESC] = "Keeps the pieces as the next free set, without dyes and colors.",
    [UI_MENU_OUTFIT_COPY] = "Copy the card",
    [UI_MENU_OUTFIT_COPY_DESC] = "Puts the picture's file on the clipboard, so that Ctrl+V attaches it in a chat or copies it into a folder.",
    [UI_MENU_OUTFIT_DISCORD] = "Share on Discord",
    [UI_MENU_OUTFIT_DISCORD_DESC] = "Puts the card on the clipboard and opens the Discord server. Start a post in #outfit-cards, or in the 18+ outfit forum for cards that show ZGW bodies, and paste it with Ctrl+V. Nothing is sent by itself.",
    [UI_MENU_OUTFIT_DELETE] = "Delete the card",
    [UI_MENU_OUTFIT_DELETE_DESC] = "Deletes the picture from the outfits folder.",
    [UI_MENU_OUTFIT_CARD] = "Card",
    [UI_MENU_OUTFIT_CARD_DESC] = "Choose a card to see what is in it, try it on or put it on.",
    [UI_MENU_OUTFIT_NO_CARDS] = "No cards yet. Make one above, or put the ones you downloaded into the outfits folder.",
    [UI_MENU_TAB_LOOKS] = "Look presets",
    [UI_MENU_GRP_LOOK_FILES] = "Preset files",
    [UI_MENU_GRP_LOOK_AUTO] = "Switch by itself",
    [UI_MENU_GRP_LOOK_CLOCK] = "Day and night on the surface",
    [UI_MENU_GRP_LOOK_AREAS] = "Other places",
    [UI_MENU_LOOK_OVERLAID] = "A look preset is showing another value right now. This is your own setting: it "
                                  "stays saved, and it counts again where no preset applies or when presets stop "
                                  "switching by themselves (Look presets page).",
    [UI_MENU_LOOK_LOAD] = "Load a preset",
    [UI_MENU_LOOK_LOAD_DESC] = "Sets color, light, fog and effects to what a preset file holds. Picture settings "
                                   "the file does not name go to their defaults. Your settings from before are kept "
                                   "as the preset \"before last load\".",
    [UI_MENU_LOOK_NO_FILES] = "No presets yet. Save the picture settings you have now, or put a preset file "
                                  "somebody shared in the presets folder.",
    [UI_MENU_LOOK_SAVE] = "Save as a new preset",
    [UI_MENU_LOOK_SAVE_DESC] = "Saves your picture settings to a small text file you can share: color, light, "
                                   "fog, depth of field and effects. Resolution, upscaling, HDR brightness and "
                                   "settings that need a restart are not part of it.",
    [UI_MENU_LOOK_SAVE_AS] = "Save under a name",
    [UI_MENU_LOOK_SAVE_AS_DESC] = "Type a name and press Enter. A preset with that name is replaced.",
    [UI_MENU_LOOK_SAVE_OVER] = "Save over",
    [UI_MENU_LOOK_SAVE_OVER_DESC] = "Replaces the preset you loaded or saved last with your picture settings as "
                                        "they are now.",
    [UI_MENU_LOOK_DELETE] = "Delete",
    [UI_MENU_LOOK_DELETE_DESC] = "Deletes the preset you loaded or saved last. Press twice.",
    [UI_MENU_LOOK_AGAIN] = "Press again to delete",
    [UI_MENU_LOOK_FOLDER] = "Open the presets folder",
    [UI_MENU_LOOK_FOLDER_DESC] = "The look-presets folder next to totk.exe. A preset is a text file: send it to a "
                                     "friend, or drop theirs here.",
    [UI_MENU_LOOK_WEATHER] = "Include the weather",
    [UI_MENU_LOOK_WEATHER_DESC] = "Presets also save and set the forced weather and the Blood Moon sky (Cheats "
                                      "page). A preset saved without them leaves the weather alone.",
    [UI_MENU_LOOK_AUTO] = "Switch presets by themselves",
    [UI_MENU_LOOK_AUTO_DESC] = "Uses the presets chosen below by time of day and by where Link is, and fades "
                                   "between them. Your own settings are not changed: turning this off brings them all "
                                   "back.",
    [UI_MENU_LOOK_WHERE] = "Link is",
    [UI_MENU_LOOK_WHERE_DESC] = "The part of the world the game reports and its time of day. This picks the "
                                    "preset.",
    [UI_MENU_LOOK_MIX] = "Preset in use",
    [UI_MENU_LOOK_MIX_DESC] = "The presets in the picture now and how much of each. Numbers are mixed; a setting "
                                  "with fixed choices changes once, halfway.",
    [UI_MENU_LOOK_PREVIEW] = "Show now",
    [UI_MENU_LOOK_PREVIEW_DESC] = "Shows one preset wherever Link is, to check it or to change your own settings "
                                      "and save them. Goes back to live at the next start.",
    [UI_MENU_LOOK_LIVE] = "Live",
    [UI_MENU_LOOK_OWN] = "Your own settings",
    [UI_MENU_LOOK_AS_FALLBACK] = "Same as the fallback",
    [UI_MENU_LOOK_MISSING] = "File not found",
    [UI_MENU_LOOK_NO_WORLD] = "No save loaded",
    [UI_MENU_LOOK_SURFACE] = "Surface",
    [UI_MENU_LOOK_FALLBACK] = "Fallback",
    [UI_MENU_LOOK_FALLBACK_DESC] = "Used everywhere that has no preset of its own.",
    [UI_MENU_LOOK_DAY] = "Day",
    [UI_MENU_LOOK_DAY_DESC] = "The surface from the start of the day until night starts.",
    [UI_MENU_LOOK_NIGHT] = "Night",
    [UI_MENU_LOOK_NIGHT_DESC] = "The surface from the start of the night until day starts.",
    [UI_MENU_LOOK_DAY_START] = "Day starts",
    [UI_MENU_LOOK_DAY_START_DESC] = "In the game's own time. The day preset begins to fade in at this hour.",
    [UI_MENU_LOOK_NIGHT_START] = "Night starts",
    [UI_MENU_LOOK_NIGHT_START_DESC] = "In the game's own time. The night preset begins to fade in at this hour.",
    [UI_MENU_LOOK_FADE] = "Day and night fade",
    [UI_MENU_LOOK_FADE_DESC] = "How long the change takes in game minutes. One game minute is about one second of "
                                   "play.",
    [UI_MENU_LOOK_SKY] = "Sky",
    [UI_MENU_LOOK_SKY_DESC] = "High up: sky islands, and a dive from them until close to the ground.",
    [UI_MENU_LOOK_DEPTHS] = "Depths",
    [UI_MENU_LOOK_DEPTHS_DESC] = "Everywhere in the Depths.",
    [UI_MENU_LOOK_CAVE] = "Caves",
    [UI_MENU_LOOK_CAVE_DESC] = "Inside caves and wells on the surface and in the sky.",
    [UI_MENU_LOOK_SHRINE] = "Shrines",
    [UI_MENU_LOOK_SHRINE_DESC] = "Inside shrines.",
    [UI_MENU_LOOK_AREA_FADE] = "Fade between places",
    [UI_MENU_LOOK_AREA_FADE_DESC] = "Seconds the change takes when Link enters another part of the world. 0 "
                                        "switches at once.",
    [UI_MENU_TAB_SHADERS] = "Shader manager",
    [UI_MENU_SHD_RESET] = "Turn everything back on",
    [UI_MENU_SHD_RESET_DESC] = "Every group is also on again at each start of the game: nothing on this page is "
                                   "saved.",
    [UI_MENU_SHD_OFF_COUNT] = "%d off",
    [UI_MENU_SHD_READING] = "Reading the game's shaders. This takes a few seconds, once per start.",
    [UI_MENU_SHD_FAILED] = "The game's shader files could not be read, so nothing can be switched here.",
    [UI_MENU_SHD_FOUND] = "%s, %d found, %d in use",
    [UI_MENU_SHD_NONE] = "No such shader in this game version",
    [UI_MENU_GRP_SHD_WORLD] = "World",
    [UI_MENU_GRP_SHD_AIR] = "Sky and weather",
    [UI_MENU_GRP_SHD_FX] = "Effects",
    [UI_MENU_GRP_SHD_LIGHT] = "Light and surfaces",
    [UI_MENU_GRP_SHD_CAMERA] = "Camera",
    [UI_MENU_SHD_GRASS] = "Grass",
    [UI_MENU_SHD_GRASS_DESC] = "Grass blades, turf and fallen leaves on the ground.",
    [UI_MENU_SHD_FLOWERS] = "Flowers in the grass",
    [UI_MENU_SHD_FLOWERS_DESC] = "The petals that grow between the grass.",
    [UI_MENU_SHD_TREES] = "Distant trees",
    [UI_MENU_SHD_TREES_DESC] = "Trees and bushes far away. Trees close by are drawn like any other object and "
                                   "stay.",
    [UI_MENU_SHD_WATER] = "Water",
    [UI_MENU_SHD_WATER_DESC] = "The surface of rivers, lakes, the sea and quicksand. Link still swims in it.",
    [UI_MENU_SHD_RAIN] = "Rain",
    [UI_MENU_SHD_RAIN_DESC] = "Falling rain and its ripples. It still rains: fire goes out and walls stay "
                                  "slippery.",
    [UI_MENU_SHD_SNOW] = "Snowfall",
    [UI_MENU_SHD_SNOW_DESC] = "Falling and kicked-up snow. Snow lying on the ground stays.",
    [UI_MENU_SHD_CLOUDS] = "Clouds",
    [UI_MENU_SHD_CLOUDS_DESC] = "The cloud layer in the sky.",
    [UI_MENU_SHD_MIST] = "Mist and drifting clouds",
    [UI_MENU_SHD_MIST_DESC] = "Mist, haze and cloud banks made of particles.",
    [UI_MENU_SHD_FOG_VOLUME] = "Light in the fog",
    [UI_MENU_SHD_FOG_VOLUME_DESC] = "The fog that catches sunlight and lamps.",
    [UI_MENU_SHD_STARS] = "Stars",
    [UI_MENU_SHD_STARS_DESC] = "Stars in the night sky.",
    [UI_MENU_SHD_GLOOM] = "Gloom",
    [UI_MENU_SHD_GLOOM_DESC] = "The red and black smoke, sparks and arms of gloom. Its effect on Link stays.",
    [UI_MENU_SHD_FIRE] = "Fire",
    [UI_MENU_SHD_FIRE_DESC] = "Flames. Shaders that fire shares with other effects stay on.",
    [UI_MENU_SHD_FAR_LIGHTS] = "Far lights",
    [UI_MENU_SHD_FAR_LIGHTS_DESC] = "Distant fires with their smoke, torches and light pillars, as they are drawn from far away.",
    [UI_MENU_SHD_SPLASH] = "Splashes and waterfall spray",
    [UI_MENU_SHD_SPLASH_DESC] = "Spray, rings and foam around water.",
    [UI_MENU_SHD_PARTICLES] = "All particle effects",
    [UI_MENU_SHD_PARTICLES_DESC] = "Everything above and all other particles: sparkles, glows, hits, insects.",
    [UI_MENU_SHD_CEL] = "Cel shading",
    [UI_MENU_SHD_CEL_DESC] = "The hard light and shadow steps on characters. The same look as the Cel shading "
                                 "setting, for a quick comparison.",
    [UI_MENU_SHD_REFLECTION] = "Scenery in reflections",
    [UI_MENU_SHD_REFLECTION_DESC] = "Land, rocks and buildings in what water and shiny surfaces reflect. Off, only the sky is reflected.",
    [UI_MENU_SHD_LAMPS] = "Lamp light",
    [UI_MENU_SHD_LAMPS_DESC] = "Light that lamps, fires and glowing things throw on their surroundings.",
    [UI_MENU_SHD_LENS_FLARE] = "Lens flare",
    [UI_MENU_SHD_LENS_FLARE_DESC] = "Flares when looking at the sun and at bright lights.",
    [UI_MENU_SHD_BLOOM] = "Bloom",
    [UI_MENU_SHD_BLOOM_DESC] = "The glow around bright areas.",
    [UI_MENU_ANIM_FAVORITE_CLEAR] = "Clear favorite",
    [UI_MENU_ANIM_FAVORITE_CLEAR_DESC] = "Removes the saved animation favorite without changing the pose currently playing.",
    [UI_MENU_ZGW_FAVORITES_MANAGE] = "Manage ZGW favorites",
    [UI_MENU_ZGW_FAVORITES_MANAGE_DESC] = "Choose body poses for exploration and inventory independently, and arrange their cycling order. Browsing does not play a pose.",
    [UI_MENU_ZGW_FAVORITES_BROWSE] = "Browse",
    [UI_MENU_ZGW_FAVORITES_EXPLORATION] = "Exploration",
    [UI_MENU_ZGW_FAVORITES_INVENTORY] = "Inventory",
    [UI_MENU_ZGW_EXPLORATION_ORDER] = "Exploration order",
    [UI_MENU_ZGW_INVENTORY_ORDER] = "Inventory order",
    [UI_MENU_ZGW_INVENTORY_NO_VANILLA] = "Ignore vanilla poses (inventory)",
    [UI_MENU_ZGW_INVENTORY_NO_NEUTRAL] = "Ignore neutral pose (inventory)",
    [UI_MENU_ZGW_FAVORITES_RESET_ORDER] = "Reset order",
    [UI_MENU_ZGW_FAVORITES_CLEAR] = "Clear",
    [UI_MENU_ZGW_FAVORITES_CLOSE] = "Close",
    [UI_MENU_ZGW_FAVORITES_MOVE_UP] = "Move up",
    [UI_MENU_ZGW_FAVORITES_MOVE_DOWN] = "Move down",
    [UI_MENU_ZGW_FAVORITES_REORDER] = "Drag the numbered handle or use Move up / Move down.",
    [UI_MENU_ZGW_FAVORITES_EMPTY] = "No favorites selected. Cycling uses all available ZGW poses in Pose Wheel order.",
    [UI_MENU_ZGW_FAVORITES_MISSING] = "Icon unavailable",
    [UI_MENU_ZGW_FAVORITES_TOTAL] = "%d poses",
    [UI_MENU_ZGW_FAVORITES_WHEEL_ORDER] = "Pose Wheel order",
    [UI_MENU_ZGW_FAVORITES_LOADING] = "Loading the installed Pose Wheel icons...",
    [UI_MENU_ZGW_FAVORITES_NO_POSES] = "No readable ZGW body poses.",
    [UI_MENU_ZGW_FAVORITES_NO_VANILLA_DESC] = "Exclude the vanilla selfie poses from inventory cycling. Requires at least one Inventory favorite.",
    [UI_MENU_ZGW_FAVORITES_NO_NEUTRAL_DESC] = "Use the first available Inventory favorite as the default and reset pose. Requires at least one Inventory favorite.",
    [UI_MENU_ZGW_FAVORITES_EXPORT] = "Export Favorites",
    [UI_MENU_ZGW_FAVORITES_IMPORT] = "Import Favorites",
    [UI_MENU_ZGW_FAVORITES_EXPORTED] = "Exported pose_favorites.ini next to totk.exe.",
    [UI_MENU_ZGW_FAVORITES_EXPORT_FAILED] = "Could not write pose_favorites.ini. Existing favorites are unchanged.",
    [UI_MENU_ZGW_FAVORITES_IMPORTED] = "Imported favorites, order, and inventory flags.",
    [UI_MENU_ZGW_FAVORITES_IMPORT_MISSING] = "No pose_favorites.ini next to totk.exe.",
    [UI_MENU_ZGW_FAVORITES_IMPORT_INVALID] = "Invalid or unreadable pose_favorites.ini. No settings changed.",
    [UI_MENU_ZGW_FAVORITES_IMPORT_UNKNOWN] = "The file contains a pose not in the installed catalog. No settings changed.",
    [UI_MENU_ZGW_FAVORITES_IMPORT_LOCKED] = "An environment variable fixes a favorites setting. No settings changed.",
};

static const char *const text_pt[UI_TEXT_COUNT] = {
    [UI_MENU_ZGW_FAVORITES_MANAGE] = "Gerir favoritos de ZGW",
    [UI_MENU_ZGW_FAVORITES_MANAGE_DESC] = "Escolhe e ordena as poses separadamente para a exploração e o inventário. Percorrer a lista não ativa as poses.",
    [UI_MENU_ZGW_FAVORITES_BROWSE] = "Procurar",
    [UI_MENU_ZGW_FAVORITES_EXPLORATION] = "Exploração",
    [UI_MENU_ZGW_FAVORITES_INVENTORY] = "Inventário",
    [UI_MENU_ZGW_EXPLORATION_ORDER] = "Ordem na exploração",
    [UI_MENU_ZGW_INVENTORY_ORDER] = "Ordem no inventário",
    [UI_MENU_ZGW_INVENTORY_NO_VANILLA] = "Ignorar poses originais (inventário)",
    [UI_MENU_ZGW_INVENTORY_NO_NEUTRAL] = "Ignorar pose neutra (inventário)",
    [UI_MENU_ZGW_FAVORITES_RESET_ORDER] = "Repor ordem",
    [UI_MENU_ZGW_FAVORITES_CLEAR] = "Limpar",
    [UI_MENU_ZGW_FAVORITES_CLOSE] = "Fechar",
    [UI_MENU_ZGW_FAVORITES_MOVE_UP] = "Subir",
    [UI_MENU_ZGW_FAVORITES_MOVE_DOWN] = "Descer",
    [UI_MENU_ZGW_FAVORITES_REORDER] = "Arrasta o número ou usa Subir e Descer.",
    [UI_MENU_ZGW_FAVORITES_EMPTY] = "Sem favoritos. As poses disponíveis de ZGW seguem a ordem da roda de poses.",
    [UI_MENU_ZGW_FAVORITES_MISSING] = "Ícone indisponível",
    [UI_MENU_ZGW_FAVORITES_TOTAL] = "%d poses",
    [UI_MENU_ZGW_FAVORITES_WHEEL_ORDER] = "Ordem da roda de poses",
    [UI_MENU_ZGW_FAVORITES_LOADING] = "A carregar os ícones da roda de poses…",
    [UI_MENU_ZGW_FAVORITES_NO_POSES] = "Não foi possível ler as poses corporais de ZGW.",
    [UI_MENU_ZGW_FAVORITES_NO_VANILLA_DESC] = "Ignora as poses de autorretrato originais no inventário. Requer um favorito de inventário.",
    [UI_MENU_ZGW_FAVORITES_NO_NEUTRAL_DESC] = "Usa o primeiro favorito disponível como pose inicial e ao repor. Requer um favorito de inventário.",
    [UI_MENU_ZGW_FAVORITES_EXPORT] = "Exportar favoritos",
    [UI_MENU_ZGW_FAVORITES_IMPORT] = "Importar favoritos",
    [UI_MENU_ZGW_FAVORITES_EXPORTED] = "Ficheiro pose_favorites.ini guardado junto a totk.exe.",
    [UI_MENU_ZGW_FAVORITES_EXPORT_FAILED] = "Não foi possível gravar pose_favorites.ini. Favoritos inalterados.",
    [UI_MENU_ZGW_FAVORITES_IMPORTED] = "Favoritos, ordem e opções de inventário importados.",
    [UI_MENU_ZGW_FAVORITES_IMPORT_MISSING] = "Não há pose_favorites.ini junto a totk.exe.",
    [UI_MENU_ZGW_FAVORITES_IMPORT_INVALID] = "pose_favorites.ini inválido ou ilegível. Definições inalteradas.",
    [UI_MENU_ZGW_FAVORITES_IMPORT_UNKNOWN] = "O catálogo instalado não contém uma das poses do ficheiro. Definições inalteradas.",
    [UI_MENU_ZGW_FAVORITES_IMPORT_LOCKED] = "Uma variável de ambiente fixa uma opção dos favoritos. Definições inalteradas.",
    SWKBD("Inserir texto", "Introduz um nome", "Cavalo", "OK", "Cancelar", "Comando: A = OK, B = Cancelar"),
    [UI_GAME_EXIT] = "Sair para o ambiente de trabalho",
    [UI_GAME_EXIT_CONFIRM] = "Sair para o ambiente de trabalho?\nO progresso desde a última gravação será perdido.",
    [UI_GAME_EXIT_CONFIRM_TITLE] = "Sair para o ambiente de trabalho?",
    [UI_GAME_EXIT_YES] = "Sair",
    [UI_GAME_EXIT_CLOSING] = "A fechar o jogo...",
};

#define COUNT_OF(array) (sizeof(array) / sizeof *(array))

// The languages of the catalog. own_name: the text with the language's name for itself, where the menu can be set to it.
typedef struct {
    const char *code;
    const char *const *text;
    UiTextId own_name;
} Language;
enum { NOT_IN_MENU = UI_TEXT_COUNT };
static const Language languages[] = {
    {"en", text_en, UI_MENU_LANGNAME_EN},
    {"de", text_de, UI_MENU_LANGNAME_DE},
    {"es", text_es, UI_MENU_LANGNAME_ES},
    {"fr", text_fr, UI_MENU_LANGNAME_FR},
    {"it", text_it, UI_MENU_LANGNAME_IT},
    {"ja", text_ja, UI_MENU_LANGNAME_JA},
    {"ko", text_ko, UI_MENU_LANGNAME_KO},
    {"nl", text_nl, UI_MENU_LANGNAME_NL},
    {"pt", text_pt, NOT_IN_MENU},
    {"pt-BR", text_pt_br, UI_MENU_LANGNAME_PT_BR},
    {"ru", text_ru, UI_MENU_LANGNAME_RU},
    {"vi", text_vi, UI_MENU_LANGNAME_VI},
    {"zh-Hans", text_zh_hans, UI_MENU_LANGNAME_ZH_HANS},
    {"zh-Hant", text_zh_hant, UI_MENU_LANGNAME_ZH_HANT},
};

static const Language *language(const char *code) {
    for (const Language *l = languages; l < languages + COUNT_OF(languages); l++)
        if (!strcmp(l->code, code)) return l;
    return NULL;
}

// The languages the game itself can be played in, in the order the menu lists them, and where the catalog has their texts.
// The game has a message file for each; the one for Brazil came with 1.4.3. Windows and older settings write Chinese with
// the country instead: those two are understood, but in no list.
enum { UNLISTED = 1 << 30 };
static const struct {
    const char *code, *catalog;
    UiTextId name;
    int first_version;
} game_languages[] = {
    {"en-US", "en", UI_MENU_LANGNAME_EN, 0},
    {"en-GB", "en", UI_MENU_LANGNAME_EN_GB, 0},
    {"ja", "ja", UI_MENU_LANGNAME_JA, 0},
    {"fr", "fr", UI_MENU_LANGNAME_FR, 0},
    {"fr-CA", "fr", UI_MENU_LANGNAME_FR_CA, 0},
    {"de", "de", UI_MENU_LANGNAME_DE, 0},
    {"it", "it", UI_MENU_LANGNAME_IT, 0},
    {"es", "es", UI_MENU_LANGNAME_ES, 0},
    {"es-419", "es", UI_MENU_LANGNAME_ES_419, 0},
    {"pt-BR", "pt-BR", UI_MENU_LANGNAME_PT_BR, 143},
    {"nl", "nl", UI_MENU_LANGNAME_NL, 0},
    {"ru", "ru", UI_MENU_LANGNAME_RU, 0},
    {"zh-Hans", "zh-Hans", UI_MENU_LANGNAME_ZH_HANS, 0},
    {"zh-Hant", "zh-Hant", UI_MENU_LANGNAME_ZH_HANT, 0},
    {"ko", "ko", UI_MENU_LANGNAME_KO, 0},
    {"zh-CN", "zh-Hans", NOT_IN_MENU, UNLISTED},
    {"zh-TW", "zh-Hant", NOT_IN_MENU, UNLISTED},
};

int ui_text_game_langs(int game_version, UiGameLang *out, int max) {
    int listed = 0;
    for (size_t i = 0; i < COUNT_OF(game_languages); i++) {
        if (listed >= max || game_languages[i].first_version > game_version) continue;
        out[listed].code = game_languages[i].code;
        out[listed].name = game_languages[i].name;
        listed++;
    }
    return listed;
}

// The region precedes extensions/private use; an optional script is not a region.
static int locale_region(const char *tag, const char *language, char region[4]) {
    size_t n = strcspn(tag, "-_.@");
    if (n != 2 || tolower((unsigned char)tag[0]) != language[0] ||
        tolower((unsigned char)tag[1]) != language[1]) return 0;
    region[0] = 0;
    for (const char *p = tag + n; *p && *p != '.' && *p != '@';) {
        p += strspn(p, "-_");
        size_t k = strcspn(p, "-_.@");
        if (k == 1) break;
        if ((k == 2 && isalpha((unsigned char)p[0]) && isalpha((unsigned char)p[1])) ||
            (k == 3 && isdigit((unsigned char)p[0]) && isdigit((unsigned char)p[1]) &&
             isdigit((unsigned char)p[2]))) {
            for (size_t i = 0; i < k; i++) region[i] = (char)tolower((unsigned char)p[i]);
            region[k] = 0;
            break;
        }
        p += k;
    }
    return 1;
}

const char *ui_text_lang(const char *code) {
    for (size_t i = 0; i < COUNT_OF(game_languages); i++)
        if (!strcmp(game_languages[i].code, code)) return game_languages[i].catalog;
    char region[4];
    if (locale_region(code, "pt", region)) return !strcmp(region, "br") ? "pt-BR" : "pt";
    return code;   // a catalog language already, or one the catalog does not know
}

// ---- texts

// What the catalog itself has for id in l, NULL when nothing.
static const char *own_text(const Language *l, UiTextId id) {
    const char *text = l && (unsigned)id < UI_TEXT_COUNT ? l->text[id] : NULL;
    return text && *text ? text : NULL;
}

int ui_text_builtin(const char *lang, UiTextId id) { return own_text(language(lang), id) != NULL; }

// A translation file's text (ui_text_user.c) wins over the catalog's, so a player can correct a built-in language.
// English is the reference every file is checked against and is never replaced.
static const char *user_text(const char *lang, UiTextId id) {
    return strcmp(lang, "en") ? ui_text_user_get(lang, id) : NULL;
}

int ui_text_defined(const char *lang, UiTextId id) {
    return ui_text_builtin(lang, id) || ((unsigned)id < UI_TEXT_COUNT && user_text(lang, id));
}

const char *ui_text_in(const char *lang, UiTextId id) {
    if ((unsigned)id >= UI_TEXT_COUNT) return "";
    const char *text = user_text(lang, id);
    if (!text) text = own_text(language(lang), id);
    return text ? text : text_en[id];
}

const char *ui_text(UiTextId id) { return ui_text_in(ui_text_lang(ov_language()), id); }

void ui_text_visit(const char *lang, void (*visit)(void *ctx, const char *text), void *ctx) {
    ui_text_user_visit(lang, visit, ctx);
    const Language *l = language(lang);
    for (int id = 0; l && id < (int)UI_TEXT_COUNT; id++) {
        const char *text = own_text(l, (UiTextId)id);
        if (text) visit(ctx, text);
    }
}

// ---- the menu's language

const char *menu_lang_name(const char *code) {
    const Language *l = language(code);
    if (l && l->own_name != NOT_IN_MENU) return text_en[l->own_name];
    const UiUserLang *u = ui_text_user_find(code);
    return u ? u->name : code;
}

// The code under which code has menu texts, from a translation file or from the catalog; NULL when it has none. The answer
// is a string that stays: code itself may lie in the settings, which change.
static const char *with_menu_text(const char *code) {
    const UiUserLang *u = ui_text_user_find(code);
    if (u) return u->code;
    const Language *l = language(code);
    return own_text(l, UI_MENU_TITLE) ? l->code : NULL;
}

// What the player set, or else what the system speaks. Systems add a country ("ru-RU"), so a tag nobody knows is tried
// without what follows the language. Chinese has no plain "zh": every other kind of it reads Simplified Chinese.
static const char *choose_menu_language(void) {
    const char *wish = cfg_value("TOTK_MENU_LANG");
    if (!wish || !*wish) wish = plat_ui_language();
    if (!wish || !*wish) return "en";
    wish = ui_text_lang(wish);
    const char *found = with_menu_text(wish);
    char alone[16];
    const size_t n = strcspn(wish, "-");
    if (!found && wish[n] && n < sizeof alone) {
        memcpy(alone, wish, n);
        alone[n] = 0;
        found = with_menu_text(alone);
    }
    return found ? found : !strncmp(wish, "zh", 2) ? "zh-Hans" : "en";
}

// Chosen anew only when a setting or the lang folder has changed; the menu asks for hundreds of texts per picture. Any
// thread may come here. Two that see the change at once both choose, and choose the same.
const char *menu_text_lang(void) {
    static _Atomic(const char *) chosen = "en";
    static _Atomic unsigned chosen_for = ~0u;
    const unsigned now = ui_text_user_generation() + cfg_version() * 2654435761u;
    if (atomic_load_explicit(&chosen_for, memory_order_acquire) != now) {
        atomic_store_explicit(&chosen, choose_menu_language(), memory_order_relaxed);
        atomic_store_explicit(&chosen_for, now, memory_order_release);
    }
    return atomic_load_explicit(&chosen, memory_order_relaxed);
}

const char *menu_text(UiTextId id) { return ui_text_in(menu_text_lang(), id); }
