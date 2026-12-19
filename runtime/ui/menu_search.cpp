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
        {"TOTK_FPS_LIMIT", "fps frame cap fps cap framerate frame rate unlock 30 60 120 144 limit"},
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
        {"TOTK_FULLSCREEN", "fullscreen windowed borderless full screen"},
        {"TOTK_HDR", "hdr hdr10 high dynamic range brightness nits"},
        {"TOTK_COLOR_PRESET", "color profile grading colour preset vivid punchy"},
        {"TOTK_PERF_OVERLAY", "fps counter overlay stats performance f10 frametime"},
        {"TOTK_ANISO", "anisotropic af texture filtering"},
        {"TOTK_LOD_BIAS", "sharp textures mipmap lod"},
        {"TOTK_DRAW_DISTANCE", "view distance lod pop in pop-in draw distance"},
        {"TOTK_GRASS_RANGE", "grass foliage distance"},
        {"TOTK_GTAO_QUALITY", "ambient occlusion ao gtao"},
        {"TOTK_RT_PRESET", "ray tracing raytracing rtx rt rtgi global illumination preset"},
        {"TOTK_HWRT", "ray tracing raytracing rtx rt rtao"},
        {"TOTK_SSR_QUALITY", "reflections ssr"},
        {"TOTK_SSGI_QUALITY", "global illumination gi ssgi bounce"},
        {"TOTK_SHADOW_RES", "shadows shadow quality"},
        {"TOTK_MSAA", "anti aliasing aa msaa jaggies"},
        {"TOTK_SMAA", "anti aliasing aa smaa jaggies"},
        {"TOTK_FXAA", "anti aliasing aa fxaa jaggies"},
        {"TOTK_MOTION_BLUR", "motion blur"},
        {"TOTK_FOG", "fog haze"},
        {"TOTK_CEL_SHADING", "cel shading toon outlines"},
        {"TOTK_EYE_LIGHT", "eye highlights catchlight shine glint iris dead eyes"},
        {"TOTK_FOV", "field of view fov zoom"},
        {"TOTK_KEEP_PLAYER_VISIBLE", "player link zelda fade transparent see-through camera close wall visible"},
        {"TOTK_FIRST_PERSON", "first person fpv pov"},
        {"FIRST_PERSON_KEY#0", "first person fpv pov key hotkey toggle"},
        {"TOTK_FREECAM_PATCH", "photo mode free camera freecam screenshot drone"},
        {"TOTK_FREECAM_HIDE_HUD", "hide hud photo mode clean screenshot"},
        {"TOTK_DOF_ENABLE", "depth of field dof bokeh blur photo"},
        {"HUD_TOGGLE_KEY#0", "hide hud hud key"},
        {"FREECAM_KEY#0", "photo mode free camera key"},
        {"TOTK_QUICKSAVE", "quick save quicksave quick load quickload f6 f7 save state"},
        {"QUICKSAVE_KEY#0", "f6 quick save key quicksave"},
        {"QUICKLOAD_KEY#0", "f7 quick load key quickload"},
        {"##go_quicksave_keys", "f6 f7 quicksave quickload keys"},
        {"TOTK_SAVE_BACKUPS", "backup backups save backup"},
        {"TOTK_SAVE_BOOT_BACKUPS", "backup backups startup"},
        {"TOTK_VOLUME", "volume master sound audio loudness"},
        {"TOTK_AUDIO_DEVICE", "headphones speakers output device audio"},
        {"TOTK_MENU_LANG", "language translation menu language"},
        {"TOTK_LANG", "language voice text subtitles"},
        {"TOTK_COORDS_FEED", "zgw map coordinates companion"},
        {"TOTK_COORDS", "coordinates position xyz"},
        {"TOTK_MOTION", "gyro motion aiming"},
        {"TOTK_PAD_LAYOUT", "controller layout xbox nintendo button swap ab swap"},
        {"TOTK_PROMPTS", "button prompts icons glyphs xbox playstation keyboard"},
        {"TOTK_MOUSE_SENS", "mouse sensitivity camera speed"},
        {"TOTK_STICK_SENS", "stick sensitivity camera speed"},
        {"TOTK_GAMEPAD_ONLY", "controller only gamepad"},
        {"TOTK_DESCEND", "descend ascend reverse"},
        {"TOTK_FAST_QUICK_MENU", "quick menu shortcut d-pad dpad weapon wheel fast"},
        {"TOTK_DREAM_HOME", "house home housing rooms"},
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
