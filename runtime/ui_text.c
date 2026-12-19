// Catalog of the text the host shows the player (ui_text.h). One array per catalog language, indexed by UiTextId: a new
// string gets an id in ui_text.h and an entry in every language that has one (a missing entry falls back to English).
// The software keyboard has every language; the menu has every game language except Portugal's Portuguese
// (English, Russian, Brazilian Portuguese, Simplified Chinese, Traditional Chinese, German, French, Spanish, Italian,
// Dutch, Japanese, Korean), and Vietnamese.
// The twelve non-English arrays live in ui_text_langs.c, with the macros every array shares in
// ui_text_langs.h.
#include <ctype.h>
#include <stdatomic.h>
#include <string.h>

#include "cfg.h"
#include "ov.h"
#include "platform/platform.h"
#include "ui_text.h"
#include "ui_text_langs.h"

typedef struct { const char *lang; const char *const *text; } Row;

static const char *const text_en[UI_TEXT_COUNT] = {
    [UI_MENU_GAMEPAD_ONLY] = "Gamepad only",
    [UI_MENU_GAMEPAD_ONLY_DESC] = "Ignore keyboard and mouse input in the game while a controller is connected. F1 and F10 still work.",
    SWKBD("Text entry", "Enter a name", "Horse", "OK", "Cancel", "Controller: A = OK, B = Cancel"),
    // The SDL text entry draws with SDL's ASCII debug font, so these three exist in English only (the other rows fall
    // back to it).
    [UI_SWKBD_SDL_KEYS_HINT] = "Keys: type, Enter OK, Esc cancel",
    // The controller lines: the add and delete buttons' labels, then the case switch's and the cancel button's.
    [UI_SWKBD_SDL_PAD_HINT1] = "Pad: D-pad move  %s add  %s delete",
    [UI_SWKBD_SDL_PAD_HINT2] = "%s upper/lower  Start OK  %s cancel",

    [UI_MENU_TITLE] = "Settings",
    [UI_MENU_TAB_SCREEN] = "Screen", [UI_MENU_TAB_COLOR] = "Color", [UI_MENU_TAB_CAMERA] = "Camera",
    [UI_MENU_GROUP_GRAPHICS] = "Graphics", [UI_MENU_GROUP_CAMERA] = "Camera", [UI_MENU_GROUP_SYSTEM] = "System", [UI_MENU_GROUP_EXTRAS] = "Extras",
    [UI_MENU_TAB_LIGHTING] = "Lighting", [UI_MENU_TAB_AA] = "Anti-aliasing", [UI_MENU_TAB_FREECAM] = "Free camera", [UI_MENU_TAB_GENERAL] = "General",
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
    [UI_MENU_CG_BYPASS_KEY] = "Bypass grade key", [UI_MENU_CG_BYPASS_KEY_DESC] = "Press this key or mouse button in play or free camera to toggle Bypass grade (A/B) without opening the menu. Delete clears it.",
    [UI_MENU_CG_BYPASS_PAD] = "Bypass grade button", [UI_MENU_CG_BYPASS_PAD_DESC] = "Gamepad button or combo that toggles Bypass grade (A/B) live without opening the menu. totk.ini accepts any combo (color_bypass_pad).",
    [UI_CG_BYPASS_ON] = "Color grade: bypassed (vanilla)", [UI_CG_BYPASS_OFF] = "Color grade: active",
    [UI_FIRST_PERSON_ON] = "First-person camera: on", [UI_FIRST_PERSON_OFF] = "First-person camera: off",
    [UI_MENU_CG_RESET] = "Reset profile to game default", [UI_MENU_CG_RESET_DESC] = "Resets the active SDR or HDR color grading controls back to vanilla defaults.",
    [UI_MENU_CG_COPY_HDR] = "Copy SDR grading to HDR", [UI_MENU_CG_COPY_HDR_DESC] = "Copies compatible tone and color settings from the SDR profile into the HDR profile.",
    [UI_MENU_CG_PRESET_DEFAULT] = "Game default", [UI_MENU_CG_PRESET_NEUTRAL] = "Neutral", [UI_MENU_CG_PRESET_PUNCHY] = "Punchy", [UI_MENU_CG_PRESET_FILMIC] = "Filmic", [UI_MENU_CG_PRESET_CUSTOM] = "Custom",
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
                                    "next to totk.ini, under the name shown. Saved preset below loads it back.",
    [UI_MENU_CAM_MODE] = "Cycle camera mode", [UI_MENU_CAM_MODE_DESC] = "Cycles Free Camera between Off, Free Fly (camera steals input), and Lock View (camera stays put while you play).",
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
    [UI_MENU_DOF_MODE] = "Focus mode", [UI_MENU_DOF_MODE_DESC] = "Center Auto-Focus tracks whatever is in the center of the frame; Manual uses the fixed Focus Distance slider.",
    [UI_MENU_DOF_AUTO] = "Center Auto-Focus", [UI_MENU_DOF_MANUAL] = "Manual Distance",
    [UI_MENU_DOF_DIST] = "Focus distance", [UI_MENU_DOF_DIST_DESC] = "Distance to the sharp focal plane in meters (used in Manual focus mode). Type a value and press Enter to set it exactly.",
    [UI_MENU_DOF_MEASURE] = "Measure focus distance",
    [UI_MENU_DOF_MEASURE_DESC] = "Measures the distance from the camera to whatever is in the center of the frame, sets Focus distance to it and switches Focus mode to Manual, so the focus stays locked there while you move the camera. Depth of Field must be showing (with the free camera on, or set to Always). The Lock focus key (F5 by default, Keybinds tab) does the same without opening the menu.",
    [UI_MENU_DOF_MEASURE_KEY] = "Lock focus key",
    [UI_MENU_DOF_MEASURE_KEY_DESC] = "A key or mouse button that measures the distance to the center of the frame and "
        "locks the Depth of Field focus there (Manual focus), as Measure focus distance on the Free camera tab does. "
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
    [UI_MENU_SMAA] = "Anti-aliasing (SMAA)",
    [UI_MENU_SMAA_DESC] = "Smooths jagged edges of the 3D scene with SMAA before the HUD is drawn, so text and icons "
                          "stay sharp. High and Ultra also find diagonal edges. Applies at once.",
    [UI_MENU_MSAA] = "Hardware MSAA",
    [UI_MENU_MSAA_DESC] = "Hardware multisample anti-aliasing (2x, 4x, 8x): draws the 3D scene with several samples a "
                          "pixel, for clean geometry edges. The most expensive option on this tab (see the row at the "
                          "top). Works at native resolution or with supersampling, not while DLSS or FSR upscales. "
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
                                "window (a 3D render scale above 100 %). Lanczos is the sharpest, Bilinear the "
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
    [UI_MENU_RT_LIGHTS] = "Placed light shadows",
    [UI_MENU_RT_LIGHTS_DESC] = "Placed lights cast ray-traced shadows that reach all the way to the light, instead of "
                               "the short contact shadows worked out from the picture. Applies at once.",
    [UI_MENU_CONTINUE] = "Continue", [UI_MENU_QUIT] = "Quit game",
    [UI_MENU_ON] = "On", [UI_MENU_OFF] = "Off", [UI_MENU_AUTO] = "Automatic", [UI_MENU_DEFAULT_MARK] = "default",
    [UI_MENU_AFTER_RESTART] = "after restart", [UI_MENU_SET_BY_ENV] = "set by environment variable",
    [UI_MENU_SAVE_FAILED] = "could not save settings",
    [UI_MENU_VERSION] = "SLOPPY ADDITIONS %s, game %s",

    [UI_MENU_FULLSCREEN] = "Fullscreen", [UI_MENU_FULLSCREEN_DESC] = "Fills the screen with the game; F11 toggles it.",
    [UI_MENU_WINDOW_SIZE] = "Window size", [UI_MENU_WINDOW_SIZE_DESC] = "Size of the game window when not fullscreen.",
    [UI_MENU_WINDOW_SIZE_CUSTOM] = "Custom",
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
    [UI_MENU_OUTPUT_RES_DESC] = "The size the game draws its picture and interface in. Above 1920 x 1080 the game needs "
                                "more video memory and GPU time. A wider size (21:9) widens the camera's view and moves "
                                "the HUD to the screen's corners; a taller one (16:10, 3:2) moves it to the top "
                                "and bottom edges.",
    [UI_MENU_HUD_WIDTH] = "HUD width",
    [UI_MENU_HUD_WIDTH_DESC] = "On a screen wider than 16:9, how far apart the HUD's left and right sides are. Full puts "
                               "them at the screen's edges; 21:9 or 16:9 keeps the HUD within the middle of the screen "
                               "of that shape. A missing layout is made in the background and used after a restart.",
    [UI_MENU_HUD_WIDTH_FULL] = "Full screen",
    [UI_MENU_RENDER_SCALE] = "3D render scale",
    [UI_MENU_RENDER_SCALE_DESC] = "Size of the 3D scene relative to the game resolution; the game's FSR scales it to "
                                  "that size. Above 100 % smooths jagged edges (supersampling) at a high GPU cost.",
    [UI_MENU_RENDER_SCALE_GAME] = "Game (83 %)",
    [UI_MENU_DYNAMIC_RES] = "Dynamic resolution",
    [UI_MENU_DYNAMIC_RES_DESC] = "Lets the game lower the 3D scene to 90 or 80 %. It judges by an estimate made for the Switch that ignores your GPU, so wide scenes drop even on a fast PC. Off keeps the render scale.",
    [UI_MENU_UPSCALER] = "Scaling to the window",
    [UI_MENU_UPSCALER_DESC] = "How the picture is scaled when the window is larger than the game resolution. FSR keeps "
                              "edges and detail sharper than bilinear.",
    [UI_MENU_UPSCALER_FSR] = "AMD FSR 1", [UI_MENU_UPSCALER_BILINEAR] = "Bilinear",
    [UI_MENU_ASPECT] = "Picture shape",
    [UI_MENU_ASPECT_DESC] = "When the window's shape differs from the game resolution's (a 16:9 picture on a 21:9 "
                            "screen): keep the picture's shape with black bars, or stretch it over the window.",
    [UI_MENU_ASPECT_FIT] = "Black bars", [UI_MENU_ASPECT_STRETCH] = "Stretch",
    [UI_MENU_MOVIE_ASPECT] = "Movie shape",
    [UI_MENU_MOVIE_ASPECT_DESC] = "When the game resolution is not 16:9, keep the cutscene movies' own shape with black "
                                  "bars, or stretch them over the whole picture. Applies from the next movie.",
    [UI_MENU_MOVIE_ASPECT_KEEP] = "Black bars", [UI_MENU_MOVIE_ASPECT_STRETCH] = "Stretch",
    [UI_MENU_FOV] = "Field of view",
    [UI_MENU_FOV_DESC] = "How much of the world the camera shows, in percent of the game's own. Game versions 1.1.0, 1.2.1 and 1.4.3.",
    [UI_MENU_VERT_PLUS] = "Keep the 16:9 width",
    [UI_MENU_VERT_PLUS_DESC] = "On screens narrower than 16:9 (Steam Deck, 16:10, 4:3) the camera shows the same width of the world as at 16:9, and more above and below. No effect at 16:9 or wider.",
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
    [UI_MENU_ANISO_DESC] = "Anisotropic filtering of surface textures: ground, roads and walls seen at a shallow angle stay sharp into the distance instead of blurring. Game: the level the game asks for, as on the Switch.",
    [UI_MENU_ANISO_GAME] = "Game",
    [UI_MENU_LOD_STEADY] = "Steady detail under load",
    [UI_MENU_LOD_STEADY_DESC] = "Skips the game's setup for lowering model and texture detail when the frame rate drops, as the emulator mod Disable LOD Quality Reduction does. Game versions 1.1.0, 1.2.1 and 1.4.3. Leave it off on weak PCs: there this drop keeps the frame rate up.",
    [UI_MENU_SHARPNESS] = "FSR 1 sharpness",
    [UI_MENU_SHARPNESS_DESC] = "Sharpening after AMD FSR 1 scales the picture to the window (Scaling to the window "
                               "above); 0 turns it off. The 3D scene upscalers (Image quality) have their own sharpness.",
    [UI_MENU_COLOR] = "Color",
    [UI_MENU_COLOR_PRESET] = "Color profile",
    [UI_MENU_COLOR_PRESET_DESC] = "Sets the grading sliders below for the profile in use (SDR, or HDR while HDR "
                                  "output is on). Game default: the game's own look. Neutral: the game's color grade "
                                  "off, a clean base for your own grading. Punchy: more contrast and color. Filmic: a "
                                  "softer film curve that keeps the highlights. Moving a slider makes the profile "
                                  "Custom. Only the 3D scene changes; the HUD and this menu do not.",
    [UI_MENU_COLOR_DEFAULT] = "Game's own", [UI_MENU_COLOR_VIVID] = "Vivid (OLED)", [UI_MENU_COLOR_CLARITY] = "Clarity",
    [UI_MENU_COLOR_CUSTOM] = "Custom",
    [UI_MENU_COLOR_BRIGHTNESS] = "Brightness", [UI_MENU_COLOR_BRIGHTNESS_DESC] = "Added to every color; 0 leaves it.",
    [UI_MENU_COLOR_CONTRAST] = "Contrast",
    [UI_MENU_COLOR_CONTRAST_DESC] = "Spreads colors away from mid-gray (above 100 %) or towards it; 100 % leaves them.",
    [UI_MENU_COLOR_SATURATION] = "Saturation",
    [UI_MENU_COLOR_SATURATION_DESC] = "Color strength against gray; 100 % leaves it.",
    [UI_MENU_COLOR_GAMMA] = "Gamma",
    [UI_MENU_COLOR_GAMMA_DESC] = "Below 1 brightens dark and middle tones, above 1 darkens them; 1 leaves them.",
    [UI_MENU_HDR_GROUP] = "HDR",
    [UI_MENU_HDR] = "HDR output",
    [UI_MENU_HDR_DESC] = "Bright highlights on an HDR display. Needs HDR turned on in Windows (\"Use HDR\") or in a "
                         "Wayland compositor with color management; without it the picture stays SDR. Applies after a "
                         "restart. HDR keeps a grading profile of its own: while this is on, the sliders above change "
                         "the HDR profile and leave the SDR one as it is.",
    [UI_MENU_HDR_PEAK] = "Peak brightness",
    [UI_MENU_HDR_PEAK_DESC] = "Your display's peak in nits; the brightest highlights stop there.",
    [UI_MENU_HDR_GAME] = "Game brightness",
    [UI_MENU_HDR_GAME_DESC] = "Nits of the picture's white (paper white). 203 is the HDR reference; raise it in a "
                              "bright room.",
    [UI_MENU_HDR_UI] = "HUD and menu brightness",
    [UI_MENU_HDR_UI_DESC] = "Nits of the HUD's and this menu's white.",
    [UI_MENU_HDR_HUE] = "Highlight hue correction",
    [UI_MENU_HDR_HUE_DESC] = "Bright colors such as fire and sparks turn towards white as in the game's own SDR picture, "
                             "matching the light they cast; 0 keeps them fully saturated.",
    [UI_MENU_SHADOW_SCALE] = "Shadow resolution",
    [UI_MENU_SHADOW_SCALE_DESC] = "Draws the sun's shadow maps this many times larger on each side than the game asks "
                                  "for (960 × 960, or Shadow map size above): sharper shadow edges and leaf shadows, "
                                  "at more GPU time and video memory. It multiplies Shadow map size: 1024 at 2x draws "
                                  "2048. Takes effect at the next start.",
    [UI_MENU_PCSS] = "Soft shadows",
    [UI_MENU_PCSS_DESC] = "Sun shadows sharp where an object meets the ground and softer the further the shadow falls "
                          "(PCSS). 0 keeps the game's filter. Takes effect at the next start.",
    [UI_MENU_CONTACT_SHADOWS] = "Contact shadows",
    [UI_MENU_CONTACT_SHADOWS_DESC] = "Small sun shadows the shadow maps miss: at feet, under stones, in grass and creases. "
                                     "Traced on the screen after lighting. Takes effect at the next start.",
    [UI_MENU_SHADOW_RANGE] = "Shadow cascade range",
    [UI_MENU_SHADOW_RANGE_DESC] = "Moves the steps where shadows turn softer (the game's 20, 40, 80 and 160 m) further "
                                  "away. Spreads the shadow map over more ground: raise Shadow resolution with it. "
                                  "Takes effect at the next start.",
    [UI_MENU_GRASS_RANGE] = "Grass range",
    [UI_MENU_GRASS_RANGE_DESC] = "How far around the camera grass grows (the game's: 62.5 m). Higher keeps the grass "
                                 "in meadows further out instead of growing it in just in front of you; lower draws "
                                 "less of it. On game version 1.4.3 it also moves where grass blades pop in: blades "
                                 "reach the square root of the setting as far (twice as far at 400 %), and high values "
                                 "draw more far grass, which costs CPU and GPU time. Takes effect at the next start.",
    [UI_MENU_DRAW_DISTANCE] = "Draw distance",
    [UI_MENU_DRAW_DISTANCE_DESC] = "How far the game keeps static scenery (terrain props, trees, rocks, ruins, caves) alive. "
                                   "Higher scales the display and load radii (1.20x, 1.35x, 1.50x) and widens the LOD middle "
                                   "band (50 -> 60, 70, 80 m). Display radius capped at 1000 m; load radius at least 20 m "
                                   "beyond display and capped at 1050 m. Takes effect at the next start.",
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
    [UI_REPORT_TOAST_SAVED_NO_VIDEO] = "Problem report saved (no video: turn on F1 > Advanced > Problem recorder)",
    [UI_REPORT_TOAST_FAILED] = "Problem report could not be saved: see totk.log",
    [UI_REPORT_TOAST_BUSY] = "A problem report is already being saved",
    [UI_MENU_DLSS_PRESET] = "DLSS model",
    [UI_MENU_DLSS_PRESET_DESC] = "Which DLSS model runs. Automatic follows NVIDIA's advice per mode: K for DLAA, Quality "
                                 "and Balanced, M for Performance, L for Ultra Performance. J: slightly less ghosting "
                                 "behind moving characters, a little more flicker. K: the sharpest model in every mode. "
                                 "Applies at once.",
    [UI_MENU_DLSS_PRESET_DEFAULT] = "Automatic", [UI_MENU_DLSS_PRESET_K] = "K (sharpest)",
    [UI_MENU_DLSS_PRESET_J] = "J (less ghosting)",
    [UI_MENU_DLSS_PRESET_M] = "M (steadiest, slower)", [UI_MENU_DLSS_PRESET_L] = "L (for Ultra Performance)",
    [UI_MENU_DLSS_CHARS] = "DLSS character trails",
    [UI_MENU_DLSS_CHARS_DESC] = "Reduces the faint trails behind moving characters, animals and what they hold: DLSS takes "
                                "less of the previous frames there. Stronger removes more of the trails and leaves those "
                                "edges a little less smooth. Applies at once.",
    [UI_MENU_DLSS_CHARS_OFF] = "Off", [UI_MENU_DLSS_CHARS_LIGHT] = "Light", [UI_MENU_DLSS_CHARS_MEDIUM] = "Medium",
    [UI_MENU_DLSS_CHARS_FULL] = "Full",
    [UI_MENU_DLSS] = "Upscaling mode",
    [UI_MENU_DLSS_DESC] = "Native anti-aliases the 3D scene at full resolution. Quality, Balanced, Performance and Ultra "
                          "Performance draw it at 67, 58, 50 and 33 % and let the upscaler (DLSS or FSR 3.1) scale it "
                          "up, which saves GPU time; they replace the 3D render scale. Takes effect at once.",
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
    [UI_MENU_REFLEX_DESC] = "Reduces system latency. On uses NVIDIA Reflex (VK_NV_low_latency2); On + Boost also keeps NVIDIA GPU clocks high in CPU-bound scenes. Auto uses Reflex on NVIDIA and AMD Anti-Lag 2 (VK_AMD_anti_lag) on AMD. Applies after a restart.",
    [UI_MENU_REFLEX_AUTO] = "Auto",
    [UI_MENU_REFLEX_OFF] = "Off",
    [UI_MENU_REFLEX_ON] = "On",
    [UI_MENU_REFLEX_BOOST] = "On + Boost",
    [UI_MENU_SCENE_UPSCALER] = "3D scene upscaler",
    [UI_MENU_SCENE_UPSCALER_DESC] = "A temporal upscaler for the 3D scene: smoother edges and less shimmer, and in a mode below Native it draws "
                                    "the scene smaller and scales it up, which saves GPU time. NVIDIA DLSS needs an NVIDIA "
                                    "RTX GPU and " DLSS_FILE " next to " EXE_FILE "; AMD FSR 3.1 runs on any GPU; AMD FSR 4 "
                                    "(Windows) needs a Radeon GPU AMD offers it for and " FFX_FILES " next to " EXE_FILE ". Off keeps "
                                    "the game's own scaling and FXAA. The HUD is not touched; the upscaler and sharpness "
                                    "above still fit the game image to the window. Takes effect after a restart.",
    [UI_MENU_SCENE_UPSCALER_OFF] = "Off", [UI_MENU_SCENE_UPSCALER_DLSS] = "NVIDIA DLSS",
    [UI_MENU_SCENE_UPSCALER_FSR3] = "AMD FSR 3.1", [UI_MENU_SCENE_UPSCALER_FSR4] = "AMD FSR 4",
    [UI_MENU_SCENE_UPSCALER_NO_FSR4_GPU] = "FSR 4: not offered for this GPU",
    [UI_MENU_SCENE_UPSCALER_NO_FSR4_DLL] = "FSR 4: AMD's FSR libraries are missing",
    [UI_MENU_SCENE_UPSCALER_NO_FSR4_OS] = "FSR 4: Windows only",
    [UI_MENU_SCENE_UPSCALER_NO_DLSS_GPU] = "DLSS: needs an NVIDIA RTX GPU",
    [UI_MENU_SCENE_UPSCALER_NO_DLSS_DLL] = "DLSS: " DLSS_FILE " is missing",
    [UI_MENU_FSR_SHARPNESS] = "FSR sharpness",
    [UI_MENU_FSR_SHARPNESS_DESC] = "Sharpening of the 3D scene after AMD FSR 3.1 or FSR 4; 0 turns it off.",

    [UI_MENU_FPS_LIMIT] = "Frame rate limit",
    [UI_MENU_FPS_LIMIT_DESC] = "The most frames per second the game draws: one of the usual rates or the monitor's "
                               "rate. Exact frame rate below takes any rate from 30 to 240. Above 60 is experimental "
                               "and needs Game speed follows the clock (Mods tab, on by default).",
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
    [UI_MENU_FPS_EXACT_DESC] = "Type the frame rate limit you want, from 30 to 240: press A or Enter (or click), type the "
                               "number with the number keys and press Enter; Esc cancels. Left and right change it by "
                               "one. It sets the same limit as Frame rate limit above, which then shows it as Custom.",
    // under a number being typed in (option_rows.cpp opt_number_entry)
    [UI_MENU_ENTRY_HINT] = "type a number, Enter sets it",
    [UI_MENU_FRAME_QUEUE] = "Frame queue",
    [UI_MENU_FRAME_QUEUE_DESC] = "The game starts a frame while the previous one waits for its turn on screen: far fewer "
                                 "dropped frames at the limit, up to one frame more input delay. Applies at once.",
    [UI_MENU_FRAME_GEN] = "Frame generation", [UI_MENU_FRAME_GEN_OFF] = "Off", [UI_MENU_FRAME_GEN_FSR3] = "AMD FSR 3",
    [UI_MENU_FRAME_GEN_DESC] = "A generated picture between each two the game draws: twice the pictures on screen, the "
                               "game at half the frame limit and the controls about half a frame later. For displays "
                               "of 120 Hz and more. Not with DLSS or HDR. Applies at once.",
    [UI_MENU_REALTIME] = "Game speed follows the clock",
    [UI_MENU_REALTIME_DESC] = "Steps the game by real time, so a slow frame does not slow the game down.",
    [UI_MENU_GARMENT_MOTION] = "Flowing garments",
    [UI_MENU_GARMENT_MOTION_DESC] = "Loose fabric folds as you move and reacts to wind, rain and water.",
    [UI_MENU_HIGHFPS_FIX] = "High frame rate fixes",
    [UI_MENU_HIGHFPS_FIX_DESC] = "Corrects physics that misbehave above 30 frames per second, and objects that stay see-through or invisible above 60.",
    [UI_MENU_CLIMB_FIX] = "Climbing speed fix",
    [UI_MENU_CLIMB_FIX_DESC] = "Keeps climbing walls and ladders at full speed above 60 frames per second, so Link reaches the top.",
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
    [UI_MENU_ASSUME_FOCUS_DESC] = "On (the default), the game keeps running while you are in another window, and the "
                                  "keyboard stays quiet until the window is in front again. Off, it pauses when its "
                                  "window loses focus, as on the Switch when Home is pressed; a load interrupted that "
                                  "way can stop for good.",

    [UI_MENU_DURABILITY_NUMBERS] = "Durability numbers",
    [UI_MENU_DURABILITY_NUMBERS_DESC] = "While the weapon, bow or shield quick-select is open, shows the hovered item's "
                                        "remaining uses above the selection frame, hidden while the strip slides. Game "
                                        "versions 1.2.1 and 1.4.3; nothing shows with infinite durability on. Off "
                                        "leaves the strip as it is.",
    [UI_MENU_ARMOR_SETS] = "Armor sets",
    [UI_MENU_FULL_SET_BONUS] = "Set bonus needs",
    [UI_MENU_FULL_SET_BONUS_DESC] = "How far each of the three pieces of a set must be upgraded for its set bonus. The "
                                    "game asks two stars on every piece; one star or no upgrade make it easier. Takes "
                                    "effect when the game starts again.",
    [UI_MENU_FULL_SET_BONUS_GAME] = "2 stars (game)",
    [UI_MENU_FULL_SET_BONUS_STAR1] = "1 star",
    [UI_MENU_FULL_SET_BONUS_ANY] = "No upgrade",
    [UI_MENU_ARMOR_SETS_DESC] = "Saves what Link wears as one of nine sets and puts a set on again with one key "
                                "(Key bindings: Next armor set, Previous outfit), with no menu. The sets list shows "
                                "each set's defense, its effects and set bonus, and pieces no longer in the inventory. "
                                "A set can go on by itself in the Depths and come off again when Link leaves. Kept "
                                "in the profile folder (armor-sets.txt). Game versions 1.2.1 and 1.4.3.",
    [UI_MENU_ARMOR_PICK] = "Set",
    [UI_MENU_ARMOR_PICK_DESC] = "The set the rows below change. Left and right step through the nine sets.",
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
    [UI_MENU_ARMOR_NEXT_KEY_DESC] = "Puts the next saved armor set on and shows the sets for a moment (Gameplay: Armor sets).",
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
    [UI_MENU_ARMOR_NONE_SAVED] = "No armor sets saved yet (Gameplay: Armor sets)",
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
    [UI_MENU_QOL_DESCEND] = "Descend",
    [UI_MENU_QOL_DESCEND_DESC] = "While aiming Ascend, click the left stick to aim down instead: under a roof, a "
                                 "floor or the ground, a green marker shows where Link comes out, and A goes there "
                                 "(Depths over a route down to the Depths). Game versions 1.2.1 and 1.4.3. Off is "
                                 "vanilla Ascend. Based on Ultimate Ascend (MIT).",
    [UI_MENU_QOL_DESCEND_BY_MOD] = "Off: the mod %s changes the same game code, so the built-in Descend stays off while "
                                   "that mod is on. Turn the mod off on the Mods tab and restart to use Descend.",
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
    [UI_MENU_PLAY_TIME_DESC] = "Time in the game over all runs, counted while the game window has the focus and the game "
                               "draws frames. Kept in playtime.txt in the profile folder, next to the saves.",
    [UI_MENU_PLAY_TIME_HM] = "%llu h %02u min", [UI_MENU_PLAY_TIME_SESSION] = "this run: %s",
    [UI_MENU_MODS_BUILTIN] = "Built into the port", [UI_MENU_MODS_INSTALLED] = "Installed mods",
    [UI_MENU_MODS_NONE] = "No mods yet. Unpack a mod into the mods folder, one folder per mod with its romfs folder "
                          "inside, and restart the game. TKMM can export its merged mods into a folder there too.",
    [UI_MENU_MODS_OPEN] = "Open mods folder",
    [UI_MENU_MODS_OPEN_DESC] = "Shows the folder the game loads mods from. It is created if it is missing.",
    [UI_MENU_MODS_ROW_DESC] = "Game files it replaces: %u. New files it adds: %u.",
    [UI_MENU_MODS_OVERRIDDEN] = "%u of its files come from %s, which is higher in the list.",
    [UI_MENU_MODS_MOVE_HINT] = "The top face button or Ctrl+Up moves it up, the left face button or Ctrl+Down moves it "
                               "down. When two mods change the same file, game data or code, the higher one wins. "
                               "Changes apply after a restart.",
    [UI_MENU_MODS_EMPTY] = "This folder has no romfs, exefs or cheats files.",
    [UI_MENU_MODS_SUBSDK] = "This mod brings its own game code (a subsdk plugin or a replaced main). The port cannot "
                            "load code modules, so the whole mod stays off. Its switch \"Use ... without its code\" "
                            "below uses the rest of it.",
    [UI_MENU_MODS_EXEFS_LATER] = "This mod patches the game code (exefs). The game builds the patches in when it "
                                 "starts next (a rebuild of a few minutes); until then the whole mod stays off.",
    [UI_MENU_MODS_CHEATS] = "Cheats: %d. Switch them on the Cheats tab.",
    [UI_MENU_MODS_CHEATS_FILE] = "Cheats for this game version are read at start from cheats\\%s in this mod.",
    [UI_MENU_MODS_BAD_NAME] = "The folder name contains |, which the mod list uses between names. Rename the folder.",
    [UI_MENU_MODS_PACKED] = "This is a packed archive (.zip, .7z or .rar), which the game cannot read. Unpack it into "
                            "a folder of its own in the mods folder, so that romfs sits directly in that folder "
                            "(mods\\ModName\\romfs), then move the archive out of the mods folder and restart the game. A TKMM .tkcl file "
                            "is the exception: it goes into mods as it is.",
    [UI_MENU_MODS_MERGE_LATER] = "This .tkcl mod archive is not merged yet, or the mod list changed. The game merges "
                                 "it when it starts next (with a rebuild of a few minutes); until then it stays off.",
    [UI_MENU_MODS_OTHER_VERSION] = "%u of its files carry another game version in their names. The game reads them only "
                                   "where something asks for those names. If the mod does nothing, look for a version "
                                   "of it made for your game version.",
    [UI_MENU_MODS_UNUSED] = "not used",
    [UI_MENU_MODS_FPS60] = "60 FPS patch",
    [UI_MENU_MODS_FPS60_DESC] = "The port's own patch that lets the game run above 30 frames per second, at the "
                                "Frame rate limit. Opens Performance, where the limit is set.",
    [UI_MENU_MODS_RES] = "Resolution patch",
    [UI_MENU_MODS_RES_DESC] = "The port's own patch for resolutions above 1080p. Set it with Game resolution on the "
                              "Screen tab.",
    [UI_MENU_MODS_QUICKMENU] = "Quick menu fix",
    [UI_MENU_MODS_QUICKMENU_DESC] = "The port's fix for the black background of the weapon, shield and material menus "
                                    "at 60 FPS.",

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
    [UI_MENU_TP_PACK_DESC] = "Its heap table requests %llu MiB more for textures. The port grows the game's memory by "
                             "up to twice that. Other mods keep any textures they replace. Switching "
                             "it applies at the next start. The Mods tab has its load order and conflicts.",
    [UI_MENU_TP_OVERRIDDEN] = "Other mods took %u of this pack's files at startup: an ordinary mod's files win over a texture pack's whatever the load order. A or a click opens the pack on Mods, which names the mods that took them.",
    [UI_MENU_TP_MEMORY_GROUP] = "Memory",
    [UI_MENU_TP_HEAP] = "Extra texture heap",
    [UI_MENU_TP_HEAP_DESC] = "0 uses the largest increase requested by an enabled pack. Set a higher value to reserve "
                             "more space for textures. The game can commit up to twice this amount in extra memory. "
                             "Return to 0 when you no longer need it.",
    [UI_MENU_TP_MEMORY_NOTE] = "A 4K pack takes about 7 GB more PC memory and much more video memory. Texture "
                               "compression keeps its textures at a quarter of the video memory.",
    [UI_MENU_TP_HEAP_OK] = "At this start the texture heap got all %llu MiB asked for.",
    [UI_MENU_TP_HEAP_SHORT] = "At this start the texture heap got %llu of the %llu MiB asked for: %llu MiB short. "
                              "Textures that do not fit make the game start its Blood Moon again and again.",
    [UI_MENU_TP_SHORT_BUDGET] = "The resolution, shadow map and grass range leave no more room. Lower one of them "
                                "and restart.",
    [UI_MENU_TP_SHORT_SLIDER] = "Extra texture heap is above 0, and its limit also cut the pack's own request. "
                                "Set it to 0 and restart.",
    [UI_MENU_TP_SHORT_POOL32] = "This is the most game 1.2.1 can give: 6400 MiB, as the game's texture memory "
                                "allocator reaches 8 GiB. With TOTK_POOL64_PATCH=0 it keeps all texture memory under "
                                "4 GiB (3072 MiB with ZGW, 3584 MiB without).",
    [UI_MENU_MUTE_DIALOGUE_CUE] = "Mute dialogue clicks",
    [UI_MENU_MUTE_DIALOGUE_CUE_DESC] = "Silences the click when you press A to go on to the next line of a conversation "
                                       "and the sound when you choose a reply. Applies after a restart.",
    [UI_MENU_AUDIO_CHANNELS] = "Speakers",
    [UI_MENU_AUDIO_CHANNELS_DESC] = "Stereo or 5.1 surround output. Automatic picks 5.1 when the Windows speaker setup "
                                    "has six or more channels. Applies after a restart.",
    [UI_MENU_CHANNELS_AUTO] = "Automatic", [UI_MENU_CHANNELS_STEREO] = "Stereo", [UI_MENU_CHANNELS_51] = "5.1 surround",
    [UI_MENU_AUDIO_DEVICE] = "Output device",
    [UI_MENU_AUDIO_DEVICE_DESC] = "Where the sound plays. System default follows the Windows default device. A chosen "
                                  "device that is unplugged falls back to the system default until it is back. "
                                  "Applies at once.",
    [UI_MENU_AUDIO_DEVICE_DEFAULT] = "System default",

    [UI_MENU_MOTION] = "Motion controls", [UI_MENU_MOTION_DESC] = "Aiming with the controller's gyroscope.",
    [UI_MENU_GYRO_CALIBRATION] = "Gyro bias calibration",
    [UI_MENU_GYRO_CALIBRATION_DESC] = "Subtracts the controller's resting drift, measured with the calibrate row "
                                      "below. The measured values stay saved when this is off.",
    [UI_MENU_GYRO_CALIBRATE] = "Calibrate gyro",
    [UI_MENU_GYRO_CALIBRATE_DESC] = "Measures the gyroscope's resting drift and removes it. Put the controller down or "
                                    "hold it still for two seconds.",
    [UI_MENU_GYRO_CALIBRATE_WAIT] = "Calibrating...",
    [UI_MENU_GYRO_CALIBRATED] = "%s, calibrated",
    [UI_MENU_GYRO_CALIBRATE_FAILED] = "Calibration failed",
    [UI_MENU_GYRO_CALIBRATE_MOVED] = "Controller moved: hold it still and try again",
    [UI_MENU_GYRO_AUTO_BIAS] = "Gyro drift learning at rest",
    [UI_MENU_GYRO_AUTO_BIAS_DESC] = "Learns the drift left in the gyro whenever the controller lies still on a "
                                    "table, and subtracts it. For a bow aim that slowly slides even after "
                                    "calibration. A controller held in the hand is not learned from. Experimental.",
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
        "the next start with Button prompts (Controls tab) set to Xbox or PlayStation; a remapped button keeps the "
        "prompt of its Switch button.",
    [UI_MENU_PROMPTS] = "Button prompts",
    [UI_MENU_PROMPTS_DESC] = "Which controller's buttons the game's prompts show. Nintendo: the game's own. Xbox: LB, "
                             "RB, LT, RT, Menu, View and a d-pad cross, and A, B, X and Y as labelled on the button "
                             "the layout above presses (with Nintendo (A right) the right button is labelled B, so the "
                             "prompts for A show B). PlayStation: the shapes on a PlayStation pad (○ × △ □, L1, R1, "
                             "L2, R2, Options and Share), on the button the layout above presses. PC: the keys and "
                             "mouse buttons of the keyboard's default layout (E, Shift, Space, left click...) and the "
                             "mouse for the camera. The game reads its prompts at start, so they change after a "
                             "restart. They are part of the game's files, so a button you remap in Controls keeps its "
                             "old prompt on screen.",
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
    [UI_MENU_PREPARE_RETRY_DESC] = "Starts the setup's tools again to make the missing interface layout or button prompt files in the background. The game keeps running; it uses them from its next start.",
    [UI_MENU_SHAPE_PREPARE_FAILED] = "the setup's tools did not start: run the setup again",
    [UI_MENU_PROMPTS_OFF_MODS] = "off: a RomFS mod replaces their files",
    [UI_MENU_PROMPTS_OFF_PATCHES] = "off while TOTK_ROMFS_PATCHES is set",
    [UI_MENU_PROMPTS_MODS_MAKING] = "fitted to your mods: on after a restart",
    [UI_MENU_RESTART] = "Restart now",
    [UI_MENU_RESTART_DESC] = "Closes the game and starts it again with the new prompts. Progress since your last save "
                             "is lost.",
    [UI_MENU_RESTART_CONFIRM] = "Restart the game now? Progress since your last save is lost.",
    [UI_MENU_RESTART_YES] = "Restart",
    [UI_MENU_RESTART_SAVING] = "The game is saving: Restart is possible in a moment.",
    [UI_MENU_GROUP_STICKS] = "Analog sticks",
    [UI_MENU_LSTICK_DEADZONE] = "Left stick dead zone", [UI_MENU_RSTICK_DEADZONE] = "Right stick dead zone",
    [UI_MENU_STICK_DEADZONE_DESC] = "How far a gamepad stick moves before the game sees it. Raise it if the character or the camera moves on its own: let go of the stick, read \"stick now\" and set the dead zone a few percent above it.",
    [UI_MENU_STICK_DEADZONE_NOW] = "stick now: %.0f %%",
    [UI_MENU_MOUSE_MODE] = "Mouse camera",
    [UI_MENU_MOUSE_MODE_DESC] = "Direct: the camera turns by how far the mouse moves, as in a PC game, with no stick dead zone or curve. Stick emulation: the mouse acts as the right stick.",
    [UI_MENU_MOUSE_STICK] = "Stick emulation",
    [UI_MENU_MOUSE_DIRECT] = "Direct",
    [UI_MENU_MENU_CURSOR] = "Mouse in the game's menus",
    [UI_MENU_MENU_CURSOR_DESC] = "In the game's own menus (title, inventory, shops, dialogue choices) the pointer shows: the item under it is selected, left click confirms, right click goes back. Only after the mouse or a key was used last, so a gamepad sees the menus unchanged (game 1.4.3).",
    [UI_MENU_MAP_CLICK] = "Left click on the map",
    [UI_MENU_MAP_CLICK_DESC] = "On the Purah Pad's map, the left mouse button presses A at the map's cursor instead of the button it is bound to (Y by default). Needs Mouse in the game's menus (game 1.4.3).",
    [UI_MENU_DIALOGUE_CLICK] = "Clicks in dialogue",
    [UI_MENU_DIALOGUE_CLICK_DESC] = "While a dialogue box is open, left click presses B (it continues the text and skips its scroll) and right click presses A, instead of the buttons they are bound to (Y by default, which opens the dialogue log, and ZL). Dialogue choices keep the pointer: left click picks (game 1.4.3).",
    [UI_MENU_POINTER_IMAGE] = "Game pointer",
    [UI_MENU_POINTER_IMAGE_DESC] = "While the cursor is not captured (the game's menus, this menu, after Esc), the window shows a gold arrowhead of its own instead of the system arrow, sized for the screen's scale.",
    [UI_MENU_CURSOR_KEY] = "Cursor key",
    [UI_MENU_CURSOR_KEY_DESC] = "Frees the mouse cursor without opening this menu: press it again, or click in the game window, to capture the mouse again. The game keeps the keyboard and the gamepad while the cursor is free, and the mouse camera and mouse buttons stop. A key or mouse button; while it is set it presses no binding, and Delete leaves it without a key. F9 by default.",
    [UI_GAME_EXIT] = "Exit to Desktop",
    [UI_GAME_EXIT_CONFIRM] = "Exit to the desktop?\nProgress since your last save will be lost.",
    [UI_GAME_EXIT_CONFIRM_TITLE] = "Exit to the desktop?",
    [UI_GAME_EXIT_YES] = "Exit",
    [UI_MENU_EXIT_BUTTONS] = "Exit to Desktop in the game's menus",
    [UI_MENU_EXIT_BUTTONS_DESC] = "Shows Exit to Desktop on the System tab of the pause menu (above To Title Screen) and at the "
        "bottom of the title menu, where a Switch 2 without the upgrade pack shows Nintendo Switch "
        "2 Edition. It asks first, then closes the game as Quit game does: progress since the last "
        "save is lost. Game version 1.4.3 only.",
    [UI_GAME_EXIT_CLOSING] = "Closing the game...",
    [UI_MENU_QUICKSAVE] = "Quick save and load",
    [UI_MENU_QUICKSAVE_DESC] = "One key saves the game at once and another loads that save (set on the Keybinds tab: F6 and F7 by default, as in Half-Life), with no menu on the screen. Keyboard and mouse keys only, game 1.4.3 only. Quick save asks the game for one of its own autosaves, so it replaces the oldest autosave (the manual save stays), keeps a copy of it as the quick save (the quicksave folder of the profile) and shows \"Game saved\" at the top of the picture. Quick load holds the picture on \"Loading the quick save\" while it goes through the game's load list out of sight, and the game loads the quick save (about 5 s). Where the game would not make an autosave itself (a cutscene, a dialogue), nothing is saved and the line says so.",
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
    [UI_MENU_QUICKSAVE_KEYS_DESC] = "The keys quick save and quick load listen to. Opens the Keybinds tab on the quick save key, where both are changed.",
    [UI_MENU_QUICKSAVE_KEY] = "Quick save key",
    [UI_MENU_QUICKLOAD_KEY] = "Quick load key",
    [UI_MENU_QUICKSAVE_KEY_DESC] = "The key that starts quick save or quick load; F6 and F7 by default, as in Half-Life. Select the cell and press any key or mouse button; Delete leaves that one without a key. While quick save is on, the two keys do nothing else (a note shows when a binding also uses the key). totk.ini takes any key name of the bindings (quicksave_key, quickload_key).",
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
    [UI_MENU_WALK_KEY_DESC] = "Hold it to tilt the keyboard's sticks part of the way, so the keyboard walks instead of "
                              "runs. The walk scale sets how far. A controller and the mouse are not affected.",
    [UI_MENU_WALK_KEY_TAKEN] = "also %s",
    [UI_MENU_WALK_SCALE] = "Walk scale",
    [UI_MENU_WALK_SCALE_DESC] = "The tilt the keyboard's sticks get while the walk key is held. Half is a walk, the "
                                "full tilt a run.",
    [UI_MENU_FREECAM] = "Free camera",
    [UI_MENU_FREECAM_DESC] = "Lets a combo or a key below detach the view from Link and fly it. Off by default: "
        "with it off the game's camera code runs as shipped. Takes effect after a restart. "
        "Game versions 1.2.1 and 1.4.3.",
    [UI_MENU_FREECAM_OFF_NOTE] = "Turn on Free camera on Camera & photo, then restart",
    [UI_MENU_FREECAM_PAD] = "Free camera combo",
    [UI_MENU_FREECAM_PAD_DESC] = "Gamepad buttons pressed together that step the view through three stages: it leaves "
        "Link and flies, it stays where it was left while Link plays on, and it comes back. While it flies the game "
        "gets no input: the left stick flies along the view and sideways, the triggers up and down, the right stick "
        "turns, and each press of L or R halves or doubles the speed. Locked, Link walks where the left stick points "
        "on screen. Game versions 1.2.1 and 1.4.3.",
    [UI_MENU_FREECAM_PAD_V143] = "Game versions 1.2.1 and 1.4.3 only",
    [UI_MENU_FREECAM_KEY] = "Free camera key",
    [UI_MENU_FREECAM_KEY_DESC] = "A key that steps the view through the same stages: it leaves Link and flies, it "
                                 "stays while Link plays on, and it comes back. While it flies: W A S D fly along the "
                                 "view and sideways, the keys bound to ZR and ZL (X and Z by default) up and down, "
                                 "the mouse and the arrow keys turn, and the keys bound to L and R (Q and R) halve or "
                                 "double the speed. Game versions 1.2.1 and 1.4.3. The keys bound to D-pad left and "
                                 "right (1 and 3) roll the view; those bound to D-pad up and down (2 and 4) and the "
                                 "mouse wheel zoom.",
    [UI_MENU_FREECAM_WARP_PAD] = "Teleport to camera combo",
    [UI_MENU_FREECAM_WARP_PAD_DESC] = "While the free camera flies, gamepad buttons pressed together that put Link where the camera "
        "is and give him back the controls. He keeps the camera's height and falls from there; a far "
        "place may still be loading when he arrives. Default: both triggers held and the bottom face "
        "button pressed.",
    [UI_MENU_FREECAM_WARP_KEY] = "Teleport to camera key",
    [UI_MENU_FREECAM_WARP_KEY_DESC] = "A key that does the same while the free camera flies: Link goes to where the camera is and "
        "the free camera switches off. T by default.",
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
    [UI_MENU_FIRST_PERSON_KEY_DESC] = "A key or mouse button that turns the first-person camera (Camera & photo) on or "
        "off, in play. None by default; while it is set it presses no other button. Game 1.2.1 and 1.4.3.",
    [UI_MENU_FIRST_PERSON_PAD] = "First-person camera button",
    [UI_MENU_FIRST_PERSON_PAD_DESC] = "Gamepad combo that turns the first-person camera on or off, as the key above "
        "does. The game does not see the combo's buttons while they are held together. Off by default.",
    [UI_MENU_GROUP_GAMEPLAY_TWEAKS] = "Gameplay tweaks",
    [UI_MENU_GAMEPLAY_TWEAKS_ENABLED] = "Gameplay tweaks",
    [UI_MENU_GAMEPLAY_TWEAKS_ENABLED_DESC] = "Mouse wheel controls for Ultrahand rotation and distance, item and weapon switching, and smooth map zoom.",
    [UI_MENU_GAMEPLAY_ULTRAHAND_ROTATE] = "Ultrahand wheel rotation",
    [UI_MENU_GAMEPLAY_ULTRAHAND_ROTATE_DESC] = "Turn objects held by Ultrahand directly with the mouse wheel.",
    [UI_MENU_GAMEPLAY_ULTRAHAND_C_AXIS] = "Ultrahand C rotation axis",
    [UI_MENU_GAMEPLAY_ULTRAHAND_C_AXIS_DESC] = "Hold C while scrolling to turn held objects around the alternate axis.",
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
    [UI_MENU_GAMEPLAY_ITEM_WHEEL_DESC] = "Scroll mouse wheel to browse items while a quick-selection menu is open.",
    [UI_MENU_GAMEPLAY_ITEM_SENSITIVITY] = "Quick menu wheel sensitivity",
    [UI_MENU_GAMEPLAY_ITEM_SENSITIVITY_DESC] = "Scroll steps needed to advance through items in quick-selection menus.",
    [UI_MENU_GAMEPLAY_ITEM_AD] = "Quick menu A / D navigation",
    [UI_MENU_GAMEPLAY_ITEM_AD_DESC] = "Press A / D to navigate left and right in quick-selection menus.",
    [UI_MENU_GAMEPLAY_MAP_ZOOM] = "Smooth map zoom",
    [UI_MENU_GAMEPLAY_MAP_ZOOM_DESC] = "Smooth inertial zoom on the Purah Pad map using the mouse wheel.",
    [UI_MENU_GAMEPLAY_MAP_ZOOM_SENSITIVITY] = "Map zoom sensitivity",
    [UI_MENU_GAMEPLAY_MAP_ZOOM_SENSITIVITY_DESC] = "How fast the mouse wheel zooms the map.",
    [UI_MENU_STICK_SENS] = "Stick camera speed",
    [UI_MENU_STICK_SENS_DESC] = "Multiplies the game's own right-stick camera speed, top speed included, at each of the "
                                "game's five camera sensitivities. The mouse keeps its own setting.",

    [UI_BINDS_HELP] = "Select a cell and press A or Enter, then the key, mouse button or controller button. Delete or "
                      "X clears a cell. A key in use moves here; a controller button swaps with the one it replaces.",
    [UI_BINDS_COL_KEY1] = "Key 1", [UI_BINDS_COL_KEY2] = "Key 2", [UI_BINDS_COL_PAD] = "Controller",
    [UI_BINDS_GROUP_BUTTONS] = "Buttons", [UI_BINDS_GROUP_MOVE] = "Movement", [UI_BINDS_GROUP_CAMERA] = "Camera",
    [UI_BINDS_PRESS_KEY] = "Press a key or mouse button for %s",
    [UI_BINDS_PRESS_PAD] = "Press a controller button for %s",
    [UI_BINDS_CANCEL_HINT] = "Esc cancels, or wait %d s",
    [UI_BINDS_TAKEN] = "%s was taken from %s", [UI_BINDS_SWAPPED] = "%s swapped with %s",
    [UI_BINDS_RESET] = "Reset all buttons",
    [UI_BINDS_RESET_DESC] = "Back to the default keys and controller buttons. The button layout above applies again: remapped controller buttons stay where you put them until this reset.",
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
    [UI_BIND_DESC_MOVE] = "Moves Link like the left stick. The controller's left stick always works too.",
    [UI_BIND_DESC_CAMERA] = "Turns the camera like the right stick. The mouse and the controller's right stick always "
                            "work too.",
    [UI_BIND_SHAKE] = "Shake the camera stick",
    [UI_BIND_DESC_SHAKE] = "Swings the right stick left and right for the game: detaches a fused part from what "
                           "Ultrahand holds. Holding the key keeps shaking.",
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
    [UI_MENU_MENU_LANG] = "Menu language", [UI_MENU_MENU_LANG_DESC] = "Language of this menu and the overlay.",
    [UI_MENU_MENU_LANG_AUTO] = "Automatic (from Windows)",
    [UI_MENU_DISCORD_RPC] = "Discord Rich Presence",
    [UI_MENU_DISCORD_RPC_DESC] = "Shows \"Playing TotK Recomp\" with the play time in your Discord status while the "
                                 "game runs. discord_app_id and discord_image in totk.ini choose the application.",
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
    [UI_MENU_GROUP_UPDATES] = "Updates",
    [UI_MENU_AUTO_UPDATE] = "Automatic updates",
    [UI_MENU_AUTO_UPDATE_DESC] = "Each start asks GitHub for a newer release of this port and downloads its small update "
                                 "in the background; a toast says when it is ready. The start after that installs it: "
                                 "the setup window rebuilds the game (seconds when only the port's code changed, a few "
                                 "minutes otherwise) and starts it again. Saves, settings and mods are kept. Off: "
                                 "nothing is checked unless you press Check for updates.",
    [UI_MENU_UPDATE_STATUS] = "Status",
    [UI_MENU_UPDATE_STATUS_DESC] = "What the last check or download found. The check asks GitHub for this fork's latest "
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

    [UI_MENU_ADV_WARNING] = "These settings are for testing and troubleshooting. Change them only when you know why.",
    [UI_MENU_GROUP_SCHED] = "Scheduling", [UI_MENU_GROUP_SHADERS] = "Shaders and pipelines",
    [UI_MENU_GROUP_TEXMEM] = "Textures and memory", [UI_MENU_GROUP_FIXES] = "Render fixes",
    [UI_MENU_GROUP_VULKAN] = "Vulkan", [UI_MENU_GROUP_DIAG] = "Diagnostics",
    [UI_MENU_ASYNC_PREEMPT] = "Virtual core preemption",
    [UI_MENU_ASYNC_PREEMPT_DESC] = "Lets a game thread interrupt another one on the same virtual core.",
    [UI_MENU_PREEMPT_OFF] = "Off", [UI_MENU_PREEMPT_ON] = "On", [UI_MENU_PREEMPT_INHERIT] = "Inheritance only",
    [UI_MENU_REPLAY_ASYNC] = "GPU frame prep on its own thread",
    [UI_MENU_REPLAY_ASYNC_DESC] = "Prepares frames for the GPU on a separate thread instead of the game thread. Adds up to one frame of latency.",
    [UI_MENU_REPLAY_WORKERS] = "GPU frame prep threads",
    [UI_MENU_REPLAY_WORKERS_DESC] = "Records large frames for the GPU on several threads at once. Helps when the CPU limits the frame rate; needs 8 or more logical processors. Off records on one thread.",
    [UI_MENU_REPLAY_WORKERS_NOW] = "now: %s",
    [UI_MENU_TIMER_1MS] = "1 ms Windows timer",
    [UI_MENU_TIMER_1MS_DESC] = "Raises the system timer resolution to 1 ms for steadier frame pacing.",
    [UI_MENU_SYNC_AHEAD] = "One frame ahead of the GPU",
    [UI_MENU_SYNC_AHEAD_DESC] = "The game builds the next frame while the graphics card still draws the previous one. More frames per second, one frame more input delay.",
    [UI_MENU_HOST_CHECKPOINT] = "Quick core hand-over",
    [UI_MENU_HOST_CHECKPOINT_DESC] = "A game thread gives its virtual core to a more important one as soon as it leaves the port's own code, not at its next system call.",
    [UI_MENU_PIPE_WAIT] = "Waiting draw handling",
    [UI_MENU_PIPE_WAIT_DESC] = "Default keeps the current scheduling with a reserved worker for waiting draws; Old (draw) uses the previous scheduling.",
    [UI_MENU_PIPE_WAIT_DEFAULT] = "Default", [UI_MENU_PIPE_WAIT_DRAW] = "Old (draw)",
    [UI_MENU_PIPE_SKIP] = "Draws skipped while a pipeline builds",
    [UI_MENU_PIPE_SKIP_DESC] = "Which draws are dropped instead of waiting for their pipeline.",
    [UI_MENU_PIPE_SKIP_STRICT] = "Strict", [UI_MENU_PIPE_SKIP_ANY] = "Any",
    [UI_MENU_PIPE_SKIP_FULLSCREEN] = "Fullscreen passes",
    [UI_MENU_LIB_PREBUILD] = "Stage library prebuild",
    [UI_MENU_LIB_PREBUILD_DESC] = "Builds shader stage libraries ahead of time in the background.",
    [UI_MENU_LIB_PREBUILD_THREADS] = "Stage library prebuild threads",
    [UI_MENU_LIB_PREBUILD_THREADS_DESC] = "Threads used for the prebuild; Automatic picks a number from your CPU.",
    [UI_MENU_PIPE_PREBUILD] = "Pipeline prebuild",
    [UI_MENU_PIPE_PREBUILD_DESC] = "Builds known pipelines ahead of time.",
    [UI_MENU_PREWARM_XLATE] = "Translator prewarm",
    [UI_MENU_PREWARM_XLATE_DESC] = "Threads that translate known shaders at start; Automatic takes half the CPU threads, at most 16.",
    [UI_MENU_GPL] = "Graphics pipeline library",
    [UI_MENU_GPL_DESC] = "Uses the Vulkan pipeline library extension; turn off if your driver misbehaves with it.",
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
    [UI_MENU_TEX_ALIAS] = "Texture aliasing", [UI_MENU_TEX_ALIAS_DESC] = "A new texture created over a live texture's memory starts with that content instead of empty.",
    [UI_MENU_TEX_VRAM_PRESSURE] = "Texture memory limit", [UI_MENU_TEX_VRAM_PRESSURE_DESC] = "Percent of video memory above which textures the game released are dropped (they come back from storage when used again). 0 keeps them.",
    [UI_MENU_ASTC_BC] = "Compress ASTC to BC3", [UI_MENU_ASTC_BC_DESC] = "With the GPU decoder: re-encodes decoded ASTC textures to BC3, a quarter of the video memory. Textures look slightly blockier. Auto: on for GPUs with 4 GB of video memory or less.",
    [UI_MENU_LOD_GUARD] = "LOD guard", [UI_MENU_LOD_GUARD_DESC] = "Prevents objects flashing in the wrong place or a flat far field for a frame, by waiting for the game to finish rewriting level-of-detail data before the GPU reads it.",
    [UI_MENU_FIX_C0] = "Constant buffer fix",
    [UI_MENU_FIX_C0_DESC] = "Fills the driver-reserved constant bank c0 (storage sizes, dispatch size, point size, base instance) instead of reading zeros.",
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
    [UI_MENU_DLSS_FIXED_EXPOSURE_DESC] = "DLSS takes the brightness of the game's picture as it is instead of "
                                         "estimating the exposure from each frame: in dark scenes (the Depths) large "
                                         "fogged areas no longer turn darker or lighter for a frame while the camera "
                                         "moves. Off: DLSS estimates the exposure itself, as before. Applies at once.",
    [UI_MENU_BIND_SKIP] = "Skip repeated binds",
    [UI_MENU_BIND_SKIP_DESC] = "Saves CPU time per draw: resource bindings that did not change are not built again. "
                               "Turn it off only to test whether it causes a graphics problem.",
    [UI_MENU_SHADER_MEMO] = "Shader memo",
    [UI_MENU_SHADER_MEMO_DESC] = "Saves CPU time per draw: the shaders a draw uses are remembered until the game "
                                 "changes them. Turn it off only to test whether it causes a graphics problem.",
    [UI_MENU_PIPE_MEMO] = "Pipeline memo",
    [UI_MENU_PIPE_MEMO_DESC] = "Saves CPU time per draw: the previous draw's pipeline is reused while its state "
                               "repeats. Turn it off only to test whether it causes a graphics problem.",
    [UI_MENU_TEX_MEMO] = "Texture binding memo",
    [UI_MENU_TEX_MEMO_DESC] = "Saves CPU time per draw: texture bindings are remembered between draws. Turn it off "
                              "only to test whether it causes a graphics problem.",
    [UI_MENU_DESC_TEMPLATE] = "Descriptor templates",
    [UI_MENU_DESC_TEMPLATE_DESC] = "Saves CPU time per draw: resource bindings reach the driver in a layout prepared "
                                   "ahead (Vulkan descriptor templates). Turn it off only to test whether it causes a "
                                   "graphics problem.",
    [UI_MENU_PUSH_SKIP] = "Skip repeated push descriptors",
    [UI_MENU_PUSH_SKIP_DESC] = "Saves CPU time per draw: a draw does not push its resource bindings (push "
                               "descriptors) again when they did not change. Turn it off only to test whether it "
                               "causes a graphics problem.",
    [UI_MENU_SPLIT_DRAWS] = "Early GPU submission",
    [UI_MENU_SPLIT_DRAWS_DESC] = "Submits GPU work in parts every N draws between passes so the GPU starts earlier; 0 turns it off.",
    [UI_MENU_VK_VALIDATION] = "Validation layer",
    [UI_MENU_VK_VALIDATION_DESC] = "Checks every Vulkan call and slows the game down a lot.",
    [UI_MENU_VK_VALIDATION_MISSING] = "The validation layer is not installed.",
    [UI_MENU_VK_DYN_VERTEX] = "Dynamic vertex state",
    [UI_MENU_VK_DYN_VERTEX_DESC] = "Forces dynamic vertex input on or off; the default depends on the GPU.",
    [UI_MENU_VK_DYN_A2C] = "Dynamic alpha to coverage",
    [UI_MENU_VK_DYN_A2C_DESC] = "Forces dynamic alpha to coverage on or off. Default: off on AMD's driver for RDNA 2 and "
                                "older, which draws characters black with it, and on Intel's Windows driver for "
                                "integrated GPUs, which draws colored noise on foliage; on elsewhere.",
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
    [UI_MENU_PASS_CRUMBS_DESC] = "After a GPU crash, the log names the render pass that was running. Automatic: AMD only. On: also NVIDIA, at a small cost.",
    [UI_MENU_INPUT_RECORD] = "Input recording",
    [UI_MENU_INPUT_RECORD_DESC] = "Writes your inputs to a file for bug reports.",
    [UI_MENU_OPEN_LOG] = "Open log folder", [UI_MENU_OPEN_LOG_DESC] = "Shows the folder with the log files.",
    [UI_MENU_COPY_INFO] = "Copy system info",
    [UI_MENU_COPY_INFO_DESC] = "Copies GPU, driver, CPU, RAM and changed settings to the clipboard.",
    [UI_MENU_COPY_INFO_DONE] = "Copied", [UI_MENU_ACTION_FAILED] = "did not work",
    [UI_MENU_RESET] = "Reset all settings to defaults", [UI_MENU_RESET_DESC] = "Applies to every tab, the key and button bindings included. Dream Home Limit++ stays as it is: turning it off with more rooms than the game allows can damage the save, so only its own row changes it.",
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
    [UI_MENU_DREAM_HOME] = "Dream Home Limit++",
    [UI_MENU_DREAM_HOME_DESC] = "Allows 128 rooms and stocks 99 of most room types. Restart required. Back up your save first. "
                                "Keep this on for expanded homes. Leave Ultrahand part unlimited on for large builds.",
    [UI_MENU_QOL_ULTRAHAND] = "Ultrahand part unlimited",
    [UI_MENU_QOL_ULTRAHAND_DESC] = "Ultrahand keeps taking parts past 21; the cap is gone (128 parts). Off is vanilla, where a 22nd part is refused. Builds past ~40 are untested.",
    [UI_MENU_CHEATS_NONE] = "No cheats for this game version. A mod's cheats are an Atmosphere cheat file in its "
                            "cheats folder, named after the game's build: mods\\<mod>\\cheats\\%s. Restart the game to "
                            "read them. For cheats that change the game's code, the game rebuilds itself at start (a "
                            "few minutes).",
    [UI_MENU_CHEATS_MOD] = "%s: %d cheats",
    [UI_MENU_CHEAT_CODE_DESC] = "Changes the game's code. Switches at once.",
    [UI_MENU_CHEAT_KEY_DESC] = "Changes the game's code while you hold %s. Switches at once.",
    [UI_MENU_CHEAT_DATA_DESC] = "Writes the game's memory every frame while it is on.",
    [UI_MENU_CHEAT_MASTER] = "always on",
    [UI_MENU_CHEAT_MASTER_DESC] = "The file's master code: it is always on.",
    [UI_MENU_CHEAT_RESTORE] = "not needed",
    [UI_MENU_CHEAT_RESTORE_DESC] = "It only writes the game's own code back. Switching a cheat off already does that.",
    [UI_MENU_CHEAT_REBUILD] = "after the rebuild",
    [UI_MENU_CHEAT_REBUILD_DESC] = "This cheat changes the game's code and is new or edited since the game was built. "
                                   "The game builds it in when it starts next (a few minutes), or use Rebuild the game "
                                   "now.",
    [UI_MENU_CHEAT_UNSUPPORTED] = "not supported",
    [UI_MENU_CHEAT_UNSUPPORTED_DESC] = "This cheat cannot be used with this version of the game:",
    [UI_LW_STAGE_START] = "Getting ready",
    [UI_LW_STAGE_GPU] = "Starting the graphics",
    [UI_LW_STAGE_FILES] = "Preparing the game files",
    [UI_LW_STAGE_SHADERS] = "Loading shaders",
    [UI_LW_STAGE_PIPELINES] = "Building pipelines",
    [UI_LW_STAGE_GAME] = "Starting the game",
    [UI_LW_FAILED] = "The game stopped",
    [UI_LW_FAILED_HINT] = "The log below says why. Copy it for a bug report, then close this window.",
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
    [UI_MENU_CHEATS_REBUILD_DESC] = "Some cheats change the game's code and are not built into it: they are new or "
                                    "edited, or their last rebuild failed or was canceled. Closes the game; the setup "
                                    "builds them in (a few minutes) and starts the game again. Progress since your "
                                    "last save is lost.",
    [UI_MENU_MODS_EXEFS_UNSUPPORTED] = "This mod patches the game code (exefs) in a way the port cannot apply, so the "
                                       "whole mod stays off. Its switch \"Use ... without its code\" below uses the "
                                       "rest of it. %s",
    [UI_MENU_MODS_EXEFS_OTHER] = "Its code patches (exefs) are made for another game version.",
    [UI_MENU_MODS_EXEFS_ON] = "Code patches in use: %d files.",
    [UI_MENU_MODS_REPLACES_BUILTIN] = "Code patches in use: %d files. They replace the port's own patch %s, which "
                                      "stays off while this mod is on.",
    [UI_MENU_MODS_CODE_SKIPPED] = "Its own game code (%s) does not load: the rest of the mod is used. Switch the mod "
                                  "off if the game misbehaves with it.",
    [UI_MENU_MODS_PLUGIN_ON] = "Its plugin runs: %d hooks into the game code.",
    [UI_MENU_MODS_PLUGIN_REFUSED] = "Its plugin %s cannot run in the port: %s.",
    [UI_MENU_MODS_PLUGIN_STAYS_OFF] = "The whole mod stays off. Its switch \"Use ... without its code\" below uses the "
                                      "rest of it.",
    [UI_MENU_MODS_PLUGIN_OFF] = "Its plugin stays off this time: it started differently from the build (%s). The game "
                                "rebuilds it at the next start.",
    [UI_MENU_MODS_WITHOUT_CODE] = "Use %s without its code",
    [UI_MENU_MODS_WITHOUT_CODE_DESC] = "The mod above brings code the port cannot run: its own game code (a subsdk "
                                       "plugin or a replaced main) or code patches (exefs) the port cannot apply. Off: "
                                       "the whole mod stays off. On: that code is left out and the rest of the mod is "
                                       "used: its RomFS files, cheats and the code patches that work. Its files may "
                                       "expect the missing code; switch it off again if the game misbehaves. Applies "
                                       "at the next start.",
    [UI_MENU_MODS_WITHOUT_CODE_ALL] = "On for every mod: mods_without_code = 1 in totk.ini.",
    [UI_MENU_MODS_PATCH] = "Patch: %s",
    [UI_MENU_MODS_PATCH_DESC] = "A fix the setup made from your own copy of the mod above. It loads directly above that "
                                "mod, whatever the order. Applies at the next start.",
    [UI_MENU_MODS_PATCH_STALE] = "The mod's files changed since the setup made this patch. Run the setup again to "
                                 "make it for the new files.",
    [UI_MENU_MODS_PATCH_CEL_OFF] = "Made by the setup from your own copy of the mod above, for Cel shading off "
                                   "(Screen tab). It is used only when the game starts with Cel shading off, so "
                                   "switching Cel shading takes it in or out at the next start.",
    [UI_MENU_MODS_EXEFS_SKIPPED] = "%u of its code patch files (exefs) cannot be applied and are left out: the rest of "
                                   "the mod is used. %s",
    [UI_MENU_MODS_OVERRIDES_FILES] = "%u of its files replace those of %s, which is lower in the list.",
    [UI_MENU_MODS_DATA_OVERRIDDEN] = "%u bytes of its game data changes come from %s, which is higher in the list.",
    [UI_MENU_MODS_OVERRIDES_DATA] = "%u bytes of its game data changes replace those of %s, which is lower in the "
                                    "list.",
    [UI_MENU_MODS_CODE_OVERRIDDEN] = "%u of its code patch sites are overridden by %s, which is higher in the list.",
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
    [UI_MENU_NATIVE_DAMAGE] = "Damage multiplier", [UI_MENU_NATIVE_DAMAGE_DESC] = "Multiplies the damage your weapons deal: 2x, 4x, 10x or 30x. Only one multiplier is active at a time.",
    [UI_MENU_NATIVE_GLIDER] = "Glider speed", [UI_MENU_NATIVE_GLIDER_DESC] = "Multiplies the paraglider's forward speed: 1.5x, 2x or 3x.",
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
    [UI_MENU_NATIVE_CLIMB_SPEED] = "Climbing speed 2x", [UI_MENU_NATIVE_CLIMB_SPEED_DESC] = "Increases Link's wall and ladder climbing speed.",
    [UI_MENU_NATIVE_SWIM_SPEED] = "Swimming speed 3x", [UI_MENU_NATIVE_SWIM_SPEED_DESC] = "Increases Link's swimming and swim-dash speed.",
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
    [UI_MENU_NATIVE_ATTACK_SPEED] = "Attack speed", [UI_MENU_NATIVE_ATTACK_SPEED_DESC] = "Multiplies melee attack animation speed (1.5x or 2x).",
    [UI_MENU_NATIVE_DAY_LENGTH] = "Day length", [UI_MENU_NATIVE_DAY_LENGTH_DESC] = "Slows the world clock so days last 2x, 3x or 4x longer (ignored while Time stop is on).",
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
    [UI_MENU_GRP_SHADOWS] = "Shadows",
    [UI_MENU_GRP_AO] = "Ambient occlusion",
    [UI_MENU_GRP_SSR] = "Screen-space reflections",
    [UI_MENU_GRP_SSGI] = "Screen-space global illumination",
    [UI_MENU_GRP_ATMOS] = "Atmosphere",
    [UI_MENU_SUN_SHAFTS] = "Sun rays",
    [UI_MENU_SUN_SHAFTS_DESC] = "Rays of sunlight in the air around the sun, with darker streaks behind trees, cliffs "
                                "and clouds. They take their color from the sky. 0 turns them off.",
    [UI_MENU_LIGHT_BEAMS] = "Light beams",
    [UI_MENU_LIGHT_BEAMS_DESC] = "Beams of sunlight in the air under trees, past cliffs and through openings, made "
                                 "from the game's own shadows. They show whichever way you look, unlike Sun rays, "
                                 "which need the sun in view. 0 turns them off.",
    [UI_MENU_GRP_WLIGHT] = "Placed lights",
    [UI_MENU_WLIGHT] = "Placed lights",
    [UI_MENU_WLIGHT_DESC] = "Lets you set down up to four lights in the world. They stay where you put them, also "
                            "after a restart. Press the Place light key (F3 by default, Keybinds tab) to set one "
                            "above the character; press it again while standing at a light to take that one away. "
                            "With the free camera on, the light goes where the camera is. A fifth light replaces "
                            "the oldest.",
    [UI_MENU_WLIGHT_COLOR] = "New light: color",
    [UI_MENU_WLIGHT_COLOR_DESC] = "Color of the next light you place. Lights already placed keep theirs.",
    [UI_MENU_WLIGHT_WARM] = "Warm", [UI_MENU_WLIGHT_WHITE] = "White", [UI_MENU_WLIGHT_COOL] = "Cool",
    [UI_MENU_WLIGHT_RED] = "Red", [UI_MENU_WLIGHT_GREEN] = "Green", [UI_MENU_WLIGHT_BLUE] = "Blue",
    [UI_MENU_WLIGHT_PURPLE] = "Purple",
    [UI_MENU_WLIGHT_BRIGHT] = "New light: brightness",
    [UI_MENU_WLIGHT_BRIGHT_DESC] = "Brightness of the next light you place. At 100 the ground under it is about as "
                                   "bright as in sunlight. Lights already placed keep theirs.",
    [UI_MENU_WLIGHT_RADIUS] = "New light: reach",
    [UI_MENU_WLIGHT_RADIUS_DESC] = "How far the next light you place shines, in meters. Lights already placed keep "
                                   "theirs.",
    [UI_MENU_WLIGHT_SHADOWS] = "New light: shadows",
    [UI_MENU_WLIGHT_SHADOWS_DESC] = "The next light you place casts short shadows behind what is on screen, such as "
                                    "the character, grass and rocks. Things outside the picture cast none.",
    [UI_MENU_WLIGHT_PLACE] = "Place or remove a light here",
    [UI_MENU_WLIGHT_PLACE_DESC] = "Does what the Place light key does: sets a light above the character (at the "
                                  "free camera while that is on), or takes away the light standing there.",
    [UI_MENU_WLIGHT_CLEAR] = "Remove all placed lights",
    [UI_MENU_WLIGHT_CLEAR_DESC] = "Takes away every light you placed.",
    [UI_MENU_WLIGHT_COUNT] = "%d of 4 placed",
    [UI_MENU_WLIGHT_KEY] = "Place light key",
    [UI_MENU_WLIGHT_KEY_DESC] = "A key or mouse button that sets a light down above the character (at the free "
        "camera while that is on), or takes away the light standing there (Lighting tab, Placed lights). F3 by "
        "default; while it is set it presses no other button.",
    [UI_MENU_WLIGHT_PAD] = "Place light button",
    [UI_MENU_WLIGHT_PAD_DESC] = "Gamepad button or combo that sets down or takes away a placed light, as the key "
        "above does; buttons by position joined with +. none by default. Changes while the game runs.",
    [UI_MENU_WLIGHT_PLACED] = "Light placed (%.0f of 4)", [UI_MENU_WLIGHT_REMOVED] = "Light removed (%.0f left)",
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
    [UI_MENU_SCENERY_CLOUD_HIGH] = "Clouds among the sky islands",
    [UI_MENU_SCENERY_CLOUD_HIGH_DESC] = "Raises the cloud layer so clouds also drift past the sky islands, not only "
                                        "over the surface. Restart required.",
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
    [UI_MENU_KEYBINDS_NOTE] = "Set on the Keybinds tab",
    [UI_MENU_WINDOW_SIZE_FULLSCREEN] = "Fullscreen is on, so the window size is not used; turn Fullscreen off to pick "
                                       "one.",
    [UI_MENU_WINDOW_SIZE_TYPED] = "Custom window size",
    [UI_MENU_WINDOW_SIZE_TYPED_DESC] = "Type any window size as width x height, such as 2560x1080, and press Enter: "
                                       "from 640x360 to 7680x4320.",
    [UI_MENU_OUTPUT_RES_TYPED] = "Custom game resolution",
    [UI_MENU_OUTPUT_RES_TYPED_DESC] = "Type any game resolution as width x height, such as 3440x1440, and press "
                                      "Enter: from 1280x720 to 7680x4320 (odd numbers are rounded down to even ones). "
                                      "Any shape from 4:3 to 32:9 gets a HUD layout of its own. Applies after a "
                                      "restart.",
    [UI_MENU_RENDER_SCALE_EXACT] = "Exact 3D render scale",
    [UI_MENU_RENDER_SCALE_EXACT_DESC] = "Any 3D render scale from 25 to 400 %: type it with the keyboard, or step it "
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
    [UI_MENU_CG_USER_PRESET] = "Saved preset",
    [UI_MENU_CG_USER_PRESET_DESC] = "Loads a preset saved with Save user preset, or put in the color-presets folder "
                                    "next to totk.ini. A opens the list; pick one to load it.",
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
    [UI_MENU_FC_HOTKEY_DESC] = "Opens the Keybinds tab, where a gamepad combo or a key steps the free camera through "
                               "Off, Free fly and Lock view.",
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
    [UI_MENU_VERSION_DESC] = "The port build and the game update in use. Copy system info (Advanced tab, Diagnostics) "
                             "puts them with the GPU, driver and Vulkan details for a bug report.",
    [UI_MENU_FIXED_MENU] = "Settings menu",
    [UI_MENU_FIXED_MENU_DESC] = "Opens and closes this menu. The keys are fixed; the gamepad combo follows the "
                                "buttons bound to Minus and Plus.",
    [UI_MENU_FIXED_OVERLAY_DESC] = "Steps the performance overlay through Off, FPS, Full and Pipeline. F10 is fixed; "
                                   "the gamepad combo follows the buttons bound to L3 and R3.",
    [UI_MENU_FIXED_FULLSCREEN_DESC] = "Switches borderless fullscreen on and off and saves it in totk.ini. A fixed "
                                      "key.",
    [UI_MENU_FIXED_FLIGHT_DESC] = "Writes the flight recorder's last frames to the log folder, while the flight "
                                  "recorder is on (Advanced tab). A fixed key.",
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
    [UI_MENU_THEME_DESC] = "Colour palette for the F1 settings menu: Default (black pyramid: charcoal stone on royal blue with gold accents), Zonai (deep slate with emerald and gold), Sheikah (midnight navy with cyan and amber), Blood Moon (obsidian with crimson and warm ivory), Light (warm parchment with dark ink), Ryan Keijzer (the channel logo: outline black and hair brown with the logo's teal), or Custom (your own colours from the rows below). Applies at once.",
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
                             "bow or shield in his left, armour on his body. Press L3 (Left Ctrl) to show the item's shot or "
                             "go back to the whole of Link. Off: the game's own camera.",
    [UI_MENU_INV_CAM_TRANSITION] = "Camera glide time",
    [UI_MENU_INV_CAM_TRANSITION_DESC] = "How long the camera takes to glide from one shot to the next, in milliseconds "
                                        "(0 cuts at once; default 350).",
    [UI_MENU_INV_CAM_HOVER_DELAY] = "Show item after",
    [UI_MENU_INV_CAM_HOVER_DELAY_DESC] = "Seconds an item stays under the cursor before the camera shows it by itself "
                                         "(default 10; 0 shows it only when you press L3 or Left Ctrl).",
    [UI_MENU_INV_CAM_AUTO] = "Show items at once",
    [UI_MENU_INV_CAM_AUTO_DESC] = "The camera moves to each item as soon as the cursor reaches it, without waiting or L3.",
    [UI_MENU_MOUSE_CAMERA] = "Mouse capture",
    [UI_MENU_MOUSE_CAMERA_DESC] = "On (the default): the mouse turns the camera and the game keeps the cursor inside its "
        "window. Off: no mouse camera, and the cursor always stays free for other programs, such as a companion app "
        "beside the game. Automatic: the cursor is free while you play with a gamepad; a key press or a click in the "
        "window brings the mouse camera back (the click does not reach the game).",
};

// The rows with the software keyboard's texts and the game's own menus' (exit_buttons.c) only
#define SWKBD_ONLY(name, exit, confirm, confirm_title, yes, closing, ...) \
    static const char *const name[UI_TEXT_COUNT] = {SWKBD(__VA_ARGS__), [UI_GAME_EXIT] = exit, \
                                                    [UI_GAME_EXIT_CONFIRM] = confirm, \
                                                    [UI_GAME_EXIT_CONFIRM_TITLE] = confirm_title, \
                                                    [UI_GAME_EXIT_YES] = yes, [UI_GAME_EXIT_CLOSING] = closing}
SWKBD_ONLY(text_pt, "Sair para o ambiente de trabalho",
           "Sair para o ambiente de trabalho?\nO progresso desde a última gravação será perdido.",
           "Sair para o ambiente de trabalho?", "Sair", "A fechar o jogo...",
           "Inserir texto", "Introduz um nome", "Cavalo", "OK", "Cancelar", "Comando: A = OK, B = Cancelar");

static const Row rows[] = {
    {"en", text_en}, {"ja", text_ja}, {"fr", text_fr}, {"de", text_de}, {"it", text_it}, {"es", text_es},
    {"nl", text_nl}, {"pt", text_pt}, {"ru", text_ru}, {"zh-Hans", text_zh_hans}, {"zh-Hant", text_zh_hant},
    {"ko", text_ko}, {"pt-BR", text_pt_br}, {"vi", text_vi},
};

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
    static const struct { const char *code, *lang; } map[] = {
        {"en-US", "en"}, {"en-GB", "en"}, {"fr-CA", "fr"}, {"es-419", "es"},
        {"zh-CN", "zh-Hans"}, {"zh-TW", "zh-Hant"},
    };
    for (size_t i = 0; i < sizeof map / sizeof *map; i++)
        if (!strcmp(code, map[i].code)) return map[i].lang;
    char region[4];
    if (locale_region(code, "pt", region)) return !strcmp(region, "br") ? "pt-BR" : "pt";
    return code;
}

// Every game language: the Mals files EUen/USen, USfr/EUfr, USes/EUes ship in both builds; USpt only from 1.4.3.
int ui_text_game_langs(int game_version, UiGameLang *out, int max) {
    static const struct { const char *code; UiTextId name; int since; } all[] = {
        {"en-US", UI_MENU_LANGNAME_EN, 0}, {"en-GB", UI_MENU_LANGNAME_EN_GB, 0}, {"ja", UI_MENU_LANGNAME_JA, 0},
        {"fr", UI_MENU_LANGNAME_FR, 0}, {"fr-CA", UI_MENU_LANGNAME_FR_CA, 0}, {"de", UI_MENU_LANGNAME_DE, 0},
        {"it", UI_MENU_LANGNAME_IT, 0}, {"es", UI_MENU_LANGNAME_ES, 0}, {"es-419", UI_MENU_LANGNAME_ES_419, 0},
        {"pt-BR", UI_MENU_LANGNAME_PT_BR, 143}, {"nl", UI_MENU_LANGNAME_NL, 0}, {"ru", UI_MENU_LANGNAME_RU, 0},
        {"zh-Hans", UI_MENU_LANGNAME_ZH_HANS, 0}, {"zh-Hant", UI_MENU_LANGNAME_ZH_HANT, 0},
        {"ko", UI_MENU_LANGNAME_KO, 0},
    };
    int n = 0;
    for (size_t i = 0; i < sizeof all / sizeof *all && n < max; i++)
        if (game_version >= all[i].since) out[n++] = (UiGameLang){all[i].code, all[i].name};
    return n;
}

static const Row *find_row(const char *lang) {
    for (size_t i = 0; i < sizeof rows / sizeof *rows; i++)
        if (!strcmp(rows[i].lang, lang)) return &rows[i];
    return NULL;
}

int ui_text_defined(const char *lang, UiTextId id) {
    const Row *r = find_row(lang);
    return (unsigned)id < UI_TEXT_COUNT && r && r->text[id] && *r->text[id];
}

const char *ui_text_in(const char *lang, UiTextId id) {
    if ((unsigned)id >= UI_TEXT_COUNT) return "";
    return ui_text_defined(lang, id) ? find_row(lang)->text[id] : rows[0].text[id];
}

const char *ui_text(UiTextId id) { return ui_text_in(ui_text_lang(ov_language()), id); }

// A language's own strings, for the font that draws them: the merged system font must cover the whole menu of the
// language, not only its name (ui/menu.cpp fonts_up).
void ui_text_visit(const char *lang, void (*visit)(void *ctx, const char *text), void *ctx) {
    const Row *r = find_row(lang);
    if (!r) return;
    for (int id = 0; id < (int)UI_TEXT_COUNT; id++)
        if (r->text[id] && *r->text[id]) visit(ctx, r->text[id]);
}

// The menu language, re-read when cfg_version changes. TOTK_MENU_LANG names a catalog language ("en", "ru", "pt-BR",
// "zh-Hans"); unset, it follows the system UI language, through the same code map the game language uses ("zh-CN" ->
// "zh-Hans"). Windows names a region with it ("ru-RU"), so a tag without menu text tries its language alone ("ru"). A
// language whose row has no menu text (only the software keyboard does) shows English, so other Windows locales keep the
// English menu.
static const char *resolve_menu_lang(void) {
    const char *v = cfg_value("TOTK_MENU_LANG");
    const char *sys = plat_ui_language();
    const char *lang = v && *v ? ui_text_lang(v) : sys && *sys ? ui_text_lang(sys) : "en";
    if (ui_text_defined(lang, UI_MENU_TITLE)) return lang;
    static char base[16];   // menu_text calls this on one thread at a time, on a cfg_version change
    size_t n = strcspn(lang, "-");
    if (n < sizeof base && lang[n]) {
        memcpy(base, lang, n), base[n] = 0;
        if (ui_text_defined(base, UI_MENU_TITLE)) return find_row(base)->lang;
    }
    // Any other unrecognized Chinese tag falls back to Simplified Chinese rather than English.
    if (!strncmp(lang, "zh", 2)) return "zh-Hans";
    return "en";
}

const char *menu_text(UiTextId id) {
    static _Atomic(const char *) lang = "en";
    static _Atomic unsigned seen = ~0u;
    unsigned v = cfg_version();
    if (v != atomic_load_explicit(&seen, memory_order_relaxed)) {
        atomic_store_explicit(&lang, resolve_menu_lang(), memory_order_relaxed);
        atomic_store_explicit(&seen, v, memory_order_relaxed);
    }
    return ui_text_in(atomic_load_explicit(&lang, memory_order_relaxed), id);
}

// From upstream 0.5.2: the language file the menu reads.

const char *menu_text_lang(void) {
    static _Atomic(const char *) lang = "en";
    static _Atomic unsigned seen = ~0u;
    unsigned v = cfg_version();
    if (v != atomic_load_explicit(&seen, memory_order_relaxed)) {
        atomic_store_explicit(&lang, resolve_menu_lang(), memory_order_relaxed);
        atomic_store_explicit(&seen, v, memory_order_relaxed);
    }
    return atomic_load_explicit(&lang, memory_order_relaxed);
}
