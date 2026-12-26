// totk.ini: file-backed defaults for the TOTK_* environment variables (docs/controls.md, totk.ini.example).
// Format: "key = value" lines, '#' or ';' at the start of a line begins a comment, [sections] only group. A key is a
// variable name without "TOTK_" (an optional TOTK_ prefix is accepted), case-insensitive. A value is the rest of the
// line, trimmed, optionally in double quotes; an empty value counts as unset. The environment wins over the file.
//
// Live settings: cfg_set changes a value in memory (readers see the new pointer; the old string is kept, so a pointer
// cfg_get handed out stays valid) and cfg_save writes only the changed keys back, keeping the rest of the file.
// Readers take no lock: an entry is complete before n_entries counts it, and value pointers are swapped atomically.
#include <ctype.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#include "cfg.h"
#include "host.h"
#include "input_map.h"
#include "platform/platform.h"

#define PREFIX "TOTK_"
#define PREFIX_LEN 5
#define CFG_MAX_KEYS 512

typedef struct { char *key, *value; int dirty, removed; } CfgEntry;   // key upper-case, without the prefix; value NULL after cfg_reset

static CfgEntry entries[CFG_MAX_KEYS];
static int n_entries;
static unsigned version;       // bumped by every change a reader can see, the overlay's included
static unsigned set_version;   // bumped by cfg_set and cfg_reset alone
static PlatMutex set_lock = PLAT_MUTEX_INIT;   // cfg_set, cfg_reset, cfg_save
static int save_ok = 1;                         // the last cfg_save_to wrote (or had nothing to write)

// Every name the runtime reads (and the patch sets in generated/), without the prefix. A file key outside this list is
// logged as unknown. A new variable goes here too, or its ini key logs a harmless "unknown key" line, and gets a
// description in totk.ini.example or docs/settings.md (tests/settings_doc_check.py checks both). One key per line, in
// strcmp order ('_' sorts after letters and digits), so changes that add different keys do not touch the same line;
// tests/settings_doc_check.py checks the order too.
static const char *const known[] = {
    "AB",
    "ABILITY_GUARD",
    "AB_ORDER",
    "ACTOR_WATCHER",
    "ADDR_REPORT",
    "AI_TURN_FIX",
    "AMIIBO_DIR",
    "ANIM_FAVORITE",
    "ANIM_KEY",
    "ANIM_LOOP",
    "ANIM_NO_IDLE",
    "ANIM_PAD",
    "ANIM_SITES",
    "ANIM_SPEED",
    "ANISO",
    "ANV_VS_BARRIER",
    "APP_POOL",
    "AP_FIRST_US",
    "ARMOR_BACK_KEY",
    "ARMOR_BACK_PAD",
    "ARMOR_BROWSER",
    "ARMOR_DEPTHS_Y",
    "ARMOR_NEXT_KEY",
    "ARMOR_NEXT_PAD",
    "ARMOR_PREVIEW",
    "ARMOR_SETS",
    "ASPECT",
    "ASPECT_PATCH",
    "ASSUME_FOCUS",
    "ASTC",
    "ASTC_BAND",
    "ASTC_BC",
    "ASTC_TIME",
    "ASYNC_PREEMPT",
    "AUDIO",
    "AUDIO_CHANNELS",
    "AUDIO_DEVICE",
    "AUDIO_DRAIN_FIX",
    "AUDIO_OFF",
    "AUDIO_PREFILL_MS",
    "AUTOBUILD_ANY_PARTS",
    "AUTOBUILD_DIR",
    "AUTOBUILD_GUARD",
    "AUTOBUILD_NORMAL_LOOK",
    "AUTO_ATTACH",
    "AUTO_EXPOSURE",
    "AUTO_EXPOSURE_BRIGHTEN",
    "AUTO_EXPOSURE_DARKEN",
    "AUTO_EXPOSURE_TIME",
    "AUTO_UPDATE",
    "BACKGROUND_WINDOW",
    "BARRIER_MERGE",
    "BENCH_FLIGHT",
    "BENCH_LOOP",
    "BG_FPS",
    "BG_MUTE",
    "BIND_A",
    "BIND_B",
    "BIND_DOWN",
    "BIND_FAST",
    "BIND_INC",
    "BIND_L",
    "BIND_LCLICK",
    "BIND_LEFT",
    "BIND_LSTICK_DOWN",
    "BIND_LSTICK_LEFT",
    "BIND_LSTICK_RIGHT",
    "BIND_LSTICK_UP",
    "BIND_MINUS",
    "BIND_PLUS",
    "BIND_R",
    "BIND_RCLICK",
    "BIND_RIGHT",
    "BIND_RSTICK_DOWN",
    "BIND_RSTICK_LEFT",
    "BIND_RSTICK_RIGHT",
    "BIND_RSTICK_UP",
    "BIND_SHAKE",
    "BIND_SKIP",
    "BIND_STATS",
    "BIND_UP",
    "BIND_WHY",
    "BIND_X",
    "BIND_Y",
    "BIND_ZL",
    "BIND_ZR",
    "BLOCK_VIEWS_2D",
    "BLOCK_VIEWS_3D",
    "CAM_SPEED_X",
    "CAM_SPEED_Y",
    "CEL_SHADING",
    "CHEAT_ALWAYS_RUN",
    "CHEAT_AMIIBO",
    "CHEAT_AMIIBO_DROPS",
    "CHEAT_ANIMALS",
    "CHEAT_ARROWS",
    "CHEAT_ARROW_MATERIALS",
    "CHEAT_ATTACK_SPEED",
    "CHEAT_BATTERY",
    "CHEAT_BLOOD_MOON",
    "CHEAT_BOW_CHARGE",
    "CHEAT_BUFF_TIMER",
    "CHEAT_CLIMB_SPEED",
    "CHEAT_DAMAGE",
    "CHEAT_DAY_LENGTH",
    "CHEAT_DIVE_BOOST",
    "CHEAT_DURABILITY",
    "CHEAT_FAIRIES",
    "CHEAT_FALL_DAMAGE",
    "CHEAT_FOOD",
    "CHEAT_FREE_SHOPPING",
    "CHEAT_FREE_UPGRADES",
    "CHEAT_GLIDER",
    "CHEAT_GLOOM",
    "CHEAT_HEALTH",
    "CHEAT_HORSE_STAMINA",
    "CHEAT_JUMP_HIGHER",
    "CHEAT_MASK",
    "CHEAT_NO_FAIRY",
    "CHEAT_NO_SLIP",
    "CHEAT_PICKUP",
    "CHEAT_QUICKFIRE",
    "CHEAT_SAGE_CD",
    "CHEAT_SHIELD_SURF",
    "CHEAT_SHOW_KOROKS",
    "CHEAT_SHOW_SHRINES",
    "CHEAT_STAMINA",
    "CHEAT_STEALTH",
    "CHEAT_SWIM_SPEED",
    "CHEAT_SWORD_BEAM",
    "CHEAT_TEMPERATURE",
    "CHEAT_TIMESTOP",
    "CHEAT_WEAPON_CHARGE",
    "CHEAT_ZONAI",
    "CHEAT_ZONAI_DURATION",
    "CHEAT_ZONAI_LIMIT",
    "CLIMB_FIX",
    "CLOTH_LOOSE",
    "CLOUD_SHADOWS",
    "COLOR_AUTO_BLACK",
    "COLOR_AUTO_MID",
    "COLOR_AUTO_TIME",
    "COLOR_AUTO_WHITE",
    "COLOR_BLOOM",
    "COLOR_BLOOM_THRESHOLD",
    "COLOR_BLOOM_WIDTH",
    "COLOR_BLUE_HUE",
    "COLOR_BLUE_SAT",
    "COLOR_BRIGHTNESS",
    "COLOR_BYPASS",
    "COLOR_BYPASS_KEY",
    "COLOR_BYPASS_PAD",
    "COLOR_CHROMATIC",
    "COLOR_CLARITY",
    "COLOR_CLARITY_LIMIT",
    "COLOR_CLARITY_RADIUS",
    "COLOR_CLARITY_THRESH",
    "COLOR_CONTRAST",
    "COLOR_CURVE",
    "COLOR_CYAN_HUE",
    "COLOR_CYAN_SAT",
    "COLOR_DITHER",
    "COLOR_FADE",
    "COLOR_GAME_GRADE",
    "COLOR_GAMMA",
    "COLOR_GRAIN",
    "COLOR_GREEN_HUE",
    "COLOR_GREEN_SAT",
    "COLOR_HDR_CHROMA",
    "COLOR_HDR_CONTRAST",
    "COLOR_HDR_EXPOSURE",
    "COLOR_HDR_GAIN_B",
    "COLOR_HDR_GAIN_G",
    "COLOR_HDR_GAIN_R",
    "COLOR_HDR_GAMMA",
    "COLOR_HDR_HUE",
    "COLOR_HDR_MONO",
    "COLOR_HDR_PIVOT",
    "COLOR_HDR_SATURATION",
    "COLOR_HDR_TEMP",
    "COLOR_HDR_TINT",
    "COLOR_HDR_VIBRANCE",
    "COLOR_LUT",
    "COLOR_LUT_INTERP",
    "COLOR_LUT_STRENGTH",
    "COLOR_MAGENTA_HUE",
    "COLOR_MAGENTA_SAT",
    "COLOR_OUTPUT_DEPTH",
    "COLOR_PRESET",
    "COLOR_RED_HUE",
    "COLOR_RED_SAT",
    "COLOR_SATURATION",
    "COLOR_SDR_BLACK",
    "COLOR_SDR_BRIGHTNESS",
    "COLOR_SDR_CHROMA",
    "COLOR_SDR_CONTRAST",
    "COLOR_SDR_EXPOSURE",
    "COLOR_SDR_GAIN_B",
    "COLOR_SDR_GAIN_G",
    "COLOR_SDR_GAIN_R",
    "COLOR_SDR_GAMMA",
    "COLOR_SDR_HIGHLIGHTS",
    "COLOR_SDR_HUE",
    "COLOR_SDR_MONO",
    "COLOR_SDR_PIVOT",
    "COLOR_SDR_SATURATION",
    "COLOR_SDR_SCENE_TEMP",
    "COLOR_SDR_SCENE_TINT",
    "COLOR_SDR_SCURVE",
    "COLOR_SDR_SHADOWS",
    "COLOR_SDR_TEMP",
    "COLOR_SDR_TINT",
    "COLOR_SDR_VIBRANCE",
    "COLOR_SDR_WHITE",
    "COLOR_SPLIT_BALANCE",
    "COLOR_SPLIT_HIGHLIGHTS",
    "COLOR_SPLIT_HIGHLIGHT_HUE",
    "COLOR_SPLIT_SHADOWS",
    "COLOR_SPLIT_SHADOW_HUE",
    "COLOR_VIGNETTE",
    "COLOR_YELLOW_HUE",
    "COLOR_YELLOW_SAT",
    "CONSOLE",
    "CONTACT_DEBUG",
    "CONTACT_SHADOWS",
    "COOP_ACTIVATION",
    "COOP_AGC",
    "COOP_ARROWS",
    "COOP_BUMP",
    "COOP_CHARACTER",
    "COOP_CHAT_KEY",
    "COOP_COMPRESSOR",
    "COOP_DUEL",
    "COOP_GATE",
    "COOP_HOST",
    "COOP_LOCAL_KEY",
    "COOP_LOCAL_ONLY",
    "COOP_LOCAL_PAD",
    "COOP_MIC",
    "COOP_MIC_GAIN",
    "COOP_MODE",
    "COOP_NAME",
    "COOP_NAME_COLOR",
    "COOP_OUTPUT",
    "COOP_PARTY_HUD",
    "COOP_PASSWORD",
    "COOP_PING_HUD",
    "COOP_PORT",
    "COOP_PRIVATE_KEY",
    "COOP_PRIVATE_PAD",
    "COOP_PROGRESS",
    "COOP_PROXIMITY",
    "COOP_QUICK_PAD",
    "COOP_RESCUE",
    "COOP_TEAM",
    "COOP_TEAM_KEY",
    "COOP_TEAM_PAD",
    "COOP_THRESHOLD",
    "COOP_TRADING",
    "COOP_VOICE",
    "COORDS",
    "COORDS_FEED",
    "CORE_DIAG",
    "CRIT",
    "CRIT_OUT",
    "CURSOR_KEY",
    "CUTSCENE_FPS",
    "DAMAGE_METER",
    "DAMAGE_TAKEN",
    "DEMOTE",
    "DEPTH_COLOR",
    "DEPTH_COLOR_BLEND",
    "DEPTH_COLOR_DARKEN",
    "DEPTH_COLOR_RANGE",
    "DEPTH_FOG",
    "DEPTH_FOG_COLOR",
    "DEPTH_FOG_CUTOFF",
    "DEPTH_FOG_END",
    "DEPTH_FOG_FOCUS",
    "DEPTH_FOG_START",
    "DEPTH_NEAR",
    "DEPTH_VIEW",
    "DESCEND",
    "DESCEND_OWN",
    "DESC_TEMPLATE",
    "DESWIZZLE",
    "DEVICE_PROFILE",
    "DIALOGUE_CLICK",
    "DISCORD_APP_ID",
    "DISCORD_IMAGE",
    "DISCORD_RPC",
    "DISCORD_ZGW_IMAGE",
    "DLAA",
    "DLAA_CAM_JITTER",
    "DLAA_EFFECTS_AFTER",
    "DLAA_JITTER",
    "DLAA_MASKDEBUG",
    "DLAA_MV",
    "DLAA_MVDEBUG",
    "DLAA_OBJMV",
    "DLAA_SURVEY",
    "DLAA_TIMES",
    "DLSS",
    "DLSS_CHAR_MASK",
    "DLSS_FIXED_EXPOSURE",
    "DLSS_PRESET",
    "DLSS_REACTIVE",
    "DOF_APERTURE",
    "DOF_BOKEH_GAIN",
    "DOF_ENABLE",
    "DOF_FOCUS_DIST",
    "DOF_FOCUS_MODE",
    "DOF_MAX_BLUR",
    "DOF_MEASURE_KEY",
    "DOF_MEASURE_PAD",
    "DOF_NEAR_BLUR",
    "DOF_STYLE",
    "DOWNSCALER",
    "DRAWCUT",
    "DRAWPLAN_CHECK",
    "DRAW_DISTANCE",
    "DRAW_MEMO",
    "DREAM_HOME",
    "DROP_COPIES",
    "DUALSENSE_LED",
    "DUALSENSE_TRIGGERS",
    "DUALSENSE_TRIGGER_STRENGTH",
    "DUMP",
    "DUMP_BUF",
    "DUMP_DIR",
    "DUMP_LOG",
    "DURABILITY_HUD",
    "DURABILITY_MULT",
    "DURABILITY_NUMBERS",
    "DYNAMIC_RES",
    "DYN_DELTA",
    "EFFECTS_BYPASS_KEY",
    "EFFECTS_BYPASS_PAD",
    "EMITTERS",
    "EMITTER_AMOUNT",
    "EMITTER_KEY",
    "EMITTER_KIND",
    "EMITTER_PAD",
    "EMITTER_RADIUS",
    "ENEMY_HEALTH",
    "ENEMY_HEALTH_RANGE",
    "ENV_BRIGHTNESS",
    "ENV_HUE",
    "ENV_SATURATION",
    "ENV_TINT",
    "EXEFS",
    "EXIT_BUTTONS",
    "EYE_LIGHT",
    "EYE_LIGHT_DEBUG",
    "EYE_LIGHT_FLOOR",
    "EYE_LIGHT_SKY",
    "FAST_QUICK_MENU",
    "FEEDBACK",
    "FEEDBACK_DEBUG",
    "FEEDBACK_R32_COPY",
    "FEEDBACK_SNAP_WRITES",
    "FEEDBACK_SPLIT",
    "FG_DEBUG",
    "FG_OBJECTS",
    "FG_SHOT",
    "FG_SHOT_DIR",
    "FG_TEST",
    "FG_TIMES",
    "FIRST_PERSON",
    "FIRST_PERSON_FOLLOW_MS",
    "FIRST_PERSON_FORWARD",
    "FIRST_PERSON_FOV",
    "FIRST_PERSON_HEIGHT",
    "FIRST_PERSON_HIDE_PLAYER",
    "FIRST_PERSON_KEY",
    "FIRST_PERSON_PAD",
    "FIRST_PERSON_VIEW",
    "FIXED_RES_PATCH",
    "FIX_C0",
    "FIX_ZERO",
    "FLIGHT",
    "FLIGHT_AT",
    "FLIGHT_DIR",
    "FLIGHT_FRAMES",
    "FLIGHT_SPIKE_MS",
    "FLIGHT_THUMBS",
    "FLUSH_SPAN",
    "FOG",
    "FOV",
    "FOV_PATCH",
    "FPS60",
    "FPS_LIMIT",
    "FRAGSKIP",
    "FRAME_GEN",
    "FRAME_QUEUE",
    "FREECAM_AIM_HEIGHT",
    "FREECAM_BACK_KEY",
    "FREECAM_BACK_PAD",
    "FREECAM_CYCLE",
    "FREECAM_DOLLY_ZOOM",
    "FREECAM_EXIT_KEY",
    "FREECAM_EXIT_PAD",
    "FREECAM_FLIGHT_PLAY_KEY",
    "FREECAM_FLIGHT_PLAY_PAD",
    "FREECAM_FLIGHT_REC_KEY",
    "FREECAM_FLIGHT_REC_PAD",
    "FREECAM_FLIGHT_SMOOTH",
    "FREECAM_FOLLOW",
    "FREECAM_FOV",
    "FREECAM_GUIDES",
    "FREECAM_HIDE_HUD",
    "FREECAM_INVERT_Y",
    "FREECAM_KEY",
    "FREECAM_LEVEL_FLIGHT",
    "FREECAM_LOCK_KEY",
    "FREECAM_LOCK_PAD",
    "FREECAM_LOOK_AT",
    "FREECAM_MOVE_SPEED",
    "FREECAM_ORBIT",
    "FREECAM_ORBIT_SPEED",
    "FREECAM_PAD",
    "FREECAM_PATCH",
    "FREECAM_PATH_ADD_KEY",
    "FREECAM_PATH_ADD_PAD",
    "FREECAM_PATH_BAR",
    "FREECAM_PATH_DRAW",
    "FREECAM_PATH_DURATION",
    "FREECAM_PATH_EASE",
    "FREECAM_PATH_END",
    "FREECAM_PATH_EVEN",
    "FREECAM_PATH_LOCK",
    "FREECAM_PATH_LOOP",
    "FREECAM_PATH_PLAY_KEY",
    "FREECAM_PATH_PLAY_PAD",
    "FREECAM_PAUSE",
    "FREECAM_PHOTO_BUTTONS",
    "FREECAM_PLAYER_LOOK",
    "FREECAM_READOUT",
    "FREECAM_ROLL",
    "FREECAM_SLOW_KEY",
    "FREECAM_SLOW_PAD",
    "FREECAM_SMOOTH",
    "FREECAM_SWAY",
    "FREECAM_TIME_SCALE",
    "FREECAM_TIME_SCOPE",
    "FREECAM_TURN_SPEED",
    "FREECAM_UNDO_KEY",
    "FREECAM_UNDO_PAD",
    "FREECAM_VIEW_NEXT_KEY",
    "FREECAM_VIEW_NEXT_PAD",
    "FREECAM_VIEW_SAVE_KEY",
    "FREECAM_VIEW_SAVE_PAD",
    "FREECAM_WALLS",
    "FREECAM_WARP_KEY",
    "FREECAM_WARP_PAD",
    "FREEZE_IDLE",
    "FREE_AUTOBUILD",
    "FREE_CORES",
    "FSR3_DEBUG",
    "FSR3_VIEW",
    "FSR4_DEBUG",
    "FSR_SHARPNESS",
    "FULLSCREEN",
    "FULL_SET_BONUS",
    "FUSE_HIDE_SHIELD",
    "FUSE_HIDE_WEAPON",
    "FXAA",
    "GAMEPAD_ONLY",
    "GAMEPLAY_DISTANCE_SENSITIVITY",
    "GAMEPLAY_ITEM_AD",
    "GAMEPLAY_ITEM_SENSITIVITY",
    "GAMEPLAY_ITEM_WHEEL",
    "GAMEPLAY_MAP_ZOOM",
    "GAMEPLAY_MAP_ZOOM_SENSITIVITY",
    "GAMEPLAY_ROTATION_SENSITIVITY",
    "GAMEPLAY_TWEAKS_ENABLED",
    "GAMEPLAY_ULTRAHAND_C_AXIS",
    "GAMEPLAY_ULTRAHAND_DISTANCE",
    "GAMEPLAY_ULTRAHAND_ROTATE",
    "GAMEPLAY_WEAPON_SENSITIVITY",
    "GAMEPLAY_WEAPON_WHEEL",
    "GAME_AO",
    "GARMENT_MOTION",
    "GLIDER_FLOAT",
    "GLOSS_PICK_KEY",
    "GLOSS_PICK_PAD",
    "GPL",
    "GPL_DRAW_BUILD",
    "GPU",
    "GPU_INDEX",
    "GPU_NAME",
    "GRASS_RANGE",
    "GRAVITY_LINK",
    "GRAVITY_WORLD",
    "GTAO_DEBUG",
    "GTAO_QUALITY",
    "GTAO_RADIUS",
    "GTAO_STRENGTH",
    "GYRO_AUTO_BIAS",
    "GYRO_BIAS_PAD",
    "GYRO_BIAS_X",
    "GYRO_BIAS_Y",
    "GYRO_BIAS_Z",
    "GYRO_CALIBRATION",
    "GYRO_ROLL_FREE",
    "HDR",
    "HDR_GAME_NITS",
    "HDR_HUE",
    "HDR_PEAK_NITS",
    "HDR_UI_NITS",
    "HEALTH_REGEN",
    "HEALTH_REGEN_DELAY",
    "HEAP_LAZY",
    "HEAP_WATCH",
    "HIDE_DIALOGUE_HINT",
    "HIDE_ITEM_SPARKLE",
    "HIDE_LENS_FLARE",
    "HIDE_POE_POPUP",
    "HIDE_RUPEE_POPUP",
    "HIGHFPS_FIX",
    "HOOD_KEY",
    "HOOD_PAD",
    "HORSE_SPUR_CHIME_FIX",
    "HOST_CHECKPOINT",
    "HUD_HIDE_ABILITY",
    "HUD_HIDE_CLOCK",
    "HUD_HIDE_COUNTER",
    "HUD_HIDE_GEAR",
    "HUD_HIDE_HEARTS",
    "HUD_HIDE_MINIMAP",
    "HUD_HIDE_NOISE",
    "HUD_HIDE_PICKUP",
    "HUD_HIDE_SENSOR",
    "HUD_HIDE_TEMPERATURE",
    "HUD_HIDE_WEATHER",
    "HUD_TOGGLE_AUTO",
    "HUD_TOGGLE_KEY",
    "HUD_TOGGLE_PAD",
    "HUD_WIDTH",
    "HWRT",
    "HWRT_AB",
    "HWRT_CASCADES",
    "HWRT_CASTERS",
    "HWRT_CHARS",
    "HWRT_DEBUG",
    "HWRT_GI",
    "HWRT_LIGHTS",
    "HWRT_SHADOW_DIST",
    "HWRT_SKY",
    "HWRT_SOFTNESS",
    "HWRT_STRENGTH",
    "HWRT_SUNLIGHT",
    "HWRT_TEMPORAL",
    "INJECT_US",
    "INJ_GUEST",
    "INJ_REPLAY",
    "INPUT",
    "INPUT_RECORD",
    "INPUT_SCRIPT",
    "INVENTORY_PLUS",
    "INV_CAM",
    "INV_CAM_AUTO",
    "INV_CAM_BODY_HEIGHT",
    "INV_CAM_BODY_ZOOM",
    "INV_CAM_DEMO",
    "INV_CAM_HEAD_HEIGHT",
    "INV_CAM_HEAD_ZOOM",
    "INV_CAM_HOVER_DELAY",
    "INV_CAM_LEGS_HEIGHT",
    "INV_CAM_LEGS_ZOOM",
    "INV_CAM_TRANSITION_MS",
    "KEEP_PLAYER_VISIBLE",
    "KSPIN_US",
    "KWORK",
    "LANG",
    "LENS_FLARE",
    "LIB_PREBUILD",
    "LIB_PREBUILD_KEEP",
    "LIB_PREBUILD_THREADS",
    "LIGHTNING_FIX",
    "LIGHT_BEAMS",
    "LIGHT_BEAMS_DEBUG",
    "LINK_SIZE",
    "LOCALE",
    "LOD_BIAS",
    "LOD_GUARD",
    "LOD_STEADY",
    "LOOK_AREA_FADE",
    "LOOK_AUTO",
    "LOOK_CAVE",
    "LOOK_DAY",
    "LOOK_DAY_START",
    "LOOK_DEBUG",
    "LOOK_DEPTHS",
    "LOOK_FADE",
    "LOOK_FALLBACK",
    "LOOK_NIGHT",
    "LOOK_NIGHT_START",
    "LOOK_SHRINE",
    "LOOK_SKY",
    "LOOK_WEATHER",
    "LSTICK_DEADZONE",
    "MAP_CLICK",
    "MAP_CURSOR_SPEED",
    "MAP_TRAVEL",
    "MAP_TRAVEL_DEBUG",
    "MAP_TRAVEL_HEIGHT",
    "MAP_TRAVEL_TEST",
    "MAP_VIEW_PATCH",
    "MAP_ZGW_CHESTS",
    "MEMORY",
    "MEMX",
    "MEM_MIRROR_FLOOR_MIB",
    "MEM_MIRROR_RETRY",
    "MEM_RESERVE_MIB",
    "MENU_BG",
    "MENU_BG_BLUR",
    "MENU_BG_DIM",
    "MENU_BG_FIT",
    "MENU_CAM",
    "MENU_CAM_BLUR",
    "MENU_CAM_DISTANCE",
    "MENU_CAM_FOV",
    "MENU_CAM_HEIGHT",
    "MENU_CAM_HIDE_HUD",
    "MENU_CAM_SIDE",
    "MENU_COLORS",
    "MENU_CURSOR",
    "MENU_CURSOR_LOG",
    "MENU_FONT",
    "MENU_FONT_FONTCONFIG",
    "MENU_FPS",
    "MENU_LANG",
    "MENU_SPLIT",
    "MENU_TEST",
    "MENU_TEST_DIR",
    "MENU_TEST_FOCUS",
    "MENU_TEST_SET",
    "MENU_THEME",
    "MINIMAL_LAYOUT",
    "MIRROR_GAP",
    "MIRROR_LAZY",
    "MODS_DIR",
    "MODS_DISABLED",
    "MODS_MERGE",
    "MODS_NO_CODE",
    "MODS_OPTIONS",
    "MODS_ORDER",
    "MODS_OVERLAY",
    "MODS_REBUILD",
    "MODS_WITHOUT_CODE",
    "MOD_HEAP_ROOM",
    "MOD_LAYOUT",
    "MOD_PATCHES_OFF",
    "MOD_PATCHES_ON",
    "MOON_JUMP",
    "MOON_JUMP_SPEED",
    "MOTION",
    "MOTION_BLUR",
    "MOTION_BLUR_DEBUG",
    "MOTION_BLUR_OBJECTS",
    "MOUSE_AIM_SCALE",
    "MOUSE_CAMERA",
    "MOUSE_DIRECT_PATCH",
    "MOUSE_MODE",
    "MOUSE_SENS",
    "MOVE_SPEED_SITES",
    "MOVIE_ASPECT",
    "MOVIE_HOST",
    "MOVIE_PACE",
    "MSAA",
    "MSAA_DEBUG",
    "MSAA_SHADING",
    "MUTE_ACTION_CUE",
    "MUTE_DIALOGUE_CUE",
    "MUTE_HEART_LOSS",
    "MUTE_HEART_REFILL",
    "MUTE_PICKUP_CHIME",
    "MUTE_POUCH_FULL_CUE",
    "MUTE_TALK_CUE",
    "MVOBJ_ADDR_SLOT",
    "MVOBJ_ALL",
    "MVOBJ_BANKS",
    "MVOBJ_EQUAL",
    "MVOBJ_EXACT",
    "MVOBJ_EXEC",
    "MVOBJ_NOC4",
    "MVOBJ_ONLY",
    "MVOBJ_TIMES",
    "MVPREV_CHECK",
    "MVPREV_GROW",
    "MVPREV_RELAX",
    "MVPREV_SKIP",
    "MVPREV_TRUST",
    "MV_CHECK",
    "MV_SURVEY",
    "NULL_ATTACH",
    "ONE_PER_CORE",
    "ONLINE_TAB",
    "OPERATION_MODE",
    "OPTREF_GUARD",
    "OUTFIT_COLORS",
    "OUTFIT_CREATOR",
    "OUTFIT_DYES",
    "OUTPUT_RES",
    "PAD_BACKGROUND",
    "PAD_LAYOUT",
    "PAD_PHOTO_FILTER",
    "PAD_PHOTO_FULL",
    "PARTICLES_ASH",
    "PARTICLES_BUTTERFLIES",
    "PARTICLES_FIREFLIES",
    "PARTICLES_LEAVES",
    "PARTICLES_SNOW",
    "PARTICLES_WHEN",
    "PASS_CRUMBS",
    "PASS_TIMES",
    "PATCH_OUTPUT",
    "PATCH_SCENE",
    "PAUSE_KEY",
    "PAUSE_PAD",
    "PCORE",
    "PCSS",
    "PCSS_K",
    "PERF_CENSUS",
    "PERF_OVERLAY",
    "PERF_SLOW_MS",
    "PIPELINE_CACHE",
    "PIPE_CACHE_LOCK",
    "PIPE_ICON_WAIT",
    "PIPE_KEEP",
    "PIPE_MEMO",
    "PIPE_PREBUILD",
    "PIPE_SAVE_QUIET",
    "PIPE_SKIP",
    "PIPE_SYNC",
    "PIPE_WAIT",
    "PLUGIN_TICK_OFFSET",
    "PLUGIN_TRACE",
    "POINTER_IMAGE",
    "POOL_FINI_MARKER",
    "PRESENT_READY",
    "PREWARM_WAIT",
    "PREWARM_XLATE",
    "PROBE_MOVIE",
    "PROBE_MOVIE_BENCH",
    "PROBE_MOVIE_SHOT",
    "PROBLEM_REC",
    "PROBLEM_REPORT_AT",
    "PROFILE",
    "PROFILER_VIEW",
    "PROFILE_CHAINS",
    "PROFILE_DIR",
    "PROFILE_FRAMES",
    "PROFILE_MAIN",
    "PROFILE_RENDER",
    "PROG_TRIM",
    "PROMPTS",
    "PUSH_SKIP",
    "PUSH_STAGE",
    "QUICKLOAD_KEY",
    "QUICKSAVE",
    "QUICKSAVE_KEY",
    "QUICK_TRAVEL",
    "RAGDOLL_KEY",
    "RAGDOLL_PAD",
    "RAGDOLL_SITES",
    "RAIN_DRIPS",
    "RAIN_LENS",
    "RANDOM_BOSSES",
    "RANDOM_ENEMIES",
    "RANDOM_ITEMS",
    "RANDOM_SEED",
    "RANDOM_SIZES",
    "RANDOM_WEAPONS",
    "RDOC",
    "RDOC_DIR",
    "RDOC_DLL",
    "REALTIME",
    "REC_ASYNC",
    "REC_COPY",
    "REC_END",
    "REC_SPIN_US",
    "REEXEC",
    "REFLEX",
    "REFRESH_CAP",
    "RENDER_SCALE",
    "REPLACE_CHECK",
    "REPLACE_CHECK_EVERY",
    "REPLAY_ASYNC",
    "REPLAY_CHECK",
    "REPLAY_CHUNKS",
    "REPLAY_CHUNK_DRAWS",
    "REPLAY_QUEUE_POOL_FINI",
    "REPLAY_QUEUE_WRITE_TEXELS",
    "REPLAY_SKEW_US",
    "REPLAY_STATE_CHECK",
    "REPLAY_WORKERS",
    "REPORT_GUARD",
    "RESOLVE_CHECK",
    "RESTART_WAIT",
    "RESTBL_BYML_ITEMS",
    "RESTBL_CACHE",
    "ROMFS",
    "ROMFS_INDEX",
    "ROMFS_MMAP",
    "ROMFS_MODS",
    "ROMFS_PATCHES",
    "ROMFS_PROOF_DIR",
    "ROMFS_VERIFY",
    "RSTICK_DEADZONE",
    "RTGI",
    "RT_ALPHA_CUT",
    "RT_ALPHA_TEST",
    "RT_MV",
    "RT_PRESET",
    "RT_STATIC_CACHE",
    "RUMBLE",
    "RUMBLE_CURVE",
    "RUMBLE_HD",
    "RUMBLE_STRENGTH",
    "RUMBLE_TRIGGERS",
    "SAVE_BACKUPS",
    "SAVE_BOOT_BACKUPS",
    "SCENERY_BLOOM",
    "SCENERY_CAVE_FOG",
    "SCENERY_CAVE_LIGHT",
    "SCENERY_CLOUD_DENSITY",
    "SCENERY_CLOUD_HIGH",
    "SCENERY_CLOUD_OPACITY",
    "SCENERY_CLOUD_SIZE",
    "SCENERY_CLOUD_SPEED",
    "SCENERY_DAY_LIGHT",
    "SCENERY_GLOW",
    "SCENERY_GLOW_REACH",
    "SCENERY_INDOOR_FOG",
    "SCENERY_NIGHT_LIGHT",
    "SCENERY_SKY_BIOMES",
    "SCENERY_SKY_FOG",
    "SCENE_SHARPEN",
    "SCENE_UPSCALER",
    "SCREENSHOT_CLEAN",
    "SCREENSHOT_CROP",
    "SCREENSHOT_HIDE_HUD",
    "SCREENSHOT_KEY",
    "SCREENSHOT_PAD",
    "SCREENSHOT_SIZE",
    "SCREENSHOT_TIMER",
    "SHADER_CACHE",
    "SHADER_CENSUS",
    "SHADER_GROUPS_OFF",
    "SHADER_MEMO",
    "SHADOW",
    "SHADOW_DEFER",
    "SHADOW_RANGE",
    "SHADOW_RES",
    "SHADOW_SCALE",
    "SHADOW_SNAP",
    "SHAFTS_DEBUG",
    "SHARED_FONTS",
    "SHARPNESS",
    "SHOTS",
    "SHOTS_DIR",
    "SHOTS_FULL",
    "SHUTTER_FIX",
    "SKIP_CS",
    "SKIP_DENSE_UB_CHUNKS",
    "SKIP_FS",
    "SKIP_VS",
    "SKY_BRIGHTNESS",
    "SKY_HUE",
    "SKY_SATURATION",
    "SKY_TINT",
    "SMAA",
    "SPAWN_AGAIN_KEY",
    "SPAWN_AGAIN_PAD",
    "SPAWN_COUNT",
    "SPAWN_DISTANCE",
    "SPAWN_HEALTH",
    "SPAWN_OFFSET_FORWARD",
    "SPAWN_OFFSET_RIGHT",
    "SPAWN_OFFSET_UP",
    "SPAWN_PLACE",
    "SPAWN_SIZE",
    "SPAWN_SPOT",
    "SPEED_CLIMB",
    "SPEED_GLIDER",
    "SPEED_PROBE",
    "SPEED_RUN",
    "SPEED_SWIM",
    "SPEED_WALK",
    "SPIN",
    "SPIN_HANDOFF_US",
    "SPLIT_ALT",
    "SPLIT_ALT_DRAWS",
    "SPLIT_ALT_US",
    "SPLIT_DRAWS",
    "SPLIT_US",
    "SSGI_BOUNCE",
    "SSGI_QUALITY",
    "SSRT_DEBUG",
    "SSR_QUALITY",
    "SSR_STRENGTH",
    "STAMINA_BAR",
    "STAMINA_COST_SITES",
    "STAMINA_DRAIN",
    "STAMINA_FREE_CLIMB",
    "STAMINA_FREE_GLIDE",
    "STAMINA_FREE_SPRINT",
    "STAMINA_FREE_SWIM",
    "STAMINA_RECOVERY",
    "STICK_DEADZONE",
    "STICK_SENS",
    "SUN_SHAFTS",
    "SWKBD_ANSWER",
    "SWKBD_TEST",
    "SYNC_AHEAD",
    "TEST_AMIIBO",
    "TEST_AMIIBO_TAPS",
    "TEST_AUTOBUILD",
    "TEST_AUTOBUILD_EXPORT",
    "TEST_OOM",
    "TEST_PAD",
    "TEST_PAD_RUMBLE_MS",
    "TEST_PAD_STALL",
    "TEST_PREPARE_SHADERS",
    "TEXCHK_PUSH",
    "TEX_ALIAS",
    "TEX_BLOCK_MIB",
    "TEX_HEAP_EXTRA_MB",
    "TEX_HEAP_GUARD",
    "TEX_MEMO",
    "TEX_RAW",
    "TEX_RELEASED_MIB",
    "TEX_VRAM_PRESSURE",
    "TIMER_1MS",
    "TRACE",
    "TRAVEL_FREEZE_FIX",
    "TXD_TRANSPOSE",
    "UBO_SNAPSHOT",
    "UB_OVERLAY",
    "UB_OVERLAY_OUT",
    "UB_REUSE",
    "UI_LAYOUT",
    "UI_LAYOUT_SITES",
    "ULTRAHAND_PARTS",
    "UPSCALER",
    "USNAP_FAST",
    "VB_USED",
    "VERT_PLUS",
    "VFOG",
    "VFOG_DEBUG",
    "VFOG_HEIGHT",
    "VFOG_HUE",
    "VFOG_LAMPS",
    "VFOG_START",
    "VFOG_SUN",
    "VFOG_TINT",
    "VK_DYN_A2C",
    "VK_DYN_VERTEX",
    "VK_NO_FLOAT64",
    "VK_NO_HOST_IMPORT",
    "VK_PRESENT",
    "VK_RECORDER",
    "VK_SSBO_ALIGN",
    "VK_SUBGROUP",
    "VK_SUBGROUP_PIN",
    "VK_VALIDATION",
    "VMA_BLOCK_MIB",
    "VOLUME",
    "VOLUME_MASK_BIAS",
    "VOLUME_MUSIC",
    "VOLUME_SFX",
    "VOLUME_VOICE",
    "VRAM_HEADROOM",
    "VRAM_LIMIT_FRAMES",
    "VRAM_LIMIT_MIB",
    "VS_OUTS",
    "WALK_KEY",
    "WALK_SCALE",
    "WATERCOLOR",
    "WATERCOLOR_EDGES",
    "WATER_CAUSTICS",
    "WATER_CLARITY",
    "WATER_DEBUG",
    "WATER_FOAM",
    "WATER_GLOW",
    "WATER_RAIN",
    "WATER_TINT",
    "WATER_TINT_COLOR",
    "WATER_WAVES",
    "WB_EAGER",
    "WB_EXACT",
    "WB_FAST",
    "WB_FENCE_LIMIT",
    "WB_GRASS_LAG",
    "WB_MERGE",
    "WET_ALWAYS",
    "WET_DEBUG",
    "WET_PUDDLES",
    "WET_SURFACES",
    "WINDOW_SIZE",
    "WORLD_BLOOD_SKY",
    "WORLD_CLIMATE",
    "WORLD_CLOUDS",
    "WORLD_LIGHTS",
    "WORLD_LIGHTS_DEBUG",
    "WORLD_LIGHT_AIM",
    "WORLD_LIGHT_BRIGHTNESS",
    "WORLD_LIGHT_COLOR",
    "WORLD_LIGHT_CONE",
    "WORLD_LIGHT_FOLLOW",
    "WORLD_LIGHT_GLOW",
    "WORLD_LIGHT_HEADING",
    "WORLD_LIGHT_KEY",
    "WORLD_LIGHT_PAD",
    "WORLD_LIGHT_RADIUS",
    "WORLD_LIGHT_SHADOWS",
    "WORLD_LIGHT_SHAPE",
    "WORLD_LIGHT_SOFTNESS",
    "WORLD_LIGHT_TILT",
    "WORLD_STATE_LOG",
    "WORLD_TIME",
    "WORLD_TIME_HOLD",
    "WORLD_TIME_MIN",
    "WORLD_WEATHER",
    "XLATE",
    "XLATE_ID",
    "XLATE_KEEP",
    "XLATE_PROCS",
    "ZGW_CLEAN_SKIN",
    "ZGW_MIMICS",
    "ZGW_POSES",
    "ZGW_POSE_KEY",
    "ZGW_POSE_PAD",
    "ZSTD_CHECK",
    "ZSTD_NATIVE",
};

// The totk.ini section a key cfg_set may write goes to when the file lacks it (totk.ini.example's sections).
static const struct { const char *key, *section; } sections[] = {
    {"FPS_LIMIT", "frame rate"},
    {"FPS60", "frame rate"},
    {"BG_FPS", "frame rate"},
    {"MENU_FPS", "frame rate"},
    {"BENCH_FLIGHT", "frame rate"},
    {"BENCH_LOOP", "frame rate"},
    {"CUTSCENE_FPS", "frame rate"},
    {"FRAME_QUEUE", "frame rate"},
    {"FRAME_GEN", "frame rate"},
    {"REALTIME", "frame rate"},
    {"GARMENT_MOTION", "frame rate"},
    {"CLOTH_LOOSE", "frame rate"},
    {"AI_TURN_FIX", "frame rate"},
    {"HIGHFPS_FIX", "frame rate"},
    {"CLIMB_FIX", "frame rate"},
    {"AUDIO_DRAIN_FIX", "frame rate"},
    {"SHUTTER_FIX", "frame rate"},
    {"TRAVEL_FREEZE_FIX", "frame rate"},
    {"LIGHTNING_FIX", "frame rate"},
    {"HORSE_SPUR_CHIME_FIX", "frame rate"},
    {"FULLSCREEN", "display"},
    {"WINDOW_SIZE", "display"},
    {"PERF_OVERLAY", "display"},
    {"VK_PRESENT", "display"},
    {"GPU_INDEX", "display"},
    {"OUTPUT_RES", "display"},
    {"RENDER_SCALE", "display"},
    {"UPSCALER", "display"},
    {"HUD_WIDTH", "display"},
    {"SHARPNESS", "display"},
    {"DRAW_DISTANCE", "display"},
    {"DYNAMIC_RES", "display"},
    {"ASPECT", "display"},
    {"MOVIE_ASPECT", "display"},
    {"FOG", "display"},
    {"FOV", "display"},
    {"VERT_PLUS", "display"},
    {"KEEP_PLAYER_VISIBLE", "display"},
    {"ANISO", "display"},
    {"LOD_STEADY", "display"},
    {"COLOR_PRESET", "display"},
    {"COLOR_BRIGHTNESS", "display"},
    {"COLOR_CONTRAST", "display"},
    {"COLOR_SATURATION", "display"},
    {"COLOR_GAMMA", "display"},
    {"HDR", "display"},
    {"HDR_PEAK_NITS", "display"},
    {"HDR_GAME_NITS", "display"},
    {"HDR_UI_NITS", "display"},
    {"HDR_HUE", "display"},
    {"SHADOW_RES", "display"},
    {"SCENE_UPSCALER", "display"},
    {"DLAA", "display"},
    {"DLSS", "display"},
    {"FSR_SHARPNESS", "display"},
    {"DLSS_PRESET", "display"},
    {"DLSS_CHAR_MASK", "display"},
    {"DLSS_FIXED_EXPOSURE", "display"},
    {"DLAA_EFFECTS_AFTER", "display"},
    {"REFLEX", "display"},
    {"FXAA", "display"},
    {"DEVICE_PROFILE", "display"},
    {"ASSUME_FOCUS", "display"},
    {"COOP_CHARACTER", "online"},
    {"DISCORD_RPC", "discord"},
    {"AUTO_UPDATE", "updates"},
    {"DISCORD_APP_ID", "discord"},
    {"DISCORD_IMAGE", "discord"},
    {"DISCORD_ZGW_IMAGE", "discord"},
    {"CONSOLE", "diagnostics"},
    {"SHADOW_SCALE", "display"},
    {"SHADOW_RANGE", "display"},
    {"GRASS_RANGE", "display"},
    {"CONTACT_SHADOWS", "display"},
    {"PCSS", "display"},
    {"MODS_DIR", "mods"},
    {"MODS_OPTIONS", "mods"},
    {"MODS_ORDER", "mods"},
    {"MODS_DISABLED", "mods"},
    {"MODS_MERGE", "mods"},
    {"MODS_NO_CODE", "mods"},
    {"MODS_REBUILD", "mods"},
    {"MODS_OVERLAY", "mods"},
    {"MODS_WITHOUT_CODE", "mods"},
    {"MOD_PATCHES_OFF", "mods"},
    {"MOD_PATCHES_ON", "mods"},
    {"MOD_HEAP_ROOM", "mods"},
    {"ZGW_CLEAN_SKIN", "mods"},
    {"ZGW_MIMICS", "mods"},
    {"ZGW_POSES", "input"},
    {"ZGW_POSE_KEY", "input"},
    {"ZGW_POSE_PAD", "input"},
    {"TEX_HEAP_EXTRA_MB", "mods"},
    {"TEX_HEAP_GUARD", "mods"},
    {"MENU_LANG", "language"},
    {"MENU_BG", "display"},
    {"MENU_BG_FIT", "display"},
    {"MENU_BG_DIM", "display"},
    {"MENU_BG_BLUR", "display"},
    {"MENU_THEME", "display"},
    {"MENU_COLORS", "display"},
    {"MENU_FONT", "display"},
    {"MENU_FONT_FONTCONFIG", "language"},
    {"LANG", "language"},
    {"OPERATION_MODE", "language"},
    {"VOLUME", "audio"},
    {"BG_MUTE", "audio"},
    {"VOLUME_MUSIC", "audio"},
    {"VOLUME_SFX", "audio"},
    {"VOLUME_VOICE", "audio"},
    {"MUTE_PICKUP_CHIME", "audio"},
    {"MUTE_TALK_CUE", "audio"},
    {"MUTE_ACTION_CUE", "audio"},
    {"MUTE_POUCH_FULL_CUE", "audio"},
    {"MUTE_DIALOGUE_CUE", "audio"},
    {"MUTE_HEART_REFILL", "audio"},
    {"MUTE_HEART_LOSS", "audio"},
    {"AUDIO_CHANNELS", "audio"},
    {"AUDIO_DEVICE", "audio"},
    {"MOTION", "input"},
    {"GYRO_CALIBRATION", "input"},
    {"GYRO_AUTO_BIAS", "input"},
    {"GYRO_ROLL_FREE", "input"},
    {"RUMBLE_STRENGTH", "input"},
    {"RUMBLE_CURVE", "input"},
    {"RUMBLE_TRIGGERS", "input"},
    {"RUMBLE_HD", "input"},
    {"DUALSENSE_TRIGGERS", "input"},
    {"DUALSENSE_TRIGGER_STRENGTH", "input"},
    {"DUALSENSE_LED", "input"},
    {"SCREENSHOT_KEY", "input"},
    {"SCREENSHOT_PAD", "input"},
    {"SCREENSHOT_SIZE", "input"},
    {"SCREENSHOT_CROP", "input"},
    {"SCREENSHOT_TIMER", "input"},
    {"SCREENSHOT_CLEAN", "input"},
    {"SCREENSHOT_HIDE_HUD", "input"},
    {"PAD_PHOTO_FULL", "input"},
    {"GYRO_BIAS_X", "input"},
    {"GYRO_BIAS_Y", "input"},
    {"GYRO_BIAS_Z", "input"},
    {"GYRO_BIAS_PAD", "input"},
    {"PAD_BACKGROUND", "input"},
    {"GAMEPAD_ONLY", "input"},
    {"PAD_LAYOUT", "input"},
    {"PROMPTS", "input"},
    {"STICK_DEADZONE", "input"},
    {"LSTICK_DEADZONE", "input"},
    {"RSTICK_DEADZONE", "input"},
    {"STICK_SENS", "input"},
    {"CAM_SPEED_X", "input"},
    {"CAM_SPEED_Y", "input"},
    {"MAP_CURSOR_SPEED", "input"},
    {"MENU_CURSOR", "input"},
    {"MAP_CLICK", "input"},
    {"DIALOGUE_CLICK", "input"},
    {"POINTER_IMAGE", "input"},
    {"CURSOR_KEY", "input"},
    {"QUICKSAVE", "input"},
    {"QUICKSAVE_KEY", "input"},
    {"QUICKLOAD_KEY", "input"},
    {"EXIT_BUTTONS", "input"},
    {"MOUSE_MODE", "input"},
    {"MOUSE_CAMERA", "input"},
    {"MOUSE_SENS", "input"},
    {"MOUSE_AIM_SCALE", "input"},
    {"WALK_KEY", "input"},
    {"WALK_SCALE", "input"},
    {"FREECAM_PATCH", "input"},
    {"FREECAM_PAD", "input"},
    {"FREECAM_KEY", "input"},
    {"FREECAM_CYCLE", "input"},
    {"FREECAM_EXIT_PAD", "input"},
    {"FREECAM_EXIT_KEY", "input"},
    {"FREECAM_WARP_PAD", "input"},
    {"FREECAM_WARP_KEY", "input"},
    {"FREECAM_SLOW_PAD", "input"},
    {"FREECAM_SLOW_KEY", "input"},
    {"FREECAM_BACK_PAD", "input"},
    {"FREECAM_BACK_KEY", "input"},
    {"FREECAM_UNDO_PAD", "input"},
    {"FREECAM_UNDO_KEY", "input"},
    {"FREECAM_PATH_ADD_PAD", "input"},
    {"FREECAM_PATH_ADD_KEY", "input"},
    {"FREECAM_PATH_PLAY_PAD", "input"},
    {"FREECAM_PATH_PLAY_KEY", "input"},
    {"FREECAM_VIEW_NEXT_PAD", "input"},
    {"FREECAM_VIEW_NEXT_KEY", "input"},
    {"FREECAM_VIEW_SAVE_PAD", "input"},
    {"FREECAM_VIEW_SAVE_KEY", "input"},
    {"FREECAM_LOCK_PAD", "input"},
    {"FREECAM_LOCK_KEY", "input"},
    {"FREECAM_FLIGHT_REC_PAD", "input"},
    {"FREECAM_FLIGHT_REC_KEY", "input"},
    {"FREECAM_FLIGHT_PLAY_PAD", "input"},
    {"FREECAM_FLIGHT_PLAY_KEY", "input"},
    {"HUD_TOGGLE_AUTO", "input"},
    {"FREECAM_PAUSE", "input"},
    {"HUD_TOGGLE_KEY", "input"},
    {"HUD_TOGGLE_PAD", "input"},
    {"FIRST_PERSON_KEY", "input"},
    {"FIRST_PERSON_PAD", "input"},
    {"PAUSE_KEY", "input"},
    {"PAUSE_PAD", "input"},
    {"HOOD_KEY", "input"},
    {"HOOD_PAD", "input"},
    {"RAGDOLL_KEY", "input"},
    {"RAGDOLL_PAD", "input"},
    {"ANIM_FAVORITE", "input"},
    {"ANIM_KEY", "input"},
    {"ANIM_LOOP", "input"},
    {"ANIM_NO_IDLE", "input"},
    {"ANIM_PAD", "input"},
    {"ANIM_SPEED", "input"},
    {"DOF_MEASURE_KEY", "input"},
    {"DOF_MEASURE_PAD", "input"},
    {"GLOSS_PICK_KEY", "input"},
    {"GLOSS_PICK_PAD", "input"},
    {"WORLD_LIGHT_KEY", "input"},
    {"WORLD_LIGHT_PAD", "input"},
    {"EMITTER_KEY", "input"},
    {"EMITTER_PAD", "input"},
    {"ARMOR_NEXT_KEY", "input"},
    {"ARMOR_BACK_KEY", "input"},
    {"ARMOR_NEXT_PAD", "input"},
    {"ARMOR_BACK_PAD", "input"},
    {"SPAWN_AGAIN_KEY", "input"},
    {"SPAWN_AGAIN_PAD", "input"},
    {"INPUT_RECORD", "input"},
    {"BIND_A", "input"},
    {"BIND_B", "input"},
    {"BIND_X", "input"},
    {"BIND_Y", "input"},
    {"BIND_LCLICK", "input"},
    {"BIND_RCLICK", "input"},
    {"BIND_L", "input"},
    {"BIND_R", "input"},
    {"BIND_ZL", "input"},
    {"BIND_ZR", "input"},
    {"BIND_PLUS", "input"},
    {"BIND_MINUS", "input"},
    {"BIND_LEFT", "input"},
    {"BIND_UP", "input"},
    {"BIND_RIGHT", "input"},
    {"BIND_DOWN", "input"},
    {"BIND_LSTICK_LEFT", "input"},
    {"BIND_LSTICK_UP", "input"},
    {"BIND_LSTICK_RIGHT", "input"},
    {"BIND_LSTICK_DOWN", "input"},
    {"BIND_RSTICK_LEFT", "input"},
    {"BIND_RSTICK_UP", "input"},
    {"BIND_RSTICK_RIGHT", "input"},
    {"BIND_RSTICK_DOWN", "input"},
    {"BIND_SHAKE", "input"},
    {"ASYNC_PREEMPT", "performance"},
    {"HOST_CHECKPOINT", "performance"},
    {"REPLAY_ASYNC", "performance"},
    {"REPLAY_WORKERS", "performance"},
    {"SKIP_DENSE_UB_CHUNKS", "performance"},
    {"FREE_CORES", "performance"},
    {"TIMER_1MS", "performance"},
    {"PIPE_WAIT", "performance"},
    {"PIPE_SKIP", "performance"},
    {"PIPE_ICON_WAIT", "performance"},
    {"BARRIER_MERGE", "performance"},
    {"LIB_PREBUILD", "performance"},
    {"LIB_PREBUILD_THREADS", "performance"},
    {"PIPE_PREBUILD", "performance"},
    {"PREWARM_WAIT", "performance"},
    {"PREWARM_XLATE", "performance"},
    {"GPL", "performance"},
    {"ASTC", "performance"},
    {"MEMORY", "performance"},
    {"MIRROR_LAZY", "performance"},
    {"TEX_ALIAS", "performance"},
    {"TEX_VRAM_PRESSURE", "performance"},
    {"TEX_RELEASED_MIB", "performance"},
    {"TEX_RAW", "performance"},
    {"TEX_BLOCK_MIB", "performance"},
    {"VMA_BLOCK_MIB", "performance"},
    {"ASTC_BC", "performance"},
    {"ASTC_BAND", "performance"},
    {"LOD_GUARD", "performance"},
    {"FIX_C0", "performance"},
    {"FIX_ZERO", "performance"},
    {"DEMOTE", "performance"},
    {"BIND_SKIP", "performance"},
    {"SHADER_MEMO", "performance"},
    {"PIPE_MEMO", "performance"},
    {"MEMX", "performance"},
    {"BIND_INC", "performance"},
    {"BIND_FAST", "performance"},
    {"DRAW_MEMO", "performance"},
    {"USNAP_FAST", "performance"},
    {"PIPE_KEEP", "performance"},
    {"PROG_TRIM", "performance"},
    {"REC_COPY", "performance"},
    {"TEX_MEMO", "performance"},
    {"TEXCHK_PUSH", "performance"},
    {"VB_USED", "performance"},
    {"DESC_TEMPLATE", "performance"},
    {"SYNC_AHEAD", "performance"},
    {"SHADOW_DEFER", "performance"},
    {"PUSH_SKIP", "performance"},
    {"SPLIT_DRAWS", "performance"},
    {"SPLIT_US", "performance"},
    {"VK_VALIDATION", "performance"},
    {"VK_DYN_VERTEX", "performance"},
    {"VK_DYN_A2C", "performance"},
    {"VK_SUBGROUP_PIN", "performance"},
    {"OPTREF_GUARD", "performance"},
    {"ABILITY_GUARD", "performance"},
    {"REPORT_GUARD", "performance"},
    {"AUTOBUILD_GUARD", "performance"},
    {"TRACE", "diagnostics"},
    {"FLIGHT", "diagnostics"},
    {"PROBLEM_REC", "diagnostics"},
    {"PASS_CRUMBS", "diagnostics"},
    {"PASS_TIMES", "diagnostics"},
    {"ADDR_REPORT", "diagnostics"},
    {"FLIGHT_SPIKE_MS", "diagnostics"},
    {"WB_FENCE_LIMIT", "diagnostics"},
    {"WB_MERGE", "diagnostics"},
    {"WB_EXACT", "diagnostics"},
    {"WB_EAGER", "diagnostics"},
    {"WB_FAST", "diagnostics"},
    {"WB_GRASS_LAG", "diagnostics"},
    {"MV_SURVEY", "diagnostics"},
    {"PLUGIN_TRACE", "diagnostics"},
    {"GAMEPLAY_TWEAKS_ENABLED", "gameplay tweaks"},
    {"GAMEPLAY_ULTRAHAND_ROTATE", "gameplay tweaks"},
    {"GAMEPLAY_ULTRAHAND_C_AXIS", "gameplay tweaks"},
    {"GAMEPLAY_ULTRAHAND_DISTANCE", "gameplay tweaks"},
    {"GAMEPLAY_ITEM_WHEEL", "gameplay tweaks"},
    {"GAMEPLAY_ITEM_AD", "gameplay tweaks"},
    {"GAMEPLAY_MAP_ZOOM", "gameplay tweaks"},
    {"GAMEPLAY_MAP_ZOOM_SENSITIVITY", "gameplay tweaks"},
    {"GAMEPLAY_ROTATION_SENSITIVITY", "gameplay tweaks"},
    {"GAMEPLAY_DISTANCE_SENSITIVITY", "gameplay tweaks"},
    {"GAMEPLAY_ITEM_SENSITIVITY", "gameplay tweaks"},
    {"GAMEPLAY_WEAPON_WHEEL", "gameplay tweaks"},
    {"GAMEPLAY_WEAPON_SENSITIVITY", "gameplay tweaks"},
    {"PROFILER_VIEW", "display"},
    {"DOWNSCALER", "display"},
    {"COLOR_BYPASS", "display"},
    {"COLOR_BYPASS_KEY", "display"},
    {"COLOR_BYPASS_PAD", "display"},
    {"EFFECTS_BYPASS_KEY", "display"},
    {"EFFECTS_BYPASS_PAD", "display"},
    {"COLOR_CURVE", "display"},
    {"COLOR_GAME_GRADE", "display"},
    {"COLOR_OUTPUT_DEPTH", "display"},
    {"COLOR_DITHER", "display"},
    {"COLOR_LUT", "display"},
    {"COLOR_LUT_STRENGTH", "display"},
    {"COLOR_LUT_INTERP", "display"},
    {"COLOR_CLARITY", "display"},
    {"COLOR_CLARITY_RADIUS", "display"},
    {"COLOR_CLARITY_THRESH", "display"},
    {"COLOR_CLARITY_LIMIT", "display"},
    {"COLOR_AUTO_BLACK", "display"},
    {"COLOR_AUTO_WHITE", "display"},
    {"COLOR_AUTO_MID", "display"},
    {"COLOR_AUTO_TIME", "display"},
    {"COLOR_BLOOM", "display"},
    {"COLOR_BLOOM_THRESHOLD", "display"},
    {"COLOR_BLOOM_WIDTH", "display"},
    {"COLOR_VIGNETTE", "display"},
    {"COLOR_GRAIN", "display"},
    {"COLOR_CHROMATIC", "display"},
    {"COLOR_RED_HUE", "display"},
    {"COLOR_RED_SAT", "display"},
    {"COLOR_YELLOW_HUE", "display"},
    {"COLOR_YELLOW_SAT", "display"},
    {"COLOR_GREEN_HUE", "display"},
    {"COLOR_GREEN_SAT", "display"},
    {"COLOR_CYAN_HUE", "display"},
    {"COLOR_CYAN_SAT", "display"},
    {"COLOR_BLUE_HUE", "display"},
    {"COLOR_BLUE_SAT", "display"},
    {"COLOR_MAGENTA_HUE", "display"},
    {"COLOR_MAGENTA_SAT", "display"},
    {"COLOR_SPLIT_SHADOWS", "display"},
    {"COLOR_SPLIT_SHADOW_HUE", "display"},
    {"COLOR_SPLIT_HIGHLIGHTS", "display"},
    {"COLOR_SPLIT_HIGHLIGHT_HUE", "display"},
    {"COLOR_SPLIT_BALANCE", "display"},
    {"COLOR_FADE", "display"},
    {"COLOR_SDR_EXPOSURE", "display"},
    {"COLOR_SDR_SCENE_TEMP", "display"},
    {"COLOR_SDR_SCENE_TINT", "display"},
    {"COLOR_SDR_BLACK", "display"},
    {"COLOR_SDR_WHITE", "display"},
    {"COLOR_SDR_CONTRAST", "display"},
    {"COLOR_SDR_PIVOT", "display"},
    {"COLOR_SDR_SHADOWS", "display"},
    {"COLOR_SDR_HIGHLIGHTS", "display"},
    {"COLOR_SDR_SCURVE", "display"},
    {"COLOR_SDR_GAMMA", "display"},
    {"COLOR_SDR_BRIGHTNESS", "display"},
    {"COLOR_SDR_SATURATION", "display"},
    {"COLOR_SDR_VIBRANCE", "display"},
    {"COLOR_SDR_CHROMA", "display"},
    {"COLOR_SDR_HUE", "display"},
    {"COLOR_SDR_TEMP", "display"},
    {"COLOR_SDR_TINT", "display"},
    {"COLOR_SDR_GAIN_R", "display"},
    {"COLOR_SDR_GAIN_G", "display"},
    {"COLOR_SDR_GAIN_B", "display"},
    {"COLOR_SDR_MONO", "display"},
    {"COLOR_HDR_EXPOSURE", "display"},
    {"COLOR_HDR_TEMP", "display"},
    {"COLOR_HDR_TINT", "display"},
    {"COLOR_HDR_CONTRAST", "display"},
    {"COLOR_HDR_PIVOT", "display"},
    {"COLOR_HDR_GAMMA", "display"},
    {"COLOR_HDR_SATURATION", "display"},
    {"COLOR_HDR_VIBRANCE", "display"},
    {"COLOR_HDR_CHROMA", "display"},
    {"COLOR_HDR_HUE", "display"},
    {"COLOR_HDR_GAIN_R", "display"},
    {"COLOR_HDR_GAIN_G", "display"},
    {"COLOR_HDR_GAIN_B", "display"},
    {"COLOR_HDR_MONO", "display"},
    {"SMAA", "display"},
    {"MSAA", "display"},
    {"MSAA_SHADING", "display"},
    {"MSAA_DEBUG", "display"},
    {"CEL_SHADING", "display"},
    {"GTAO_QUALITY", "display"},
    {"GTAO_STRENGTH", "display"},
    {"GTAO_RADIUS", "display"},
    {"GTAO_DEBUG", "display"},
    {"GAME_AO", "display"},
    {"SSR_QUALITY", "display"},
    {"SSR_STRENGTH", "display"},
    {"SSGI_QUALITY", "display"},
    {"SSGI_BOUNCE", "display"},
    {"SSRT_DEBUG", "display"},
    {"SUN_SHAFTS", "display"},
    {"HIDE_LENS_FLARE", "display"},
    {"LENS_FLARE", "display"},
    {"SCENERY_BLOOM", "display"},
    {"SCENERY_CAVE_FOG", "display"},
    {"SCENERY_CAVE_LIGHT", "display"},
    {"SCENERY_CLOUD_DENSITY", "display"},
    {"SCENERY_CLOUD_HIGH", "display"},
    {"SCENERY_CLOUD_OPACITY", "display"},
    {"SCENERY_CLOUD_SIZE", "display"},
    {"SCENERY_CLOUD_SPEED", "display"},
    {"SCENERY_DAY_LIGHT", "display"},
    {"SCENERY_GLOW", "display"},
    {"SCENERY_GLOW_REACH", "display"},
    {"SCENERY_INDOOR_FOG", "display"},
    {"SCENERY_NIGHT_LIGHT", "display"},
    {"SCENERY_SKY_BIOMES", "display"},
    {"SCENERY_SKY_FOG", "display"},
    {"SHAFTS_DEBUG", "display"},
    {"MOTION_BLUR", "display"},
    {"MOTION_BLUR_DEBUG", "display"},
    {"MOTION_BLUR_OBJECTS", "display"},
    {"AUTO_EXPOSURE", "display"},
    {"AUTO_EXPOSURE_TIME", "display"},
    {"AUTO_EXPOSURE_DARKEN", "display"},
    {"AUTO_EXPOSURE_BRIGHTEN", "display"},
    {"DEPTH_COLOR", "display"},
    {"DEPTH_COLOR_RANGE", "display"},
    {"DEPTH_COLOR_BLEND", "display"},
    {"DEPTH_COLOR_DARKEN", "display"},
    {"DEPTH_FOG", "display"},
    {"DEPTH_FOG_START", "display"},
    {"DEPTH_FOG_END", "display"},
    {"DEPTH_FOG_CUTOFF", "display"},
    {"DEPTH_FOG_FOCUS", "display"},
    {"DEPTH_FOG_COLOR", "display"},
    {"DEPTH_VIEW", "display"},
    {"WATERCOLOR", "display"},
    {"WATERCOLOR_EDGES", "display"},
    {"SCENE_SHARPEN", "display"},
    {"LIGHT_BEAMS", "display"},
    {"LIGHT_BEAMS_DEBUG", "display"},
    {"WET_SURFACES", "display"},
    {"WET_PUDDLES", "display"},
    {"WET_ALWAYS", "display"},
    {"WET_DEBUG", "display"},
    {"WATER_CAUSTICS", "display"},
    {"WATER_CLARITY", "display"},
    {"WATER_DEBUG", "display"},
    {"WATER_FOAM", "display"},
    {"WATER_GLOW", "display"},
    {"WATER_RAIN", "display"},
    {"WATER_TINT", "display"},
    {"WATER_TINT_COLOR", "display"},
    {"WATER_WAVES", "display"},
    {"CLOUD_SHADOWS", "display"},
    {"ENV_BRIGHTNESS", "display"},
    {"ENV_HUE", "display"},
    {"ENV_SATURATION", "display"},
    {"ENV_TINT", "display"},
    {"SKY_BRIGHTNESS", "display"},
    {"SKY_HUE", "display"},
    {"SKY_SATURATION", "display"},
    {"SKY_TINT", "display"},
    {"VFOG", "display"},
    {"VFOG_DEBUG", "display"},
    {"VFOG_HEIGHT", "display"},
    {"VFOG_HUE", "display"},
    {"VFOG_LAMPS", "display"},
    {"VFOG_START", "display"},
    {"VFOG_SUN", "display"},
    {"VFOG_TINT", "display"},
    {"EYE_LIGHT", "display"},
    {"EYE_LIGHT_DEBUG", "display"},
    {"EYE_LIGHT_FLOOR", "display"},
    {"EYE_LIGHT_SKY", "display"},
    {"WORLD_LIGHTS", "display"},
    {"WORLD_LIGHTS_DEBUG", "display"},
    {"WORLD_LIGHT_BRIGHTNESS", "display"},
    {"WORLD_LIGHT_COLOR", "display"},
    {"WORLD_LIGHT_RADIUS", "display"},
    {"WORLD_LIGHT_SHADOWS", "display"},
    {"WORLD_LIGHT_SHAPE", "display"},
    {"WORLD_LIGHT_AIM", "display"},
    {"WORLD_LIGHT_HEADING", "display"},
    {"WORLD_LIGHT_TILT", "display"},
    {"WORLD_LIGHT_CONE", "display"},
    {"WORLD_LIGHT_SOFTNESS", "display"},
    {"WORLD_LIGHT_FOLLOW", "display"},
    {"WORLD_LIGHT_GLOW", "display"},
    {"PARTICLES_WHEN", "display"},
    {"PARTICLES_FIREFLIES", "display"},
    {"PARTICLES_BUTTERFLIES", "display"},
    {"PARTICLES_LEAVES", "display"},
    {"PARTICLES_ASH", "display"},
    {"PARTICLES_SNOW", "display"},
    {"RAIN_LENS", "display"},
    {"RAIN_DRIPS", "display"},
    {"EMITTERS", "display"},
    {"EMITTER_KIND", "display"},
    {"EMITTER_AMOUNT", "display"},
    {"EMITTER_RADIUS", "display"},
    {"HUD_WIDTH", "display"}, {"INPUT", "display"},
    {"HUD_HIDE_CLOCK", "display"},
    {"HUD_HIDE_WEATHER", "display"},
    {"HUD_HIDE_MINIMAP", "display"},
    {"HUD_HIDE_NOISE", "display"},
    {"HUD_HIDE_SENSOR", "display"},
    {"HUD_HIDE_HEARTS", "display"},
    {"HUD_HIDE_TEMPERATURE", "display"},
    {"HUD_HIDE_GEAR", "display"},
    {"HUD_HIDE_ABILITY", "display"},
    {"HUD_HIDE_COUNTER", "display"},
    {"HUD_HIDE_PICKUP", "display"},
    {"HIDE_RUPEE_POPUP", "display"},
    {"HIDE_POE_POPUP", "display"},
    {"HWRT", "display"},
    {"HWRT_CASCADES", "display"},
    {"HWRT_CASTERS", "display"},
    {"HWRT_CHARS", "display"},
    {"HWRT_DEBUG", "display"},
    {"HWRT_GI", "display"},
    {"HWRT_LIGHTS", "display"},
    {"HWRT_SHADOW_DIST", "display"},
    {"HWRT_SKY", "display"},
    {"HWRT_SOFTNESS", "display"},
    {"HWRT_STRENGTH", "display"},
    {"HWRT_SUNLIGHT", "display"},
    {"HWRT_TEMPORAL", "display"},
    {"RTGI", "display"},
    {"RT_ALPHA_CUT", "display"},
    {"RT_ALPHA_TEST", "display"},
    {"RT_MV", "display"},
    {"RT_PRESET", "display"},
    {"RT_STATIC_CACHE", "display"},
    // The port's own switches are the [cheats] section totk.ini.example documents for them; without a row here cfg_save
    // writes them under whatever section it happens to be in (they landed in [diagnostics] before this).
    {"CHEAT_ALWAYS_RUN", "cheats"}, {"CHEAT_AMIIBO", "cheats"}, {"CHEAT_AMIIBO_DROPS", "cheats"}, {"CHEAT_ARROWS", "cheats"}, {"CHEAT_ATTACK_SPEED", "cheats"},
    {"CHEAT_BATTERY", "cheats"}, {"CHEAT_BLOOD_MOON", "cheats"}, {"CHEAT_BOW_CHARGE", "cheats"}, {"CHEAT_BUFF_TIMER", "cheats"}, {"CHEAT_CLIMB_SPEED", "cheats"},
    {"CHEAT_DAMAGE", "cheats"}, {"CHEAT_DAY_LENGTH", "cheats"}, {"CHEAT_DIVE_BOOST", "cheats"}, {"CHEAT_DURABILITY", "cheats"}, {"CHEAT_FALL_DAMAGE", "cheats"},
    {"CHEAT_FOOD", "cheats"}, {"CHEAT_FREE_SHOPPING", "cheats"}, {"CHEAT_FREE_UPGRADES", "cheats"}, {"CHEAT_GLIDER", "cheats"}, {"CHEAT_GLOOM", "cheats"},
    {"CHEAT_HEALTH", "cheats"}, {"CHEAT_HORSE_STAMINA", "cheats"}, {"CHEAT_JUMP_HIGHER", "cheats"}, {"CHEAT_ANIMALS", "cheats"}, {"CHEAT_MASK", "cheats"}, {"CHEAT_NO_SLIP", "cheats"}, {"CHEAT_PICKUP", "cheats"},
    {"CHEAT_QUICKFIRE", "cheats"}, {"CHEAT_SAGE_CD", "cheats"}, {"CHEAT_SHIELD_SURF", "cheats"}, {"CHEAT_SHOW_KOROKS", "cheats"}, {"CHEAT_SHOW_SHRINES", "cheats"}, {"CHEAT_STAMINA", "cheats"},
    {"CHEAT_STEALTH", "cheats"}, {"CHEAT_SWIM_SPEED", "cheats"}, {"CHEAT_SWORD_BEAM", "cheats"}, {"CHEAT_TEMPERATURE", "cheats"}, {"CHEAT_TIMESTOP", "cheats"},
    {"CHEAT_WEAPON_CHARGE", "cheats"}, {"CHEAT_ZONAI", "cheats"}, {"CHEAT_ZONAI_DURATION", "cheats"}, {"CHEAT_ZONAI_LIMIT", "cheats"}, {"DREAM_HOME", "cheats"}, {"ULTRAHAND_PARTS", "cheats"}, {"FREE_AUTOBUILD", "cheats"}, {"AUTOBUILD_NORMAL_LOOK", "cheats"}, {"DURABILITY_NUMBERS", "cheats"}, {"DURABILITY_MULT", "cheats"}, {"AUTO_ATTACH", "cheats"}, {"FUSE_HIDE_WEAPON", "cheats"}, {"FUSE_HIDE_SHIELD", "cheats"}, {"DURABILITY_HUD", "cheats"}, {"STAMINA_BAR", "cheats"}, {"DAMAGE_METER", "cheats"}, {"ENEMY_HEALTH", "cheats"}, {"ENEMY_HEALTH_RANGE", "cheats"}, {"ACTOR_WATCHER", "cheats"}, {"ARMOR_SETS", "cheats"}, {"FULL_SET_BONUS", "cheats"}, {"MAP_TRAVEL", "cheats"}, {"MAP_ZGW_CHESTS", "cheats"}, {"QUICK_TRAVEL", "cheats"}, {"DESCEND", "cheats"}, {"DESCEND_OWN", "cheats"}, {"FAST_QUICK_MENU", "cheats"}, {"HIDE_ITEM_SPARKLE", "cheats"}, {"HIDE_DIALOGUE_HINT", "cheats"}, {"WORLD_TIME", "cheats"}, {"WORLD_WEATHER", "cheats"}, {"WORLD_BLOOD_SKY", "cheats"}, {"COORDS", "display"}, {"COORDS_FEED", "display"}, {"LOD_BIAS", "display"}, {"RANDOM_ENEMIES", "cheats"}, {"RANDOM_BOSSES", "cheats"}, {"RANDOM_ITEMS", "cheats"}, {"RANDOM_WEAPONS", "cheats"}, {"RANDOM_SIZES", "cheats"}, {"RANDOM_SEED", "cheats"}, {"SPAWN_COUNT", "cheats"}, {"SPAWN_DISTANCE", "cheats"}, {"SPAWN_HEALTH", "cheats"}, {"SPAWN_PLACE", "cheats"}, {"SPAWN_SIZE", "cheats"}, {"SPAWN_SPOT", "cheats"}, {"SPAWN_OFFSET_RIGHT", "cheats"}, {"SPAWN_OFFSET_UP", "cheats"}, {"SPAWN_OFFSET_FORWARD", "cheats"}, {"CHEAT_FAIRIES", "cheats"}, {"CHEAT_NO_FAIRY", "cheats"}, {"CHEAT_ARROW_MATERIALS", "cheats"},
    {"DAMAGE_TAKEN", "cheats"}, {"HEALTH_REGEN", "cheats"}, {"HEALTH_REGEN_DELAY", "cheats"}, {"DROP_COPIES", "cheats"},
    {"MOON_JUMP", "cheats"}, {"MOON_JUMP_SPEED", "cheats"}, {"GRAVITY_LINK", "cheats"}, {"GRAVITY_WORLD", "cheats"}, {"GLIDER_FLOAT", "cheats"}, {"LINK_SIZE", "cheats"},
    {"SPEED_WALK", "cheats"}, {"SPEED_RUN", "cheats"}, {"SPEED_CLIMB", "cheats"}, {"SPEED_SWIM", "cheats"}, {"SPEED_GLIDER", "cheats"},
    {"STAMINA_DRAIN", "cheats"}, {"STAMINA_RECOVERY", "cheats"}, {"STAMINA_FREE_SPRINT", "cheats"}, {"STAMINA_FREE_GLIDE", "cheats"},
    {"STAMINA_FREE_CLIMB", "cheats"}, {"STAMINA_FREE_SWIM", "cheats"},
    {"WORLD_TIME_MIN", "cheats"}, {"WORLD_CLIMATE", "cheats"}, {"WORLD_CLOUDS", "cheats"},
    {"SAVE_BACKUPS", "files"}, {"SAVE_BOOT_BACKUPS", "files"},
    {"AUTOBUILD_DIR", "files"}, {"AUTOBUILD_ANY_PARTS", "files"},
    {"MENU_SPLIT", "display"},
    {"ARMOR_BROWSER", "cheats"},
    {"ARMOR_PREVIEW", "cheats"},
    {"OUTFIT_COLORS", "cheats"}, {"OUTFIT_CREATOR", "cheats"}, {"OUTFIT_DYES", "cheats"},
    {"INVENTORY_PLUS", "cheats"},
    {"UI_LAYOUT", "display"},
    {"INV_CAM", "input"},
    {"INV_CAM_TRANSITION_MS", "input"},
    {"INV_CAM_AUTO", "input"},
    {"INV_CAM_HOVER_DELAY", "input"},
    {"INV_CAM_HEAD_ZOOM", "input"},
    {"INV_CAM_HEAD_HEIGHT", "input"},
    {"INV_CAM_BODY_ZOOM", "input"},
    {"INV_CAM_BODY_HEIGHT", "input"},
    {"INV_CAM_LEGS_ZOOM", "input"},
    {"INV_CAM_LEGS_HEIGHT", "input"},
    {"FIRST_PERSON", "input"},
    {"FIRST_PERSON_FOV", "input"},
    {"FIRST_PERSON_HEIGHT", "input"},
    {"FIRST_PERSON_FORWARD", "input"},
    {"FIRST_PERSON_HIDE_PLAYER", "input"},
    {"FIRST_PERSON_VIEW", "input"},
    {"FIRST_PERSON_FOLLOW_MS", "input"},
    {"FREECAM_ROLL", "input"},
    {"FREECAM_FOV", "input"},
    {"FREECAM_SMOOTH", "input"},
    {"FREECAM_MOVE_SPEED", "input"},
    {"FREECAM_TURN_SPEED", "input"},
    {"FREECAM_INVERT_Y", "input"},
    {"FREECAM_ORBIT", "input"},
    {"FREECAM_HIDE_HUD", "input"},
    {"FREECAM_ORBIT_SPEED", "input"},
    {"FREECAM_FOLLOW", "input"},
    {"FREECAM_LOOK_AT", "input"},
    {"FREECAM_PLAYER_LOOK", "input"},
    {"FREECAM_LEVEL_FLIGHT", "input"},
    {"FREECAM_DOLLY_ZOOM", "input"},
    {"FREECAM_SWAY", "input"},
    {"FREECAM_GUIDES", "input"},
    {"FREECAM_PHOTO_BUTTONS", "input"},
    {"FREECAM_TIME_SCALE", "input"},
    {"FREECAM_TIME_SCOPE", "input"},
    {"MENU_CAM", "input"},
    {"MENU_CAM_SIDE", "input"},
    {"MENU_CAM_HEIGHT", "input"},
    {"MENU_CAM_DISTANCE", "input"},
    {"MENU_CAM_FOV", "input"},
    {"MENU_CAM_BLUR", "input"},
    {"MENU_CAM_HIDE_HUD", "input"},
    {"FREECAM_PATH_DURATION", "input"},
    {"FREECAM_PATH_LOOP", "input"},
    {"FREECAM_PATH_EASE", "input"},
    {"FREECAM_PATH_EVEN", "input"},
    {"FREECAM_PATH_END", "input"},
    {"FREECAM_PATH_LOCK", "input"},
    {"FREECAM_PATH_DRAW", "input"},
    {"FREECAM_PATH_BAR", "input"},
    {"FREECAM_WALLS", "input"},
    {"FREECAM_READOUT", "input"},
    {"FREECAM_AIM_HEIGHT", "input"},
    {"FREECAM_FLIGHT_SMOOTH", "input"},
    {"DOF_ENABLE", "display"},
    {"DOF_STYLE", "display"},
    {"DEPTH_NEAR", "display"},
    {"DOF_FOCUS_MODE", "display"},
    {"DOF_FOCUS_DIST", "display"},
    {"DOF_APERTURE", "display"},
    {"DOF_MAX_BLUR", "display"},
    {"DOF_NEAR_BLUR", "display"},
    {"DOF_BOKEH_GAIN", "display"},
    {"LOOK_AREA_FADE", "display"},
    {"LOOK_AUTO", "display"},
    {"LOOK_CAVE", "display"},
    {"LOOK_DAY", "display"},
    {"LOOK_DAY_START", "display"},
    {"LOOK_DEPTHS", "display"},
    {"LOOK_FADE", "display"},
    {"LOOK_FALLBACK", "display"},
    {"LOOK_NIGHT", "display"},
    {"LOOK_NIGHT_START", "display"},
    {"LOOK_SHRINE", "display"},
    {"LOOK_SKY", "display"},
    {"LOOK_WEATHER", "display"},
};

// The settings the menu shows: the value in effect when the key is unset, and what the key accepts. The only place a
// default lives: consumers read cfg_value / cfg_int / cfg_double / cfg_bool. A row with an empty default has no fixed
// value (it depends on the machine); its consumer reads cfg_get and keeps an "unset" branch.
#define LIVE 1
#define RESTART 0
// A live setting that is part of the picture: look presets (look_presets.c) save it and switch it by themselves. Writing
// LOOK in place of LIVE is all a new setting needs. Its values decide how it changes: a range ("0..100") fades, a list
// ("0|1") switches once. LOOK_WX is the same for the weather, which presets carry only when the player asks for it.
#define LOOK (LIVE | CFG_LOOK)
#define LOOK_WX (LIVE | CFG_LOOK | CFG_LOOK_WEATHER)
static const CfgMeta metas[] = {
    // Screen
    {"FULLSCREEN", "0", "0|1|exclusive", LIVE},
    {"WINDOW_SIZE", "1920x1080", NULL, LIVE},
    {"VK_PRESENT", "mailbox", "mailbox|fifo|immediate|adaptive", LIVE},
    {"GPU_INDEX", "", NULL, RESTART},
    {"PERF_OVERLAY", "off", "off|fps|full|pipeline", LIVE},
    {"OUTPUT_RES", "1920x1080", NULL, RESTART},
    {"RENDER_SCALE", "game", "game|50|67|75|100|125|150|200", RESTART},
    {"HUD_WIDTH", "full", "full|21:9|16:9", RESTART},
    {"DRAW_DISTANCE", "off", "off|subtle|balanced|extended", RESTART},
    {"DYNAMIC_RES", "1", "0|1", LIVE},   // resolution.c res_dynres_live
    {"UPSCALER", "fsr", "fsr|bilinear", LIVE},
    {"SHARPNESS", "80", "0..100", LIVE},
    {"SCENE_UPSCALER", "off", "off|dlss|fsr3|fsr4|taa", RESTART},
    {"DLAA", "0", "0|1", RESTART},
    {"DLSS", "dlaa", "dlaa|quality|balanced|performance|ultra_performance", LIVE},
    {"FSR_SHARPNESS", "80", "0..100", LIVE},   // vk_dlaa.c fsr_evaluate
    {"DLSS_PRESET", "default", "default|k|j|m|l", LIVE},
    {"DLSS_FIXED_EXPOSURE", "0", "0|1", LIVE},
    {"DLAA_EFFECTS_AFTER", "0", "0|1", LIVE},
    {"DLSS_CHAR_MASK", "65", "0|35|65|100", LIVE},
    {"REFLEX", "off", "off|auto|on|boost", RESTART},
    {"FXAA", "1", "0|1", LIVE},
    {"LOD_STEADY", "0", "0|1", RESTART},   // sets steady
    {"ASPECT", "fit", "fit|stretch", LIVE},
    {"MOVIE_ASPECT", "keep", "keep|stretch", LIVE},
    // vk_frame.c: the game's fog scaled in its light block, percent of the game's own (100: untouched)
    {"FOG", "100", "0..400", LOOK},
    {"FOV", "100", "70..140", LIVE},
    {"VERT_PLUS", "0", "0|1", LIVE},   // resolution.c res_fov_live
    {"KEEP_PLAYER_VISIBLE", "0", "0|1", RESTART},   // player_fade.c: the player pack romfs.c serves at start
    {"ANISO", "game", "game|2|4|8|16", RESTART},   // vk_texture.c sampler_features
    // colour adjustment (vk_color.c); the preset is the menu's, the four values are what the present uses
    // default, neutral, punchy, filmic, lulu, daydream, custom or a file of color-presets/ (Name.ini)
    {"COLOR_PRESET", "default", NULL, LIVE},
    {"COLOR_BRIGHTNESS", "0", "-30..30", LIVE},
    {"COLOR_CONTRAST", "100", "70..150", LIVE},
    {"COLOR_SATURATION", "100", "50..200", LIVE},
    {"COLOR_GAMMA", "1", "0.8..1.2", LIVE},
    // HDR output (vk_hdr.c): on at start (the tonemap shader is swapped as shaders load); the nits apply at once
    {"HDR", "0", "0|1", RESTART},
    {"HDR_PEAK_NITS", "1000", "400..10000", LIVE},
    {"HDR_GAME_NITS", "203", "80..500", LIVE},
    {"HDR_UI_NITS", "203", "80..500", LIVE},
    {"HDR_HUE", "70", "0..100", LIVE},
    {"DEVICE_PROFILE", "auto", "auto|desktop|deck|ally|legion_go|claw", RESTART},
    {"SHADOW_RES", "game", "game|256|512|768|1024|1536|2048", RESTART},
    {"SHADOW_SCALE", "1", "1..4", RESTART},
    {"SHADOW_RANGE", "100", "50..400", RESTART},
    {"GRASS_RANGE", "100", "50..400", RESTART},
    {"CONTACT_SHADOWS", "0", "0..100", LOOK},
    {"PCSS", "0", "0..200", LOOK},
    // Game
    {"FPS_LIMIT", "60", "30|40|45|60|72|80|90|120|144|display", LIVE},
    {"FPS60", "1", "0|1", LIVE},
    {"FRAME_QUEUE", "0", "0|1", LIVE},
    {"FRAME_GEN", "off", "off|fsr3", LIVE},   // the generator; vk_fg.cpp vk_fg_engine maps it
    {"REALTIME", "1", "0|1", RESTART},
    {"GARMENT_MOTION", "0", "0|1", LIVE},
    {"CLOTH_LOOSE", "0", "0..100", LIVE},   // garments.c, cloth_fixed.c
    {"MODS_REBUILD", "auto", "auto|off", RESTART},
    {"MODS_MERGE", "auto", "auto|off", RESTART},   // off: the game ignores build-cache/mods-merged (mods_merge.c)
    {"MODS_WITHOUT_CODE", "0", "0|1", RESTART},
    {"MODS_OVERLAY", "1", "0|1", LIVE},   // ui/menu.cpp mods_overlay_draw: the list of mods in use, at start   // 1: a mod is used without the code module it cannot run (mods.c)
    {"MOD_HEAP_ROOM", "1", "0|1", RESTART},   // 1: room for content mods in the heaps they fill (mod_heaps.c)
    {"HEAP_WATCH", "1", "0|1", RESTART},      // 1: name a game heap that runs out (heap_watch.c, patch set heapwatch)
    {"AI_TURN_FIX", "1", "0|1", RESTART},   // romfs.c: 1.2.1 Colgera turn rate
    {"HIGHFPS_FIX", "1", "0|1", RESTART},
    {"CLIMB_FIX", "1", "0|1", RESTART},
    {"AUDIO_DRAIN_FIX", "1", "0|1", RESTART},
    {"SHUTTER_FIX", "1", "0|1", RESTART},   // patch set shutter; romfs.c: the 1.2.1 Tenbez map mark
    {"TRAVEL_FREEZE_FIX", "1", "0|1", RESTART},   // patch set travelfreeze
    {"LIGHTNING_FIX", "1", "0|1", RESTART},
    {"HORSE_SPUR_CHIME_FIX", "1", "0|1", RESTART},
    {"LANG", "", "ja|en-US|fr|de|it|es|zh-CN|ko|nl|pt|ru|zh-TW|en-GB|fr-CA|es-419|zh-Hans|zh-Hant|pt-BR", RESTART},
    {"OPERATION_MODE", "docked", "docked|handheld", RESTART},
    {"ASSUME_FOCUS", "1", "0|1", LIVE},   // read on every focus change (ov_system.c)
    {"COOP_CHARACTER", "link", "link|zelda|zelda_dress|riju|tulin|purah|teba|yona|mineru", LIVE},   // char_model.c; tools/coop/characters.py, MODELS
    {"ONLINE_TAB", "0", "0|1", RESTART},   // cfg_online: online co-op, which is not finished
    {"COOP_MODE", "off", "off|host|join", RESTART},   // Online tab: off, host:<port>, or join:<host>:<port>
    {"COOP_HOST", "127.0.0.1", NULL, RESTART},        // Online tab: server/host IPv4 or hostname
    {"COOP_PORT", "5578", "1..65535", RESTART},       // Online tab: TCP port
    {"COOP_NAME_COLOR", "auto", NULL, LIVE},
    {"COOP_MIC", "", NULL, LIVE},
    {"COOP_MIC_GAIN", "100", "0..400", LIVE},
    {"COOP_AGC", "1", "0|1", LIVE},
    {"COOP_COMPRESSOR", "1", "0|1", LIVE},
    {"COOP_OUTPUT", "", NULL, LIVE},
    {"COOP_RESCUE", "0", "0|1", LIVE},
    {"COOP_TRADING", "0", "0|1", LIVE},
    {"COOP_DUEL", "0", "0|1", LIVE},
    {"COOP_TEAM", "none", "none|red|blue|green|yellow", LIVE},
    {"COOP_BUMP", "0", "0|1", LIVE},
    {"COOP_PARTY_HUD", "1", "0|1", LIVE},
    {"COOP_ARROWS", "1", "0|1", LIVE},
    {"COOP_PROGRESS", "0", "0|1", RESTART},
    {"COOP_PING_HUD", "always", "off|problems|always", LIVE},
    {"COOP_PROXIMITY", "0", "0|1", LIVE},
    {"COOP_ACTIVATION", "0", "0|1", LIVE},
    {"COOP_THRESHOLD", "3", "1..25", LIVE},
    {"COOP_GATE", "0", "0|1", LIVE},
    {"COOP_VOICE", "0", "0|1", LIVE},
    {"COOP_CHAT_KEY", "enter", NULL, LIVE},
    {"COOP_LOCAL_KEY", "k", NULL, LIVE},
    {"COOP_PRIVATE_KEY", "p", NULL, LIVE},
    {"COOP_TEAM_KEY", "o", NULL, LIVE},
    {"COOP_QUICK_PAD", "none", NULL, LIVE},
    {"COOP_LOCAL_PAD", "none", NULL, LIVE},
    {"COOP_PRIVATE_PAD", "none", NULL, LIVE},
    {"COOP_TEAM_PAD", "none", NULL, LIVE},
    {"COOP_NAME", "Player", NULL, LIVE},              // Online tab: player display name
    {"COOP_PASSWORD", "", NULL, RESTART},             // Online tab: optional room password
    {"COOP_LOCAL_ONLY", "0", "0|1", RESTART},         // Online tab: bind hosted relay to 127.0.0.1 only
    {"BG_FPS", "0", "0|10|15|20|30", LIVE},   // frame_rate.c frame_bg_period_ns
    {"BENCH_FLIGHT", "all", "all|kakariko|lookout-landing|faron-forest", LIVE},   // bench_flight.c, with the one below
    {"BENCH_LOOP", "0", "0|1", LIVE},
    {"MENU_FPS", "0", "0|30|45|60|90|120", LIVE},   // fps_scene.c, with the one below
    {"CUTSCENE_FPS", "0", "0|30|45|60|90|120", LIVE},
    // Sound, Controls, Menu
    {"VOLUME", "100", "0..200", LIVE},
    {"BG_MUTE", "1", "0|1", LIVE},   // audio_mixer.c bg_target, read on each mix
    {"VOLUME_MUSIC", "100", "0..100", LIVE},
    {"VOLUME_SFX", "100", "0..100", LIVE},
    {"VOLUME_VOICE", "100", "0..100", LIVE},
    {"MUTE_PICKUP_CHIME", "0", "0|1", RESTART},   // sound_mutes.c, written into the sound-link table romfs.c serves
    {"MUTE_TALK_CUE", "0", "0|1", RESTART},
    {"MUTE_ACTION_CUE", "0", "0|1", RESTART},
    {"MUTE_POUCH_FULL_CUE", "0", "0|1", RESTART},
    {"MUTE_DIALOGUE_CUE", "0", "0|1", RESTART},
    {"MUTE_HEART_REFILL", "0", "0|1", RESTART},
    {"MUTE_HEART_LOSS", "0", "0|1", RESTART},
    {"AUDIO_CHANNELS", "stereo", "auto|stereo|5.1", RESTART},
    {"AUDIO_DEVICE", "", NULL, LIVE},   // audio_mixer.c output_worker: a device name, empty for the system default
    {"MOTION", "1", "0|1", LIVE},
    {"GYRO_CALIBRATION", "1", "0|1", LIVE},
    {"GYRO_AUTO_BIAS", "0", "0|1", LIVE},
    {"GYRO_ROLL_FREE", "0", "0|1", LIVE},
    {"RUMBLE_STRENGTH", "130", "0..300", LIVE},
    {"RUMBLE_CURVE", "0.6", "0.2..1.5", LIVE},
    // Written by the Calibrate gyro row (motion_fusion.c save_bias), not by hand; read by input.c pad_bias_select when a
    // controller connects and gyro_bias_pad names it.
    {"GYRO_BIAS_X", "", NULL, RESTART},
    {"GYRO_BIAS_Y", "", NULL, RESTART},
    {"GYRO_BIAS_Z", "", NULL, RESTART},
    {"GYRO_BIAS_PAD", "", NULL, RESTART},
    {"RUMBLE_TRIGGERS", "0", "0|1", LIVE},
    {"RUMBLE_HD", "1", "0|1", LIVE},
    {"GAMEPAD_ONLY", "0", "0|1", LIVE},
    {"DUALSENSE_TRIGGERS", "0", "0|1", LIVE},
    {"DUALSENSE_TRIGGER_STRENGTH", "70", "0..100", LIVE},
    {"DUALSENSE_LED", "default", "default|off|green|blue|gold|crimson", LIVE},
    {"PAD_LAYOUT", "auto", "auto|nintendo|xbox|western", LIVE},
    {"PAD_BACKGROUND", "auto", "auto|0|1", RESTART},   // input.c start: SDL's background joystick events (#971, #1462)
    {"PROMPTS", "nintendo", "nintendo|xbox|playstation|pc", RESTART},
    {"STICK_DEADZONE", "8", "0..50", LIVE},
    {"STICK_SENS", "1", "0.1..3", RESTART},
    {"CAM_SPEED_X", "1", "0.1..3", LIVE},   // world_tune.c, with the two below
    {"CAM_SPEED_Y", "1", "0.1..3", LIVE},
    {"MAP_CURSOR_SPEED", "1", "0.25..4", LIVE},
    {"LSTICK_DEADZONE", "", "0..50", LIVE},
    {"RSTICK_DEADZONE", "", "0..50", LIVE},
    {"MOUSE_MODE", "direct", "stick|direct", LIVE},
    {"MOUSE_CAMERA", "on", "on|off|auto", LIVE},   // input.c mouse_camera_mode
    {"MOUSE_SENS", "1", "0..10", LIVE},
    {"MOUSE_AIM_SCALE", "1", "0.1..3", LIVE},
    {"MENU_CURSOR", "1", "0|1", LIVE},
    {"MENU_BG", "off", NULL, LIVE},   // a file in backgrounds/ (ui/menu_bg.cpp)
    {"MENU_BG_FIT", "cover", "cover|contain|stretch", LIVE},
    {"MENU_BG_DIM", "40", "0..90", LIVE},
    {"MENU_BG_BLUR", "0", "0..40", LIVE},
    {"MENU_THEME", "default", "default|zonai|sheikah|blood_moon|light|rk|custom", LIVE},
    // The custom palette (TOTK_MENU_THEME=custom): ten #RRGGBB colours comma separated, in the order
    // menu_palette.h names them (background, panel, panel hover, panel active, header, text, muted
    // text, accent, separator, warning). The General tab's colour rows edit it; empty keeps the
    // chosen theme's own colours.
    {"MENU_COLORS", "", NULL, LIVE},
    // A font file from the fonts folder next to totk.exe (.ttf or .otf) that draws the menu; empty is
    // the built-in Roboto. The General tab lists the folder; a file the font parser cannot read
    // falls back to the built-in one (ui/menu.cpp fonts_up).
    {"MENU_FONT", "", NULL, LIVE},
    {"MAP_CLICK", "0", "0|1", LIVE},   // input.c: the left mouse button is A on the Purah Pad's map
    {"DIALOGUE_CLICK", "0", "0|1", LIVE},   // menu_cursor.c: in a dialogue box left click is B, right click A
    {"POINTER_IMAGE", "0", "0|1", LIVE},    // input_win.c / input_sdl.c: the game window's own pointer (cursor_art.c)
    // input_win.c / input_sdl.c: frees the cursor and captures it again without the settings menu; a key name or none
    {"CURSOR_KEY", "f9", NULL, LIVE},
    {"QUICKSAVE", "0", "0|1", LIVE},        // quicksave.c: one key saves (an autosave), another loads it
    // Half-Life's keys; a key name or none
    {"QUICKSAVE_KEY", "f6", NULL, LIVE},
    {"QUICKLOAD_KEY", "f7", NULL, LIVE},
    // screenshot.c: the key and gamepad combo that save the next presented frame into screenshots/ (the combo's names
    // are the bind_ pad names plus guide: "capture" is a Switch Pro Controller's Capture button)
    {"SCREENSHOT_KEY", "none", NULL, LIVE},
    {"SCREENSHOT_PAD", "guide", NULL, LIVE},
    {"SCREENSHOT_SIZE", "window", "window|game", LIVE},
    {"SCREENSHOT_CROP", "off", "off|square|4x5|9x16|4x3|21x9", LIVE},
    {"SCREENSHOT_TIMER", "0", "0..10", LIVE},
    {"SCREENSHOT_CLEAN", "1", "0|1", LIVE},
    {"SCREENSHOT_HIDE_HUD", "0", "0|1", LIVE},
    {"PAD_PHOTO_FULL", "0", "0|1", LIVE},
    {"EXIT_BUTTONS", "0", "0|1", RESTART},   // exit_buttons.c: Exit to Desktop on the System tab (patch set, 1.4.3)
    {"WALK_KEY", "none", NULL, LIVE},
    {"WALK_SCALE", "0.51", "0.2..0.9", LIVE},
    // freecam.c: the patch set of its hook (off: the game's camera code as shipped), then the combo and key that step it
    {"FREECAM_PATCH", "0", "0|1", RESTART},
    {"FREECAM_PAD", "capture", NULL, LIVE},
    {"FREECAM_KEY", "none", NULL, LIVE},
    // input.c FCH_EXIT: a combo and key that only leave the free camera, flying or locked
    {"FREECAM_CYCLE", "0", "0|1", LIVE},
    {"FREECAM_EXIT_PAD", "none", NULL, LIVE},
    {"FREECAM_EXIT_KEY", "none", NULL, LIVE},
    // freecam.c freecam_warp_request: the combo and key that teleport Link to the flying free camera
    {"FREECAM_WARP_PAD", "zl+zr+south", NULL, LIVE},
    {"FREECAM_WARP_KEY", "t", NULL, LIVE},
    // freecam.c SLOW_MUL: the button and key that slow the flying free camera down while held
    {"FREECAM_SLOW_PAD", "lstick", NULL, LIVE},
    {"FREECAM_SLOW_KEY", "lshift", NULL, LIVE},
    // input.c freecam_hotkeys_gate: the flying camera's other hotkeys
    {"FREECAM_BACK_PAD", "zl+zr+west", NULL, LIVE},
    {"FREECAM_BACK_KEY", "h", NULL, LIVE},
    {"FREECAM_UNDO_PAD", "zl+zr+east", NULL, LIVE},
    {"FREECAM_UNDO_KEY", "u", NULL, LIVE},
    {"FREECAM_PATH_ADD_PAD", "zl+zr+dpad_up", NULL, LIVE},
    {"FREECAM_PATH_ADD_KEY", "k", NULL, LIVE},
    {"FREECAM_PATH_PLAY_PAD", "zl+zr+north", NULL, LIVE},
    {"FREECAM_PATH_PLAY_KEY", "p", NULL, LIVE},
    {"FREECAM_VIEW_NEXT_PAD", "zl+zr+dpad_right", NULL, LIVE},
    {"FREECAM_VIEW_NEXT_KEY", "v", NULL, LIVE},
    {"FREECAM_VIEW_SAVE_PAD", "zl+zr+dpad_down", NULL, LIVE},
    {"FREECAM_VIEW_SAVE_KEY", "b", NULL, LIVE},
    {"FREECAM_LOCK_PAD", "zl+zr+dpad_left", NULL, LIVE},
    {"FREECAM_LOCK_KEY", "l", NULL, LIVE},
    {"FREECAM_FLIGHT_REC_PAD", "zl+zr+rstick", NULL, LIVE},
    {"FREECAM_FLIGHT_REC_KEY", "o", NULL, LIVE},
    {"FREECAM_FLIGHT_PLAY_PAD", "zl+zr+lstick", NULL, LIVE},
    {"FREECAM_FLIGHT_PLAY_KEY", "i", NULL, LIVE},
    // input.c / freecam.c: the manual HUD hide — the key and gamepad combo that hide or show the game HUD for
    // screenshots, and the auto-follow that hides it while the free camera is on (on by default)
    {"HUD_TOGGLE_AUTO", "1", "0|1", LIVE},
    // true_pause.c camera_asks: the world stands still while the free camera flies
    {"FREECAM_PAUSE", "0", "0|1", LIVE},
    {"HUD_TOGGLE_KEY", "f12", NULL, LIVE},
    {"HUD_TOGGLE_PAD", "none", NULL, LIVE},
    // input.c / first_person.c first_person_toggle: the key and gamepad combo that turn the first-person camera on
    // or off (first_person); none by default
    {"FIRST_PERSON_KEY", "none", NULL, LIVE},
    {"FIRST_PERSON_PAD", "none", NULL, LIVE},
    {"PAUSE_KEY", "none", NULL, LIVE},
    {"PAUSE_PAD", "none", NULL, LIVE},
    {"HOOD_KEY", "none", NULL, LIVE},
    {"HOOD_PAD", "none", NULL, LIVE},
    {"RAGDOLL_KEY", "none", NULL, LIVE},
    {"RAGDOLL_PAD", "none", NULL, LIVE},
    // anim_player.c: the key and combo that play the favorite animation or stop what plays, and how animations play
    {"ANIM_KEY", "none", NULL, LIVE},
    {"ANIM_PAD", "none", NULL, LIVE},
    {"ANIM_FAVORITE", "", NULL, LIVE},
    {"ANIM_LOOP", "1", "0|1", LIVE},
    {"ANIM_SPEED", "100", "10..300", LIVE},
    {"ANIM_NO_IDLE", "0", "0|1", LIVE},
    // zgw_play.c: the key and combo of the next ZGW pose, and the favorites they step through; the chest mimics (romfs.c)
    {"ZGW_POSE_KEY", "none", NULL, LIVE},
    {"ZGW_POSE_PAD", "none", NULL, LIVE},
    {"ZGW_POSES", "", NULL, LIVE},
    {"ZGW_MIMICS", "normal", "normal|fewer|more|off", RESTART},
    {"DOF_MEASURE_KEY", "f5", NULL, LIVE},
    {"DOF_MEASURE_PAD", "none", NULL, LIVE},
    // input.c / vk_itempick.c: the key and gamepad combo that step the gloss of the surface in the middle of the picture
    {"GLOSS_PICK_KEY", "none", NULL, LIVE},
    {"GLOSS_PICK_PAD", "none", NULL, LIVE},
    // input.c / vk_wlight.c: the key and gamepad combo that set down or take away a placed light
    {"WORLD_LIGHT_KEY", "f3", NULL, LIVE},
    {"WORLD_LIGHT_PAD", "none", NULL, LIVE},
    // input.c / vk_emitters.c: the key and gamepad combo that set down or take away a particle emitter
    {"EMITTER_KEY", "none", NULL, LIVE},
    {"EMITTER_PAD", "none", NULL, LIVE},
    {"ARMOR_NEXT_KEY", "f4", NULL, LIVE},
    {"ARMOR_BACK_KEY", "f2", NULL, LIVE},
    {"ARMOR_NEXT_PAD", "none", NULL, LIVE},
    {"ARMOR_BACK_PAD", "none", NULL, LIVE},
    // input.c / spawner.c: the key and gamepad combo that spawn the last spawned setup again
    {"SPAWN_AGAIN_KEY", "insert", NULL, LIVE},
    {"SPAWN_AGAIN_PAD", "none", NULL, LIVE},
    // spawner.c: how many actors one spawn makes and how far in front of Link (metres)
    {"SPAWN_COUNT", "1", NULL, LIVE},
    {"SPAWN_DISTANCE", "4", NULL, LIVE},
    {"SPAWN_SIZE", "100", NULL, LIVE},
    {"SPAWN_HEALTH", "0", NULL, LIVE},
    {"SPAWN_PLACE", "link", "link|camera|spot", LIVE},
    {"SPAWN_SPOT", "0 0 0", NULL, LIVE},
    {"SPAWN_OFFSET_RIGHT", "0", NULL, LIVE},
    {"SPAWN_OFFSET_UP", "0", NULL, LIVE},
    {"SPAWN_OFFSET_FORWARD", "0", NULL, LIVE},
    // Gameplay Tweaks
    {"GAMEPLAY_TWEAKS_ENABLED", "0", "0|1", LIVE},
    {"GAMEPLAY_ULTRAHAND_ROTATE", "1", "0|1", LIVE},
    {"GAMEPLAY_ULTRAHAND_C_AXIS", "1", "0|1", LIVE},
    {"GAMEPLAY_ULTRAHAND_DISTANCE", "1", "0|1", LIVE},
    {"GAMEPLAY_ITEM_WHEEL", "1", "0|1", LIVE},
    {"GAMEPLAY_ITEM_AD", "1", "0|1", LIVE},
    {"GAMEPLAY_MAP_ZOOM", "1", "0|1", LIVE},
    {"GAMEPLAY_MAP_ZOOM_SENSITIVITY", "1", "0.25..4", LIVE},
    {"GAMEPLAY_ROTATION_SENSITIVITY", "1", "0.25..4", LIVE},
    {"GAMEPLAY_DISTANCE_SENSITIVITY", "1", "0.25..4", LIVE},
    {"GAMEPLAY_ITEM_SENSITIVITY", "1", "0.25..4", LIVE},
    {"GAMEPLAY_WEAPON_WHEEL", "1", "0|1", LIVE},
    {"GAMEPLAY_WEAPON_SENSITIVITY", "1", "0.25..4", LIVE},
    {"MENU_LANG", "", "en|ru|pt-BR|zh-Hans|zh-Hant|de|fr|es|it|nl|ja|ko|vi", LIVE},
    // plat_font_path on Linux: 1 asks fontconfig which file draws the language, 0 keeps the fixed distribution
    // paths. A rebuild of the atlas reads it, so a change shows on the next window size or language switch.
    {"MENU_FONT_FONTCONFIG", "1", "0|1", LIVE},
    {"AMIIBO_DIR", "", NULL, LIVE},
    // The Autobuild tab (ui/autobuild_page.cpp): the folder it lists, and whether an import may hold characters.
    {"AUTOBUILD_DIR", "", NULL, LIVE},
    {"AUTOBUILD_ANY_PARTS", "0", "0|1", LIVE},
    // Discord Rich Presence (discord_rpc.c): off by default, the Game tab of the settings menu switches it.
    {"DISCORD_RPC", "0", "0|1", LIVE},
    {"DISCORD_APP_ID", "1582617832770904104", NULL, LIVE},
    {"DISCORD_IMAGE", "totk_512x512", NULL, LIVE},
    // the art key shown instead while the run plays with ZGW (discord_rpc.c)
    {"DISCORD_ZGW_IMAGE", "zgw_logo", NULL, LIVE},
    // In-game updates (update.c): off by default, as it downloads from GitHub and rebuilds the game; a start reads it.
    // The General tab switches it, and switching it on starts a download at once.
    {"AUTO_UPDATE", "0", "0|1", LIVE},
    // loadwin.c: 1 keeps the console window of a game run and shows no loading window
    {"CONSOLE", "0", "0|1", RESTART},
    // Advanced: scheduling
    {"ASYNC_PREEMPT", "1", "0|1|2", RESTART},
    {"HOST_CHECKPOINT", "1", "0|1", RESTART},
    {"REPLAY_ASYNC", "0", "0|1", RESTART},
    {"REPLAY_WORKERS", "0", "0..16", RESTART},
    {"REPLAY_CHUNKS", "0", "0..64", RESTART},
    {"REPLAY_CHUNK_DRAWS", "128", "1..100000", RESTART},
    {"REPLAY_STATE_CHECK", "0", "0|1", RESTART},
    {"REPLAY_SKEW_US", "0", "0..100000", RESTART},
    // vk_exec.c: 1 keeps a submission with fewer than 10 draws per inline uniform update in one stream; ab is on in
    // the B blocks of TOTK_AB.
    {"SKIP_DENSE_UB_CHUNKS", "1", "0|1|ab", RESTART},
    {"DEPTH_NEAR", "1", "0|1|ab", RESTART},   // vk_frame.c vk_depth_near: the near plane in the effects' depth
    // With REPLAY_ASYNC: 0 drains the replay queue at nvnMemoryPoolFinalize / nvnTextureWriteTexels as before
    // (vk_backend.c vk_be_pool_fini, vk_be_write_texels) instead of queueing the teardown or the image write.
    {"REPLAY_QUEUE_POOL_FINI", "1", "0|1", RESTART},
    {"REPLAY_QUEUE_WRITE_TEXELS", "1", "0|1", RESTART},
    {"SYNC_AHEAD", "1", "0|1|check", RESTART},
    {"SHADOW_DEFER", "1", "0|1", RESTART},
    {"FREE_CORES", "0", "0|1", RESTART},
    {"TIMER_1MS", "1", "0|1", RESTART},
    // shaders and pipelines
    {"PIPE_WAIT", "default", "default|draw", RESTART},
    {"PIPE_SKIP", "fullscreen", "strict|any|fullscreen", RESTART},
    {"PIPE_ICON_WAIT", "1", "0|1", RESTART},
    {"BARRIER_MERGE", "1", "0|1", RESTART},
    {"LIB_PREBUILD", "1", "0|1", RESTART},
    {"LIB_PREBUILD_THREADS", "", "1..64", RESTART},
    {"PIPE_PREBUILD", "1", "0|1", RESTART},
    {"PREWARM_WAIT", "0", "0|1", RESTART},
    {"PREWARM_XLATE", "", "1..64", RESTART},
    {"GPL", "1", "0|1", RESTART},
    // textures and memory
    {"ASTC", "auto", "auto|gpu|native|cpu", RESTART},
    {"MEMORY", "auto", "auto|import|mirror|verify", RESTART},
    // vk_memory.c lazy granules: 1 copies only the 64 KiB granules of a mirror the replay uses; count and poison test it
    {"MIRROR_LAZY", "0", "0|1|count|poison", RESTART},
    {"TEX_ALIAS", "1", "0|1", RESTART},
    {"TEX_VRAM_PRESSURE", "90", "0..100", RESTART},
    {"TEX_RELEASED_MIB", "256", "0..65536", RESTART},
    {"TEX_RAW", "1", "0|1", RESTART},
    {"TEX_BLOCK_MIB", "64", "0..1024", RESTART},
    {"VMA_BLOCK_MIB", "64", "0..1024", RESTART},
    {"ASTC_BC", "", "0|1", RESTART},
    {"ASTC_BAND", "1", "0|1", RESTART},
    {"ZSTD_NATIVE", "1", "0|1", RESTART},
    {"ZSTD_CHECK", "0", "0|1", RESTART},
    {"REPLACE_CHECK", "0", NULL, RESTART},   // replace.c: 1, all or names of patch sets
    {"REPLACE_CHECK_EVERY", "1", "1..1000000", RESTART},
    // crash guards: code patch sets (recomp/patches-v*.txt) over game reads that crash on stale data
    {"OPTREF_GUARD", "1", "0|1", RESTART},
    {"ABILITY_GUARD", "1", "0|1", RESTART},
    {"REPORT_GUARD", "1", "0|1", RESTART},
    {"AUTOBUILD_GUARD", "1", "0|1", RESTART},
    // render fixes
    {"LOD_GUARD", "1", "0|1", RESTART},
    {"FIX_C0", "1", "0|1", RESTART},
    {"FIX_ZERO", "1", "0|1", RESTART},
    {"DEMOTE", "", "0|1", RESTART},   // vk_pipeline.c spirv_demote: 1 on AMD's own driver, else 0
    {"BIND_SKIP", "1", "0|1", RESTART},
    {"SHADER_MEMO", "1", "0|1", RESTART},
    {"PIPE_MEMO", "1", "0|1", RESTART},
    {"MEMX", "1", "0|1|check", RESTART},
    // The group switches (GROUPS below): a member read takes its group's row when the group is unset (cfg_get)
    {"BIND_INC", "1", "0|1|check|ab", RESTART},
    {"BIND_FAST", "1", "0|1|check|ab", RESTART},
    {"DRAW_MEMO", "1", "0|1|check|ab", RESTART},
    {"USNAP_FAST", "1", "0|1|check|ab", RESTART},
    {"PIPE_KEEP", "1", "0|1|check|ab", RESTART},
    {"PROG_TRIM", "1", "0|1|check|ab", RESTART},
    {"REC_COPY", "1", "0|1|check|ab", RESTART},
    {"TEX_MEMO", "1", "0|1", RESTART},
    {"TEXCHK_PUSH", "1", "0|1|check|ab", RESTART},
    {"VB_USED", "1", "0|1", RESTART},
    {"DESC_TEMPLATE", "1", "0|1", RESTART},
    {"FEEDBACK_R32_COPY", "1", "0|1|2", RESTART},
    {"FEEDBACK_SNAP_WRITES", "1", "0|1", RESTART},
    {"FEEDBACK_SPLIT", "auto", "auto|0|1", RESTART},   // vk_exec_draw.c feedback_split_budget
    {"FEEDBACK_DEBUG", "0", "0|1", RESTART},
    {"PUSH_SKIP", "1", "0|1", RESTART},
    {"SPLIT_DRAWS", "64", "0..1000", RESTART},
    {"SPLIT_US", "1000", "0..20000", RESTART},
    // Vulkan
    {"VK_VALIDATION", "0", "0|1", RESTART},
    {"VK_DYN_VERTEX", "", "0|1", RESTART},
    {"VK_DYN_A2C", "", "0|1", RESTART},
    {"VK_SUBGROUP_PIN", "1", "0|1", RESTART},
    // diagnostics
    {"TRACE", "", NULL, RESTART},
    {"FLIGHT", "0", "0|1", RESTART},
    // problem_report.c: the last 20 s of video for a problem report (Ctrl+F8); the present picks a change up at once
    {"PROBLEM_REC", "0", "0|1", LIVE},
    {"FLIGHT_SPIKE_MS", "100", "0..60000", RESTART},
    {"WB_FENCE_LIMIT", "65536", "0..1073741824", RESTART},
    {"WB_MERGE", "1", "0|1", RESTART},
    {"WB_EXACT", "1", "0|1", RESTART},
    {"WB_FAST", "1", "0|1", RESTART},
    {"WB_GRASS_LAG", "1", "0|1", RESTART},   // vk_texture.c: previous grass cut map; 0 keeps only the newest copy
    {"WB_EAGER", "1", "0|1|check", RESTART},   // vk_texture.c: part of sync_ahead; 0 and check for comparing
    {"PASS_CRUMBS", "", "0|1", RESTART},   // vk_crumbs.c pass marks; unset: AMD GPUs only
    {"PASS_TIMES", "", NULL, RESTART},   // vk_pass_times.c: w<lo>-<hi>, GPU time per pass over those world seconds
    {"ADDR_REPORT", "0", "0|1", RESTART},   // vk_device.c GPU address map for device faults
    {"PLUGIN_TRACE", "0", "0|1", RESTART},   // plugin_init.c: the first call of each mod plugin hook entry
    {"INPUT_RECORD", "", NULL, RESTART},
    {"REFRESH_CAP", "off", NULL, RESTART},
    {"PROFILER_VIEW", "both", "options|calls|both", LIVE},
    {"DOWNSCALER", "lanczos3", "bilinear|catmull_rom|lanczos3", LIVE},
    {"SMAA", "off", "off|low|medium|high|ultra", LIVE},
    {"MSAA", "off", "off|2x|4x|8x", LIVE},
    {"MSAA_SHADING", "standard", "standard|supersample", LIVE},
    {"MSAA_DEBUG", "0", "0|1", LIVE},
    {"CEL_SHADING", "1", "0|1", LOOK},
    {"COLOR_BYPASS", "0", "0|1", LIVE},
    {"COLOR_BYPASS_KEY", "none", NULL, LIVE},
    {"COLOR_BYPASS_PAD", "none", NULL, LIVE},
    {"EFFECTS_BYPASS_KEY", "none", NULL, LIVE},   // fx_bypass.c: every picture effect off and back
    {"EFFECTS_BYPASS_PAD", "none", NULL, LIVE},
    {"COLOR_CURVE", "game", "game|filmic|agx", LOOK},
    {"COLOR_GAME_GRADE", "1", "0|1", LOOK},
    {"COLOR_OUTPUT_DEPTH", "auto", "auto|8bit|10bit", LIVE},
    {"COLOR_DITHER", "ordered", "off|ordered|triangular", LIVE},
    {"COLOR_SDR_EXPOSURE", "0", "-2..2", LOOK},
    {"COLOR_SDR_SCENE_TEMP", "0", "-50..50", LOOK},
    {"COLOR_SDR_SCENE_TINT", "0", "-50..50", LOOK},
    {"COLOR_SDR_BLACK", "0", "-10..20", LOOK},
    {"COLOR_SDR_WHITE", "100", "80..110", LOOK},
    {"COLOR_SDR_CONTRAST", "100", "50..200", LOOK},
    {"COLOR_SDR_PIVOT", "0.5", "0.3..0.7", LOOK},
    {"COLOR_SDR_SHADOWS", "0", "-50..50", LOOK},
    {"COLOR_SDR_HIGHLIGHTS", "0", "-50..50", LOOK},
    {"COLOR_SDR_SCURVE", "0", "0..100", LOOK},
    {"COLOR_SDR_GAMMA", "1", "0.5..2", LOOK},
    {"COLOR_SDR_BRIGHTNESS", "0", "-30..30", LOOK},
    {"COLOR_SDR_SATURATION", "100", "0..200", LOOK},
    {"COLOR_SDR_VIBRANCE", "0", "-100..100", LOOK},
    {"COLOR_SDR_CHROMA", "100", "0..200", LOOK},
    {"COLOR_SDR_HUE", "0", "-30..30", LOOK},
    {"COLOR_SDR_TEMP", "0", "-50..50", LOOK},
    {"COLOR_SDR_TINT", "0", "-50..50", LOOK},
    {"COLOR_SDR_GAIN_R", "1", "0.8..1.2", LOOK},
    {"COLOR_SDR_GAIN_G", "1", "0.8..1.2", LOOK},
    {"COLOR_SDR_GAIN_B", "1", "0.8..1.2", LOOK},
    {"COLOR_SDR_MONO", "0", "0|1", LOOK},
    {"COLOR_LUT", "none", NULL, LOOK},
    {"COLOR_LUT_STRENGTH", "100", "0..100", LOOK},
    {"COLOR_LUT_INTERP", "tetrahedral", "tetrahedral|trilinear", LIVE},
    {"COLOR_CLARITY", "0", "0..100", LOOK},
    {"COLOR_CLARITY_RADIUS", "3", "1..8", LOOK},
    {"COLOR_CLARITY_THRESH", "5", "0..20", LOOK},
    {"COLOR_CLARITY_LIMIT", "18", "1..18", LOOK},
    {"COLOR_AUTO_BLACK", "0", "0..100", LOOK},
    {"COLOR_AUTO_WHITE", "0", "0..100", LOOK},
    {"COLOR_AUTO_MID", "0", "0..100", LOOK},
    {"COLOR_AUTO_TIME", "0.5", "0.1..5", LOOK},
    {"COLOR_BLOOM", "0", "0..100", LOOK},
    {"COLOR_BLOOM_THRESHOLD", "33", "0..100", LOOK},
    {"COLOR_BLOOM_WIDTH", "30", "5..60", LOOK},
    {"COLOR_VIGNETTE", "0", "0..100", LOOK},
    {"COLOR_GRAIN", "0", "0..100", LOOK},
    {"COLOR_CHROMATIC", "0", "0..100", LOOK},
    {"COLOR_RED_HUE", "0", "-45..45", LOOK},
    {"COLOR_RED_SAT", "100", "0..200", LOOK},
    {"COLOR_YELLOW_HUE", "0", "-45..45", LOOK},
    {"COLOR_YELLOW_SAT", "100", "0..200", LOOK},
    {"COLOR_GREEN_HUE", "0", "-45..45", LOOK},
    {"COLOR_GREEN_SAT", "100", "0..200", LOOK},
    {"COLOR_CYAN_HUE", "0", "-45..45", LOOK},
    {"COLOR_CYAN_SAT", "100", "0..200", LOOK},
    {"COLOR_BLUE_HUE", "0", "-45..45", LOOK},
    {"COLOR_BLUE_SAT", "100", "0..200", LOOK},
    {"COLOR_MAGENTA_HUE", "0", "-45..45", LOOK},
    {"COLOR_MAGENTA_SAT", "100", "0..200", LOOK},
    {"COLOR_SPLIT_SHADOWS", "0", "0..100", LOOK},
    {"COLOR_SPLIT_SHADOW_HUE", "220", "0..360", LOOK},
    {"COLOR_SPLIT_HIGHLIGHTS", "0", "0..100", LOOK},
    {"COLOR_SPLIT_HIGHLIGHT_HUE", "40", "0..360", LOOK},
    {"COLOR_SPLIT_BALANCE", "0", "-100..100", LOOK},
    {"COLOR_FADE", "0", "0..100", LOOK},
    {"COLOR_HDR_EXPOSURE", "0", "-2..2", LOOK},
    {"COLOR_HDR_TEMP", "0", "-50..50", LOOK},
    {"COLOR_HDR_TINT", "0", "-50..50", LOOK},
    {"COLOR_HDR_CONTRAST", "100", "50..200", LOOK},
    {"COLOR_HDR_PIVOT", "0.5", "0.3..0.7", LOOK},
    {"COLOR_HDR_GAMMA", "1", "0.5..2", LOOK},
    {"COLOR_HDR_SATURATION", "100", "0..200", LOOK},
    {"COLOR_HDR_VIBRANCE", "0", "-100..100", LOOK},
    {"COLOR_HDR_CHROMA", "100", "0..200", LOOK},
    {"COLOR_HDR_HUE", "0", "-30..30", LOOK},
    {"COLOR_HDR_GAIN_R", "1", "0.8..1.2", LOOK},
    {"COLOR_HDR_GAIN_G", "1", "0.8..1.2", LOOK},
    {"COLOR_HDR_GAIN_B", "1", "0.8..1.2", LOOK},
    {"COLOR_HDR_MONO", "0", "0|1", LOOK},
    {"GTAO_QUALITY", "off", "off|low|medium|high|ultra", LOOK},
    {"GTAO_STRENGTH", "100", "0..200", LOOK},
    {"GTAO_RADIUS", "1.5", "0.2..4.0", LOOK},
    {"GTAO_DEBUG", "0", "0|1", LIVE},
    {"GAME_AO", "100", "0..100", LOOK},
    {"SSR_QUALITY", "off", "off|low|medium|high", LOOK},
    {"SSR_STRENGTH", "65", "0..100", LOOK},
    {"SSGI_QUALITY", "off", "off|low|medium|high", LOOK},
    {"SSGI_BOUNCE", "100", "0..200", LOOK},
    {"SSRT_DEBUG", "0", "0..4", LIVE},
    {"SUN_SHAFTS", "0", "0..100", LOOK},
    {"HIDE_LENS_FLARE", "0", "0|1", LOOK},   // lens_flare.c: the patch set hide_lens_flare, switched live
    {"LENS_FLARE", "100", "0..300", LOOK},   // world_tune.c: the patch set lens_flare multiplies its brightness
    // scenery.c: the environment packs romfs.c serves at start (fog, bloom, light, clouds); 100 / 1 / 0 = the game's own
    {"SCENERY_SKY_FOG", "100", "25..400", RESTART},
    {"SCENERY_CAVE_FOG", "100", "0..300", RESTART},
    {"SCENERY_INDOOR_FOG", "1", "0|1", RESTART},
    {"SCENERY_BLOOM", "100", "0..300", RESTART},
    {"SCENERY_DAY_LIGHT", "100", "50..200", RESTART},
    {"SCENERY_NIGHT_LIGHT", "100", "10..200", RESTART},
    {"SCENERY_CAVE_LIGHT", "100", "10..200", RESTART},
    {"SCENERY_GLOW", "100", "25..300", RESTART},
    {"SCENERY_GLOW_REACH", "100", "50..400", RESTART},
    {"SCENERY_CLOUD_DENSITY", "100", "25..400", RESTART},
    {"SCENERY_CLOUD_OPACITY", "100", "0..350", RESTART},
    {"SCENERY_CLOUD_SIZE", "100", "25..400", RESTART},
    {"SCENERY_CLOUD_SPEED", "100", "0..400", RESTART},
    {"SCENERY_CLOUD_HIGH", "0", "0|1", RESTART},
    {"SCENERY_SKY_BIOMES", "0", "0|1", RESTART},
    {"SHAFTS_DEBUG", "0", "0..2", LIVE},
    {"MOTION_BLUR", "0", "0..100", LOOK},
    {"MOTION_BLUR_DEBUG", "0", "0..1", LIVE},
    {"MOTION_BLUR_OBJECTS", "0", "0|1", LOOK},
    {"AUTO_EXPOSURE", "0", "0..100", LOOK},
    {"AUTO_EXPOSURE_TIME", "1.5", "0.1..20", LOOK},
    {"AUTO_EXPOSURE_DARKEN", "2", "0..6", LOOK},
    {"AUTO_EXPOSURE_BRIGHTEN", "1.5", "0..6", LOOK},
    {"DEPTH_COLOR", "0", "0..100", LOOK},
    {"DEPTH_COLOR_RANGE", "5", "0..500", LOOK},
    {"DEPTH_COLOR_BLEND", "5", "0..500", LOOK},
    {"DEPTH_COLOR_DARKEN", "0", "0..100", LOOK},
    {"DEPTH_FOG", "0", "0..100", LOOK},
    {"DEPTH_FOG_START", "20", "0..5000", LOOK},
    {"DEPTH_FOG_END", "200", "0..10000", LOOK},
    {"DEPTH_FOG_CUTOFF", "0", "0|1", LOOK},
    {"DEPTH_FOG_FOCUS", "0", "0|1", LOOK},
    {"DEPTH_FOG_COLOR", "#B8C4D0", NULL, LOOK},
    {"DEPTH_VIEW", "off", "off|distance|ranges", LIVE},
    {"WATERCOLOR", "0", "0..16", LOOK},
    {"WATERCOLOR_EDGES", "50", "0..100", LOOK},
    {"SCENE_SHARPEN", "0", "0..100", LOOK},
    {"LIGHT_BEAMS", "0", "0..100", LOOK},
    {"LIGHT_BEAMS_DEBUG", "0", "0..2", LIVE},
    // vk_wet.c: wet surfaces in the rain
    {"WET_SURFACES", "0", "0..100", LOOK},
    {"WET_PUDDLES", "60", "0..100", LOOK},
    {"WET_ALWAYS", "0", "0..100", LOOK},
    {"WET_DEBUG", "0", "0..2", LIVE},
    // vk_water.c: realistic water
    {"WATER_WAVES", "0", "0..100", LOOK},
    {"WATER_CLARITY", "0", "0..100", LOOK},
    {"WATER_TINT", "0", "0..100", LOOK},
    {"WATER_TINT_COLOR", "turquoise", "turquoise|blue|green|brown|violet|red", LOOK},
    {"WATER_CAUSTICS", "0", "0..100", LOOK},
    {"WATER_RAIN", "0", "0..100", LOOK},
    {"WATER_FOAM", "0", "0..100", LOOK},
    {"WATER_GLOW", "0", "0..100", LOOK},
    {"WATER_DEBUG", "0", "0..3", LIVE},
    // vk_skycolor.c: percent; 0 = the game's own cloud shadows
    {"CLOUD_SHADOWS", "0", "0..150", LOOK},
    // vk_skycolor.c: percent, and degrees of hue (0 red, 120 green, 240 blue)
    {"ENV_BRIGHTNESS", "100", "0..400", LOOK},
    {"ENV_HUE", "30", "0..360", LOOK},
    {"ENV_SATURATION", "100", "0..300", LOOK},
    {"ENV_TINT", "0", "0..100", LOOK},
    {"SKY_BRIGHTNESS", "100", "0..400", LOOK},
    {"SKY_HUE", "210", "0..360", LOOK},
    {"SKY_SATURATION", "100", "0..300", LOOK},
    {"SKY_TINT", "0", "0..100", LOOK},
    // vk_vfog.c: the volumetric fog. Percent, metres, degrees of hue
    {"VFOG", "0", "0..100", LOOK},
    {"VFOG_DEBUG", "0", "0..2", LIVE},
    {"VFOG_HEIGHT", "30", "2..300", LOOK},
    {"VFOG_HUE", "210", "0..360", LOOK},
    {"VFOG_LAMPS", "100", "0..300", LIVE},
    {"VFOG_START", "0", "0..200", LOOK},
    {"VFOG_SUN", "100", "0..300", LOOK},
    {"VFOG_TINT", "0", "0..100", LOOK},
    // vk_wlight.c: the placed lights. All but the first two are the look of the light selected in the menu, or of the
    // next one placed. The colour: #RRGGBB, or a name an older version had (vk_wlight_color)
    {"WORLD_LIGHTS", "1", "0|1", LIVE},
    {"WORLD_LIGHTS_DEBUG", "0", "0..1", LIVE},
    {"WORLD_LIGHT_BRIGHTNESS", "100", "5..1000", LIVE},
    {"WORLD_LIGHT_COLOR", "#FFE5BF", NULL, LIVE},
    {"WORLD_LIGHT_RADIUS", "10", "1..100", LIVE},
    {"WORLD_LIGHT_SHADOWS", "1", "0|1", LIVE},
    {"WORLD_LIGHT_SHAPE", "lamp", "lamp|spot", LIVE},
    {"WORLD_LIGHT_AIM", "camera", "camera|down|character|keep", LIVE},
    {"WORLD_LIGHT_HEADING", "0", "0..360", LIVE},
    {"WORLD_LIGHT_TILT", "-90", "-90..90", LIVE},
    {"WORLD_LIGHT_CONE", "60", "5..170", LIVE},
    {"WORLD_LIGHT_SOFTNESS", "40", "0..100", LIVE},
    {"WORLD_LIGHT_FOLLOW", "0", "0|1", LIVE},
    {"WORLD_LIGHT_GLOW", "1", "0|1", LIVE},
    // vk_particles.c: the amounts of each kind, percent (0 = that kind is off), and when they show
    {"PARTICLES_WHEN", "auto", "auto|always", LIVE},
    {"PARTICLES_FIREFLIES", "0", "0..200", LOOK},
    {"PARTICLES_BUTTERFLIES", "0", "0..200", LOOK},
    {"PARTICLES_LEAVES", "0", "0..200", LOOK},
    {"PARTICLES_ASH", "0", "0..200", LOOK},
    {"PARTICLES_SNOW", "0", "0..200", LOOK},
    {"RAIN_LENS", "0", "0..200", LOOK},    // vk_rain_lens.c
    {"RAIN_DRIPS", "0", "0..200", LOOK},
    // vk_emitters.c: the placed emitters. Kind, amount and reach are those of the next one placed
    {"EMITTERS", "0", "0|1", LIVE},
    {"EMITTER_KIND", "fireflies", "fireflies|butterflies|leaves|embers|snow|sparkles", LIVE},
    {"EMITTER_AMOUNT", "100", "10..300", LIVE},
    {"EMITTER_RADIUS", "4", "1..20", LIVE},
    // vk_eyelight.c: the catchlight's strength (0 = the pass is off), the floor and the sky reflection, percent
    {"EYE_LIGHT", "0", "0..200", LOOK},
    {"EYE_LIGHT_FLOOR", "125", "0..200", LOOK},
    {"EYE_LIGHT_SKY", "0", "0..200", LOOK},
    {"EYE_LIGHT_DEBUG", "0", "0..2", LIVE},
    // Both live: ray tracing set up at start changes its parts at once; turning it on from off waits for a restart,
    // which the menu says on the row (ui/menu.cpp tab_lighting)
    {"RT_PRESET", "off", "off|low|medium|high|custom", LIVE},
    {"HWRT", "off", "off|rtao|shadows|both", LIVE},
    {"HWRT_STRENGTH", "100", "0..150", LOOK},
    {"HWRT_SOFTNESS", "35", "0..100", LOOK},
    {"HWRT_DEBUG", "0", "0..29", LIVE},
    {"HWRT_TEMPORAL", "1", "0|1", LIVE},
    {"HWRT_SUNLIGHT", "1", "0|1", LIVE},
    {"HWRT_LIGHTS", "1", "0|1", LIVE},
    {"HWRT_CHARS", "0", "0|1", LIVE},
    {"HWRT_SKY", "60", "0..100", LOOK},
    {"HWRT_GI", "0", "0|1", LIVE},
    {"HWRT_SHADOW_DIST", "60", "20..150", LIVE},
    {"HWRT_CASTERS", "0", "0|1", LIVE},
    {"HWRT_CASCADES", "15", "0..15", LIVE},
    {"RTGI", "0", "0..300", LIVE},
    {"RT_STATIC_CACHE", "0", "0|1", LIVE},
    {"RT_ALPHA_TEST", "1", "0|1", LIVE},
    {"RT_ALPHA_CUT", "50", "0..100", LIVE},
    {"RT_MV", "1", "0|1", LIVE},
    {"UI_LAYOUT", "", NULL, LIVE},
    {"MOVE_SPEED_SITES", "0", "0|1", LIVE},     // switched by movement.c while a speed is not 1
    {"STAMINA_COST_SITES", "0", "0|1", LIVE},   // switched by movement.c while a stamina setting is not the game's
    {"RAGDOLL_SITES", "0", "0|1", LIVE},     // switched by ragdoll.c at the first press
    {"ANIM_SITES", "0", "0|1", LIVE},        // switched by anim_player.c at the first animation, by actor_walk.c at the first walk
    {"UI_LAYOUT_SITES", "0", "0|1", LIVE},   // switched by ui_layout.c while UI_LAYOUT moves a panel
    {"INV_CAM", "0", "0|1", LIVE},
    {"INV_CAM_TRANSITION_MS", "350", "0..2000", LIVE},
    {"INV_CAM_AUTO", "0", "0|1", LIVE},
    {"INV_CAM_HOVER_DELAY", "10", "0..60", LIVE},
    {"INV_CAM_HEAD_ZOOM", "100", "50..200", LIVE},
    {"INV_CAM_HEAD_HEIGHT", "0", "-40..40", LIVE},
    {"INV_CAM_BODY_ZOOM", "100", "50..200", LIVE},
    {"INV_CAM_BODY_HEIGHT", "0", "-40..40", LIVE},
    {"INV_CAM_LEGS_ZOOM", "100", "50..200", LIVE},
    {"INV_CAM_LEGS_HEIGHT", "0", "-40..40", LIVE},
    {"INV_CAM_DEMO", "0", "0..60000", LIVE},
    {"FIRST_PERSON", "0", "0|1", LIVE},
    {"FIRST_PERSON_FOV", "75", "0..115", LIVE},
    {"FIRST_PERSON_HEIGHT", "8", "-40..40", LIVE},
    {"FIRST_PERSON_FORWARD", "10", "-25..40", LIVE},
    {"FIRST_PERSON_HIDE_PLAYER", "1", "0|1", LIVE},
    {"FIRST_PERSON_VIEW", "camera", "camera|facing|head", LIVE},
    {"FIRST_PERSON_FOLLOW_MS", "600", "100..3000", LIVE},
    {"FREECAM_ROLL", "0", "-180..180", LIVE},
    {"FREECAM_FOV", "0", "0..120", LIVE},
    {"FREECAM_SMOOTH", "35", "0..95", LIVE},
    {"FREECAM_MOVE_SPEED", "100", "10..500", LIVE},
    {"FREECAM_TURN_SPEED", "100", "10..300", LIVE},
    {"FREECAM_INVERT_Y", "0", "0|1", LIVE},
    {"FREECAM_ORBIT", "0", "0|1", LIVE},
    {"FREECAM_HIDE_HUD", "off", "off|freecam|always", LIVE},
    {"FREECAM_ORBIT_SPEED", "0", "-90..90", LIVE},
    {"FREECAM_FOLLOW", "0", "0|1", LIVE},
    {"FREECAM_LOOK_AT", "0", "0|1", LIVE},
    // photo_look.c: the player looks at the free camera with the eyes
    {"FREECAM_PLAYER_LOOK", "off", "off|eyes|head", LIVE},
    {"FREECAM_LEVEL_FLIGHT", "0", "0|1", LIVE},
    {"FREECAM_DOLLY_ZOOM", "0", "0|1", LIVE},
    {"FREECAM_SWAY", "0", "0..100", LIVE},
    {"FREECAM_GUIDES", "off", "off|thirds|golden|cross", LIVE},
    {"FREECAM_PHOTO_BUTTONS", "1", "0|1", LIVE},
    {"FREECAM_TIME_SCALE", "100", "15..200", LIVE},
    {"FREECAM_TIME_SCOPE", "freecam", "freecam|always", LIVE},
    {"MENU_CAM", "0", "0|1", LIVE},          // menu_cam.c: the camera while the settings menu is open in play
    {"MENU_CAM_SIDE", "0.5", "-3..3", LIVE},
    {"MENU_CAM_HEIGHT", "0", "-2..3", LIVE},
    {"MENU_CAM_DISTANCE", "2.3", "-8..8", LIVE},
    {"MENU_CAM_FOV", "30", "10..100", LIVE},
    {"MENU_CAM_BLUR", "0", "0..100", LIVE},
    {"MENU_CAM_HIDE_HUD", "1", "0|1", LIVE},
    {"FREECAM_PATH_DURATION", "10", "2..120", LIVE},
    {"FREECAM_PATH_LOOP", "0", "0|1", LIVE},
    {"FREECAM_PATH_EASE", "1", "0|1", LIVE},
    {"FREECAM_PATH_EVEN", "1", "0|1", LIVE},
    {"FREECAM_PATH_END", "fly", "fly|hold|game", LIVE},
    {"FREECAM_PATH_LOCK", "off", "off|root|link", LIVE},
    {"FREECAM_PATH_DRAW", "0", "0|1", LIVE},
    {"FREECAM_PATH_BAR", "0", "0|1", LIVE},
    {"FREECAM_WALLS", "0", "0|1", LIVE},          // freecam_more.inc
    {"FREECAM_READOUT", "0", "0|1", LIVE},
    {"FREECAM_AIM_HEIGHT", "0", "-2..5", LIVE},
    {"FREECAM_FLIGHT_SMOOTH", "0", "0..2", LIVE},
    {"DOF_ENABLE", "off", "off|freecam|always", LOOK},
    {"DOF_STYLE", "disc", "disc|gaussian|hex|anamorphic|ring", LOOK},
    {"DOF_FOCUS_MODE", "auto", "auto|manual|link", LOOK},
    {"DOF_FOCUS_DIST", "8", "0.5..200", LOOK},
    {"DOF_APERTURE", "2.8", "1.4..16", LOOK},
    {"DOF_MAX_BLUR", "16", "4..32", LOOK},
    {"DOF_NEAR_BLUR", "100", "0..100", LOOK},
    {"DOF_BOKEH_GAIN", "35", "0..100", LOOK},
    {"CHEAT_ARROWS", "0", "0|1", LIVE},
    {"DREAM_HOME", "0", "0|1", RESTART},
    {"RANDOM_ENEMIES", "0", "0|1", RESTART},
    {"RANDOM_BOSSES", "0", "0|1", RESTART},
    {"RANDOM_ITEMS", "0", "0|1", RESTART},
    {"RANDOM_WEAPONS", "0", "0|1", RESTART},
    {"RANDOM_SIZES", "0", "0|1", RESTART},
    {"RANDOM_SEED", "1", NULL, RESTART},
    {"ULTRAHAND_PARTS", "1", "0|1", LIVE},
    {"FREE_AUTOBUILD", "0", "0|1", LIVE},
    {"AUTOBUILD_NORMAL_LOOK", "0", "0|1", LIVE},   // parts made from Zonaite without the green look
    // Inventory+ (INVENTORY_MEMBERS below): one switch over the inventory options; on keeps each one's own value
    {"INVENTORY_PLUS", "1", "0|1", LIVE},
    {"DURABILITY_NUMBERS", "0", "0|1", LIVE},
    {"ARMOR_BROWSER", "0", "0|1", LIVE},
    {"DURABILITY_MULT", "1", "1..10", LIVE},   // durability_mult.c: weapons wear N times slower; 1 the game's wear
    {"FUSE_HIDE_WEAPON", "0", "0|1", LIVE},   // fuse_hide.c: what is fused to it is not drawn
    {"FUSE_HIDE_SHIELD", "0", "0|1", LIVE},
    {"DURABILITY_HUD", "0", "0|1", LIVE},   // ui/game_hud.cpp gear_draw
    {"STAMINA_BAR", "0", "0|bar|number|both", LIVE},   // ui/game_hud.cpp stamina_draw
    {"DAMAGE_METER", "0", "0|1", LIVE},   // damage_meter.c
    {"ENEMY_HEALTH", "0", "0|bar|number|both", LIVE},   // ui/game_hud.cpp health_draw
    {"ENEMY_HEALTH_RANGE", "40", "10..150", LIVE},
    {"ACTOR_WATCHER", "0", "0|1", LIVE},   // ui/actor_page.cpp
    {"AUTO_ATTACH", "0", "0|1", LIVE},   // auto_attach.c: the last material goes on the next arrow
    {"ARMOR_PREVIEW", "0", "0|1", LIVE},
    {"ARMOR_SETS", "0", "0|1", LIVE},
    // ui/outfits_page.cpp: what an outfit's code or card carries beside the pieces, and the name under it
    {"OUTFIT_DYES", "1", "0|1", LIVE},
    {"OUTFIT_COLORS", "1", "0|1", LIVE},
    {"OUTFIT_CREATOR", "", NULL, LIVE},
    {"FULL_SET_BONUS", "0", "0|star1|any", RESTART},
    {"MAP_TRAVEL", "0", "0|1", LIVE},   // map_travel.c: left stick click + A on a map stamp or pin travels there
    {"MAP_TRAVEL_DEBUG", "0", "0|1", LIVE},   // map_travel.c: logs each A on the map with the hovered icon's type
    {"MAP_ZGW_CHESTS", "0", "0|1", LIVE},   // map_chests.c: ZGW's opened chests drawn on the game's map
    {"DESCEND", "1", "0|1", LIVE},   // the built-in Descend (QOL tab; menu.cpp qol_apply, mods_exefs.c descend_apply)
    {"DESCEND_OWN", "0", "0|1", RESTART},   // the port's own Descend, in development (descend.c descend_init)
    {"HIDE_DIALOGUE_HINT", "0", "0|1", RESTART},
    // romfs.c layout_edit_overlay (hud_elements.h): single HUD elements hidden in the served UI layout archive
    {"HUD_HIDE_CLOCK", "0", "0|1", RESTART},
    {"HUD_HIDE_WEATHER", "0", "0|1", RESTART},
    {"HUD_HIDE_MINIMAP", "0", "0|1", RESTART},
    {"HUD_HIDE_NOISE", "0", "0|1", RESTART},
    {"HUD_HIDE_SENSOR", "0", "0|1", RESTART},
    {"HUD_HIDE_HEARTS", "0", "0|1", RESTART},
    {"HUD_HIDE_TEMPERATURE", "0", "0|1", RESTART},
    {"HUD_HIDE_GEAR", "0", "0|1", RESTART},
    {"HUD_HIDE_ABILITY", "0", "0|1", RESTART},
    {"QUICK_TRAVEL", "0", "0|1", RESTART},   // quick_travel.c: the fast travel events romfs.c serves at start
    {"HUD_HIDE_COUNTER", "0", "0|1", RESTART},
    {"HUD_HIDE_PICKUP", "0", "0|1", RESTART},
    {"HIDE_RUPEE_POPUP", "0", "0|1", LIVE},   // gfx_present.c popup_sets_live: the patch sets of these names
    {"HIDE_POE_POPUP", "0", "0|1", LIVE},
    {"FAST_QUICK_MENU", "0", "0|1", RESTART},   // romfs.c: the quick menus' Sequence modules (tools/fast_quick_menu.py)
    {"HIDE_ITEM_SPARKLE", "0", "0|1", RESTART},   // sound_mutes.c item_sparkle_build: the effect-link table romfs.c serves
    {"COORDS", "0", "0|1", LIVE},
    {"COORDS_FEED", "0", "0|1", LIVE},
    {"SAVE_BACKUPS", "3", "1..50", LIVE},        // fs_host.c save_backups_limit
    {"SAVE_BOOT_BACKUPS", "10", "0..50", LIVE},   // fs_host.c save_boot_backups_limit (0 turns boot snapshots off)
    {"LOD_BIAS", "0", "-1..1", LIVE},
    {"CHEAT_HEALTH", "0", "0|1", LIVE},
    {"CHEAT_DURABILITY", "0", "0|1", LIVE},
    {"CHEAT_STAMINA", "0", "0|1", LIVE},
    {"CHEAT_ZONAI", "0", "0|1", LIVE},
    {"CHEAT_FOOD", "0", "0|1", LIVE},
    {"CHEAT_FREE_SHOPPING", "0", "0|1", LIVE},
    {"CHEAT_BATTERY", "0", "0|1", LIVE},
    // player_cheats.c, the Cheats tab's Link and enemies group; CHEAT_DAMAGE 0 is the game's own too, as before it was a slider
    {"CHEAT_DAMAGE", "1", "0..100", LIVE},
    {"DAMAGE_TAKEN", "1", "0..10", LIVE},
    {"HEALTH_REGEN", "0", "0..40", LIVE},          // quarter hearts a second
    {"HEALTH_REGEN_DELAY", "5", "0..60", LIVE},    // seconds since the last hit
    {"DROP_COPIES", "0", "0..20", LIVE},
    {"CHEAT_FALL_DAMAGE", "0", "0|1", LIVE},
    {"CHEAT_PICKUP", "0", "0|2|4|8", LIVE},
    {"CHEAT_STEALTH", "0", "0|1", LIVE},
    {"CHEAT_AMIIBO", "0", "0|1", LIVE},
    {"CHEAT_AMIIBO_DROPS", "0", "0|1|2", LIVE},
    {"CHEAT_TIMESTOP", "0", "0|1", LIVE},
    {"CHEAT_HORSE_STAMINA", "0", "0|1", LIVE},
    {"CHEAT_TEMPERATURE", "0", "0|1", LIVE},
    {"CHEAT_GLOOM", "0", "0|1", LIVE},
    {"CHEAT_SAGE_CD", "0", "0|1", LIVE},
    {"CHEAT_WEAPON_CHARGE", "0", "0|1", LIVE},
    {"CHEAT_BOW_CHARGE", "0", "0|1", LIVE},
    {"CHEAT_QUICKFIRE", "0", "0|1", LIVE},
    {"CHEAT_SWORD_BEAM", "0", "0|1", LIVE},
    {"CHEAT_NO_SLIP", "0", "0|1", LIVE},
    {"CHEAT_DIVE_BOOST", "0", "0|1", LIVE},
    {"CHEAT_JUMP_HIGHER", "0", "0|1", LIVE},
    {"CHEAT_ALWAYS_RUN", "0", "0|1", LIVE},
    {"CHEAT_ZONAI_DURATION", "0", "0|1", LIVE},
    {"CHEAT_BUFF_TIMER", "0", "0|1", LIVE},
    {"CHEAT_FREE_UPGRADES", "0", "0|1", LIVE},
    {"CHEAT_SHOW_SHRINES", "0", "0|1", LIVE},
    {"CHEAT_SHOW_KOROKS", "0", "0|1", LIVE},
    {"CHEAT_ZONAI_LIMIT", "0", "0|1", LIVE},
    {"CHEAT_BLOOD_MOON", "0", "0|1", LIVE},
    {"CHEAT_SHIELD_SURF", "0", "0|1", LIVE},
    {"CHEAT_MASK", "0", "0|1", LIVE},
    {"CHEAT_ANIMALS", "0", "0|1", LIVE},   // animals_calm.c
    {"CHEAT_FAIRIES", "0", "0|1", LIVE},
    {"CHEAT_NO_FAIRY", "0", "0|1", LIVE},
    {"CHEAT_ARROW_MATERIALS", "0", "0|1", LIVE},
    {"CHEAT_ATTACK_SPEED", "0", "0|1.5|2", LIVE},
    {"CHEAT_DAY_LENGTH", "0", "0|2|3|4|1/2|1/5|1/10|1/30", LIVE},
    // movement.c, the Cheats page's Movement and Stamina groups: multipliers of the game's own value
    {"SPEED_WALK", "1", "0.25..5", LIVE},
    {"SPEED_RUN", "1", "0.25..5", LIVE},
    {"SPEED_CLIMB", "1", "0.25..5", LIVE},    // an older cheat_climb_speed = 1 is read as 2.5 (migrate)
    {"SPEED_SWIM", "1", "0.25..5", LIVE},     // an older cheat_swim_speed = 1 is read as 3
    {"SPEED_GLIDER", "1", "0.25..10", LIVE},  // an older cheat_glider = 1.5, 2 or 3 is read as 4.3, 5.7 or 8.6
    {"MOON_JUMP", "off", "off|x|y|b|l|r|zl|zr|lclick|rclick", LIVE},   // the button to hold
    {"MOON_JUMP_SPEED", "10", "1..50", LIVE},   // metres per second
    {"GRAVITY_LINK", "1", "0..5", LIVE},
    {"GRAVITY_WORLD", "1", "0..5", LIVE},
    {"GLIDER_FLOAT", "0", "0|1", LIVE},
    {"LINK_SIZE", "1", "0.2..5", LIVE},
    {"STAMINA_DRAIN", "1", "0..5", LIVE},
    {"STAMINA_RECOVERY", "1", "0..5", LIVE},
    {"STAMINA_FREE_SPRINT", "0", "0|1", LIVE},
    {"STAMINA_FREE_GLIDE", "0", "0|1", LIVE},
    {"STAMINA_FREE_CLIMB", "0", "0|1", LIVE},
    {"STAMINA_FREE_SWIM", "0", "0|1", LIVE},
    // world_env.c, the Cheats tab's World group: an hour held (or the clock held where it is), a forced weather, the
    // Blood Moon's sky palette in percent (only its look; the event is not started)
    // look_presets.c: the preset of each part of the world (a file name of look-presets/ without .txt, "none"), when
    // the day and the night start, and how long a change takes
    {"LOOK_AUTO", "0", "0|1", LIVE},
    {"LOOK_FALLBACK", "none", NULL, LIVE},
    {"LOOK_DAY", "none", NULL, LIVE},
    {"LOOK_NIGHT", "none", NULL, LIVE},
    {"LOOK_SKY", "none", NULL, LIVE},
    {"LOOK_DEPTHS", "none", NULL, LIVE},
    {"LOOK_CAVE", "none", NULL, LIVE},
    {"LOOK_SHRINE", "none", NULL, LIVE},
    {"LOOK_DAY_START", "06:00", NULL, LIVE},
    {"LOOK_NIGHT_START", "19:00", NULL, LIVE},
    {"LOOK_FADE", "30", "0..180", LIVE},
    {"LOOK_AREA_FADE", "2", "0..10", LIVE},
    {"LOOK_WEATHER", "0", "0|1", LIVE},
    {"WORLD_TIME", "game", "game|hold|0|1|2|3|4|5|6|7|8|9|10|11|12|13|14|15|16|17|18|19|20|21|22|23", LIVE},
    {"WORLD_TIME_MIN", "0", "0..59", LIVE},
    {"WORLD_WEATHER", "game", "game|clear|cloudy|rain|heavy_rain|snow|heavy_snow|thunderstorm|thunder_rain|sunshower", LOOK_WX},
    {"WORLD_CLIMATE", "game", "game|hyrule_field|north_hyrule|hebra|tabanta|snowfield|gerudo_desert|gerudo_highlands|gerudo_snow|eldin|death_mountain|akkala|lanayru|hateno|faron|south_necluda|dark_woods|lost_woods|korok_forest|sky_islands|hebra_sky|gerudo_sky|depths", LOOK_WX},
    {"WORLD_CLOUDS", "0", "0..20", LOOK_WX},
    {"WORLD_BLOOD_SKY", "0", "0..100", LOOK_WX},
    {"MENU_SPLIT", "0.58", "0.30..0.80", LIVE},
    {"TEX_HEAP_EXTRA_MB", "0", "0..16384", RESTART},
};

static int is_known(const char *key) {
    for (size_t i = 0; i < sizeof known / sizeof *known; i++)
        if (!strcmp(known[i], key)) return 1;
    return !strncmp(key, "CHEAT_", 6);   // cheats.c and the cheat patch sets (tools/cheats.py)
}

static void clear(void) {
    for (int i = 0; i < n_entries; i++) free(entries[i].key), free(entries[i].value);
    n_entries = 0;
}

static char *trim(char *s) {
    while (*s == ' ' || *s == '\t') s++;
    char *e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r')) *--e = 0;
    return s;
}

// The upper-case key without the prefix, in place.
static char *norm_key(char *key) {
    for (char *p = key; *p; p++) *p = (char)toupper((unsigned char)*p);
    return strncmp(key, PREFIX, PREFIX_LEN) ? key : key + PREFIX_LEN;
}

static void add(char *key, char *value, int line) {
    key = norm_key(key);
    size_t vl = strlen(value);
    if (vl >= 2 && value[0] == '"' && value[vl - 1] == '"') value[vl - 1] = 0, value++;
    if (!*key) return;
    if (!is_known(key)) rt_log("cfg: totk.ini line %d: unknown key '%s'", line, key);
    if (!*value) return;   // "key =" leaves the setting at its default
    for (int i = 0; i < n_entries; i++)
        if (!strcmp(entries[i].key, key)) {   // a repeated key: the later line wins
            free(entries[i].value);
            entries[i].value = strdup(value);
            return;
        }
    if (n_entries == CFG_MAX_KEYS) return;
    entries[n_entries++] = (CfgEntry){strdup(key), strdup(value), 0, 0};
}

// 0.1.9 had the Xbox prompts as a pad layout: pad_layout = xbox_prompts is pad_layout = nintendo with prompts = xbox.
// Read as those two, which the menu shows and the next cfg_save writes; a prompts line of the file's own wins. The
// value still works from the environment (input_pad_layout_pick, input_prompts_pick).
static void migrate_pad_layout(void) {
    CfgEntry *layout = NULL, *prompts = NULL;
    for (int i = 0; i < n_entries; i++) {
        if (!strcmp(entries[i].key, "PAD_LAYOUT")) layout = &entries[i];
        if (!strcmp(entries[i].key, "PROMPTS")) prompts = &entries[i];
    }
    if (!layout || strcasecmp(layout->value, "xbox_prompts")) return;
    free(layout->value);
    layout->value = strdup("nintendo");
    layout->dirty = 1;
    if (!prompts && n_entries < CFG_MAX_KEYS) entries[n_entries++] = (CfgEntry){strdup("PROMPTS"), strdup("xbox"), 1, 0};
    rt_log("cfg: totk.ini pad_layout = xbox_prompts is read as pad_layout = nintendo and prompts = %s",
           prompts ? prompts->value : "xbox");
}

// Up to 1.8.0 the climbing, swimming and glider speeds were cheats with fixed steps: cheat_climb_speed = 1 played 2.5
// times the speed, cheat_swim_speed = 1 three times. cheat_glider = 1.5, 2 or 3 was the distance of a step (the game's is
// 0.35), so 4.3, 5.7 or 8.6 times the speed. Read as the free multipliers
// that took their place (movement.c), which the next cfg_save writes in the old line's stead; a line of the new
// setting wins.
static void migrate_speeds(void) {
    static const struct { const char *on, *old, *now; } moved[] = {   // on: what "1" stood for, NULL for a step
        {"2.5", "CHEAT_CLIMB_SPEED", "SPEED_CLIMB"}, {"3", "CHEAT_SWIM_SPEED", "SPEED_SWIM"}, {NULL, "CHEAT_GLIDER", "SPEED_GLIDER"}};
    for (size_t m = 0; m < sizeof moved / sizeof *moved; m++) {
        CfgEntry *was = NULL, *now = NULL;
        for (int i = 0; i < n_entries; i++) {
            if (!strcmp(entries[i].key, moved[m].old)) was = &entries[i];
            if (!strcmp(entries[i].key, moved[m].now)) now = &entries[i];
        }
        if (!was || !was->value) continue;
        double v = strtod(was->value, NULL);
        char times[16];
        snprintf(times, sizeof times, "%.1f", v / 0.35 < 10 ? v / 0.35 : 10.0);
        const char *to = !(v > 0) ? NULL : moved[m].on ? moved[m].on : times;
        if (to && !now && n_entries < CFG_MAX_KEYS) {
            entries[n_entries++] = (CfgEntry){strdup(moved[m].now), strdup(to), 1, 0};
            rt_log("cfg: totk.ini %s = %s is read as %s = %s", moved[m].old, was->value, moved[m].now, to);
        }
        free(was->value);
        was->value = NULL;
        was->removed = 1;   // cfg_save drops the old line
    }
}

static void migrate(void) {
    migrate_pad_layout();
    migrate_speeds();
}

// The setup accepts CR, LF and CRLF. Use the same boundaries when reading settings and editing the file.
static size_t line_size(const char *s, size_t n, size_t *body) {
    size_t i = 0;
    while (i < n && s[i] != '\r' && s[i] != '\n') i++;
    *body = i;
    if (i < n && s[i] == '\r') i++;
    if (i < n && s[i] == '\n') i++;
    return i;
}

int cfg_load(const char *path) {
    clear();
    uint64_t size = 0;
    uint8_t *data = plat_file_read(path, &size);
    if (!data) return 0;
    char *p = (char *)data;
    if (size >= 3 && !memcmp(p, "\xEF\xBB\xBF", 3)) p += 3;   // editors add a BOM
    const char *end = (char *)data + size;
    for (int line = 1; p < end && *p; line++) {
        size_t body, span = line_size(p, (size_t)(end - p), &body);
        p[body] = 0;
        char *s = trim(p);
        char *eq = strchr(s, '=');
        if (*s && *s != '#' && *s != ';' && *s != '[') {
            if (!eq) rt_log("cfg: totk.ini line %d: no '=' in '%s'", line, s);
            else {
                *eq = 0;
                add(trim(s), trim(eq + 1), line);
            }
        }
        p += span;
    }
    free(data);
    migrate();
    return 1;
}

// ---- device profiles: defaults for a known handheld, below the environment and totk.ini and above the table, so any
// key the player sets wins and resetting a key in the menu returns to the profile's value. TOTK_DEVICE_PROFILE = auto
// (default: detected handheld from DMI / SteamDeck=1), desktop (none), deck, ally, legion_go or claw.
//
// Handheld profiles match installer/presets.py so first-start defaults and one-click resets agree.
typedef struct { const char *key, *value; } DeviceDefault;
enum { DEV_DESKTOP = 0, DEV_DECK = 1, DEV_ALLY = 2, DEV_LEGION_GO = 3, DEV_CLAW = 4, DEV_CLAW8 = 5 };

static const DeviceDefault DECK[] = {
    {"FULLSCREEN", "1"}, {"WINDOW_SIZE", "1280x800"}, {"OUTPUT_RES", "1280x800"}, {"RENDER_SCALE", "game"},
    {"VK_PRESENT", "fifo"}, {"FPS_LIMIT", "40"}, {"SCENE_UPSCALER", "off"}, {"ANISO", "8"},
};
static const DeviceDefault ALLY[] = {
    {"FULLSCREEN", "1"}, {"WINDOW_SIZE", "1920x1080"}, {"OUTPUT_RES", "1920x1080"}, {"RENDER_SCALE", "game"},
    {"SCENE_UPSCALER", "fsr3"}, {"DLSS", "quality"}, {"VK_PRESENT", "mailbox"}, {"FPS_LIMIT", "60"}, {"ANISO", "8"},
};
static const DeviceDefault LEGION_GO[] = {
    {"FULLSCREEN", "1"}, {"WINDOW_SIZE", "1920x1200"}, {"OUTPUT_RES", "1920x1200"}, {"RENDER_SCALE", "game"},
    {"SCENE_UPSCALER", "fsr3"}, {"DLSS", "quality"}, {"VK_PRESENT", "mailbox"}, {"FPS_LIMIT", "60"}, {"ANISO", "8"},
};
static const DeviceDefault CLAW[] = {
    {"FULLSCREEN", "1"}, {"WINDOW_SIZE", "1920x1080"}, {"OUTPUT_RES", "1920x1080"}, {"RENDER_SCALE", "game"},
    {"SCENE_UPSCALER", "fsr3"}, {"DLSS", "quality"}, {"VK_PRESENT", "mailbox"}, {"FPS_LIMIT", "45"}, {"ANISO", "8"},
};
static const DeviceDefault CLAW8[] = {
    {"FULLSCREEN", "1"}, {"WINDOW_SIZE", "1920x1200"}, {"OUTPUT_RES", "1920x1200"}, {"RENDER_SCALE", "game"},
    {"SCENE_UPSCALER", "fsr3"}, {"DLSS", "quality"}, {"VK_PRESENT", "mailbox"}, {"FPS_LIMIT", "45"}, {"ANISO", "8"},
};
static int profile = -1;   // -1 unset, else DEV_*

#ifndef _WIN32
static int read_line(const char *path, char *out, size_t n) {
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    int ok = fgets(out, (int)n, f) != NULL;
    fclose(f);
    out[ok ? strcspn(out, "\r\n") : 0] = 0;
    return ok;
}
#endif

static int ci_contains(const char *hay, const char *needle) {
    if (!hay || !needle || !*needle) return 0;
    size_t nl = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < nl && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) i++;
        if (i == nl) return 1;
    }
    return 0;
}

static void read_dmi_strings(char *vendor, size_t vcap, char *product, size_t pcap) {
    vendor[0] = product[0] = 0;
#ifdef _WIN32
    typedef LONG(WINAPI *RegGetValueAFn)(HKEY, LPCSTR, LPCSTR, DWORD, LPDWORD, PVOID, LPDWORD);
    HMODULE adv = LoadLibraryA("advapi32.dll");
    RegGetValueAFn fn = adv ? (RegGetValueAFn)(void *)GetProcAddress(adv, "RegGetValueA") : NULL;
    if (fn) {
        const char *sub = "HARDWARE\\DESCRIPTION\\System\\BIOS";
        DWORD sz = (DWORD)vcap;
        if (fn(HKEY_LOCAL_MACHINE, sub, "SystemManufacturer", RRF_RT_REG_SZ, NULL, vendor, &sz) != ERROR_SUCCESS) {
            sz = (DWORD)vcap;
            fn(HKEY_LOCAL_MACHINE, sub, "BaseBoardManufacturer", RRF_RT_REG_SZ, NULL, vendor, &sz);
        }
        sz = (DWORD)pcap;
        if (fn(HKEY_LOCAL_MACHINE, sub, "SystemProductName", RRF_RT_REG_SZ, NULL, product, &sz) != ERROR_SUCCESS || !product[0]) {
            sz = (DWORD)pcap;
            fn(HKEY_LOCAL_MACHINE, sub, "BaseBoardProduct", RRF_RT_REG_SZ, NULL, product, &sz);
        }
    }
    if (adv) FreeLibrary(adv);
#else
    if (!read_line("/sys/class/dmi/id/board_vendor", vendor, vcap))
        read_line("/sys/class/dmi/id/sys_vendor", vendor, vcap);
    if (!read_line("/sys/class/dmi/id/product_name", product, pcap))
        read_line("/sys/class/dmi/id/board_name", product, pcap);
#endif
}

static int detect_handheld_dmi(void) {
    const char *env = getenv("SteamDeck");
    if (env && !strcmp(env, "1")) return DEV_DECK;
    char vendor[128], product[128];
    read_dmi_strings(vendor, sizeof vendor, product, sizeof product);
    if ((ci_contains(vendor, "valve") && (!strcasecmp(product, "Jupiter") || !strcasecmp(product, "Galileo"))) ||
        ci_contains(product, "steam deck"))
        return DEV_DECK;
    if (ci_contains(product, "rog ally") || ci_contains(product, "rc71l") || ci_contains(product, "rc72l"))
        return DEV_ALLY;
    if (ci_contains(product, "legion go") || ci_contains(product, "8apu1") || ci_contains(product, "83e1") ||
        ci_contains(product, "83l3") || ci_contains(product, "83n6"))
        return DEV_LEGION_GO;
    if (ci_contains(product, "claw"))
        return ci_contains(product, "claw 8") ? DEV_CLAW8 : DEV_CLAW;
    return DEV_DESKTOP;
}

static const DeviceDefault *profile_table(int p, size_t *count) {
    switch (p) {
    case DEV_DECK:      *count = sizeof DECK / sizeof *DECK;           return DECK;
    case DEV_ALLY:      *count = sizeof ALLY / sizeof *ALLY;           return ALLY;
    case DEV_LEGION_GO: *count = sizeof LEGION_GO / sizeof *LEGION_GO; return LEGION_GO;
    case DEV_CLAW:      *count = sizeof CLAW / sizeof *CLAW;           return CLAW;
    case DEV_CLAW8:     *count = sizeof CLAW8 / sizeof *CLAW8;         return CLAW8;
    default:            *count = 0;                                    return NULL;
    }
}

static const char *profile_name(int p) {
    switch (p) {
    case DEV_DECK:      return "deck";
    case DEV_ALLY:      return "ally";
    case DEV_LEGION_GO: return "legion_go";
    case DEV_CLAW:
    case DEV_CLAW8:     return "claw";
    default:            return "desktop";
    }
}

static const char *profile_label(int p) {
    switch (p) {
    case DEV_DECK:      return "Steam Deck";
    case DEV_ALLY:      return "ASUS ROG Ally";
    case DEV_LEGION_GO: return "Lenovo Legion Go";
    case DEV_CLAW8:     return "MSI Claw 8";
    case DEV_CLAW:      return "MSI Claw";
    default:            return "Desktop";
    }
}

static const char *raw_get(const char *name);

static int profile_of(void) {
    int p = __atomic_load_n(&profile, __ATOMIC_ACQUIRE);
    if (p >= 0) return p;
    const char *set = raw_get(PREFIX "DEVICE_PROFILE");
    if (set && !strcasecmp(set, "deck")) p = DEV_DECK;
    else if (set && !strcasecmp(set, "ally")) p = DEV_ALLY;
    else if (set && !strcasecmp(set, "legion_go")) p = DEV_LEGION_GO;
    else if (set && !strcasecmp(set, "claw")) p = DEV_CLAW;
    else if (set && *set && strcasecmp(set, "auto")) p = DEV_DESKTOP;
    else p = detect_handheld_dmi();
    __atomic_store_n(&profile, p, __ATOMIC_RELEASE);
    return p;
}

const char *cfg_device_profile(void) { return profile_name(profile_of()); }

static int classify_desktop_gpu(const char *gpu, int *has_rtx, int *has_rdna4) {
    *has_rtx = gpu && ci_contains(gpu, "nvidia") && ci_contains(gpu, "rtx");
    *has_rdna4 = gpu && (ci_contains(gpu, "rx 9070") || ci_contains(gpu, "rx 9060") || ci_contains(gpu, "rx 9080"));
    if (!gpu || !*gpu) return 0;
    static const char *const high[] = {"rtx 3090", "rtx 4080", "rtx 4090", "rtx 5070 ti", "rtx 5080", "rtx 5090",
                                       "rx 7900", "rx 9070"};
    for (size_t i = 0; i < sizeof high / sizeof *high; i++)
        if (ci_contains(gpu, high[i])) return 2;
    static const char *const mid[] = {"rtx 2060", "rtx 2070", "rtx 2080", "rtx 3060", "rtx 3070", "rtx 3080",
                                      "rtx 4060", "rtx 4070", "rtx 5060", "rtx 5070", "rx 6600", "rx 6650",
                                      "rx 6700", "rx 6750", "rx 6800", "rx 6900", "rx 6950", "rx 7600", "rx 7700",
                                      "rx 7800", "rx 9060", "arc a750", "arc a770", "arc b570", "arc b580"};
    for (size_t i = 0; i < sizeof mid / sizeof *mid; i++)
        if (ci_contains(gpu, mid[i])) return 1;
    return 0;
}

// While cfg_recommended_preview runs: the "key = value (now)" lines of what the preset would change, in place of
// setting it.
static char *g_preview;
static size_t g_preview_cap;

static void preset_set(const char *key, const char *value) {
    if (!g_preview) {
        cfg_set(key, value);
        return;
    }
    const char *now = cfg_value(key);
    if (now && !strcmp(now, value)) return;
    size_t at = strlen(g_preview);
    char name[64];
    snprintf(name, sizeof name, "%s", key + strlen(PREFIX));
    for (char *p = name; *p; p++) *p = (char)(*p >= 'A' && *p <= 'Z' ? *p - 'A' + 'a' : *p);
    if (at < g_preview_cap)
        snprintf(g_preview + at, g_preview_cap - at, "%s%s = %s (%s)", at ? "\n" : "", name, value,
                 now && *now ? now : "-");
}

int cfg_recommended_preview(const char *gpu_name, int mon_w, int mon_h, char *out, size_t cap) {
    if (!out || !cap) return 0;
    out[0] = 0;
    g_preview = out, g_preview_cap = cap;
    int ok = cfg_recommended_preset(gpu_name, mon_w, mon_h, NULL, 0, 1);
    g_preview = NULL, g_preview_cap = 0;
    return ok;
}

int cfg_recommended_preset(const char *gpu_name, int mon_w, int mon_h, char *label_out, size_t label_cap, int apply) {
    int hh = detect_handheld_dmi();
    if (hh != DEV_DESKTOP) {
        if (label_out && label_cap) snprintf(label_out, label_cap, "%s", profile_label(hh));
        if (!apply) return 1;
        size_t n = 0;
        const DeviceDefault *t = profile_table(hh, &n);
        preset_set(PREFIX "DEVICE_PROFILE", profile_name(hh));
        for (size_t i = 0; i < n; i++) {
            char key[64];
            snprintf(key, sizeof key, PREFIX "%s", t[i].key);
            preset_set(key, t[i].value);
        }
        return g_preview ? 1 : cfg_save();
    }
    int has_rtx = 0, has_rdna4 = 0;
    int tier = classify_desktop_gpu(gpu_name, &has_rtx, &has_rdna4);
    const char *tier_label = tier == 2 ? "High-end desktop" : tier == 1 ? "Mid-range desktop" : "Entry desktop";
    if (label_out && label_cap) snprintf(label_out, label_cap, "%s", tier_label);
    if (!apply) return 1;
    int cap_h = tier == 2 ? 2160 : tier == 1 ? 1440 : 1080;
    int dw = mon_w > mon_h ? mon_w : mon_h, dh = mon_w > mon_h ? mon_h : mon_w;
    int target_h = (dh > 0 && dh < cap_h) ? dh : cap_h;
    const char *res = (target_h >= 2160 && (!dw || dw >= 3840)) ? "3840x2160"
                    : (target_h >= 1440 && (!dw || dw >= 2560)) ? "2560x1440"
                                                                : "1920x1080";
    preset_set(PREFIX "DEVICE_PROFILE", "desktop");
    preset_set(PREFIX "OUTPUT_RES", res);
    preset_set(PREFIX "RENDER_SCALE", tier >= 1 ? "100" : "game");
    preset_set(PREFIX "FPS_LIMIT", "60");
    preset_set(PREFIX "ANISO", tier >= 1 ? "16" : "8");
    if (tier == 2) {
#ifdef _WIN32
        const char *up = has_rtx ? "dlss" : has_rdna4 ? "fsr4" : "fsr3";
#else
        const char *up = has_rtx ? "dlss" : "fsr3";
#endif
        preset_set(PREFIX "SHADOW_RES", "1024");
        preset_set(PREFIX "SHADOW_SCALE", "2");
        preset_set(PREFIX "SCENE_UPSCALER", up);
        preset_set(PREFIX "DLSS", target_h <= 1440 ? "dlaa" : "quality");
    } else if (tier == 1) {
        preset_set(PREFIX "SHADOW_RES", "1024");
        preset_set(PREFIX "SHADOW_SCALE", "1");
        preset_set(PREFIX "SCENE_UPSCALER", has_rtx ? "dlss" : "fsr3");
        preset_set(PREFIX "DLSS", "quality");
    } else {
        preset_set(PREFIX "SHADOW_RES", "game");
        preset_set(PREFIX "SHADOW_SCALE", "1");
        preset_set(PREFIX "SCENE_UPSCALER", "fsr3");
        preset_set(PREFIX "DLSS", "quality");
    }
    return g_preview ? 1 : cfg_save();
}

// Performance switches that only make sense together are set as one group switch (docs/settings.md). The runtime
// keeps reading each member under its own key (cfg_get("TOTK_SHADER_KEY"), rt_knob("SHADER_KEY")), and the code's
// comments name the members by those keys; raw_get resolves a member key to its group's, so every member takes the
// group's value and a member key set in the environment or totk.ini does nothing (the members are not in known[]). A
// group that keeps a member's name (TOTK_USNAP_FAST, TOTK_BIND_FAST) is not listed for that member. A group neither
// the environment nor totk.ini sets (or sets empty) takes its metas[] row's default: cfg_get answers the group key and
// each member key with it, so a member's own fallback (rt_knob's def) never applies and one row turns a group on or
// off by default. One member reads
// the group's value differently: bind_dirty (vk_exec_draw.c bind_inc_base) runs its own check, which is bind_inc's
// check, only under TOTK_BIND_INC=check, where TOTK_BIND_FAST 1 and check both mean check; elsewhere TOTK_BIND_FAST=check
// runs bind_dirty on (1), so bind_fast's and slot_desc's checks have the sparse path to compare with.
static const struct { const char *member, *group; } GROUPS[] = {
    {PREFIX "SHADER_KEY", PREFIX "DRAW_MEMO"},
    {PREFIX "FB_KEY", PREFIX "DRAW_MEMO"},
    {PREFIX "DRAWREST", PREFIX "DRAW_MEMO"},
    {PREFIX "USNAP_HINT", PREFIX "USNAP_FAST"},
    {PREFIX "USNAP_BINDS", PREFIX "USNAP_FAST"},
    {PREFIX "PIPE_KEYGEN", PREFIX "PIPE_KEEP"},
    {PREFIX "PIPE_VI", PREFIX "PIPE_KEEP"},
    {PREFIX "PROG_OBJ", PREFIX "PROG_TRIM"},
    {PREFIX "DRAWTRIM", PREFIX "PROG_TRIM"},
    {PREFIX "BIND_DIRTY", PREFIX "BIND_FAST"},
    {PREFIX "SLOT_DESC", PREFIX "BIND_FAST"},
    {PREFIX "DESCWRITE", PREFIX "REC_COPY"},
    {PREFIX "MAINCOPY", PREFIX "REC_COPY"},
    {PREFIX "ENDHAND", PREFIX "REC_COPY"},
};

static const char *group_of(const char *name) {
    for (size_t i = 0; i < sizeof GROUPS / sizeof *GROUPS; i++)
        if (!strcasecmp(GROUPS[i].member, name)) return GROUPS[i].group;
    return name;
}

// The group key (TOTK_DRAW_MEMO, ...) of a group key or a member key, else NULL.
static const char *group_key(const char *name) {
    for (size_t i = 0; i < sizeof GROUPS / sizeof *GROUPS; i++)
        if (!strcasecmp(GROUPS[i].member, name) || !strcasecmp(GROUPS[i].group, name)) return GROUPS[i].group;
    return NULL;
}

static const char *raw_get(const char *name) {
    if (!strncmp(name, PREFIX, PREFIX_LEN)) name = group_of(name);
    const char *e = getenv(name);
    if (e || strncmp(name, PREFIX, PREFIX_LEN)) return e;
    int n = __atomic_load_n(&n_entries, __ATOMIC_ACQUIRE);
    for (int i = 0; i < n; i++)
        if (!strcasecmp(entries[i].key, name + PREFIX_LEN)) return __atomic_load_n(&entries[i].value, __ATOMIC_ACQUIRE);
    return NULL;
}

// ---- the screen's shape (desktop): a primary display of another shape than 16:9 gives output_res a default of that
// shape while neither the environment nor totk.ini sets it, so the first start fills the screen instead of a 16:9
// picture between black bars. The sizes are the ones the installer lays the HUD out for (installer/steps.py
// ASPECT_SIZES, ui/menu.cpp row_output_res): of the display's shape within 1%, the smallest at least 1080 high that fits
// the display, else the largest that fits. A 16:9 display, an unknown one or one of another shape keeps 1920x1080.
// Xbox, PlayStation and keyboard prompts need their folder for that size's shape too (romfs-patches-<style>-<w>x<h>,
// written by installer/steps.py Shapes for the style totk.ini selects and the connected displays' shapes): they
// keep 1920x1080 when it is missing, as in a source build without make_romfs_patches.py --prompts <style> --aspect or
// after a switch of prompts in the menu, where a default of another shape would trade the prompts the player chose for
// the Switch ones.
static const unsigned SHAPED[][2] = {
    {2560, 1080}, {3440, 1440}, {3840, 1600}, {5120, 2160},             // 21:9
    {3840, 1080}, {5120, 1440}, {7680, 2160},                           // 32:9
    {1280, 800}, {1680, 1050}, {1920, 1200}, {2560, 1600},              // 16:10
    {1920, 1280}, {2160, 1440}, {2256, 1504}, {2880, 1920}, {3000, 2000}, // 3:2
    {1440, 1080}, {1600, 1200}, {2048, 1536}, {2732, 2048},             // 4:3 (CRT monitors, iPads)
    {2340, 1080}, {3120, 1440}, {2400, 1080}, {3200, 1440},             // 19.5:9 and 20:9 (phones, streamed)
};

// The shapes a UI layout can be made for (tools/ultrawide_layout.py works on any aspect ratio between these): from 4:3
// to 32:9, 1% either side. A shape between them that SHAPED does not list takes a folder of its own exact size.
#define SHAPE_MIN (4.0 / 3.0 * 0.99)
#define SHAPE_MAX (32.0 / 9.0 * 1.01)

// The folder size of w x h's shape: of SHAPED within 1% of its aspect ratio, the closest, the first of equal ones
// (5120x2160 takes 2560x1080). The UI layout depends on the aspect ratio alone (tools/ultrawide_layout.py apply), so
// the setup writes one romfs-patches-<w>x<h> per shape, named after this size (installer/screens.py shape_size, the
// same rule), and romfs.c overlay_init looks for it. A shape SHAPED does not list but within SHAPE_MIN..SHAPE_MAX (a
// phone's 13:6 screen streamed to, say) is its own folder, w x h itself, which the setup and the game's background
// generator make as they make the listed ones. 0 for 16:9 and outside that range (portrait screens).
int cfg_shape_size(unsigned w, unsigned h, unsigned out[2]) {
    if (!w || !h) return 0;
    double r = (double)w / h, err = 0;
    if (fabs(r / (16.0 / 9.0) - 1) <= 0.01) return 0;
    int best = -1;
    for (int i = 0; i < (int)(sizeof SHAPED / sizeof *SHAPED); i++) {
        double e = fabs((double)SHAPED[i][0] / SHAPED[i][1] / r - 1);
        if (e <= 0.01 && (best < 0 || e < err)) best = i, err = e;
    }
    if (best >= 0) {
        out[0] = SHAPED[best][0], out[1] = SHAPED[best][1];
        return 1;
    }
    if (r < SHAPE_MIN || r > SHAPE_MAX) return 0;
    out[0] = w, out[1] = h;
    return 1;
}

static char screen_res[16];   // set once by cfg_init, "" for none
// Which pad and keyboard prompts' folders have a manifest at screen_res's shape (<folder>-<screen_res>; set once by
// cfg_init): the folders input_map.c input_prompts_folder names
#define SCREEN_FOLDERS 7
static const char *const screen_folders[SCREEN_FOLDERS] = {
    "romfs-patches-xbox", "romfs-patches-xbox-label", "romfs-patches-xbox-western", "romfs-patches-playstation",
    "romfs-patches-playstation-xbox", "romfs-patches-playstation-western", "romfs-patches-pc"};
static int screen_prompts[SCREEN_FOLDERS];

// Whether the prompts in effect have their folder at screen_res: the folder input_map.c input_prompts_pick and
// input_prompts_folder pick at start. The game's own prompts need none.
static int shape_keeps_prompts(void) {
    const char *layout = raw_get(PREFIX "PAD_LAYOUT");
    const char *want = input_prompts_folder(input_prompts_pick(raw_get(PREFIX "PROMPTS"), layout), layout);
    for (int i = 0; want && i < SCREEN_FOLDERS; i++)
        if (!strcmp(screen_folders[i], want)) return screen_prompts[i];
    return 1;
}

static void screen_default(void) {
    int sw, sh;
    if (!plat_screen_size(&sw, &sh)) return;
    double r = (double)sw / sh;
    if (fabs(r / (16.0 / 9.0) - 1) <= 0.01) return;
    int best = -1, fit = -1;
    for (int i = 0; i < (int)(sizeof SHAPED / sizeof *SHAPED); i++) {
        unsigned w = SHAPED[i][0], h = SHAPED[i][1];
        if (fabs((double)w / h / r - 1) > 0.01 || w > (unsigned)sw || h > (unsigned)sh) continue;
        if (fit < 0 || w > SHAPED[fit][0]) fit = i;   // the largest that fits
        if (h >= 1080 && (best < 0 || w < SHAPED[best][0])) best = i;
    }
    if (best < 0) best = fit;
    if (best < 0) return;
    snprintf(screen_res, sizeof screen_res, "%ux%u", SHAPED[best][0], SHAPED[best][1]);
    for (int i = 0; i < SCREEN_FOLDERS; i++)
        screen_prompts[i] = romfs_shaped_prompts_ready(screen_folders[i], SHAPED[best][0], SHAPED[best][1]);
    if (!raw_get(PREFIX "OUTPUT_RES") && shape_keeps_prompts())
        rt_log("cfg: the display is %dx%d: output_res defaults to %s, its shape (totk.ini output_res sets another)", sw,
               sh, screen_res);
}

int cfg_screen_size(unsigned out[2]) {
    unsigned w = 0, h = 0;
    if (raw_get(PREFIX "OUTPUT_RES") || !screen_res[0] || sscanf(screen_res, "%ux%u", &w, &h) != 2) return 0;
    out[0] = w, out[1] = h;
    return 1;
}

static const char *overlay_get(const char *name);

const char *cfg_get(const char *name) {
    const char *v = raw_get(name);
    if (strncmp(name, PREFIX, PREFIX_LEN)) return v;
    if (!RT_ONLINE && !strcasecmp(name + PREFIX_LEN, "COOP")) return NULL;   // no session in a build without online co-op
    if ((!v || !*v) && !strcasecmp(name + PREFIX_LEN, "COOP")) {
        // Synthesize TOTK_COOP from the Online tab's settings when TOTK_COOP is not explicitly set.
        const char *mode = cfg_online() ? raw_get("TOTK_COOP_MODE") : NULL;
        if (mode && (!strcasecmp(mode, "host") || !strcasecmp(mode, "join"))) {
            const char *port_s = raw_get("TOTK_COOP_PORT");
            int port = (port_s && *port_s) ? atoi(port_s) : 5578;
            if (port < 1 || port > 65535) port = 5578;
            static _Thread_local char synth[192];
            if (!strcasecmp(mode, "host")) {
                snprintf(synth, sizeof synth, "host:%d", port);
            } else {
                const char *host = raw_get("TOTK_COOP_HOST");
                if (!host || !*host) host = "127.0.0.1";
                snprintf(synth, sizeof synth, "join:%.128s:%d", host, port);
            }
            return synth;
        }
    }
    if (!v || !*v) {   // an unset group: its metas[] default, for every member (GROUPS)
        const char *g = group_key(name);
        const CfgMeta *m = g ? cfg_meta(g) : NULL;
        if (m) return m->def;
    }
    if (v) return v;
    int p = profile_of();
    if (!p)
        return screen_res[0] && !strcasecmp(name + PREFIX_LEN, "OUTPUT_RES") && shape_keeps_prompts() ? screen_res
                                                                                                         : NULL;
    size_t pn = 0;
    const DeviceDefault *pt = profile_table(p, &pn);
    for (size_t i = 0; i < pn; i++)
        if (!strcasecmp(pt[i].key, name + PREFIX_LEN)) return pt[i].value;
    return NULL;
}

// Whether name's value comes from the player (the environment or totk.ini), not a profile or the table.
// While a look preset covers it, a setting counts as set when the preset moves it off its default, as in a file.
int cfg_is_set(const char *name) {
    const char *o = overlay_get(name);
    return o ? strcmp(o, cfg_meta(name)->def) != 0 : raw_get(name) != NULL;
}
int cfg_stored_is_set(const char *name) { return raw_get(name) != NULL; }

unsigned cfg_version(void) { return __atomic_load_n(&version, __ATOMIC_ACQUIRE); }
unsigned cfg_set_version(void) { return __atomic_load_n(&set_version, __ATOMIC_ACQUIRE); }

int cfg_from_env(const char *name) { return getenv(name) != NULL; }

void cfg_set(const char *name, const char *value) {
    if (strncmp(name, PREFIX, PREFIX_LEN) || !value) return;
    char key[64];
    snprintf(key, sizeof key, "%s", name + PREFIX_LEN);
    for (char *p = key; *p; p++) *p = (char)toupper((unsigned char)*p);
    plat_mutex_lock(&set_lock);
    int i = 0, n = n_entries;
    while (i < n && strcmp(entries[i].key, key)) i++;
    if (i < n) {
        if (!entries[i].value || strcmp(entries[i].value, value)) {
            __atomic_store_n(&entries[i].value, strdup(value), __ATOMIC_RELEASE);   // the old string stays for readers
            entries[i].dirty = 1;
        }
        entries[i].removed = 0;   // a value set after cfg_reset replaces the line instead of deleting it
    } else if (n < CFG_MAX_KEYS) {
        entries[n] = (CfgEntry){strdup(key), strdup(value), 1, 0};
        __atomic_store_n(&n_entries, n + 1, __ATOMIC_RELEASE);
    }
    __atomic_add_fetch(&set_version, 1, __ATOMIC_RELEASE);
    __atomic_add_fetch(&version, 1, __ATOMIC_RELEASE);
    plat_mutex_unlock(&set_lock);
}

int cfg_reset(const char *const *keys, int n) {
    int done = 0;
    plat_mutex_lock(&set_lock);
    for (int k = 0; k < n; k++) {
        char key[64], var[80];
        snprintf(key, sizeof key, "%s", keys[k]);
        const char *name = norm_key(key);
        snprintf(var, sizeof var, PREFIX "%s", name);
        if (getenv(var)) continue;   // the environment wins; the file line stays
        int i = 0;
        while (i < n_entries && strcmp(entries[i].key, name)) i++;
        if (i == n_entries) {   // no value in memory ("key =" in the file): the line still has to go
            if (i == CFG_MAX_KEYS) continue;
            entries[i] = (CfgEntry){strdup(name), NULL, 0, 1};
            __atomic_store_n(&n_entries, i + 1, __ATOMIC_RELEASE);
        } else if (entries[i].value) {
            __atomic_store_n(&entries[i].value, NULL, __ATOMIC_RELEASE);   // the old string stays for readers
            entries[i].dirty = 0;
            entries[i].removed = 1;   // cfg_save_to deletes the key's lines
            done++;
        } else {
            entries[i].removed = 1;
        }
    }
    if (done) __atomic_add_fetch(&set_version, 1, __ATOMIC_RELEASE), __atomic_add_fetch(&version, 1, __ATOMIC_RELEASE);
    plat_mutex_unlock(&set_lock);
    return done;
}

int cfg_last_save_ok(void) { return __atomic_load_n(&save_ok, __ATOMIC_ACQUIRE); }

void cfg_each_active(void (*cb)(const char *key, const char *value, int from_env, void *ctx), void *ctx) {
    int n = __atomic_load_n(&n_entries, __ATOMIC_ACQUIRE);
    for (int i = 0; i < n; i++) {
        const char *v = __atomic_load_n(&entries[i].value, __ATOMIC_ACQUIRE);
        if (v) cb(entries[i].key, v, 0, ctx);
    }
    for (size_t i = 0; i < sizeof known / sizeof *known; i++) {
        char var[80];
        snprintf(var, sizeof var, PREFIX "%s", known[i]);
        const char *e = getenv(var);
        if (e) cb(known[i], e, 1, ctx);
    }
}

static unsigned meta_hash(const char *s) {
    unsigned h = 2166136261u;
    while (*s) h = (h ^ (unsigned char)*s++) * 16777619u;
    return h ^ h >> 15;
}

const CfgMeta *cfg_meta(const char *key) {
    char k[64];
    snprintf(k, sizeof k, "%s", key);
    const char *name = norm_key(k);
    // A fading look preset makes every reader parse its settings again several times a second, so the row is found
    // through a table built at the first call. A slot goes from 0 to the same row number whichever thread fills it.
    enum { SLOTS = 4096 };
    static uint16_t slots[SLOTS];
    static int built;
    _Static_assert(sizeof metas / sizeof *metas < SLOTS / 2, "the settings table outgrew its index");
    if (!__atomic_load_n(&built, __ATOMIC_ACQUIRE)) {
        static PlatMutex build_lock = PLAT_MUTEX_INIT;
        plat_mutex_lock(&build_lock);
        if (!built) {
            for (size_t i = 0; i < sizeof metas / sizeof *metas; i++) {
                unsigned h = meta_hash(metas[i].key) % SLOTS;
                while (slots[h] && strcmp(metas[slots[h] - 1].key, metas[i].key)) h = (h + 1) % SLOTS;
                if (!slots[h]) slots[h] = (uint16_t)(i + 1);   // the first of two equal rows, as a search would find
            }
            __atomic_store_n(&built, 1, __ATOMIC_RELEASE);
        }
        plat_mutex_unlock(&build_lock);
    }
    for (unsigned h = meta_hash(name) % SLOTS; slots[h]; h = (h + 1) % SLOTS)
        if (!strcmp(metas[slots[h] - 1].key, name)) return &metas[slots[h] - 1];
    return NULL;
}

const CfgMeta *cfg_meta_at(int i) { return i >= 0 && (size_t)i < sizeof metas / sizeof *metas ? &metas[i] : NULL; }

// Inventory+ (the menu's Inventory+ page): the inventory options under one switch. With TOTK_INVENTORY_PLUS = 0 each
// of them reads as off ("0", every member's off value), whatever totk.ini holds, so the features and their patch sets
// stay vanilla while the player's own choices are kept for when the switch goes back on. cfg_get still returns the
// stored value: the menu's rows show it.
static const char *const INVENTORY_MEMBERS[] = {
    PREFIX "INV_CAM",           PREFIX "DURABILITY_NUMBERS", PREFIX "FAST_QUICK_MENU",
    PREFIX "ARMOR_BROWSER",     PREFIX "ARMOR_PREVIEW",
    PREFIX "ARMOR_SETS",        PREFIX "FULL_SET_BONUS",     PREFIX "MUTE_POUCH_FULL_CUE",
};

int cfg_inventory_member(const char *name) {
    for (size_t i = 0; i < sizeof INVENTORY_MEMBERS / sizeof *INVENTORY_MEMBERS; i++)
        if (!strcasecmp(INVENTORY_MEMBERS[i], name)) return 1;
    return 0;
}

// The effects bypass (fx_bypass.c): while it is on, every picture effect of the port reads as the game's own look. It
// is a state of this run, never a setting: the stored values are not touched, so switching it off brings back exactly
// what the player had, and nothing of it can reach totk.ini. A new picture effect gets one row here, with the value
// that turns it off. The settings read only at start (the scenery packs), the shadow maps' size and reach, the
// resolution, the upscaler and the display's HDR output are not effects laid over the picture and stay as they are.
static const struct { const char *key, *value; } BYPASSED[] = {
    {"COLOR_BYPASS", "1"},    {"SMAA", "off"},         {"MSAA", "off"},          {"FXAA", "1"},
    {"CEL_SHADING", "1"},     {"EYE_LIGHT", "0"},      {"GTAO_QUALITY", "off"},  {"SSR_QUALITY", "off"},
    {"SSGI_QUALITY", "off"},  {"HWRT", "off"},         {"RTGI", "0"},            {"CONTACT_SHADOWS", "0"},
    {"PCSS", "0"},            {"SUN_SHAFTS", "0"},     {"LIGHT_BEAMS", "0"},     {"WORLD_LIGHTS", "0"},
    {"FOG", "100"},           {"MOTION_BLUR", "0"},    {"HIDE_LENS_FLARE", "0"}, {"DOF_ENABLE", "off"},
    {"SCENE_SHARPEN", "0"},   {"GAME_AO", "100"},
    {"WATERCOLOR", "0"},
    {"DEPTH_COLOR", "0"}, {"DEPTH_FOG", "0"}, {"DEPTH_VIEW", "off"},
    {"AUTO_EXPOSURE", "0"},
    {"LENS_FLARE", "100"},    {"VFOG", "0"},           {"CLOUD_SHADOWS", "0"},
    {"SKY_BRIGHTNESS", "100"}, {"SKY_SATURATION", "100"}, {"SKY_TINT", "0"},
    {"ENV_BRIGHTNESS", "100"}, {"ENV_SATURATION", "100"}, {"ENV_TINT", "0"},
    {"PARTICLES_FIREFLIES", "0"}, {"PARTICLES_BUTTERFLIES", "0"}, {"PARTICLES_LEAVES", "0"}, {"PARTICLES_ASH", "0"},
    {"PARTICLES_SNOW", "0"},  {"EMITTERS", "0"},       {"RAIN_LENS", "0"},       {"RAIN_DRIPS", "0"},
    {"WET_SURFACES", "0"},    {"WATER_WAVES", "0"},    {"WATER_CLARITY", "0"},   {"WATER_TINT", "0"},
    {"WATER_CAUSTICS", "0"},  {"WATER_RAIN", "0"},     {"WATER_FOAM", "0"},    {"WATER_GLOW", "0"},
};
static int effects_bypass;

int cfg_effects_bypass(void) { return __atomic_load_n(&effects_bypass, __ATOMIC_ACQUIRE); }

void cfg_effects_bypass_set(int on) {
    __atomic_store_n(&effects_bypass, on != 0, __ATOMIC_RELEASE);
    __atomic_add_fetch(&version, 1, __ATOMIC_RELEASE);   // after the state: whoever sees the new number reads it
}

// The overlay: values look presets (look_presets.c) lay over the settings without changing them. cfg_value and the
// functions over it return an overlaid value; cfg_get, cfg_save and the menu's rows keep to the player's own, so
// totk.ini never sees one, and taking the overlay away hands every setting back. A pointer cfg_value handed out has to
// stay valid, so a value that repeats is kept for good and the numbers of a fade go round a ring per setting: a
// reader parses a number at once, and the ring lasts a second or more at the rate they change.
enum { OVER_RING = 32, OVER_TEXTS = 512 };
typedef struct { const char *value; char (*ring)[16]; unsigned next; } Over;
static Over over[sizeof metas / sizeof *metas];
static int over_on;   // settings overlaid now

static const char *overlay_get(const char *name) {
    if (!__atomic_load_n(&over_on, __ATOMIC_ACQUIRE)) return NULL;
    const CfgMeta *m = cfg_meta(name);
    return m && m->live & CFG_LOOK ? __atomic_load_n(&over[m - metas].value, __ATOMIC_ACQUIRE) : NULL;
}

static const char *kept_text(const char *v) {
    static const char *texts[OVER_TEXTS];
    static int n;
    for (int i = 0; i < n; i++)
        if (!strcmp(texts[i], v)) return texts[i];
    return n < OVER_TEXTS ? texts[n++] = strdup(v) : strdup(v);
}

int cfg_overlay_set(const CfgMeta *m, const char *value, int passing) {
    char var[80];
    if (!(m->live & CFG_LOOK)) return 0;
    Over *o = &over[m - metas];
    if (value) {
        snprintf(var, sizeof var, PREFIX "%s", m->key);
        if (getenv(var)) value = NULL;   // the environment wins over a preset too
    }
    plat_mutex_lock(&set_lock);
    const char *old = o->value;
    int change = value ? !old || strcmp(old, value) : old != NULL;
    if (change) {
        if (value && passing && strlen(value) < sizeof *o->ring) {
            if (!o->ring) o->ring = calloc(OVER_RING, sizeof *o->ring);
            char *slot = o->ring[o->next++ % OVER_RING];
            snprintf(slot, sizeof *o->ring, "%s", value);
            value = slot;
        } else if (value) value = kept_text(value);
        __atomic_store_n(&o->value, value, __ATOMIC_RELEASE);
        __atomic_add_fetch(&over_on, (value != NULL) - (old != NULL), __ATOMIC_RELEASE);
    }
    plat_mutex_unlock(&set_lock);
    return change;
}

void cfg_overlay_commit(void) { __atomic_add_fetch(&version, 1, __ATOMIC_RELEASE); }
int cfg_overlaid(const char *name) { return overlay_get(name) != NULL; }

const char *cfg_value(const char *name) {
    if (cfg_effects_bypass() && !strncasecmp(name, PREFIX, sizeof PREFIX - 1))
        for (size_t i = 0; i < sizeof BYPASSED / sizeof *BYPASSED; i++)
            if (!strcasecmp(BYPASSED[i].key, name + sizeof PREFIX - 1)) return BYPASSED[i].value;
    return cfg_own_value(name);
}

const char *cfg_own_value(const char *name) {
    const char *o = overlay_get(name);
    return o ? o : cfg_stored(name);
}

const char *cfg_stored(const char *name) {
    if (cfg_inventory_member(name) && cfg_meta(name)) {
        const char *m = cfg_get(PREFIX "INVENTORY_PLUS");
        if (m && !strcmp(m, "0")) return "0";
    }
    const char *e = cfg_get(name);
    if (e && *e) return e;
    const CfgMeta *m = cfg_meta(name);
    if (!m) rt_fatal("cfg: %s has no row in the settings table", name);
    return m->def;
}

// The row's default as a number, for a set value that does not parse.
static double default_number(const char *name) {
    return strtod(cfg_meta(name)->def, NULL);
}

static double to_double(const char *name, const char *v) {
    char *end;
    double d = strtod(v, &end);
    return end == v || *end || !isfinite(d) ? default_number(name) : d;
}
double cfg_double(const char *name) { return to_double(name, cfg_value(name)); }
double cfg_stored_double(const char *name) { return to_double(name, cfg_stored(name)); }

double cfg_own_double(const char *name) { return to_double(name, cfg_own_value(name)); }

static int to_int(const char *name, const char *v) {
    char *end;
    long long l = strtoll(v, &end, 10);
    if (*end == '.' && cfg_overlaid(name)) return (int)lround(to_double(name, v));   // a whole-number setting mid-fade
    return end == v || *end || l < INT_MIN || l > INT_MAX ? (int)default_number(name) : (int)l;
}

int cfg_int(const char *name) { return to_int(name, cfg_value(name)); }
int cfg_own_int(const char *name) { return to_int(name, cfg_own_value(name)); }

int cfg_bool(const char *name) { return strcmp(cfg_value(name), "0") != 0; }
int cfg_own_bool(const char *name) { return strcmp(cfg_own_value(name), "0") != 0; }
int cfg_stored_int(const char *name) { return to_int(name, cfg_stored(name)); }
int cfg_stored_bool(const char *name) { return strcmp(cfg_stored(name), "0") != 0; }

int cfg_online(void) { return RT_ONLINE && RT_V143 && cfg_bool("TOTK_ONLINE_TAB"); }

// ---- cfg_save: the file as lines, each with its line ending
typedef struct { const char *s; size_t n, body; } Line;   // n includes the line ending, body excludes it

static int line_count(const char *p, size_t size) {
    int n = 0;
    for (size_t at = 0, body; at < size; n++) at += line_size(p + at, size - at, &body);
    return n;
}

// The line's text without its ending, BOM and surrounding blanks, into out.
static void line_text(const Line *l, int first, char *out, size_t cap) {
    size_t n = l->body;
    const char *s = l->s;
    if (first && n >= 3 && !memcmp(s, "\xEF\xBB\xBF", 3)) s += 3, n -= 3;
    if (n >= cap) n = cap - 1;
    memcpy(out, s, n);
    out[n] = 0;
    char *t = trim(out);
    memmove(out, t, strlen(t) + 1);
}

// The key of a "key = value" line (comment = 0) or of a commented "# key = value" line (comment = 1), normalised,
// into key; 0 when the line is not one.
static int line_key(const char *text, int comment, char *key, size_t cap) {
    if (comment) {
        if (*text != '#' && *text != ';') return 0;
        text++;
        while (*text == ' ' || *text == '\t') text++;
    }
    if (!*text || *text == '#' || *text == ';' || *text == '[') return 0;
    const char *eq = strchr(text, '=');
    if (!eq) return 0;
    size_t n = (size_t)(eq - text);
    while (n && (text[n - 1] == ' ' || text[n - 1] == '\t')) n--;
    if (!n || n >= cap) return 0;
    for (size_t i = 0; i < n; i++)
        if (!isalnum((unsigned char)text[i]) && text[i] != '_') return 0;
    char tmp[128];
    memcpy(tmp, text, n);
    tmp[n] = 0;
    snprintf(key, cap, "%s", norm_key(tmp));
    return 1;
}

// The section name of a "[name]" line, lower-case, into out; 0 when the line is not one.
static int line_section(const char *text, char *out, size_t cap) {
    if (*text != '[') return 0;
    const char *e = strchr(text, ']');
    if (!e) return 0;
    char tmp[128];
    size_t n = (size_t)(e - text - 1);
    if (n >= sizeof tmp) n = sizeof tmp - 1;
    memcpy(tmp, text + 1, n);
    tmp[n] = 0;
    snprintf(out, cap, "%s", trim(tmp));
    for (char *p = out; *p; p++) *p = (char)tolower((unsigned char)*p);
    return 1;
}

typedef struct { char *buf; size_t n, cap; } Out;
static void put(Out *o, const char *s, size_t n) {
    if (o->n + n + 1 > o->cap) {
        o->cap = (o->n + n + 1) * 2;
        o->buf = realloc(o->buf, o->cap);
        if (!o->buf) rt_fatal("cfg: out of memory writing totk.ini");
    }
    memcpy(o->buf + o->n, s, n);
    o->n += n;
}
static void puts_(Out *o, const char *s) { put(o, s, strlen(s)); }

static const char *section_of(const char *key) {
    for (size_t i = 0; i < sizeof sections / sizeof *sections; i++)
        if (!strcmp(sections[i].key, key)) return sections[i].section;
    if (!strncmp(key, "CHEAT_", 6)) return "cheats";   // cheats.c: one key per cheat of the cheat file
    return NULL;
}

// "key = value" + eol for entry e (key lower-case)
static void put_entry(Out *o, const CfgEntry *e, const char *eol) {
    char k[64];
    snprintf(k, sizeof k, "%s", e->key);
    for (char *p = k; *p; p++) *p = (char)tolower((unsigned char)*p);
    puts_(o, k);
    puts_(o, " = ");
    puts_(o, e->value);
    puts_(o, eol);
}

int cfg_save_to(const char *path) {
    plat_mutex_lock(&set_lock);
    int n = n_entries, any = 0;
    for (int i = 0; i < n; i++) any |= entries[i].dirty | entries[i].removed;
    if (!any) {
        __atomic_store_n(&save_ok, 1, __ATOMIC_RELEASE);
        plat_mutex_unlock(&set_lock);
        return 1;
    }
    uint64_t size = 0;
    uint8_t *data = plat_file_read(path, &size);
    if (!data && plat_file_exists(path) && plat_file_size(path) != 0) {
        // the file is there but unreadable (locked, transient error): rebuilding it from nothing would lose its lines
        rt_log("cfg: cannot read %s, nothing written", path);
        __atomic_store_n(&save_ok, 0, __ATOMIC_RELEASE);
        plat_mutex_unlock(&set_lock);
        return 0;
    }
    const char *text = data ? (const char *)data : "";
    int nl = data ? line_count(text, size) : 0;
    Line *lines = calloc((size_t)nl + 1, sizeof *lines);
    // after[i]: entries to write after line i (-1 = none); replace[i]: the entry whose value line i now carries
    int *replace = malloc(sizeof(int) * ((size_t)nl + 1)), *after_key = malloc(sizeof(int) * (size_t)(n + 1));
    char *drop = calloc((size_t)nl + 1, 1);   // lines of a reset key
    if (!lines || !replace || !after_key || !drop) rt_fatal("cfg: out of memory writing totk.ini");
    size_t at = 0;
    const char *eol = "\n";   // new lines follow the first ending; existing lines retain their own
    for (int i = 0; i < nl; i++) {
        size_t body, span = line_size(text + at, size - at, &body);
        lines[i] = (Line){text + at, span, body};
        if (i == 0 && span > body) eol = span - body == 2 ? "\r\n" : text[body] == '\r' ? "\r" : "\n";
        at += span;
        replace[i] = -1;
    }
    char t[1024], k[128], sec[128];
    for (int e = 0; e < n; e++) {
        after_key[e] = -2;   // -2 clean, -1 append in a new section at the end, >= 0 insert after that line
        if (entries[e].removed)
            for (int i = 0; i < nl; i++) {
                line_text(&lines[i], i == 0, t, sizeof t);
                if (line_key(t, 0, k, sizeof k) && !strcmp(k, entries[e].key)) drop[i] = 1;
            }
        if (!entries[e].dirty) continue;
        int last = -1;
        for (int i = 0; i < nl; i++) {
            line_text(&lines[i], i == 0, t, sizeof t);
            if (line_key(t, 0, k, sizeof k) && !strcmp(k, entries[e].key)) last = i;
        }
        if (last >= 0) {
            replace[last] = e;
            continue;
        }
        const char *want = section_of(entries[e].key);
        int in = 0, example = -1, tail = -1;
        for (int i = 0; i < nl && want; i++) {
            line_text(&lines[i], i == 0, t, sizeof t);
            if (line_section(t, sec, sizeof sec)) {
                in = !strcmp(sec, want);
                if (in) tail = i;
                continue;
            }
            if (!in) continue;
            if (*t) tail = i;
            if (line_key(t, 1, k, sizeof k) && !strcmp(k, entries[e].key)) example = i;
        }
        after_key[e] = example >= 0 ? example : tail;
    }
    Out o = {0};
    for (int i = 0; i < nl; i++) {
        if (drop[i]) {
            // A reset removes the key, not the file's UTF-8 marker.
            if (i == 0 && size >= 3 && !memcmp(text, "\xEF\xBB\xBF", 3)) put(&o, text, 3);
        } else if (replace[i] >= 0) {
            // keep the line's indentation and key spelling, put the new value after " = "
            const char *s = lines[i].s;
            size_t len = lines[i].n;
            if (i == 0 && len >= 3 && !memcmp(s, "\xEF\xBB\xBF", 3)) put(&o, s, 3), s += 3, len -= 3;
            const char *eq = memchr(s, '=', len);
            size_t kn = (size_t)(eq - s);
            while (kn && (s[kn - 1] == ' ' || s[kn - 1] == '\t')) kn--;
            put(&o, s, kn);
            puts_(&o, " = ");
            puts_(&o, entries[replace[i]].value);
            put(&o, lines[i].s + lines[i].body, lines[i].n - lines[i].body);
        } else {
            put(&o, lines[i].s, lines[i].n);
        }
        for (int e = 0; e < n; e++)
            if (after_key[e] == i) {
                if (o.n && o.buf[o.n - 1] != '\n' && o.buf[o.n - 1] != '\r') puts_(&o, eol);
                put_entry(&o, &entries[e], eol);
            }
    }
    // keys whose section the file lacks: one new section each, at the end
    for (int e = 0; e < n; e++) {
        if (after_key[e] != -1) continue;
        const char *want = section_of(entries[e].key);
        if (o.n && o.buf[o.n - 1] != '\n' && o.buf[o.n - 1] != '\r') puts_(&o, eol);
        if (want) {
            if (o.n) puts_(&o, eol);
            puts_(&o, "[");
            puts_(&o, want);
            puts_(&o, "]");
            puts_(&o, eol);
        }
        put_entry(&o, &entries[e], eol);
        // the following keys of the same new section go right after this one
        for (int f = e + 1; f < n && want; f++)
            if (after_key[f] == -1 && section_of(entries[f].key) && !strcmp(section_of(entries[f].key), want)) {
                put_entry(&o, &entries[f], eol);
                after_key[f] = -3;
            }
    }
    int ok = plat_file_write_atomic(path, o.buf ? o.buf : "", o.n);
    if (ok)
        for (int e = 0; e < n; e++) entries[e].dirty = entries[e].removed = 0;
    else
        rt_log("cfg: cannot write %s", path);
    __atomic_store_n(&save_ok, ok ? 1 : 0, __ATOMIC_RELEASE);
    free(o.buf);
    free(drop);
    free(after_key);
    free(replace);
    free(lines);
    free(data);
    plat_mutex_unlock(&set_lock);
    return ok;
}

static char ini_path[1024];

static int find_ini(void) {
    if (ini_path[0]) return 1;
    char path[1024];
    if (!plat_exe_path(path, sizeof path)) return 0;
    char *cut = plat_last_sep(path);
    if (!cut) cut = strrchr(path, '/');
    if (!cut || cut + 10 >= path + sizeof path) return 0;
    strcpy(cut + 1, "totk.ini");
    snprintf(ini_path, sizeof ini_path, "%s", path);
    return 1;
}

int cfg_save(void) {
    if (find_ini()) return cfg_save_to(ini_path);
    __atomic_store_n(&save_ok, 0, __ATOMIC_RELEASE);
    return 0;
}

static void load_ini(void) {
    if (!find_ini()) return;
    if (!cfg_load(ini_path)) {
        rt_log("cfg: no settings file at %s", ini_path);
        return;
    }
    rt_log("cfg: read %s: %d keys", ini_path, n_entries);
    for (int i = 0; i < n_entries; i++) {
        char var[128];
        snprintf(var, sizeof var, PREFIX "%s", entries[i].key);
        if (getenv(var)) rt_log("cfg: %s is set in the environment and overrides totk.ini", var);
    }
}

void cfg_init(void) {
    load_ini();
    int p = profile_of();
    if (!p) screen_default();
    if (p)
        rt_log("cfg: device profile %s: defaults for the keys totk.ini does not set (TOTK_DEVICE_PROFILE=desktop "
               "turns it off)", profile_label(p));
}

// scene_upscaler, or for a totk.ini that predates it the dlaa switch it replaced: dlaa = 1 is DLSS, anything else off.
// FSR is never the answer for a player who did not pick it. An unknown value is off.
const char *cfg_scene_upscaler(void) {
    if (!cfg_is_set("TOTK_SCENE_UPSCALER")) return cfg_bool("TOTK_DLAA") ? "dlss" : "off";
    const char *v = cfg_value("TOTK_SCENE_UPSCALER");
    return !strcmp(v, "dlss") ? "dlss" : !strcmp(v, "fsr3") ? "fsr3" : !strcmp(v, "fsr4") ? "fsr4"
         : !strcmp(v, "taa") ? "taa" : "off";
}
