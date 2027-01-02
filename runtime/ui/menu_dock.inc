// The settings menu's window, included by ui/menu.cpp: tabs along the top, the tab's pages and their rows in a panel on
// the left, and the game in view beside it, so a graphics setting shows what it does while it changes.
//
// The rows themselves, with their values, checks and actions, come from the row functions in menu.cpp (tab_display and the
// others, one per TAB_ of draw_page). This file holds the plan of where each row goes (kDock) and draws it there: a rule
// (opt_host_rule) lets one pass of a row function draw just the rows wanted, in the order wanted. The index of all rows
// (search_index) tells which function has a row, whether it shows now and where it comes in that function.

static const UiTextId kNoText = UI_TEXT_COUNT;

struct DockGroup {
    UiTextId title;               // kNoText none
    const char *rows;             // setting names without TOTK_, or row ids with their ##
    bool fold;                    // fine-tuning: closed until opened
    int tab = -1;                 // instead of rows: this row function's rows from the row `from` (nullptr its first) up to,
    const char *from = nullptr;   // but without, the row `to` (nullptr its last), with its headings and texts
    const char *to = nullptr;
};
struct DockPage {
    UiTextId cat, name;           // the tab it is on and its own name
    std::vector<DockGroup> groups;
    int width = 584;              // of 1280, the panel's
    int own = -1;                 // a page that lays out its own panes (Amiibo, Autobuild)
};

static std::vector<DockPage> kDock = {
    {UI_MENU_DOCK_TAB_START, UI_MENU_DOCK_TAB_START, {}},
    {UI_MENU_GROUP_GRAPHICS, UI_MENU_TAB_SCREEN, {
        {kNoText, "GFX_PRESET ##gfx_preset_apply LOW_RAM", false},
        {UI_MENU_GRP_WINDOW, "FULLSCREEN BORDERLESS_MONITORS BORDERLESS_AREA WINDOW_SIZE ##window_size_typed VK_PRESENT GPU_INDEX", false},
        {UI_MENU_DOCK_GRP_PICTURE, "OUTPUT_RES ##output_res_typed ##shape_prepare ASPECT MOVIE_ASPECT UPSCALER SHARPNESS", false},
        {UI_MENU_HDR_GROUP, "HDR HDR_PEAK_NITS HDR_GAME_NITS HDR_UI_NITS HDR_HUE", false}}},
    {UI_MENU_GROUP_GRAPHICS, UI_MENU_GRP_FRAMERATE, {
        {kNoText, "FPS_LIMIT ##fps_limit_exact FRAME_GEN FRAME_QUEUE REFLEX MENU_FPS CUTSCENE_FPS BG_FPS", false},
        {UI_MENU_DOCK_GRP_ON_SCREEN_COUNTER, "PERF_OVERLAY PROFILER_VIEW ##prof_pin ##prof_csv", false},
        {UI_MENU_DOCK_GRP_BENCHMARK, "##bench_flight BENCH_FLIGHT BENCH_LOOP ##bench_run BENCH_HIDE BENCH_MUTE", false}}},
    {UI_MENU_GROUP_GRAPHICS, UI_MENU_TAB_IMAGE, {
        {UI_MENU_DOCK_GRP_UPSCALING, "SCENE_UPSCALER DLSS DLSS_PRESET DLSS_CHAR_MASK FSR_SHARPNESS RENDER_SCALE ##render_scale_exact DYNAMIC_RES LOD_STEADY", false},
        {UI_MENU_DOCK_GRP_SMOOTH_EDGES, "SMAA MSAA MSAA_SHADING FXAA SCENE_SHARPEN DOWNSCALER ##aa_cost", false},
        {UI_MENU_GRP_TEXTURES, "ANISO DRAW_DISTANCE DISTANCE_FADE GRASS_RANGE LOD_BIAS OPERATION_MODE", false},
        {UI_MENU_DOCK_GRP_DLSS_FIXES, "DLSS_FIXED_EXPOSURE DLAA_EFFECTS_AFTER", true}}},
    {UI_MENU_GROUP_GRAPHICS, UI_MENU_CEL_SHADING, {
        {kNoText, "CEL_SHADING EYE_LIGHT", false},
        {kNoText, "", false, TAB_MATERIALS}}},
    {UI_MENU_GROUP_GRAPHICS, UI_MENU_TAB_LIGHTING, {
        {UI_MENU_GRP_SHADOWS, "SHADOW_RES SHADOW_SCALE SHADOW_RANGE PCSS CONTACT_SHADOWS", false},
        {UI_MENU_DOCK_GRP_DEPTH_AND_BOUNCE, "GTAO_QUALITY GTAO_HALF_RES GTAO_STRENGTH GTAO_RADIUS GAME_AO SSGI_QUALITY SSGI_BOUNCE", false},
        {UI_MENU_DOCK_GRP_REFLECTIONS, "SSR_QUALITY SSR_STRENGTH", false},
        {UI_MENU_DOCK_GRP_RADIANT_ARMOR, "SCENERY_GLOW SCENERY_GLOW_REACH", false}}},
    {UI_MENU_GROUP_GRAPHICS, UI_MENU_GRP_WLIGHT, {
        {kNoText, "WORLD_LIGHTS ##wlight_place ##wlight_pick WORLD_LIGHT_SHAPE WORLD_LIGHT_BRIGHTNESS WORLD_LIGHT_RADIUS WORLD_LIGHT_SHADOWS WORLD_LIGHT_GLOW", false},
        {UI_MENU_TAB_COLOR, "WORLD_LIGHT_COLOR ##wlight_field ##wlight_lightness ##wlight_vivid ##wlight_hue", false},
        {UI_MENU_WLIGHT_GRP_BEAM, "WORLD_LIGHT_CONE WORLD_LIGHT_SOFTNESS ##wlight_point_camera ##wlight_point_character WORLD_LIGHT_FOLLOW WORLD_LIGHT_HEADING WORLD_LIGHT_TILT WORLD_LIGHT_AIM", false},
        {UI_MENU_WLIGHT_GRP_PLACE, "##wlight_side ##wlight_height ##wlight_ahead ##wlight_here ##wlight_copy ##wlight_remove", false},
        {kNoText, "##wlight_clear", false}}},
    {UI_MENU_GROUP_GRAPHICS, UI_MENU_DOCK_PAGE_RAY_TRACING, {
        {kNoText, "RT_PRESET HWRT HWRT_STRENGTH HWRT_SOFTNESS HWRT_SHADOW_DIST HWRT_SKY RTGI RT_AMBIENT HWRT_CHARS HWRT_LIGHTS HWRT_GAME_LIGHTS RT_STATIC_CACHE", false}}},
    {UI_MENU_GROUP_GRAPHICS, UI_MENU_DOCK_PAGE_SKY_AND_WEATHER, {
        {UI_MENU_COLOR_BRIGHTNESS, "SCENERY_DAY_LIGHT SCENERY_NIGHT_LIGHT SCENERY_CAVE_LIGHT", false},
        {UI_MENU_DOCK_GRP_SUN, "SUN_SHAFTS LIGHT_BEAMS", false},
        {UI_MENU_GRP_WET, "WET_SURFACES WET_PUDDLES WET_ALWAYS", false},
        {UI_MENU_GRP_WATER, "WATER_WAVES WATER_CLARITY WATER_TINT WATER_TINT_COLOR WATER_CAUSTICS WATER_FOAM WATER_GLOW WATER_RAIN", false},
        {UI_MENU_SCENERY_FOG, "FOG SCENERY_SKY_FOG SCENERY_CAVE_FOG SCENERY_INDOOR_FOG", false},
        {UI_MENU_GRP_VFOG, "VFOG VFOG_HEIGHT VFOG_START VFOG_SUN VFOG_LAMPS VFOG_TINT VFOG_HUE", false},
        {UI_MENU_GRP_LAMPS, "LAMP_STRENGTH LAMP_TINT LAMP_HUE", false},
        {UI_MENU_GRP_SKYCOLOR, "SKY_BRIGHTNESS SKY_SATURATION SKY_TINT SKY_HUE", false},
        {UI_MENU_GRP_ENVCOLOR, "ENV_BRIGHTNESS ENV_SATURATION ENV_TINT ENV_HUE", false},
        {UI_MENU_GRP_CLOUDS, "CLOUD_SHADOWS SCENERY_CLOUD_DENSITY SCENERY_CLOUD_OPACITY SCENERY_CLOUD_SIZE SCENERY_CLOUD_SPEED SCENERY_CLOUD_HIGH SCENERY_SKY_BIOMES", false}}},
    {UI_MENU_GROUP_GRAPHICS, UI_MENU_GRP_PARTICLES, {
        {UI_MENU_GRP_PART_AIR, "PARTICLES_WHEN PARTICLES_FIREFLIES PARTICLES_BUTTERFLIES PARTICLES_LEAVES PARTICLES_ASH PARTICLES_SNOW", false},
        {UI_MENU_GRP_PART_RAIN, "RAIN_LENS RAIN_DRIPS", false},
        {UI_MENU_GRP_EMITTER, "EMITTERS EMITTER_KIND EMITTER_AMOUNT EMITTER_RADIUS ##emitter_place ##emitter_clear", false}}},
    {UI_MENU_GROUP_GRAPHICS, UI_MENU_DOCK_PAGE_EFFECTS, {
        {kNoText, "##fx_bypass", false},
        {UI_MENU_DOCK_GRP_GLOW, "SCENERY_BLOOM COLOR_BLOOM COLOR_BLOOM_THRESHOLD COLOR_BLOOM_WIDTH", false},
        {UI_MENU_DOCK_GRP_LENS_AND_FILM, "HIDE_LENS_FLARE LENS_FLARE MOTION_BLUR MOTION_BLUR_OBJECTS DEBAND COLOR_VIGNETTE COLOR_GRAIN COLOR_CHROMATIC", false},
        {UI_MENU_GRP_RETRO, "RETRO_FILTER RETRO_STRENGTH", false},
        {UI_MENU_DOCK_GRP_PAINT, "WATERCOLOR WATERCOLOR_EDGES", false},
        {UI_MENU_DOCK_GRP_DEPTH, "DEPTH_COLOR DEPTH_COLOR_RANGE DEPTH_COLOR_BLEND DEPTH_COLOR_DARKEN DEPTH_FOG DEPTH_FOG_START DEPTH_FOG_END DEPTH_FOG_CUTOFF DEPTH_FOG_FOCUS ##depth_fog_color ##depth_fog_green DEPTH_VIEW", false},
        {UI_MENU_DOCK_ROW_EXPOSURE, "AUTO_EXPOSURE AUTO_EXPOSURE_TIME AUTO_EXPOSURE_DARKEN AUTO_EXPOSURE_BRIGHTEN", false}}},
    {UI_MENU_GROUP_GRAPHICS, UI_MENU_TAB_COLOR, {
        {kNoText, "COLOR_PRESET COLOR_LUT COLOR_LUT_STRENGTH COLOR_BYPASS", false},
        {UI_MENU_DOCK_GRP_BASICS, "COLOR_SDR_EXPOSURE COLOR_HDR_EXPOSURE COLOR_SDR_CONTRAST COLOR_HDR_CONTRAST COLOR_SDR_SATURATION COLOR_HDR_SATURATION COLOR_SDR_BRIGHTNESS COLOR_SDR_SCENE_TEMP COLOR_HDR_TEMP", false},
        {UI_MENU_DOCK_GRP_YOUR_PRESETS, "##cg_save_preset ##cg_copy_hdr ##cg_reset", false},
        {UI_MENU_GRP_CG_TONE, "COLOR_CURVE COLOR_GAME_GRADE COLOR_SDR_BLACK COLOR_SDR_WHITE COLOR_SDR_PIVOT COLOR_HDR_PIVOT COLOR_SDR_SHADOWS COLOR_SDR_HIGHLIGHTS COLOR_SDR_SCURVE COLOR_SDR_GAMMA COLOR_HDR_GAMMA COLOR_SDR_SCENE_TINT COLOR_HDR_TINT", true},
        {UI_MENU_DOCK_GRP_COLOR_BALANCE, "COLOR_SDR_VIBRANCE COLOR_HDR_VIBRANCE COLOR_SDR_CHROMA COLOR_HDR_CHROMA COLOR_SDR_HUE COLOR_HDR_HUE COLOR_SDR_TEMP COLOR_SDR_TINT COLOR_SDR_GAIN_R COLOR_SDR_GAIN_G COLOR_SDR_GAIN_B COLOR_HDR_GAIN_R COLOR_HDR_GAIN_G COLOR_HDR_GAIN_B COLOR_SDR_MONO COLOR_HDR_MONO", true},
        {UI_MENU_DOCK_GRP_ONE_COLOR_AT_A_TIME, "COLOR_RED_HUE COLOR_RED_SAT COLOR_YELLOW_HUE COLOR_YELLOW_SAT COLOR_GREEN_HUE COLOR_GREEN_SAT COLOR_CYAN_HUE COLOR_CYAN_SAT COLOR_BLUE_HUE COLOR_BLUE_SAT COLOR_MAGENTA_HUE COLOR_MAGENTA_SAT", true},
        {UI_MENU_GRP_CG_SPLIT, "COLOR_SPLIT_SHADOWS COLOR_SPLIT_SHADOW_HUE COLOR_SPLIT_HIGHLIGHTS COLOR_SPLIT_HIGHLIGHT_HUE COLOR_SPLIT_BALANCE COLOR_FADE", true},
        {UI_MENU_GRP_CG_CLARITY, "COLOR_CLARITY COLOR_CLARITY_RADIUS COLOR_CLARITY_THRESH COLOR_CLARITY_LIMIT", true},
        {UI_MENU_DOCK_GRP_AUTOMATIC_CORRECTION, "COLOR_AUTO_BLACK COLOR_AUTO_WHITE COLOR_AUTO_MID COLOR_AUTO_TIME", true},
        {UI_MENU_GRP_COLORBLIND, "COLORBLIND_MODE COLORBLIND_STRENGTH", false},
        {UI_MENU_DOCK_GRP_OUTPUT, "COLOR_OUTPUT_DEPTH COLOR_DITHER COLOR_LUT_INTERP ##cg_lut_info ##cg_lut_reload ##cg_st_grade ##cg_st_out", true}}},
    {UI_MENU_GROUP_GRAPHICS, UI_MENU_TAB_LOOKS, {{kNoText, "", false, TAB_LOOKS}}},
    {UI_MENU_GROUP_GRAPHICS, UI_MENU_TAB_SHADERS, {{kNoText, "", false, TAB_SHADERS}}},
    {UI_MENU_TAB_GAME, UI_MENU_TAB_QOL, {
        {UI_MENU_DOCK_GRP_TRAVEL, "QUICK_TRAVEL MAP_TRAVEL MAP_FOG MAP_ZGW_CHESTS ##zgw_chests_off MAP_HINTS ##map_hints_off MAP_HINTS_KOROKS MAP_HINTS_SHRINES MAP_HINTS_CAVES MAP_HINTS_BOSSES MAP_HINTS_CHESTS DESCEND ##descend_off WALK_SCALE MIRROR_WORLD", false},
        {UI_MENU_GRP_QOL_BUILDING, "ULTRAHAND_PARTS MORE_DROPPED_ITEMS FREE_AUTOBUILD AUTOBUILD_NORMAL_LOOK GLUE_HIDE GLUE_IN_ULTRAHAND DREAM_HOME ##dream_home_off", false},
        {UI_MENU_DOCK_GRP_MENUS, "FAST_QUICK_MENU EXIT_BUTTONS TEXT_SPEED", false},
        {UI_MENU_DOCK_GRP_LESS_CLUTTER, "SKIP_BLOOD_MOON HIDE_ITEM_SPARKLE HIDE_DIALOGUE_HINT", false}}},
    {UI_MENU_TAB_GAME, UI_MENU_GRP_TELEPORT, {
        {kNoText, "##tp_place ##tp_east ##tp_north ##tp_height ##tp_go ##tp_back", false},
        {UI_MENU_GRP_TP_PLACES, "##tp_save ##tp_name ##tp_delete", false}}},
    {UI_MENU_TAB_GAME, UI_MENU_DOCK_PAGE_GEAR, {
        {UI_MENU_SPAWN_CAT_WEAPONS, "POUCH_SLOTS ##pouch_slots_off DURABILITY_MULT SWORD_RECHARGE DURABILITY_NUMBERS AUTO_ATTACH FUSE_HIDE_WEAPON FUSE_HIDE_SHIELD", false},
        {UI_MENU_GRP_DYE, "##dye_all ##dye_head ##dye_body ##dye_legs", false},
        {UI_MENU_GRP_ZGW_COLORS, "##zgwc_scope ##zgwc_skin ##zgwc_hair ##zgwc_eyes ##zgwc_nails ##zgwc_shared", false},
        {UI_MENU_GRP_ARMOR_LOOK, "", false, TAB_INVENTORY, "TOTK_ARMOR_LOOK", "TOTK_ARMOR_BROWSER"},
        {UI_MENU_GRP_ARMOR, "FULL_SET_BONUS", false},
        {kNoText, "", false, TAB_INVENTORY, "TOTK_ARMOR_SETS"}}},
    {UI_MENU_TAB_GAME, UI_MENU_DOCK_PAGE_INVENTORY, {
        {kNoText, "INVENTORY_PLUS ARMOR_PREVIEW UI_LAYOUT ##ui_layout_edit", false},
        {UI_MENU_DOCK_GRP_ITEM_CAMERA, "INV_CAM INV_CAM_HOVER_DELAY INV_CAM_AUTO INV_CAM_TRANSITION_MS", false},
        {UI_MENU_DOCK_GRP_CAMERA_POSITION_PER_ARMOR_PART, "INV_CAM_HEAD_ZOOM INV_CAM_HEAD_HEIGHT INV_CAM_BODY_ZOOM INV_CAM_BODY_HEIGHT INV_CAM_LEGS_ZOOM INV_CAM_LEGS_HEIGHT", true},
        {UI_MENU_GRP_INV_LOOK, "INV_THEME ##inv_col_page ##inv_col_text ##inv_col_accent INV_BG INV_BG_FADE ##inv_bg_reload", false},
        {UI_MENU_ARMOR_FIND, "", false, TAB_INVENTORY, "TOTK_ARMOR_BROWSER", "TOTK_ARMOR_SETS"}}},
    {UI_MENU_TAB_GAME, UI_MENU_TAB_OUTFITS, {{kNoText, "", false, TAB_OUTFITS}}},
    {UI_MENU_TAB_GAME, UI_MENU_TAB_ACHIEVEMENTS, {{kNoText, "", false, TAB_ACHIEVEMENTS}}},
    {UI_MENU_TAB_GAME, UI_MENU_DOCK_PAGE_HUD, {
        {UI_MENU_DOCK_GRP_ON_SCREEN, "DYNAMIC_HUD DYNAMIC_HUD_DELAY HUD_HIDE_HEARTS HUD_HIDE_MINIMAP HUD_HIDE_CLOCK HUD_HIDE_WEATHER HUD_HIDE_TEMPERATURE HUD_HIDE_NOISE HUD_HIDE_SENSOR HUD_HIDE_GEAR HUD_HIDE_ABILITY", false},
        {UI_MENU_DOCK_GRP_READOUTS, "ENEMY_HEALTH ENEMY_HEALTH_RANGE DAMAGE_METER HEALTH_BAR STAMINA_BAR DURABILITY_HUD ACTOR_WATCHER", false},
        {UI_MENU_DOCK_GRP_POPUPS, "HIDE_RUPEE_POPUP HIDE_POE_POPUP HUD_HIDE_PICKUP HUD_HIDE_COUNTER", false},
        {UI_MENU_UI_LAYOUT, "HUD_WIDTH", false}}},
    {UI_MENU_TAB_GAME, UI_MENU_GRP_SAVES, {{kNoText, "QUICKSAVE ##go_quicksave_keys SAVE_BACKUPS SAVE_BOOT_BACKUPS SAVE_MANUAL_HISTORY ##save_history_pick ##save_history_load", false}, {kNoText, "##play_time", false}}},
    {UI_MENU_TAB_GAME, UI_MENU_TAB_CHEATS, {{kNoText, "", false, TAB_CHEATS}}},
    {UI_MENU_TAB_GAME, UI_MENU_TAB_AMIIBO, {}, 1000, TAB_AMIIBO},
    {UI_MENU_TAB_GAME, UI_MENU_TAB_AUTOBUILD, {}, 1000, TAB_AUTOBUILD},
    {UI_MENU_TAB_GAME, UI_MENU_TAB_ACTORS, {}, 1000, TAB_ACTORS},
    {UI_MENU_TAB_ONLINE, UI_MENU_COOP_PAGE_ROOM, {
        {kNoText, "##coop_beta ##coop_status COOP_MODE COOP_BROKER COOP_ROOM_CODE ##coop_active_code ##coop_clear_code ##coop_clear_broker COOP_HOST COOP_PORT COOP_PLAYER_LIMIT COOP_FAR_AREAS COOP_PASSWORD ##coop_pw_clear COOP_LOCAL_ONLY", false},
        {UI_MENU_COOP_GRP_IN_ROOM, "##coop_who* ##coop_mods", false}}},
    {UI_MENU_TAB_ONLINE, UI_MENU_COOP_PAGE_PLAYERS, {
        {kNoText, "##ping ##waypoint ##clear_pin", false},
        {kNoText, "##chat_to ##room_chat", false},
        {kNoText, "", false, TAB_PLAYERS},
        {UI_MENU_GRP_COOP_EMOTES, "##emote*", true}}},
    {UI_MENU_TAB_ONLINE, UI_MENU_COOP_PAGE_YOU, {
        {kNoText, "COOP_NAME COOP_CHARACTER", false},
        {kNoText, "COOP_NAME_COLOR ##name_field ##name_light ##name_vivid ##name_hue ##coop_auto", false}}},
    {UI_MENU_TAB_ONLINE, UI_MENU_COOP_PAGE_VOICE, {
        {kNoText, "COOP_VOICE", false},
        {UI_MENU_COOP_GRP_SPEAKING, "COOP_MIC COOP_ACTIVATION COOP_THRESHOLD COOP_GATE COOP_MIC_GAIN COOP_AGC COOP_COMPRESSOR ##testmic ##mic_peak", false},
        {UI_MENU_COOP_GRP_LISTENING, "COOP_OUTPUT COOP_PROXIMITY", false}}},
    {UI_MENU_TAB_ONLINE, UI_MENU_COOP_PAGE_TOGETHER, {
        {UI_MENU_COOP_GRP_SHARED, "COOP_PROGRESS COOP_RESCUE", false},
        {UI_MENU_COOP_GRP_BETWEEN, "COOP_TEAM COOP_DUEL COOP_DUEL_END COOP_BUMP", false},
        {UI_MENU_DOCK_GRP_ON_SCREEN, "COOP_PARTY_HUD COOP_ARROWS", false}}},
    {UI_MENU_TAB_ONLINE, UI_MENU_COOP_PAGE_TRADING, {{kNoText, "COOP_TRADING", false}, {kNoText, "", false, TAB_TRADE}}},
    {UI_MENU_TAB_ONLINE, UI_MENU_COOP_PAGE_CONNECTION, {
        {kNoText, "COOP_PING_HUD ##coop_report", false},
        {kNoText, "", false, TAB_CONNECTION}}, 760},
    {UI_MENU_TAB_CONTROLS, UI_MENU_GRP_CONTROLLER, {
        {kNoText, "PAD_LAYOUT PROMPTS ##prompts_prepare ##restart GAMEPAD_ONLY TAP_SPRINT", false},
        {UI_MENU_DOCK_GRP_STICKS, "LSTICK_DEADZONE RSTICK_DEADZONE STICK_SENS", false},
        {UI_MENU_GROUP_DUALSENSE, "##dualsense_battery DUALSENSE_TRIGGERS DUALSENSE_TRIGGER_STRENGTH DUALSENSE_LED", false}}},
    {UI_MENU_TAB_CONTROLS, UI_MENU_GRP_MOTION, {
        {UI_MENU_DOCK_GRP_MOTION, "MOTION GYRO_ROLL_FREE GYRO_CALIBRATION ##gyro_calib GYRO_AUTO_BIAS", false},
        {UI_MENU_DOCK_GRP_RUMBLE, "RUMBLE_STRENGTH RUMBLE_CURVE RUMBLE_TRIGGERS RUMBLE_HD", false}}},
    {UI_MENU_TAB_CONTROLS, UI_MENU_DOCK_PAGE_MOUSE, {
        {UI_MENU_TAB_CAMERA, "MOUSE_CAMERA MOUSE_SENS MOUSE_MODE MOUSE_AIM_SCALE", false},
        {UI_MENU_DOCK_GRP_POINTER, "MENU_CURSOR MAP_CLICK DIALOGUE_CLICK POINTER_IMAGE", false}}},
    {UI_MENU_TAB_CONTROLS, UI_MENU_DOCK_PAGE_WHEELS_AND_MAP, {
        {kNoText, "GAMEPLAY_TWEAKS_ENABLED", false},
        {UI_MENU_DOCK_GRP_ULTRAHAND, "GAMEPLAY_ULTRAHAND_ROTATE GAMEPLAY_ULTRAHAND_C_AXIS GAMEPLAY_ROTATION_SENSITIVITY GAMEPLAY_ULTRAHAND_DISTANCE GAMEPLAY_DISTANCE_SENSITIVITY", false},
        {UI_MENU_DOCK_GRP_WEAPON_AND_QUICK_MENUS, "GAMEPLAY_WEAPON_WHEEL GAMEPLAY_WEAPON_SENSITIVITY GAMEPLAY_ITEM_WHEEL GAMEPLAY_ITEM_SENSITIVITY GAMEPLAY_ITEM_AD", false},
        {UI_MENU_DOCK_GRP_MAP, "MAP_CURSOR_SPEED GAMEPLAY_MAP_ZOOM GAMEPLAY_MAP_ZOOM_SENSITIVITY", false}}},
    {UI_MENU_TAB_CONTROLS, UI_MENU_TAB_KEYBINDS, {{kNoText, "", false, TAB_KEYBINDS}}, 860},
    {UI_MENU_TAB_CAMERA, UI_MENU_GRP_GAME_CAMERA, {
        {kNoText, "FOV VERT_PLUS KEEP_PLAYER_VISIBLE CAM_SPEED_X CAM_SPEED_Y", false},
        {UI_MENU_GRP_MENU_CAM, "MENU_CAM MENU_CAM_SIDE MENU_CAM_HEIGHT MENU_CAM_DISTANCE MENU_CAM_FOV MENU_CAM_BLUR MENU_CAM_HIDE_HUD", false},
        {UI_MENU_GRP_FIRST_PERSON, "FIRST_PERSON FIRST_PERSON_FOV FIRST_PERSON_HEIGHT FIRST_PERSON_FORWARD FIRST_PERSON_HIDE_PLAYER FIRST_PERSON_VIEW FIRST_PERSON_FOLLOW_MS", false}}},
    {UI_MENU_TAB_CAMERA, UI_MENU_TAB_FREECAM, {
        {kNoText, "FREECAM_PATCH ##cam_status ##cam_cycle ##cam_leave ##cam_pause FREECAM_PAUSE ##cam_reset_pose ##cam_warp_undo FREECAM_HIDE_HUD HUD_TOGGLE_AUTO FREECAM_GUIDES FREECAM_READOUT", false},
        {UI_MENU_DOCK_GRP_LENS, "FREECAM_FOV FREECAM_ROLL ##cam_reset_roll FREECAM_DOLLY_ZOOM FREECAM_SWAY", false},
        {UI_MENU_DOCK_GRP_FLYING, "FREECAM_MOVE_SPEED FREECAM_TURN_SPEED FREECAM_SMOOTH FREECAM_LEVEL_FLIGHT FREECAM_WALLS FREECAM_INVERT_Y", false},
        {UI_MENU_DOCK_GRP_FOLLOW_LINK, "FREECAM_ORBIT FREECAM_ORBIT_SPEED FREECAM_FOLLOW FREECAM_LOOK_AT ##cam_lock FREECAM_AIM_HEIGHT FREECAM_PLAYER_LOOK", false},
        {UI_MENU_GRP_FC_VIEWS, "##cam_view ##cam_view_go ##cam_view_save", false},
        {UI_MENU_DOCK_GRP_SLOW_MOTION, "FREECAM_TIME_SCALE FREECAM_TIME_SCOPE", true}}},
    {UI_MENU_TAB_CAMERA, UI_MENU_GRP_FC_PATHS, {
        {kNoText, "##cam_path_stat ##cam_path_add ##cam_path_del ##cam_path_clr ##cam_path_play ##cam_path_pause ##cam_path_at FREECAM_PATH_DURATION FREECAM_PATH_EVEN FREECAM_PATH_LOOP FREECAM_PATH_EASE FREECAM_PATH_END FREECAM_PATH_LOCK FREECAM_PATH_DRAW FREECAM_PATH_BAR", false},
        {UI_MENU_GRP_KEYFRAME, "##cam_key ##cam_key_go ##cam_key_play ##cam_key_from ##cam_key_time ##cam_key_curve ##cam_key_set ##cam_key_insert ##cam_key_up ##cam_key_down ##cam_key_del", false},
        {UI_MENU_GRP_WHOLE_PATH, "##cam_path_east ##cam_path_north ##cam_path_up ##cam_path_turn ##cam_path_bring ##cam_path_root_link ##cam_path_root_cam", false},
        {UI_MENU_GRP_FLIGHT, "##cam_flight_stat ##cam_flight_rec ##cam_flight_play FREECAM_FLIGHT_SMOOTH", false},
        {UI_MENU_GRP_PATH_FILES, "##cam_path_save ##cam_path_load", false},
        {UI_MENU_GRP_ACTOR_PATHS, "##act_who ##act_ground ##act_give ##act_play ##act_forget", true}}},
    {UI_MENU_TAB_CAMERA, UI_MENU_GRP_PHOTOS, {
        {kNoText, "SCREENSHOT_SIZE SCREENSHOT_CROP SCREENSHOT_TIMER SCREENSHOT_HIDE_HUD SCREENSHOT_CLEAN PAD_PHOTO_FULL FREECAM_PHOTO_BUTTONS ##shots_open", false},
        {UI_MENU_SHOT_CLIPS, "SCREENSHOT_CLIPS SCREENSHOT_CLIP_RES SCREENSHOT_CLIP_FPS SCREENSHOT_CLIP_TIME SCREENSHOT_CLIP_QUALITY SCREENSHOT_CLIP_AUDIO SCREENSHOT_CLIP_HOLD ##clips_open", false},
        {UI_MENU_GRP_FC_DOF, "DOF_ENABLE DOF_FOCUS_MODE DOF_FOCUS_DIST ##dof_measure ##dof_reset_dist DOF_APERTURE DOF_STYLE DOF_MAX_BLUR DOF_NEAR_BLUR DOF_BOKEH_GAIN", false}}},
    {UI_MENU_TAB_CAMERA, UI_MENU_TAB_POSES, {
        {UI_MENU_ANIM_GRP_PLAY, "##anim_kind ##anim_find ##anim_pick ##anim_play ##anim_stop ANIM_LOOP ANIM_SPEED ##anim_pause ##anim_frame ##anim_favorite ##anim_clear_favorite", false},
        {kNoText, "##anim_face", false},
        {kNoText, "ANIM_NO_IDLE", false},
        {UI_MENU_GRP_ZGW_POSES, "##zgw_pose_manage", false}}},
    {UI_MENU_TAB_MODS, UI_MENU_MODS_INSTALLED, {{kNoText, "", false, TAB_MODS, nullptr, "TOTK_REALTIME"},
        {UI_MENU_DOCK_GRP_BUILT_IN_FIXES, "REALTIME GARMENT_MOTION CLOTH_LOOSE HIGHFPS_FIX CLIMB_FIX ##mods_quickmenu", true}}, 760},
    {UI_MENU_TAB_MODS, UI_MENU_ZGW_PAGE, {{kNoText, "", false, TAB_ZGW}}, 760},
    {UI_MENU_TAB_MODS, UI_MENU_TAB_TEXPACKS, {{kNoText, "", false, TAB_TEXPACKS}}, 760},
    {UI_MENU_TAB_COMPANION, UI_MENU_GRP_COMPANION_APP, {
        {kNoText, "##companion_open ##companion_status", false},
        {kNoText, "##companion_map ##companion_saves ##companion_mods ##companion_wiki", false},
        {kNoText, "##companion_report ##companion_logs", false}}},
    {UI_MENU_TAB_COMPANION, UI_MENU_DOCK_PAGE_LIVE_MAP, {{kNoText, "COORDS COORDS_FEED", false}}},
    {UI_MENU_GROUP_SYSTEM, UI_MENU_TAB_SOUND, {
        {UI_MENU_VOLUME, "VOLUME VOLUME_MUSIC VOLUME_SFX VOLUME_VOICE BG_MUTE", false},
        {UI_MENU_DOCK_GRP_DEVICE, "AUDIO_DEVICE AUDIO_CHANNELS", false},
        {UI_MENU_DOCK_GRP_TURN_OFF_A_SOUND, "MUTE_PICKUP_CHIME MUTE_TALK_CUE MUTE_ACTION_CUE MUTE_DIALOGUE_CUE MUTE_POUCH_FULL_CUE MUTE_HEART_REFILL MUTE_HEART_LOSS", false}}},
    {UI_MENU_GROUP_SYSTEM, UI_MENU_GRP_LANGUAGE, {
        {kNoText, "MENU_LANG LANG RTL_TEXT ##ptbr_import ##ptbr_remove", false},
        {UI_MENU_GRP_TRANSLATIONS, "##lang_export ##lang_reload ##lang_open ##lang_*", true}}},
    {UI_MENU_GROUP_SYSTEM, UI_MENU_DOCK_PAGE_MENU_LOOK, {
        {kNoText, "MENU_THEME MENU_FONT", false},
        {UI_MENU_DOCK_GRP_BACKGROUND_PICTURE, "MENU_BG MENU_BG_FIT MENU_BG_DIM MENU_BG_BLUR ##menu_bg_reload", false},
        {UI_MENU_DOCK_GRP_YOUR_OWN_COLORS, "##menu_col_* ##menu_preset_pick ##menu_preset_save ##menu_preset_delete", true}}},
    {UI_MENU_GROUP_SYSTEM, UI_MENU_TAB_GENERAL, {
        {UI_MENU_GROUP_UPDATES, "AUTO_UPDATE ##update_status ##update_notes ##update_check ##update_page ##update_download ##update_install", false},
        {kNoText, "DISCORD_RPC ASSUME_FOCUS ##version", false}}},
    {UI_MENU_GROUP_SYSTEM, UI_MENU_GROUP_REPORT, {{kNoText, "##problem_report ##open_reports PROBLEM_REC ##copy_info ##open_log", false}}},
    {UI_MENU_GROUP_SYSTEM, UI_MENU_TAB_ADVANCED, {
        {UI_MENU_GROUP_SCHED, "ASYNC_PREEMPT HOST_CHECKPOINT SYNC_AHEAD REPLAY_ASYNC REPLAY_WORKERS TIMER_1MS", true},
        {UI_MENU_GROUP_SHADERS, "PIPE_WAIT PIPE_SKIP LIB_PREBUILD LIB_PREBUILD_THREADS PIPE_PREBUILD PREWARM_XLATE GPL", true},
        {UI_MENU_GROUP_TEXMEM, "ASTC MEMORY TEX_ALIAS TEX_VRAM_PRESSURE", true},
        {UI_MENU_GROUP_FIXES, "LOD_GUARD FIX_C0 FIX_ZERO SHADER_MEMO TEX_MEMO DESC_TEMPLATE SPLIT_DRAWS", true},
        {UI_MENU_GROUP_VULKAN, "VK_VALIDATION VK_DYN_VERTEX VK_DYN_A2C VK_SUBGROUP_PIN", true},
        {UI_MENU_GROUP_DIAG, "TRACE FLIGHT FLIGHT_SPIKE_MS PASS_CRUMBS INPUT_RECORD", true},
        {kNoText, "##reset", false}}},
};

// The Online tab is there only where online co-op is offered (cfg.c cfg_online). Before the first use of kDock.
static void dock_fit(void) {
    if (cfg_online()) return;
    for (size_t p = kDock.size(); p--;)
        if (kDock[p].cat == UI_MENU_TAB_ONLINE) kDock.erase(kDock.begin() + p);
}

// Shorter names for the pages, where the heading above says the rest; search finds a row's own label too (search_hits). A "Hide ..." switch is named after what it hides and
// reads Shown / Hidden.
static const struct { const char *key; UiTextId name; bool hides; } kDockNames[] = {
    {"FULLSCREEN", UI_MENU_WINDOW_MODE}, {"VK_PRESENT", UI_MENU_DOCK_ROW_V_SYNC}, {"GPU_INDEX", UI_MENU_GPU},
    {"OUTPUT_RES", UI_MENU_OUTPUT_RES}, {"HDR_UI_NITS", UI_MENU_HDR_UI}, {"SCENE_UPSCALER", UI_MENU_DOCK_ROW_UPSCALER},
    {"RENDER_SCALE", UI_MENU_DOCK_ROW_RENDER_SCALE}, {"DLSS_CHAR_MASK", UI_MENU_DOCK_ROW_LESS_SMEAR_ON_CHARACTERS}, {"SMAA", UI_MENU_DOCK_ROW_SMAA}, {"MSAA", UI_MENU_DOCK_ROW_MSAA},
    {"MSAA_SHADING", UI_MENU_DOCK_ROW_MSAA_SHADING}, {"FXAA", UI_MENU_DOCK_ROW_GAME_S_OWN_FXAA}, {"DOWNSCALER", UI_MENU_DOCK_ROW_DOWNSCALE_FILTER},
    {"OPERATION_MODE", UI_MENU_OPERATION_MODE}, {"EYE_LIGHT", UI_MENU_EYE_LIGHT}, {"SHADOW_RES", UI_MENU_SHADOW_RES},
    {"SHADOW_SCALE", UI_MENU_SHADOW_SCALE}, {"SHADOW_RANGE", UI_MENU_DOCK_ROW_SHADOW_DISTANCE}, {"GTAO_QUALITY", UI_MENU_GRP_AO},
    {"GTAO_STRENGTH", UI_MENU_DOCK_ROW_STRENGTH}, {"GTAO_RADIUS", UI_MENU_DOCK_ROW_REACH}, {"SSGI_QUALITY", UI_MENU_RT_GI}, {"SSGI_BOUNCE", UI_MENU_DOCK_ROW_STRENGTH},
    {"SSR_QUALITY", UI_MENU_DOCK_GRP_REFLECTIONS}, {"SSR_STRENGTH", UI_MENU_DOCK_ROW_STRENGTH}, {"WORLD_LIGHTS", UI_MENU_GRP_WLIGHT},
    {"WORLD_LIGHT_COLOR", UI_MENU_TAB_COLOR}, {"WORLD_LIGHT_BRIGHTNESS", UI_MENU_COLOR_BRIGHTNESS}, {"WORLD_LIGHT_RADIUS", UI_MENU_DOCK_ROW_REACH},
    {"WORLD_LIGHT_SHADOWS", UI_MENU_GRP_SHADOWS}, {"RT_PRESET", UI_MENU_DOCK_ROW_RAY_TRACING_LEVEL}, {"RTGI", UI_MENU_RT_GI},
    {"COLOR_BLOOM", UI_MENU_DOCK_ROW_EXTRA_BLOOM}, {"COLOR_BLOOM_THRESHOLD", UI_MENU_DOCK_ROW_THRESHOLD}, {"COLOR_BLOOM_WIDTH", UI_MENU_DOCK_ROW_WIDTH},
    {"COLOR_LUT_STRENGTH", UI_MENU_CG_LUT_STRENGTH}, {"COLOR_BYPASS", UI_MENU_DOCK_ROW_COMPARE_WITH_THE_GAME_S_COLORS},
    {"COLOR_SDR_EXPOSURE", UI_MENU_DOCK_ROW_EXPOSURE}, {"COLOR_SDR_SCENE_TEMP", UI_MENU_DOCK_ROW_TEMPERATURE}, {"COLOR_CURVE", UI_MENU_GRP_CG_TONEMAP},
    {"COLOR_SPLIT_SHADOW_HUE", UI_MENU_DOCK_ROW_SHADOW_COLOR}, {"COLOR_SPLIT_HIGHLIGHT_HUE", UI_MENU_DOCK_ROW_HIGHLIGHT_COLOR},
    {"WALK_SCALE", UI_MENU_DOCK_ROW_WALKING_SPEED}, {"ULTRAHAND_PARTS", UI_MENU_DOCK_ROW_UNLIMITED_ULTRAHAND_PARTS}, {"DREAM_HOME", UI_MENU_DOCK_ROW_BIGGER_DREAM_HOME},
    {"DURABILITY_MULT", UI_MENU_DURABILITY_MULT}, {"HUD_WIDTH", UI_MENU_HUD_WIDTH}, {"DUALSENSE_LED", UI_MENU_DOCK_ROW_LIGHTBAR_COLOR},
    {"FREECAM_PATCH", UI_MENU_TAB_FREECAM}, {"FREECAM_FOV", UI_MENU_FOV}, {"FREECAM_ROLL", UI_MENU_DOCK_ROW_ROLL},
    {"MODS_OVERLAY", UI_MENU_MODS_OVERLAY},
    {"COOP_PORT", UI_MENU_COOP_PORT}, {"COOP_PLAYER_LIMIT", UI_MENU_COOP_LIMIT}, {"COOP_FAR_AREAS", UI_MENU_COOP_FAR_AREAS}, {"COOP_MIC", UI_MENU_COOP_MIC}, {"COOP_OUTPUT", UI_MENU_COOP_OUTPUT},
    {"HUD_HIDE_HEARTS", UI_MENU_LE_P_HEARTS, true}, {"HUD_HIDE_MINIMAP", UI_MENU_DOCK_ROW_MINIMAP, true}, {"HUD_HIDE_CLOCK", UI_MENU_OV_CLOCK, true},
    {"HUD_HIDE_WEATHER", UI_MENU_WORLD_WEATHER, true}, {"HUD_HIDE_TEMPERATURE", UI_MENU_DOCK_ROW_TEMPERATURE_GAUGE, true},
    {"HUD_HIDE_NOISE", UI_MENU_DOCK_ROW_NOISE_METER, true}, {"HUD_HIDE_SENSOR", UI_MENU_DOCK_ROW_SENSOR, true}, {"HUD_HIDE_GEAR", UI_MENU_DOCK_ROW_GEAR_ICONS, true},
    {"HUD_HIDE_ABILITY", UI_MENU_DOCK_ROW_POWER_ICON, true}, {"HIDE_RUPEE_POPUP", UI_MENU_LE_P_RUPEES, true}, {"HIDE_POE_POPUP", UI_MENU_DOCK_ROW_POES, true},
    {"HUD_HIDE_PICKUP", UI_MENU_DOCK_ROW_PICKED_UP_ITEMS, true}, {"HUD_HIDE_COUNTER", UI_MENU_DOCK_ROW_ITEM_COUNTER, true},
    {"HIDE_ITEM_SPARKLE", UI_MENU_DOCK_ROW_SPARKLE_ON_ITEMS, true}, {"HIDE_DIALOGUE_HINT", UI_MENU_DOCK_ROW_QUEST_HINT_IN_SPEECH_BUBBLES, true},
};

// A setting that does something only while another one is on: it stands under that one, indented, and only then.
static const struct { const char *key, *parent; } kDockNeeds[] = {
    {"HDR_PEAK_NITS", "HDR"}, {"HDR_GAME_NITS", "HDR"}, {"HDR_UI_NITS", "HDR"}, {"HDR_HUE", "HDR"},
    {"PROFILER_VIEW", "PERF_OVERLAY"}, {"ENEMY_HEALTH_RANGE", "ENEMY_HEALTH"}, {"DYNAMIC_HUD_DELAY", "DYNAMIC_HUD"}, {"DLSS", "SCENE_UPSCALER"}, {"DLSS_PRESET", "SCENE_UPSCALER"},
    {"DLSS_CHAR_MASK", "SCENE_UPSCALER"}, {"FSR_SHARPNESS", "SCENE_UPSCALER"}, {"MSAA_SHADING", "MSAA"},
    {"GTAO_HALF_RES", "GTAO_QUALITY"}, {"GTAO_STRENGTH", "GTAO_QUALITY"}, {"GTAO_RADIUS", "GTAO_QUALITY"}, {"SSGI_BOUNCE", "SSGI_QUALITY"},
    {"SSR_STRENGTH", "SSR_QUALITY"},
    {"EMITTER_KIND", "EMITTERS"}, {"EMITTER_AMOUNT", "EMITTERS"}, {"EMITTER_RADIUS", "EMITTERS"},
    {"COLOR_BLOOM_THRESHOLD", "COLOR_BLOOM"}, {"COLOR_BLOOM_WIDTH", "COLOR_BLOOM"}, {"COLOR_LUT_STRENGTH", "COLOR_LUT"},
    {"INV_CAM_HOVER_DELAY", "INV_CAM"}, {"INV_CAM_AUTO", "INV_CAM"}, {"INV_CAM_TRANSITION_MS", "INV_CAM"},
    {"DUALSENSE_TRIGGER_STRENGTH", "DUALSENSE_TRIGGERS"}, {"FIRST_PERSON_FOV", "FIRST_PERSON"},
    {"MENU_CAM_SIDE", "MENU_CAM"}, {"MENU_CAM_HEIGHT", "MENU_CAM"}, {"MENU_CAM_DISTANCE", "MENU_CAM"},
    {"MENU_CAM_FOV", "MENU_CAM"}, {"MENU_CAM_BLUR", "MENU_CAM"}, {"MENU_CAM_HIDE_HUD", "MENU_CAM"},
    {"FIRST_PERSON_HEIGHT", "FIRST_PERSON"}, {"FIRST_PERSON_FORWARD", "FIRST_PERSON"},
    {"FIRST_PERSON_HIDE_PLAYER", "FIRST_PERSON"}, {"FIRST_PERSON_VIEW", "FIRST_PERSON"},
    {"FIRST_PERSON_FOLLOW_MS", "FIRST_PERSON"}, {"MENU_BG_FIT", "MENU_BG"}, {"MENU_BG_DIM", "MENU_BG"},
    {"MENU_BG_BLUR", "MENU_BG"}, {"INV_BG_FADE", "INV_BG"}, {"FREECAM_ORBIT_SPEED", "FREECAM_ORBIT"}, {"DOF_FOCUS_MODE", "DOF_ENABLE"},
    {"DOF_FOCUS_DIST", "DOF_ENABLE"}, {"##dof_measure", "DOF_ENABLE"}, {"##dof_reset_dist", "DOF_ENABLE"},
    {"DOF_APERTURE", "DOF_ENABLE"}, {"DOF_STYLE", "DOF_ENABLE"}, {"DOF_MAX_BLUR", "DOF_ENABLE"},
    {"DOF_NEAR_BLUR", "DOF_ENABLE"}, {"DOF_BOKEH_GAIN", "DOF_ENABLE"},
    {"WATERCOLOR_EDGES", "WATERCOLOR"}, {"RETRO_STRENGTH", "RETRO_FILTER"}, {"COLORBLIND_STRENGTH", "COLORBLIND_MODE"},
    {"DEPTH_COLOR_RANGE", "DEPTH_COLOR"}, {"DEPTH_COLOR_BLEND", "DEPTH_COLOR"}, {"DEPTH_COLOR_DARKEN", "DEPTH_COLOR"},
    {"DEPTH_FOG_START", "DEPTH_FOG"}, {"DEPTH_FOG_END", "DEPTH_FOG"}, {"DEPTH_FOG_CUTOFF", "DEPTH_FOG"},
    {"DEPTH_FOG_FOCUS", "DEPTH_FOG"}, {"##depth_fog_color", "DEPTH_FOG"},
    {"AUTO_EXPOSURE_TIME", "AUTO_EXPOSURE"}, {"AUTO_EXPOSURE_DARKEN", "AUTO_EXPOSURE"}, {"AUTO_EXPOSURE_BRIGHTEN", "AUTO_EXPOSURE"},
    {"MOTION_BLUR_OBJECTS", "MOTION_BLUR"},
};

static const char kDockStart[] = "FULLSCREEN OUTPUT_RES FPS_LIMIT SCENE_UPSCALER CEL_SHADING VOLUME MENU_LANG";

struct DockRow { std::string key; UiTextId name; int flags; std::string parent; };

static std::string dock_key(const char *s, size_t n) {
    return *s == '#' ? std::string(s, n) : "TOTK_" + std::string(s, n);
}

static DockRow dock_row(std::string key) {
    static const std::unordered_map<std::string, std::pair<UiTextId, bool>> names = [] {
        std::unordered_map<std::string, std::pair<UiTextId, bool>> m;
        for (const auto &e : kDockNames) m[dock_key(e.key, strlen(e.key))] = {e.name, e.hides};
        return m;
    }();
    static const std::unordered_map<std::string, std::string> needs = [] {
        std::unordered_map<std::string, std::string> m;
        for (const auto &e : kDockNeeds) m[dock_key(e.key, strlen(e.key))] = dock_key(e.parent, strlen(e.parent));
        return m;
    }();
    DockRow r{key, kNoText, OPT_SHOW, ""};
    if (auto it = names.find(key); it != names.end()) {
        r.name = it->second.first;
        if (it->second.second) r.flags |= OPT_SHOWN_HIDDEN;
    }
    if (auto it = needs.find(key); it != needs.end()) r.parent = it->second, r.flags |= OPT_INDENT;
    return r;
}

static UiTextId dock_name(const char *key) { return dock_row(key).name; }

static std::vector<DockRow> dock_parse(const char *s) {
    std::vector<DockRow> out;
    while (*s) {
        size_t n = strcspn(s, " ");
        if (n) out.push_back(dock_row(dock_key(s, n)));
        s += n;
        while (*s == ' ') s++;
    }
    return out;
}

static const std::vector<DockRow> &dock_rows_of(int page, int group) {
    static std::vector<std::vector<std::vector<DockRow>>> all;
    if (all.empty())
        for (const DockPage &p : kDock) {
            all.emplace_back();
            for (const DockGroup &g : p.groups) all.back().push_back(dock_parse(g.rows));
        }
    return all[page][group];
}

// ---- where the index has each row
static std::unordered_map<std::string, int> g_dock_at;   // key -> its first place in g_index
static unsigned g_dock_ver;
static double g_dock_time = -1;

static int dock_entry(const std::string &key) {
    auto it = g_dock_at.find(key);
    return it == g_dock_at.end() ? -1 : it->second;
}

static bool dock_changed(const std::string &key) {
    const CfgMeta *m = cfg_meta(key.c_str());
    if (!m) return false;
    const char *v = cfg_get(key.c_str());
    if (!v || !*v || !strcmp(v, m->def)) return false;
    char *a, *b;   // 100 and 100.0 are one value
    const double x = strtod(v, &a), y = strtod(m->def, &b);
    return a == v || *a || b == m->def || *b || fabs(x - y) > 1e-6;
}

static bool dock_on_value(const std::string &key) {
    const char *v = cfg_meta(key.c_str()) ? cfg_value(key.c_str()) : "";
    return *v && strcmp(v, "0") && strcasecmp(v, "off") && strcasecmp(v, "none");
}

static bool dock_shows(const DockRow &r) {
    return dock_entry(r.key) >= 0 && (r.parent.empty() || dock_on_value(r.parent));
}

// The rows of a group as they are now: the plan's names that show, with a name ending in * for every row that starts so.
static std::vector<DockRow> dock_group_rows(int page, int group) {
    const DockGroup &g = kDock[page].groups[group];
    std::vector<DockRow> out;
    if (g.tab >= 0) {
        bool in = !g.from;
        for (const SearchEntry &e : g_index) {
            if (e.tab != g.tab || e.key.empty()) continue;
            if (g.from && e.key == g.from) in = true;
            if (g.to && e.key == g.to) break;
            if (in) out.push_back(dock_row(e.key));
        }
        return out;
    }
    for (const DockRow &r : dock_rows_of(page, group)) {
        if (r.key.back() == '*') {
            const size_t n = r.key.size() - 1;
            for (const SearchEntry &e : g_index) {
                if (e.key.compare(0, n, r.key, 0, n)) continue;
                bool listed = false;
                for (const DockRow &o : dock_rows_of(page, group)) listed |= o.key == e.key;
                if (!listed) out.push_back(dock_row(e.key));
            }
        } else if (dock_shows(r)) {
            out.push_back(r);
        }
    }
    return out;
}

static int dock_page_of(const char *key, int tab, int *group) {
    const std::string k = key;
    for (int p = 0; p < (int)kDock.size(); p++)
        for (int g = 0; g < (int)kDock[p].groups.size(); g++) {
            if (kDock[p].groups[g].tab < 0 && kDock[p].groups[g].rows[0]) {
                for (const DockRow &r : dock_rows_of(p, g))
                    if (r.key == k || (r.key.back() == '*' && !k.compare(0, r.key.size() - 1, r.key, 0, r.key.size() - 1))) {
                        if (group) *group = g;
                        return p;
                    }
            }
        }
    for (int p = 0; p < (int)kDock.size(); p++) {
        if (tab >= 0 && kDock[p].own == tab) return p;
        for (int g = 0; g < (int)kDock[p].groups.size(); g++)
            if (kDock[p].groups[g].tab >= 0 && (tab < 0 || kDock[p].groups[g].tab == tab))
                for (const DockRow &r : dock_group_rows(p, g))
                    if (r.key == k) {
                        if (group) *group = g;
                        return p;
                    }
    }
    return -1;
}

static std::vector<int> g_dock_new;   // for each page, how many of its rows are new and not seen yet (ui/new_settings.h)

static void dock_count_new(void) {
    static unsigned counted;
    static double when = -1;
    if (g_dock_new.size() == kDock.size() && counted == g_new_settings.version() && when == g_dock_time) return;
    counted = g_new_settings.version();
    when = g_dock_time;
    g_dock_new.assign(kDock.size(), 0);
    if (g_new_settings.none()) return;
    for (int p = 0; p < (int)kDock.size(); p++)
        for (int g = 0; g < (int)kDock[p].groups.size(); g++)
            for (const DockRow &r : dock_group_rows(p, g)) g_dock_new[p] += g_new_settings.due(r.key.c_str());
}

static void dock_index(float scale) {
    if (g_dock_time >= 0 && g_dock_ver == cfg_set_version() && ImGui::GetTime() - g_dock_time < 0.5 && !g_index.empty()) return;
    search_index(scale);
    g_dock_ver = cfg_set_version();
    g_dock_time = ImGui::GetTime();
    g_dock_at.clear();
    for (int i = 0; i < (int)g_index.size(); i++)
        if (!g_index[i].key.empty()) g_dock_at.emplace(g_index[i].key, i);
    static bool told;   // the check that the plan leaves nothing out, in the log of a menu test run
    if (!told && g_test.at) {
        told = true;
        int missing = 0;
        for (const SearchEntry &e : g_index)
            if (!e.key.empty() && dock_page_of(e.key.c_str(), -1, nullptr) < 0) {
                rt_log("menu: on no page: %s \"%s\" (%s)", e.key.c_str(), e.label.c_str(), menu_text(kTabNames[e.tab]));
                missing++;
            }
        for (int p = 0; p < (int)kDock.size(); p++)
            for (int g = 0; g < (int)kDock[p].groups.size(); g++)
                for (const DockRow &r : dock_rows_of(p, g))
                    if (r.key.back() != '*' && dock_entry(r.key) < 0)
                        rt_log("menu: %s does not show now (%s)", r.key.c_str(), menu_text(kDock[p].name));
        rt_log("menu: %d rows, %d on no page", (int)g_dock_at.size(), missing);
    }
}

// ---- drawing rows out of their functions
struct DockPass { const std::vector<DockRow> *rows; size_t from, to; };

static int dock_rule(void *ctx, const char *key, const char **name) {
    const DockPass &p = *(const DockPass *)ctx;
    if (!key) return OPT_SKIP;
    for (size_t i = p.from; i < p.to; i++)
        if ((*p.rows)[i].key == key) {
            if ((*p.rows)[i].name != kNoText) *name = menu_text((*p.rows)[i].name);
            return (*p.rows)[i].flags;
        }
    return OPT_SKIP;
}

// The rows in the order given: each pass of a row function draws as many as come in that function's own order.
static void dock_draw(const std::vector<DockRow> &rows, float scale) {
    for (size_t i = 0; i < rows.size();) {
        int at = dock_entry(rows[i].key);
        if (at < 0) {
            i++;
            continue;
        }
        size_t n = i + 1;
        for (int last = at; n < rows.size(); n++) {
            const int next = dock_entry(rows[n].key);
            if (next < last || g_index[next].tab != g_index[at].tab) break;
            last = next;
        }
        DockPass pass = {&rows, i, n};
        opt_host_rule(dock_rule, &pass);
        draw_page(g_index[at].tab, scale);
        i = n;
    }
    opt_host_rule(nullptr, nullptr);
}

struct DockSpan { const char *from, *to; bool in; };

static int dock_span_rule(void *ctx, const char *key, const char **) {
    DockSpan &s = *(DockSpan *)ctx;
    if (key && s.from && !strcmp(key, s.from)) s.in = true;
    if (key && s.to && !strcmp(key, s.to)) s.in = false;
    return s.in ? OPT_SHOW : OPT_SKIP;
}

static std::unordered_map<std::string, bool> g_dock_open;   // the folded groups the player opened

static std::string dock_fold_id(int page, int group) { return "##fold_" + std::to_string(page) + "_" + std::to_string(group); }

// "Set this page back to default", the last row of a page with changed settings.
static std::vector<std::string> dock_page_changed(int page) {
    std::vector<std::string> keys;
    for (int g = 0; g < (int)kDock[page].groups.size(); g++)
        for (const DockRow &r : dock_group_rows(page, g))
            if (dock_changed(r.key) && !cfg_from_env(r.key.c_str()) && r.key != "TOTK_DREAM_HOME" &&   // left alone as in reset_all
                r.key != "TOTK_GFX_PRESET")   // a note of what was applied, not a setting
                keys.push_back(r.key);
    return keys;
}

static void dock_draw_page(int page, float scale) {
    const DockPage &p = kDock[page];
    for (int g = 0; g < (int)p.groups.size(); g++) {
        const DockGroup &grp = p.groups[g];
        const std::vector<DockRow> rows = dock_group_rows(page, g);
        if (rows.empty() && (grp.tab < 0 || grp.from || grp.to)) continue;   // a whole function may have only a text to show
        if (grp.fold) {
            int changed = 0;
            bool fresh = false;
            for (const DockRow &r : rows) changed += dock_changed(r.key), fresh |= g_new_settings.due(r.key.c_str());
            const std::string id = dock_fold_id(page, g);
            bool &open = g_dock_open[id];
            char note[160];
            int k = snprintf(note, sizeof note, menu_text(open ? UI_MENU_DOCK_HIDE : rows.size() == 1 ? UI_MENU_DOCK_1_SETTING : UI_MENU_DOCK_D_SETTINGS),
                             (int)rows.size());
            if (changed && k > 0 && k < (int)sizeof note) snprintf(note + k, sizeof note - k, menu_text(UI_MENU_DOCK_CHANGED), changed);
            if (opt_host_fold(id.c_str(), menu_text(grp.title), note, open, fresh)) open = !open;
            if (!open) continue;
        } else if (grp.title != kNoText) {
            opt_host_heading(menu_text(grp.title));
        } else if (g) {
            ImGui::Dummy(ImVec2(0, 12 * scale));
        }
        if (grp.tab < 0) {
            dock_draw(rows, scale);
        } else {
            DockSpan span = {grp.from, grp.to, !grp.from};
            opt_host_rule(dock_span_rule, &span);
            draw_page(grp.tab, scale);
            opt_host_rule(nullptr, nullptr);
        }
    }
    if (const int n = (int)dock_page_changed(page).size()) {
        char count[12];
        snprintf(count, sizeof count, "%d", n);
        ImGui::Dummy(ImVec2(0, 12 * scale));
        if (opt_text_row("##page_reset", menu_text(UI_MENU_DOCK_PAGE_RESET), count, nullptr, menu_text(UI_MENU_DOCK_PAGE_RESET_DESC),
                         false) == 2)
            g_ask_popup = "##page_reset_confirm";
    }
}

// Restart and Quit, on the start page and in the search (both also stand in the footer of every page).
static const struct { const char *id; UiTextId name, desc; const char *ask; } kDockLeave[] = {
    {"##restart_game", UI_MENU_DOCK_RESTART_THE_GAME, UI_MENU_DOCK_RESTART_DESC, "##restart_confirm"},
    {"##quit", UI_MENU_DOCK_QUIT_THE_GAME, UI_MENU_DOCK_QUIT_DESC, "##quit_confirm"},
};
static int dock_draw_leave(const char *query) {
    int n = 0;
    for (const auto &l : kDockLeave) {
        if (query && !search_score(query, menu_text(l.name), "", "", "", "", "")) continue;
        if (opt_text_row(l.id, menu_text(l.name), "", nullptr, menu_text(l.desc), false) == 2) g_ask_popup = l.ask;
        n++;
    }
    return n;
}

static void dock_page_reset_confirm(void) {
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal("##page_reset_confirm", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize))
        return;
    const std::vector<std::string> keys = dock_page_changed(g_dock_page);
    ImGui::Text(menu_text(UI_MENU_DOCK_PAGE_RESET_CONFIRM), (int)keys.size());
    ImGui::Spacing();
    const char *yes = menu_text(UI_MENU_RESET_YES), *no = menu_text(UI_MENU_RESET_NO);
    const float bw = fmaxf(ImGui::CalcTextSize(yes).x, ImGui::CalcTextSize(no).x) + ImGui::GetStyle().FramePadding.x * 4;
    bool close = ImGui::Button(no, ImVec2(bw, 0));
    if (ImGui::IsWindowAppearing()) ImGui::SetItemDefaultFocus();
    ImGui::SameLine();
    if (ImGui::Button(yes, ImVec2(bw, 0))) {
        std::vector<const char *> list;
        for (const std::string &k : keys) list.push_back(k.c_str());
        if (!list.empty()) rt_log("menu: set %d settings of a page back", cfg_reset(list.data(), (int)list.size()));
        opt_save_soon();
        opt_focus_first();   // the row is gone with the changes
        close = true;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)) close = true;
    if (close) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

static void dock_draw_start(float scale) {
    dock_draw({dock_row("##device_preset")}, scale);
    opt_host_heading(menu_text(UI_MENU_DOCK_COMMON_SETTINGS));
    const std::vector<DockRow> common = dock_parse(kDockStart);
    dock_draw(common, scale);
    opt_host_heading(menu_text(UI_MENU_TAB_GAME));
    dock_draw_leave(nullptr);
    std::vector<DockRow> mine;
    for (const SearchEntry &e : g_index) {
        if (!dock_changed(e.key) || g_index[dock_entry(e.key)].key.data() != e.key.data()) continue;
        bool listed = false;
        for (const DockRow &r : common) listed |= r.key == e.key;
        if (listed || dock_page_of(e.key.c_str(), -1, nullptr) < 0) continue;
        DockRow r = dock_row(e.key);
        if (!r.parent.empty() && !dock_on_value(r.parent)) continue;
        r.flags &= ~OPT_INDENT;
        if (!r.parent.empty()) r.name = kNoText;   // "Strength" alone says nothing away from its page
        mine.push_back(r);
    }
    if (!mine.empty()) {
        opt_host_heading(menu_text(UI_MENU_DOCK_CHANGED_BY_YOU));
        dock_draw(mine, scale);
    }
}

// The search: the settings themselves, under the page each is on, best page first, so a value can be changed right there.
static void dock_draw_results(float scale) {
    static char shown_for[sizeof g_query];
    if (g_typing || strcmp(shown_for, g_query)) opt_desc_follow_first();
    snprintf(shown_for, sizeof shown_for, "%s", g_query);
    struct Found { int page; std::vector<DockRow> rows; };
    std::vector<Found> found;
    int total = 0;
    for (int p = 1; p < (int)kDock.size(); p++) {
        const char *cat = menu_text(kDock[p].cat), *name = menu_text(kDock[p].name);
        if (!search_score(g_query, name, "", "", "", cat, "")) continue;
        char id[24], label[256];
        snprintf(id, sizeof id, "##page%d", p);
        snprintf(label, sizeof label, "%s \xE2\x80\xBA %s", cat, name);
        if (opt_text_row(id, label, menu_text(UI_MENU_AMIIBO_OPEN), nullptr, menu_text(UI_MENU_SEARCH_PAGE_DESC), false) == 2) {
            nav_push();
            g_query[0] = 0;
            g_tab_request = p;
        }
        total++;
    }
    total += dock_draw_leave(g_query);
    for (const SearchHit &h : search_hits()) {
        const SearchEntry &e = g_index[h.index];
        if (e.key.empty() || dock_entry(e.key) != h.index || total >= 40) continue;
        const int page = dock_page_of(e.key.c_str(), e.tab, nullptr);
        if (page < 0) continue;
        Found *f = nullptr;
        for (Found &x : found)
            if (x.page == page) f = &x;
        if (!f) found.push_back({page, {}}), f = &found.back();
        DockRow r = dock_row(e.key);
        r.flags &= ~OPT_INDENT;
        if (!r.parent.empty()) r.name = kNoText;
        f->rows.push_back(r);
        total++;
    }
    for (const Found &f : found) {
        char head[256];
        snprintf(head, sizeof head, "%s \xE2\x80\xBA %s", menu_text(kDock[f.page].cat), menu_text(kDock[f.page].name));
        opt_host_heading(head);
        dock_draw(f.rows, scale);
    }
    if (!total) opt_text(UI_MENU_SEARCH_NONE);
}

// ---- the window
static std::string g_dock_row[64];      // the row each page was left on
static bool g_dock_away;                // held out of view: the game alone, with the row's value in a strip

static int dock_go(int tab, const char *key) {   // tab: the row function that draws it
    int group = -1, page = dock_page_of(key, tab, &group);
    if (page < 0) return g_dock_page;
    if (group >= 0 && kDock[page].groups[group].fold)
        g_dock_open[dock_fold_id(page, group)] = true;
    return page;
}

static float dock_cap(ImDrawList *dl, float x, float mid, const char *text, float u, ImU32 col) {   // a key's name in a box
    ImFont *font = ImGui::GetFont();
    const float fs = ImGui::GetFontSize() * 0.74f, w = font->CalcTextSizeA(fs, FLT_MAX, 0, text).x + 12 * u;
    dl->AddRect(ImVec2(x, mid - 11 * u), ImVec2(x + w, mid + 11 * u), (col & 0x00FFFFFFu) | 0x50000000u, 5 * u);
    dl->AddText(font, fs, ImVec2(x + 6 * u, mid - fs * 0.5f), col, text);
    return x + w;
}

// A gamepad button in the short form printed on the pad: LB on an Xbox pad, L on a Nintendo one, L1 on a PlayStation one.
static const char *dock_pad(int p) {
    const int south = input_pad_label(PAD_SOUTH);
    if (south == PAD_LABEL_CROSS) return binds_pad_label(p);
    const bool nin = south == PAD_LABEL_B;
    switch (p) {
    case PAD_L: return nin ? "L" : "LB";
    case PAD_R: return nin ? "R" : "RB";
    case PAD_ZL: return nin ? "ZL" : "LT";
    case PAD_ZR: return nin ? "ZR" : "RT";
    case PAD_RSTICK: return "RS";
    case PAD_WEST: return nin ? "Y" : "X";
    case PAD_NORTH: return nin ? "X" : "Y";
    }
    return binds_pad_label(p);
}

static bool dock_button(const char *id, const char *label, ImVec2 at, float h, float u, float *w) {
    const ImGuiStyle &st = ImGui::GetStyle();
    const float fs = ImGui::GetFontSize() * 0.88f;
    *w = ImGui::GetFont()->CalcTextSizeA(fs, FLT_MAX, 0, label).x + 28 * u;
    ImGui::SetCursorScreenPos(ImVec2(at.x - *w, at.y));
    ImGui::PushStyleColor(ImGuiCol_NavCursor, ImVec4(0, 0, 0, 0));
    const bool hit = ImGui::InvisibleButton(id, ImVec2(*w, h), ImGuiButtonFlags_EnableNav);
    ImGui::PopStyleColor();
    const bool on = ImGui::IsItemHovered() || (ImGui::IsItemFocused() && GImGui->NavCursorVisible);
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    dl->AddRectFilled(a, b, on ? ImGui::GetColorU32(st.Colors[ImGuiCol_TabSelected])
                               : (ImGui::GetColorU32(st.Colors[ImGuiCol_Text]) & 0x00FFFFFFu) | 0x1E000000u, 6 * u);
    dl->AddText(ImGui::GetFont(), fs, ImVec2(a.x + 14 * u, a.y + (h - fs) * 0.5f), ImGui::GetColorU32(st.Colors[ImGuiCol_Text]), label);
    return hit;
}

static void layout_dock(uint32_t w, uint32_t h, float scale) {
    armor_ready = armor_screen::ready(w, h);
    GImGui->NavWindowingTarget = nullptr;   // X is "back to default" here, not the library's window switcher
    opt_host_words(menu_text(UI_MENU_OV_SHOWN), menu_text(UI_MENU_DOCK_HIDDEN), menu_text(UI_MENU_DOCK_MORE),
                   menu_text(UI_MENU_DOCK_LESS), menu_text(UI_MENU_DOCK_SET_BACK),
                   menu_text(UI_MENU_DOCK_DEFAULT_S), menu_text(UI_MENU_DOCK_NEEDS_A_RESTART));
    dock_index(scale);
    dock_count_new();
    const float u = 1.5f * scale;
    const ImGuiStyle &st = ImGui::GetStyle();
    const ImVec4 bg4 = st.Colors[ImGuiCol_WindowBg];
    const bool light_ui = style_is_light(st);
    const ImU32 bg = ImGui::GetColorU32(ImVec4(bg4.x, bg4.y, bg4.z, 0.95f));
    const float dark = light_ui ? 0.94f : 0.68f;
    const ImU32 bar = ImGui::GetColorU32(ImVec4(bg4.x * dark, bg4.y * dark, bg4.z * dark, 0.97f));
    const ImU32 fg = ImGui::GetColorU32(st.Colors[ImGuiCol_Text]), quiet = ImGui::GetColorU32(st.Colors[ImGuiCol_TextDisabled]);
    const ImU32 gold = ImGui::GetColorU32(st.Colors[ImGuiCol_TabSelectedOverline]);
    const bool pad = GImGui->NavInputSource == ImGuiInputSource_Gamepad;

    ImGui::SetNextWindowPos(ImVec2(0, 0), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2((float)w, (float)h), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::Begin("##menu", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBackground |
                                        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(2);
    g_modal = GImGui->OpenPopupStack.Size > 0;
    const bool busy = g_modal || g_typing || binds_modal() || opt_entry_active() || opt_list_open();
    auto hit = [](ImGuiKey a, ImGuiKey b) { return ImGui::IsKeyPressed(a, false) || ImGui::IsKeyPressed(b, false); };
    for (ImGuiKey k : {ImGuiKey_PageUp, ImGuiKey_PageDown}) ImGui::SetKeyOwner(k, ImGui::GetID("##pages"));

    // tabs and pages: Q / E or the shoulders, Page Up / Down or the triggers
    static std::unordered_map<int, int> left_at;   // the page each tab was left on
    std::vector<int> tabs;                                 // each tab's first page
    for (int p = 0; p < (int)kDock.size(); p++)
        if (!p || kDock[p].cat != kDock[p - 1].cat) tabs.push_back(p);
    if (g_dock_page >= (int)kDock.size()) g_dock_page = 0;
    int tab_now = 0;
    for (int t = 0; t < (int)tabs.size(); t++)
        if (kDock[tabs[t]].cat == kDock[g_dock_page].cat) tab_now = t;
    auto tab_page = [&](int t) {
        auto it = left_at.find(kDock[tabs[t]].cat);
        return it == left_at.end() ? tabs[t] : it->second;
    };
    if (!busy) {
        const int nt = (int)tabs.size();
        const int dt = hit(ImGuiKey_GamepadR1, ImGuiKey_E) ? 1 : hit(ImGuiKey_GamepadL1, ImGuiKey_Q) ? -1 : 0;
        const int dp = hit(ImGuiKey_GamepadR2, ImGuiKey_PageDown) ? 1 : hit(ImGuiKey_GamepadL2, ImGuiKey_PageUp) ? -1 : 0;
        const int first = tabs[tab_now], count = (tab_now + 1 < nt ? tabs[tab_now + 1] : (int)kDock.size()) - first;
        if (dt) g_tab_request = tab_page((tab_now + dt + nt) % nt), g_query[0] = 0;
        else if (dp) g_tab_request = first + (g_dock_page - first + dp + count) % count, g_query[0] = 0;
    }
    if (g_tab_request >= 0) {
        if (!g_searching && g_tab_request != g_dock_page) g_dock_row[g_dock_page] = opt_focused_key();
        g_dock_page = g_tab_request < (int)kDock.size() ? g_tab_request : 0;
        left_at[kDock[g_dock_page].cat] = g_dock_page;
        g_focus_page = g_dock_page;
        if (!g_jump && !g_dock_row[g_dock_page].empty()) opt_focus_key(g_dock_row[g_dock_page].c_str());
        g_jump = false;
        g_tab_request = -1;
        for (int t = 0; t < (int)tabs.size(); t++)
            if (kDock[tabs[t]].cat == kDock[g_dock_page].cat) tab_now = t;
    }
    const DockPage &page = kDock[g_dock_page];
    const bool searching = g_query[0] != 0, start = g_dock_page == 0;
    const float top_h = floorf(56 * u), foot_h = floorf(44 * u);
    const float panel_w = floorf(fminf((searching || start ? 584 : page.width) * u, w * 0.96f));
    const float list_w = start && !searching ? 0 : floorf(190 * u);
    const float panel_b = h - foot_h;
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(ImVec2(0, 0), ImVec2((float)w, top_h), bar);
    dl->AddRectFilled(ImVec2(0, top_h), ImVec2(panel_w, panel_b), bg);
    dl->AddRectFilled(ImVec2(0, panel_b), ImVec2((float)w, (float)h), bar);

    // the tabs
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
    float x = 20 * u;
    x = dock_cap(dl, x, top_h * 0.5f, pad ? dock_pad(PAD_L) : "Q", u, quiet) + 4 * u;
    float names_w = 0;
    for (int t : tabs) names_w += ImGui::CalcTextSize(menu_text(kDock[t].cat)).x;
    // the search field gives way first, then the room between the tabs, then the size of their names (1280 pixels wide)
    const float full = ImGui::GetFontSize(), span = w - 20 * u - 12 * u - 40 * u - x;
    const float ts = full * fmaxf(0.7f, fminf(1.0f, (span - (90 + 12 * tabs.size()) * u) / names_w));
    names_w *= ts / full;
    const float room = span - names_w, gap = fmaxf(12 * u, fminf(28 * u, (room - 120 * u) / tabs.size()));
    const float find_w = fmaxf(80 * u, fminf(230 * u, room - gap * tabs.size()));
    for (int t = 0; t < (int)tabs.size(); t++) {
        const char *name = menu_text(kDock[tabs[t]].cat);
        const ImVec2 sz = ImGui::GetFont()->CalcTextSizeA(ts, FLT_MAX, 0, name);
        const float bw = sz.x + gap;
        ImGui::SetCursorScreenPos(ImVec2(x, 0));
        ImGui::PushID(t);
        if (ImGui::InvisibleButton("##tab", ImVec2(bw, top_h))) g_tab_request = tab_page(t), g_query[0] = 0;
        ImGui::PopID();
        const bool on = t == tab_now && !searching;
        dl->AddText(ImGui::GetFont(), ts, ImVec2(x + gap * 0.5f, (top_h - sz.y) * 0.5f), on || ImGui::IsItemHovered() ? fg : quiet, name);
        bool fresh = false;
        for (int p = tabs[t]; p < (int)kDock.size() && kDock[p].cat == kDock[tabs[t]].cat; p++) fresh |= g_dock_new[p] != 0;
        if (fresh) opt_new_dot(dl, x + gap * 0.5f + sz.x - 2 * u, (top_h - sz.y) * 0.5f, sz.y);
        if (on) dl->AddRectFilled(ImVec2(x + gap * 0.5f, top_h - 3 * u), ImVec2(x + bw - gap * 0.5f, top_h), fg);
        x += bw;
    }
    dock_cap(dl, x + 4 * u, top_h * 0.5f, pad ? dock_pad(PAD_R) : "E", u, quiet);
    // the search field
    bool search_enter;
    {
        const float fw = find_w;
        ImGui::SetCursorScreenPos(ImVec2(w - 20 * u - fw, (top_h - ImGui::GetFrameHeight()) * 0.5f));
        ImGui::SetNextItemWidth(fw);
        const bool ctrl_f = ImGui::IsKeyDown(ImGuiKey_LeftCtrl) && ImGui::IsKeyPressed(ImGuiKey_F, false);
        if ((ctrl_f || g_search_focus) && !g_modal) ImGui::SetKeyboardFocusHere();
        g_search_focus = false;
        search_enter = ImGui::InputTextWithHint("##find", menu_text(UI_MENU_SEARCH_HINT), g_query, sizeof g_query,
                                                ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_EscapeClearsAll);
        g_typing = ImGui::IsItemActive() || actor_page_typing();
    }
    // the pages of the tab
    if (list_w > 0) {
        const int first = tabs[tab_now], end = tab_now + 1 < (int)tabs.size() ? tabs[tab_now + 1] : (int)kDock.size();
        float y = top_h + 14 * u;
        const float bh = floorf(fminf(40 * u, (panel_b - y - 8 * u) / (end - first))), fs = ImGui::GetFontSize() * 0.94f;
        for (int p = first; p < end; p++, y += bh) {
            ImGui::SetCursorScreenPos(ImVec2(12 * u, y));
            ImGui::PushID(1000 + p);
            if (ImGui::InvisibleButton("##page", ImVec2(list_w - 20 * u, bh))) g_tab_request = p, g_query[0] = 0;
            ImGui::PopID();
            const bool on = p == g_dock_page && !searching, over = ImGui::IsItemHovered();
            const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
            if (on || over) dl->AddRectFilled(a, b, (fg & 0x00FFFFFFu) | (on ? 0x1C000000u : 0x0F000000u), 6 * u);
            int changed = 0;
            for (int g = 0; g < (int)kDock[p].groups.size(); g++)
                for (const DockRow &r : dock_group_rows(p, g)) changed += dock_changed(r.key);
            // a long page name (French, Russian) is drawn smaller, so it ends before the count and the list's edge
            const char *name = menu_text(kDock[p].name);
            const float room = b.x - a.x - (changed ? 40 : 18) * u - (g_dock_new[p] ? opt_new_room() : 0);
            const float nw0 = ImGui::GetFont()->CalcTextSizeA(fs, FLT_MAX, 0, name).x;
            const float ts = nw0 > room ? fmaxf(fs * room / nw0, fs * 0.7f) : fs;
            dl->AddText(ImGui::GetFont(), ts, ImVec2(a.x + 10 * u, (a.y + b.y - ts) * 0.5f), on || over ? fg : quiet, name);
            if (g_dock_new[p]) opt_new_dot(dl, a.x + 10 * u + nw0 * ts / fs, (a.y + b.y - ts) * 0.5f, ts);
            if (changed) {
                char n[12];
                snprintf(n, sizeof n, "%d", changed);
                const float ns = fs * 0.88f, nw = ImGui::GetFont()->CalcTextSizeA(ns, FLT_MAX, 0, n).x;
                dl->AddText(ImGui::GetFont(), ns, ImVec2(b.x - 10 * u - nw, (a.y + b.y - ns) * 0.5f), gold, n);
            }
        }
    }
    ImGui::PopItemFlag();

    if (g_focus_page == g_dock_page || search_enter) {
        opt_focus_first();
        g_focus_page = -1;
    }
    // New settings are seen as their rows stand in view; the dots of those seen go once another page is turned to.
    static int shown_page = -1;
    const int shows = searching ? -2 : g_dock_page;
    if (shows != shown_page) g_new_settings.leave_page();
    shown_page = shows;
    g_new_settings.frame(g_dock_away || g_modal || opt_list_open() ? 0 : ImGui::GetIO().DeltaTime);
    const float rows_x = list_w + (list_w > 0 ? 4 : 16) * u, desc_h = opt_host_desc_height();
    ImGui::SetCursorScreenPos(ImVec2(rows_x, top_h + 8 * u));
    if (page.own >= 0 && !searching) {   // its panes fill the room the root window says it has
        ImGuiWindow *win = ImGui::GetCurrentWindow();
        const ImRect content = win->ContentRegionRect, work = win->WorkRect;
        win->ContentRegionRect.Max = win->WorkRect.Max = ImVec2(panel_w - 16 * u, panel_b - 12 * u);
        draw_page(page.own, scale);
        win->ContentRegionRect = content, win->WorkRect = work;
    } else {
        char page_id[24];
        snprintf(page_id, sizeof page_id, searching ? "##search" : "##page%d", g_dock_page);
        opt_host_begin(page_id, scale, ImVec2(panel_w - rows_x - 10 * u, panel_b - top_h - 16 * u - desc_h));
        if (searching) dock_draw_results(scale);
        else if (start) dock_draw_start(scale);
        else dock_draw_page(g_dock_page, scale);
        opt_host_end();
        ImGui::SetCursorScreenPos(ImVec2(rows_x, panel_b - desc_h));
        opt_host_desc(ImVec2(panel_w - rows_x - 10 * u, desc_h));
        opt_host_choices();
    }
    g_searching = searching;

    // the footer: the way back, Restart and Quit at the right, restarts due, and what the buttons do in the room left
    const float mid = panel_b + foot_h * 0.5f, hint = ImGui::GetFontSize() * 0.82f;
    const float bh = 32 * u, by = floorf(mid - bh * 0.5f);
    float right = w - 16 * u, bw;
    if (dock_button("##quit_now", menu_text(UI_MENU_QUIT), ImVec2(right, by), bh, u, &bw)) g_ask_popup = "##quit_confirm";
    right -= bw + 12 * u;
    const int due = opt_restarts_due();
    if (dock_button("##restart_now", menu_text(due ? UI_MENU_RESTART : UI_MENU_RESTART_YES), ImVec2(right, by), bh, u, &bw))
        g_ask_popup = "##restart_confirm";
    right -= bw + 12 * u;
    if (dock_button("##back", menu_text(UI_MENU_DOCK_BACK_TO_THE_GAME), ImVec2(right, by), bh, u, &bw)) set_open(0);
    right -= bw + 12 * u;
    x = 16 * u;
    if (due) {
        char t[192];
        snprintf(t, sizeof t, menu_text(due == 1 ? UI_MENU_DOCK_1_CHANGE_NEEDS_A_RESTART : UI_MENU_DOCK_D_CHANGES_NEED_A_RESTART), due);
        const float tw = ImGui::GetFont()->CalcTextSizeA(hint, FLT_MAX, 0, t).x;
        if (right - tw > x) {
            dl->AddText(ImGui::GetFont(), hint, ImVec2(right - tw, mid - hint * 0.5f), gold, t);
            right -= tw + 16 * u;
        }
    }
    if (!cfg_last_save_ok()) {
        dl->AddText(ImGui::GetFont(), hint, ImVec2(x, mid - hint * 0.5f), IM_COL32(242, 115, 89, 255), menu_text(UI_MENU_SAVE_FAILED));
    } else {
        // key names in boxes, then what they do; one that does not fit is left out with those after it
        bool fits = true;
        auto say = [&](const char *key, const char *key2, const char *what) {
            ImFont *font = ImGui::GetFont();
            auto box = [&](const char *k) { return k ? font->CalcTextSizeA(ImGui::GetFontSize() * 0.74f, FLT_MAX, 0, k).x + 16 * u : 0; };
            const float tw = font->CalcTextSizeA(hint, FLT_MAX, 0, what).x;
            fits = fits && x + box(key) + box(key2) + 6 * u + tw <= right;
            if (!fits) return;
            x = dock_cap(dl, x, mid, key, u, quiet);
            if (key2) x = dock_cap(dl, x + 4 * u, mid, key2, u, quiet);
            dl->AddText(font, hint, ImVec2(x + 6 * u, mid - hint * 0.5f), quiet, what);
            x += tw + 22 * u;
        };
        say(pad ? dock_pad(PAD_ZL) : "PgUp", pad ? dock_pad(PAD_ZR) : "PgDn", menu_text(UI_MENU_DOCK_HINT_PAGE));
        say(pad ? dock_pad(PAD_WEST) : "X", nullptr, menu_text(UI_MENU_DEFAULT_MARK));
        say(pad ? dock_pad(PAD_NORTH) : "Y", nullptr, menu_text(UI_MENU_DOCK_HINT_MORE));
        char hold[128];
        snprintf(hold, sizeof hold, menu_text(UI_MENU_DOCK_HOLD_S), pad ? dock_pad(PAD_RSTICK) : "H");
        say(hold, nullptr, menu_text(UI_MENU_DOCK_SEE_THE_GAME));
        if (!pad && opt_host_typable()) say("0-9", nullptr, menu_text(UI_MENU_DOCK_HINT_TYPE));
    }

    if (g_ask_popup) {
        snprintf(g_asked_from, sizeof g_asked_from, "%s", opt_focused_key());
        ImGui::OpenPopup(g_ask_popup), g_ask_popup = nullptr;
    }
    restart_confirm();
    reset_confirm();
    dock_page_reset_confirm();
    gfx_preset_confirm();
    quit_confirm(scale);

    // hold R3 or H: the menu steps aside, the row under the cursor still changes with left and right
    g_dock_away = !busy && !g_typing && (ImGui::IsKeyDown(ImGuiKey_GamepadR3) || ImGui::IsKeyDown(ImGuiKey_H));
    if (g_dock_away) {
        const char *name, *value;
        opt_host_current(&name, &value);
        char strip[384];
        snprintf(strip, sizeof strip, *value ? "%s     %s" : "%s", name, value);
        const ImVec2 sz = ImGui::CalcTextSize(strip);
        const ImVec2 a(24 * u, h - 24 * u - sz.y - 20 * u);
        ImDrawList *over = ImGui::GetForegroundDrawList();
        over->AddRectFilled(a, ImVec2(a.x + sz.x + 32 * u, a.y + sz.y + 20 * u), bar, 8 * u);
        over->AddText(ImVec2(a.x + 16 * u, a.y + 10 * u), fg, strip);
    }

    if (!busy && !opt_list_open() && hit(ImGuiKey_Escape, ImGuiKey_GamepadFaceRight)) {
        if (g_query[0]) g_query[0] = 0;
        else if (!nav_back()) set_open(0);
    }
    ImGui::End();
}

// While the menu is held out of view its windows are laid out as always but left out of the picture.
static void dock_hide(ImDrawData *dd) {
    if (!g_dock_away) return;
    for (int i = dd->CmdLists.Size - 1; i >= 0; i--) {
        ImDrawList *l = dd->CmdLists[i];
        if (!l->_OwnerName || strncmp(l->_OwnerName, "##menu", 6)) continue;
        dd->TotalVtxCount -= l->VtxBuffer.Size;
        dd->TotalIdxCount -= l->IdxBuffer.Size;
        dd->CmdLists.erase(dd->CmdLists.Data + i);
        dd->CmdListsCount--;
    }
}
