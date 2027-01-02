// Finding a setting by typing: the score of a query against one menu row (ui/menu_search.h). Our own code.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "ui/menu_search.h"

namespace {

enum { MAX_WORDS = 96, MAX_WORD = 40, MAX_TEXT = 4096 };

struct Words {
    int n = 0;
    char w[MAX_WORDS][MAX_WORD];
};

// ASCII letters lowered, punctuation turned into spaces; bytes past ASCII (UTF-8) are kept, so a Cyrillic or CJK label
// still matches the same bytes typed.
static char fold(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return (char)(c - 'A' + 'a');
    if (c >= 0x80 || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) return (char)c;
    if (c == '+') return (char)c;   // a button combo ("l+r") stays one word
    return ' ';
}

static void split(const char *text, Words &out) {
    out.n = 0;
    if (!text) return;
    int len = 0;
    for (const char *p = text;; p++) {
        char c = *p ? fold((unsigned char)*p) : ' ';
        if (c != ' ' && len < MAX_WORD - 1) {
            if (out.n < MAX_WORDS) out.w[out.n][len] = c;
            len++;
        } else if (c == ' ' && len) {
            if (out.n < MAX_WORDS) out.w[out.n++][len < MAX_WORD ? len : MAX_WORD - 1] = 0;
            len = 0;
        }
        if (!*p) break;
    }
}

// Optimal string alignment distance (insertions, deletions, substitutions and swaps of two neighbours), stopped early
// once it passes limit.
static int edits(const char *a, const char *b, int limit) {
    int la = (int)strlen(a), lb = (int)strlen(b);
    if (abs(la - lb) > limit) return limit + 1;
    int d[MAX_WORD + 1][MAX_WORD + 1];
    for (int i = 0; i <= la; i++) d[i][0] = i;
    for (int j = 0; j <= lb; j++) d[0][j] = j;
    for (int i = 1; i <= la; i++) {
        int best = limit + 1;
        for (int j = 1; j <= lb; j++) {
            int cost = a[i - 1] != b[j - 1];
            int v = d[i - 1][j] + 1;
            if (d[i][j - 1] + 1 < v) v = d[i][j - 1] + 1;
            if (d[i - 1][j - 1] + cost < v) v = d[i - 1][j - 1] + cost;
            if (i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1] && d[i - 2][j - 2] + 1 < v)
                v = d[i - 2][j - 2] + 1;
            d[i][j] = v;
            if (v < best) best = v;
        }
        if (best > limit) return limit + 1;
    }
    return d[la][lb];
}

// The letters of token in order inside text (spaces skipped), as "rndr" in "render scale"; text already folded.
static bool in_order(const char *token, const char *text) {
    for (; *token; token++) {
        while (*text && *text != *token) text++;
        if (!*text) return false;
        text++;
    }
    return true;
}

// One query word against one text's words: 0 none, up to 120 for the whole word.
static int word_score(const char *token, const Words &words, const char *folded_text, bool letters_in_order) {
    const int tl = (int)strlen(token);
    int best = 0;
    for (int i = 0; i < words.n && i < MAX_WORDS; i++) {
        const char *w = words.w[i];
        int s = 0;
        if (!strcmp(w, token)) s = 120;
        else if (!strncmp(w, token, (size_t)tl)) s = 100 - (i ? 5 : 0);   // the start of a word, the first word best
        else if (tl >= 3 && strstr(w, token)) s = 60;
        else if (tl >= 4) {
            const int limit = tl >= 7 ? 2 : 1;
            // a typo in the word, or in the start of a longer word ("perfomance", "brigt")
            int d = edits(token, w, limit);
            if (d > limit && (int)strlen(w) > tl) {
                char head[MAX_WORD];
                snprintf(head, sizeof head, "%.*s", tl, w);
                d = edits(token, head, limit);
            }
            if (d <= limit) s = 50 - 12 * d;
        }
        if (s > best) best = s;
    }
    if (!best && letters_in_order && tl >= 3 && in_order(token, folded_text)) best = 20;
    return best;
}

static void fold_text(const char *text, char *out, size_t cap) {
    size_t n = 0;
    for (const char *p = text ? text : ""; *p && n + 1 < cap; p++) {
        char c = fold((unsigned char)*p);
        if (c != ' ') out[n++] = c;
    }
    out[n] = 0;
}

}  // namespace

int search_score(const char *query, const char *label, const char *aliases, const char *key, const char *group,
                 const char *page, const char *desc) {
    static Words q, f[6];
    split(query, q);
    if (!q.n) return 0;
    const char *texts[6] = {label, aliases, key, group, page, desc};
    static const int weight[6] = {10, 9, 7, 4, 4, 1};   // tenths
    for (int i = 0; i < 6; i++) {
        // a key's TOTK_ prefix matches every setting: it is not a word of the row
        const char *t = texts[i];
        if (i == 2 && t && !strncasecmp(t, "TOTK_", 5)) t += 5;
        split(t, f[i]);
    }
    static char label_letters[MAX_TEXT];
    fold_text(label, label_letters, sizeof label_letters);
    int total = 0;
    for (int k = 0; k < q.n && k < MAX_WORDS; k++) {
        int best = 0;
        for (int i = 0; i < 6; i++) {
            int s = word_score(q.w[k], f[i], label_letters, i == 0) * weight[i] / 10;
            if (s > best) best = s;
        }
        if (!best) return 0;   // every word must match somewhere
        total += best;
    }
    // the whole query at the start of the label, as typed: "frame rate" for "Frame rate limit"
    char lq[256], ll[256];
    snprintf(lq, sizeof lq, "%s", query);
    snprintf(ll, sizeof ll, "%s", label ? label : "");
    for (char *p = lq; *p; p++) *p = fold((unsigned char)*p);
    for (char *p = ll; *p; p++) *p = fold((unsigned char)*p);
    if (*lq && !strncmp(ll, lq, strlen(lq))) total += 60;
    return total;
}

const char *search_aliases(const char *key) {
    static const struct { const char *key, *words; } kAliases[] = {
        {"TOTK_FPS_LIMIT", "fps frame cap fps cap framerate frame rate unlock 30 60 120 144 240 360 uncapped limit"},
        {"TOTK_FPS_PANIC_KEY", "fps panic 30 fps cap hotkey physics toggle"},
        {"TOTK_FPS_PANIC_PAD", "fps panic 30 fps cap gamepad button combo physics toggle"},
        {"TOTK_FRAME_GEN", "frame generation fg fsr3 frames interpolation"},
        {"TOTK_FRAME_QUEUE", "input lag latency"},
        {"TOTK_REFLEX", "latency input lag nvidia"},
        {"TOTK_VK_PRESENT", "vsync v-sync tearing mailbox present mode adaptive immediate"},
        {"TOTK_SCENE_UPSCALER", "dlss fsr fsr3 fsr4 dlaa upscaling upscaler ai nvidia amd"},
        {"TOTK_DLSS", "dlss quality balanced performance dlaa mode"},
        {"TOTK_RENDER_SCALE", "resolution scale internal resolution supersampling render resolution"},
        {"TOTK_DYNAMIC_RES", "dynamic resolution drs"},
        {"TOTK_OUTPUT_RES", "resolution screen resolution 4k 1440p 1080p 2160p"},
        {"TOTK_WINDOW_SIZE", "window size resolution windowed"},
        {"TOTK_FULLSCREEN", "fullscreen windowed borderless exclusive full screen"},
        {"TOTK_BORDERLESS_MONITORS", "multi monitor multiple monitors screens span surround eyefinity triple"},
        {"TOTK_HDR", "hdr hdr10 high dynamic range brightness nits"},
        {"TOTK_COLOR_PRESET", "color profile grading colour preset saved punchy lulu nostalgic daydream"},
        {"TOTK_PERF_OVERLAY", "fps counter overlay stats performance f10 frametime"},
        {"TOTK_ANISO", "anisotropic af texture filtering"},
        {"TOTK_LOD_BIAS", "sharp textures mipmap lod"},
        {"TOTK_SPEED_RUN", "run sprint dash speed faster movement"},
        {"TOTK_SPEED_WALK", "walk jog move speed faster slower movement"},
        {"TOTK_SPEED_CLIMB", "climb ladder wall speed faster"},
        {"TOTK_SPEED_SWIM", "swim dash water speed faster"},
        {"TOTK_SPEED_GLIDER", "paraglider parasail glide speed faster"},
        {"TOTK_MOON_JUMP", "moon jump fly flight levitate rise high jump"},
        {"TOTK_MOON_JUMP_SPEED", "moon jump fly strength height"},
        {"TOTK_GRAVITY_LINK", "low gravity zero gravity jump higher fall slower player"},
        {"TOTK_GRAVITY_WORLD", "low gravity zero gravity physics moon objects enemies"},
        {"TOTK_GLIDER_FLOAT", "zero gravity paraglider parasail hover infinite glide"},
        {"TOTK_LINK_SIZE", "player scale giant tiny big small height"},
        {"TOTK_STAMINA_DRAIN", "stamina wheel cost usage drain endurance"},
        {"TOTK_STAMINA_RECOVERY", "stamina wheel refill regeneration regen"},
        {"TOTK_STAMINA_FREE_SPRINT", "infinite unlimited stamina run dash sprinting"},
        {"TOTK_STAMINA_FREE_GLIDE", "infinite unlimited stamina paraglider parasail"},
        {"TOTK_STAMINA_FREE_CLIMB", "infinite unlimited stamina climbing wall"},
        {"TOTK_STAMINA_FREE_SWIM", "infinite unlimited stamina swimming"},
        {"TOTK_DRAW_DISTANCE", "view distance lod pop in pop-in draw distance"},
        {"TOTK_DISTANCE_FADE", "smooth distance fade in fade-in pop in pop-in lod draw distance"},
        {"TOTK_GFX_PRESET", "graphics preset quality tier potato low original high savage handheld"},
        {"TOTK_LOW_RAM", "use less ram low memory 8gb igpu bc3 astc save ram"},
        {"TOTK_GRASS_RANGE", "grass foliage distance"},
        {"TOTK_GTAO_QUALITY", "ambient occlusion ao gtao"},
        {"TOTK_GTAO_HALF_RES", "half resolution half-res xegtao ambient occlusion ao fast"},
        {"TOTK_GAME_AO", "ambient occlusion ao ssao game black lines distant buildings"},
        {"TOTK_RT_PRESET", "ray tracing raytracing rtx rt rtgi global illumination preset"},
        {"TOTK_HWRT", "ray tracing raytracing rtx rt rtao"},
        {"TOTK_SSR_QUALITY", "reflections ssr"},
        {"TOTK_LOOK_AUTO", "preset schedule automatic day night time area switch mix blend"},
        {"TOTK_LOOK_FALLBACK", "master preset default preset"},
        {"TOTK_LOOK_DEPTHS", "underground preset"},
        {"TOTK_LOOK_SKY", "sky islands preset"},
        {"##shd_reset", "shader manager hide disable toggle game shaders"},
        {"##look_load", "preset import share look reshade profile"},
        {"##look_save", "preset export share look profile"},
        {"TOTK_SSGI_QUALITY", "global illumination gi ssgi bounce"},
        {"TOTK_SHADOW_RES", "shadows shadow quality"},
        {"TOTK_MSAA", "anti aliasing aa msaa jaggies"},
        {"TOTK_SMAA", "anti aliasing aa smaa jaggies"},
        {"TOTK_FXAA", "anti aliasing aa fxaa jaggies"},
        {"TOTK_MOTION_BLUR", "motion blur"},
        {"TOTK_SCENE_SHARPEN", "sharpen sharpening sharpness cas rcas blurry soft dlss"},
        {"TOTK_WATERCOLOR", "watercolor watercolour paint painting painterly kuwahara waterpaint oil brush"},
        {"TOTK_DEBAND", "deband debanding banding sky fog gradient smooth dither"},
        {"TOTK_RETRO_FILTER", "retro filter crt scanlines handheld lcd pixelate mosaic 3d anaglyph red cyan"},
        {"TOTK_RETRO_STRENGTH", "retro filter strength intensity crt lcd pixelate anaglyph"},
        {"TOTK_COLORBLIND_MODE", "colorblind colourblind color vision protanopia deuteranopia tritanopia accessibility daltonize"},
        {"TOTK_COLORBLIND_STRENGTH", "colorblind colourblind color vision strength accessibility"},
        {"TOTK_DEPTH_COLOR", "depth desaturate color in focus black and white selective colour"},
        {"TOTK_DEPTH_FOG", "depth fog distance fog green screen greenscreen chroma key background"},
        {"##depth_fog_green", "green screen greenscreen chroma key background cut out"},
        {"TOTK_DEPTH_VIEW", "depth view depth buffer map"},
        {"TOTK_AUTO_EXPOSURE", "auto exposure adaptive exposure eye adaptation brightness dark caves"},
        {"TOTK_MOTION_BLUR_OBJECTS", "motion blur objects per object characters enemies link sword"},
        {"##fx_bypass", "bypass all effects before after compare vanilla original disable effects"},
        {"EFFECTS_BYPASS_KEY#0", "bypass all effects before after compare vanilla key hotkey"},
        {"TOTK_FOG", "fog haze"},
        {"TOTK_WET_SURFACES", "rain wet ground wetness puddles reflections shiny"},
        {"TOTK_WET_PUDDLES", "rain puddle wet reflections"},
        {"TOTK_WET_ALWAYS", "rain wet always photo"},
        {"TOTK_WATER_WAVES", "realistic water sea ocean lake river ripples waves"},
        {"TOTK_WATER_CLARITY", "realistic water transparent clear clean see through"},
        {"TOTK_WATER_TINT", "realistic water color colour tint"},
        {"TOTK_WATER_TINT_COLOR", "realistic water color colour tint"},
        {"TOTK_WATER_CAUSTICS", "realistic water caustics light patterns bed"},
        {"TOTK_WATER_FOAM", "realistic water shore foam surf beach coast"},
        {"TOTK_WATER_GLOW", "realistic water light through waves sun glow translucent subsurface scattering"},
        {"TOTK_WATER_RAIN", "realistic water rain ripples drops rings"},
        {"TOTK_VFOG", "volumetric fog mist god rays haze height fog"},
        {"TOTK_VFOG_LAMPS", "fog torch torches lantern lamp fire campfire glow light volumetric"},
        {"TOTK_CLOUD_SHADOWS", "cloud shadow shadows of clouds moving land"},
        {"TOTK_SKY_BRIGHTNESS", "sky color colour brighter darker"},
        {"TOTK_SKY_SATURATION", "sky color colour saturation gray vivid"},
        {"TOTK_LAMP_STRENGTH", "torch fire lantern brightness point lights"},
        {"TOTK_LAMP_TINT", "torch fire lantern color colour tint"},
        {"TOTK_LAMP_HUE", "torch fire lantern color colour hue"},
        {"TOTK_SKY_TINT", "sky color colour tint hue"},
        {"TOTK_ENV_BRIGHTNESS", "environment color colour ambient sunlight brighter darker"},
        {"TOTK_ENV_SATURATION", "environment color colour ambient sunlight saturation"},
        {"TOTK_ENV_TINT", "environment color colour ambient sunlight tint hue"},
        {"TOTK_PARTICLES_WHEN", "particles automatic always weather time"},
        {"TOTK_PARTICLES_FIREFLIES", "particles fireflies firefly glow bugs night insects"},
        {"TOTK_PARTICLES_BUTTERFLIES", "particles butterflies butterfly insects day"},
        {"TOTK_PARTICLES_LEAVES", "particles leaves leaf autumn falling wind"},
        {"TOTK_PARTICLES_ASH", "particles ash embers sparks fire volcano"},
        {"TOTK_PARTICLES_SNOW", "particles snow snowflakes snowfall winter"},
        {"TOTK_RAIN_LENS", "rain drops lens water screen droplets wet camera"},
        {"TOTK_RAIN_DRIPS", "rain drips dripping water drops roof edges wet"},
        {"TOTK_WORLD_LIGHTS", "placeable light lights lamp spotlight point light world lights"},
        {"TOTK_WORLD_LIGHT_SHAPE", "placeable light spotlight spot directional cone beam lamp"},
        {"TOTK_WORLD_LIGHT_COLOR", "placeable light color colour picker rgb hex"},
        {"##wlight_pick", "placeable light edit select change placed"},
        {"TOTK_EMITTERS", "world emitters emitter particles place spawn effects"},
        {"EMITTER_KEY#0", "world emitters place particles key hotkey"},
        {"TOTK_CEL_SHADING", "cel shading toon outlines"},
        {"TOTK_EYE_LIGHT", "eye highlights catchlight shine glint iris dead eyes"},
        {"TOTK_FOV", "field of view fov zoom"},
        {"TOTK_KEEP_PLAYER_VISIBLE", "player link zelda fade transparent see-through camera close wall visible"},
        {"TOTK_FIRST_PERSON", "first person fpv pov"},
        {"TOTK_MENU_CAM", "settings menu camera link view portrait background blur"},
        {"FIRST_PERSON_KEY#0", "first person fpv pov key hotkey toggle"},
        {"COOP_CHAT_KEY#0", "online chat message type text key room"},
        {"TOTK_COOP_BROKER", "online room code broker discovery relay stun nat traversal internet"},
        {"TOTK_COOP_ROOM_CODE", "online room code hyrule join host invite share"},
        {"COOP_LOCAL_KEY#0", "online local chat voice near proximity toggle key"},
        {"COOP_TEAM_KEY#0", "online team chat voice group toggle key"},
        {"TOTK_COOP_TEAM", "online team teams red blue green yellow pvp friendly fire side"},
        {"TOTK_COOP_DUEL", "online pvp player versus fight hurt kill friendly fire"},
        {"TOTK_COOP_DUEL_END", "online pvp duel lost lose death die kill respawn game over you lost"},
        {"COOP_PRIVATE_KEY#0", "online private chat voice whisper toggle key"},
        {"TOTK_COOP_QUICK_PAD", "online chat quick ready-made message list controller gamepad button combo help"},
        {"RAGDOLL_KEY#0", "ragdoll rag doll limp fall tumble flop trip silly key hotkey button"},
        {"HOOD_KEY#0", "hood up down head headgear hylian cece raise lower key hotkey button"},
        {"PAUSE_KEY#0", "pause freeze stop time world photo mode key hotkey button"},
        {"##cam_pause", "pause freeze stop time world photo mode still"},
        {"##tp_go", "teleport warp travel coordinates position xyz go to"},
        {"##tp_place", "teleport bookmark bookmarks saved places list warp"},
        {"##tp_save", "teleport bookmark save place position coordinates"},
        {"ANIM_KEY#0", "animation pose emote favorite dance key hotkey button"},
        {"ZGW_POSE_KEY#0", "zgw pose poses favorite next cycle selfie key hotkey button"},
        {"##zgw_pose_favorite", "zgw pose poses favorite list idle selfie"},
        {"TOTK_ZGW_MIMICS", "zgw chest mimic mimics monster trap treasure fake crate fewer more off"},
        {"##anim_pick", "animation pose emote dance move play controller link zelda photo body"},
        {"##anim_find", "animation pose emote search list"},
        {"##anim_face", "face expression emotion smile angry sad surprised photo selfie"},
        {"##anim_pause", "animation pose freeze hold photo"},
        {"TOTK_ANIM_NO_IDLE", "idle animation fidget yawn stretch stand still wait stop"},
        {"TOTK_ANIM_SPEED", "animation pose speed slow fast"},
        {"TOTK_FREECAM_PATCH", "photo mode free camera freecam screenshot drone"},
        {"TOTK_FREECAM_HIDE_HUD", "hide hud photo mode clean screenshot"},
        {"TOTK_DOF_ENABLE", "depth of field dof bokeh blur photo"},
        {"HUD_TOGGLE_KEY#0", "hide hud hud key"},
        {"FREECAM_KEY#0", "photo mode free camera key"},
        {"TOTK_FREECAM_PAUSE", "pause freeze stop time world automatic only in free camera photo mode"},
        {"TOTK_FREECAM_CYCLE", "free camera button cycle fly lock off leave exit home tap"},
        {"TOTK_FREECAM_EXIT_PAD", "free camera leave exit off quit normal camera home button"},
        {"FREECAM_EXIT_KEY#0", "free camera leave exit off quit normal camera key"},
        {"TOTK_FREECAM_PLAYER_LOOK", "look at camera eyes gaze face selfie photo mode"},
        {"FREECAM_SLOW_KEY#0", "free camera speed slow precise precision fine photo mode key"},
        {"FREECAM_BACK_KEY#0", "free camera return home link snap back photo mode key"},
        {"FREECAM_UNDO_KEY#0", "free camera undo teleport warp back key"},
        {"FREECAM_PATH_ADD_KEY#0", "free camera path spline keyframe record key"},
        {"FREECAM_PATH_PLAY_KEY#0", "free camera path spline play stop key"},
        {"FREECAM_VIEW_NEXT_KEY#0", "free camera saved views bookmark next key"},
        {"FREECAM_VIEW_SAVE_KEY#0", "free camera saved views bookmark save key"},
        {"FREECAM_LOCK_KEY#0", "free camera lock on target character npc enemy horse track key"},
        {"FREECAM_FLIGHT_REC_KEY#0", "free camera record flight capture move key"},
        {"FREECAM_FLIGHT_PLAY_KEY#0", "free camera replay flight play move key"},
        {"##cam_lock", "free camera lock on target track subject character npc enemy animal horse follow aim"},
        {"TOTK_FREECAM_AIM_HEIGHT", "free camera target offset face head chest height"},
        {"TOTK_FREECAM_WALLS", "free camera collision wall ground clip through solid stop"},
        {"TOTK_FREECAM_READOUT", "free camera on screen info overlay speed fov tilt height distance"},
        {"##cam_flight_rec", "free camera record flight capture movement"},
        {"##cam_flight_play", "free camera replay flight playback movement"},
        {"TOTK_FREECAM_FLIGHT_SMOOTH", "free camera flight smooth steady stabilize"},
        {"TOTK_FREECAM_PATH_EVEN", "free camera path constant speed smooth steady spline"},
        {"##cam_path_at", "camera path sequencer timeline scrub seek position time"},
        {"##cam_key", "camera path sequencer keyframe select jump list"},
        {"##cam_key_time", "camera path sequencer keyframe duration seconds length"},
        {"##cam_key_curve", "camera path sequencer keyframe interpolation easing curve linear smooth hold cut"},
        {"##cam_path_turn", "camera path rotate turn whole"},
        {"##cam_path_bring", "camera path move whole here"},
        {"##act_give", "actor sequence path npc enemy animal horse travel move follow"},
        {"TOTK_FREECAM_PATH_END", "camera path hold last frame freeze end"},
        {"TOTK_FREECAM_PATH_LOCK", "camera path lock look at root point target"},
        {"TOTK_FREECAM_PATH_DRAW", "camera path show line draw world keyframes"},
        {"TOTK_FREECAM_PATH_BAR", "camera path timeline bar overlay"},
        {"TOTK_QUICKSAVE", "quick save quicksave quick load quickload f6 f7 save state"},
        {"QUICKSAVE_KEY#0", "f6 quick save key quicksave"},
        {"QUICKLOAD_KEY#0", "f7 quick load key quickload"},
        {"##go_quicksave_keys", "f6 f7 quicksave quickload keys"},
        {"TOTK_SAVE_BACKUPS", "backup backups save backup"},
        {"TOTK_SAVE_BOOT_BACKUPS", "backup backups startup"},
        {"TOTK_SAVE_MANUAL_HISTORY", "manual save history archive checkpoint retain"},
        {"TOTK_RTL_TEXT", "rtl arabic hebrew right to left text pack"},
        {"TOTK_VOLUME", "volume master sound audio loudness"},
        {"TOTK_AUDIO_DEVICE", "headphones speakers output device audio"},
        {"TOTK_MENU_LANG", "language translation menu language"},
        {"TOTK_LANG", "language voice text subtitles"},
        {"TOTK_COORDS_FEED", "zgw map coordinates companion live feed"},
        {"TOTK_COORDS", "coordinates position xyz"},
        {"##companion_open", "companion app window open"},
        {"##companion_status", "companion connection status running connected"},
        {"##companion_map", "companion interactive map compendium live"},
        {"##companion_saves", "companion saves manager backup import export"},
        {"##companion_mods", "companion mods manager download"},
        {"##companion_wiki", "companion zgw wiki guide"},
        {"##companion_report", "companion bug report problem logs zip"},
        {"##companion_logs", "logs folder log files open"},
        {"TOTK_MOTION", "gyro motion aiming"},
        {"TOTK_PAD_LAYOUT", "controller layout xbox nintendo button swap ab swap"},
        {"TOTK_PROMPTS", "button prompts icons glyphs xbox playstation keyboard"},
        {"TOTK_MOUSE_SENS", "mouse sensitivity camera speed"},
        {"TOTK_STICK_SENS", "stick sensitivity camera speed"},
        {"TOTK_CAM_SPEED_X", "camera sensitivity horizontal speed left right yaw stick mouse axis"},
        {"TOTK_CAM_SPEED_Y", "camera sensitivity vertical speed up down pitch stick mouse axis"},
        {"TOTK_MAP_CURSOR_SPEED", "map pan scroll cursor speed sensitivity purah pad"},
        {"TOTK_LENS_FLARE", "lens flare strength brightness sun glare intensity"},
        {"##bench_flight", "benchmark flight fly test fps measure kakariko lookout landing faron forest performance"},
        {"TOTK_BENCH_HIDE", "benchmark spoiler hide picture black cover progress"},
        {"TOTK_BENCH_MUTE", "benchmark mute sound silent quiet"},
        {"TOTK_BENCH_FLIGHT", "benchmark flight place kakariko lookout landing faron forest"},
        {"TOTK_MENU_FPS", "menu fps cap inventory map frame limit power"},
        {"TOTK_CUTSCENE_FPS", "cutscene movie fps cap 30 cinematic frame limit"},
        {"TOTK_WORLD_TIME", "time of day hour clock set noon night sunset"},
        {"TOTK_WORLD_TIME_MIN", "time of day minute minutes clock"},
        {"TOTK_WEATHER_RAIN_FREQ", "rain frequency less more no rain never always forecast wet climbing"},
        {"TOTK_WEATHER_THUNDER_FREQ", "thunder lightning storm frequency less more never always forecast"},
        {"TOTK_WEATHER_RAIN_INTENSITY", "rain intensity strength light heavy drizzle downpour"},
        {"TOTK_WORLD_CLIMATE", "climate region temperature weather snow desert sky dark black"},
        {"TOTK_WORLD_CLOUDS", "clouds cloud type pattern shape sky"},
        {"TOTK_CHEAT_DAY_LENGTH", "time speed faster slower day length clock time lapse timelapse"},
        {"TOTK_GAMEPAD_ONLY", "controller only gamepad"},
        {"TOTK_TAP_SPRINT", "tap toggle hold sprint run dash accessibility auto b button"},
        {"TOTK_DESCEND", "descend ascend reverse"},
        {"TOTK_QUICK_TRAVEL", "fast travel quick warp teleport loading screen animation skip shorter"},
        {"TOTK_MIRROR_WORLD", "mirror mode flip world left right reversed hero master quest flipped"},
        {"TOTK_SKIP_BLOOD_MOON", "blood moon cutscene movie skip disable off red moon cinematic"},
        {"TOTK_MAP_FOG", "fog of war map unexplored unvisited visited explored exploration dark shade tower hero's path purah pad"},
        {"TOTK_MAP_ZGW_CHESTS", "zgw chest chests treasure map marker markers icons opened armor armour purah pad"},
        {"TOTK_MAP_HINTS", "map hints hint korok seed shrine cave well chest collectible missing undiscovered completion region purah pad"},
        {"##zgw_chests_off", "zgw chest chests treasure map marker markers icons opened armor armour purah pad"},
        {"TOTK_FUSE_HIDE_WEAPON", "fuse fused fusion invisible hide material weapon sword spear look appearance transmog cosmetic"},
        {"TOTK_FUSE_HIDE_SHIELD", "fuse fused fusion invisible hide material shield look appearance transmog cosmetic"},
        {"TOTK_DURABILITY_HUD", "durability always visible weapon bow shield uses left health display hud numbers ultracam"},
        {"TOTK_STAMINA_BAR", "stamina bar number numeric wheel endurance percent hud ultracam"},
        {"TOTK_DAMAGE_METER", "dps damage per second counter meter combat fight hit numbers total ultracam"},
        {"TOTK_ENEMY_HEALTH", "enemy health bar hp life hit points numbers boss display hud ultracam"},
        {"TOTK_ACTOR_WATCHER", "actor watcher actors list enemies npc animals objects entity entities spawned loaded freeze hide delete move teleport focus"},
        {"TOTK_AUTO_ATTACH", "arrow arrows bow fuse material attach again repeat reattach automatic last"},
        {"TOTK_MORE_DROPPED_ITEMS", "drop limit no unlimited items materials weapons ground despawn vanish disappear 21"},
        {"TOTK_AUTOBUILD_NORMAL_LOOK", "autobuild green colour color texture zonaite ultrahand original look tint"},
        {"TOTK_GLUE_HIDE", "ultrahand glue green hide invisible remove clean build vehicle bond joint autobuild"},
        {"TOTK_GLUE_IN_ULTRAHAND", "ultrahand glue green show while building build bond joint"},
        {"TOTK_TEXT_SPEED", "dialogue dialog text speed instant fast skip talk speech message typewriter npc"},
        {"TOTK_FAST_QUICK_MENU", "quick menu shortcut d-pad dpad weapon wheel fast"},
        {"TOTK_CHEAT_ANIMALS", "animal animals wildlife hunt hunting bird deer boar fox fish blupee run away flee scared photo phantom"},
        {"TOTK_DREAM_HOME", "house home housing rooms"},
        {"TOTK_POUCH_SLOTS", "weapon weapons bow bows shield shields slot slots pouch inventory space korok hestu more 100 expand"},
        {"TOTK_CHEAT_DAMAGE", "damage multiplier attack power strength stronger one hit kill"},
        {"TOTK_DAMAGE_TAKEN", "damage multiplier defense defence armor armour god mode invincible hard mode difficulty"},
        {"TOTK_DODGE_WINDOW", "perfect dodge flurry rush backflip side hop timing window easier frames accessibility assist"},
        {"TOTK_DODGE_SLOWDOWN", "perfect dodge flurry rush bullet time slow motion slowmo"},
        {"TOTK_PARRY_WINDOW", "perfect guard parry shield timing window easier frames deflect guardian beam accessibility assist"},
        {"TOTK_HEALTH_REGEN", "health hp hearts regeneration regenerate regen heal passive recover"},
        {"TOTK_HEALTH_REGEN_DELAY", "health hp hearts regeneration regen heal passive combat"},
        {"TOTK_DROP_COPIES", "duplicate duplication dupe drop items materials multiply"},
        {"TOTK_CHEAT_FAIRIES", "fairy fairies revive infinite unlimited"},
        {"TOTK_CHEAT_NO_FAIRY", "fairy fairies revive ignore death die hardcore"},
        {"TOTK_CHEAT_ARROW_MATERIALS", "arrow attach fuse materials infinite unlimited bow"},
        {"##link_hearts", "health hp life current hearts"},
        {"##link_max_hearts", "health hp life maximum max hearts containers"},
        {"##link_stamina", "stamina current energy"},
        {"##link_max_stamina", "stamina maximum max wheels vessels"},
        {"##link_heal", "health hp heal player restore full hearts stamina"},
        {"##link_kill", "kill player die death suicide respawn"},
        {"##link_enemies", "kill all enemies die monsters defeat"},
        {"TOTK_AUTO_UPDATE", "update updates version"},
        {"TOTK_DISCORD_RPC", "discord rich presence"},
        {"TOTK_MENU_THEME", "theme colours colors dark light"},
        {"TOTK_DUALSENSE_TRIGGERS", "ps5 dualsense adaptive triggers"},
        {"TOTK_RUMBLE_STRENGTH", "vibration rumble haptics"},
    };
    if (!key) return "";
    for (const auto &a : kAliases)
        if (!strcasecmp(a.key, key)) return a.words;
    return "";
}
