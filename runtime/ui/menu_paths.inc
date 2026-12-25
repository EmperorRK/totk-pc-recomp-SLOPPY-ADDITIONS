// The Camera paths page and what a path draws over the picture (freecam_seq.inc does the work). menu.cpp includes this once.

#include "../actor_path.h"

static void path_files_rows(void) {
    enum { MAX_PATHS = 64 };
    static char path_files[MAX_PATHS][64];
    static int path_count = -1, path_sel = 0;
    if (path_count < 0) path_count = freecam_path_list(path_files, MAX_PATHS);
    char next_path[32];
    next_free_name("path_%02d.path", path_files[0], sizeof path_files[0], path_count, next_path, sizeof next_path);
    if (next_path[0] &&
        opt_button("##cam_path_save", UI_MENU_CAM_PATH_SAVE, UI_MENU_CAM_PATH_SAVE_DESC, next_path) &&
        freecam_path_save(next_path) > 0) {
        path_count = freecam_path_list(path_files, MAX_PATHS);
        for (int i = 0; i < path_count; i++)
            if (!strcasecmp(path_files[i], next_path)) path_sel = i;   // the picker shows the file just saved
    }
    if (path_count > 0) {
        const char *pn[MAX_PATHS];
        for (int i = 0; i < path_count; i++) pn[i] = path_files[i];
        if (opt_pick_text("##cam_path_load", menu_text(UI_MENU_FC_PATH_LOAD), pn, path_count, &path_sel,
                          menu_text(UI_MENU_FC_PATH_LOAD_DESC)))
            freecam_path_load(path_files[path_sel]);
    }
}

// One keyframe: which one, where it is in the order, how long the camera takes to the next and how it goes there
static void path_key_rows(const FreecamPathInfo &pi) {
    static const UiTextId curves[] = {UI_MENU_KEY_SMOOTH, UI_MENU_KEY_LINEAR, UI_MENU_KEY_EASE_IN,
                                      UI_MENU_KEY_EASE_OUT, UI_MENU_KEY_EASE_BOTH, UI_MENU_KEY_HOLD};
    char names[FREECAM_PATH_KEYS][48];
    const char *kn[FREECAM_PATH_KEYS];
    for (int i = 0; i < pi.keys; i++) {
        snprintf(names[i], sizeof names[i], menu_text(UI_MENU_KEY_ITEM), i + 1, pi.key[i].at);
        kn[i] = names[i];
    }
    int key = pi.selected;
    opt_group(UI_MENU_GRP_KEYFRAME);
    bool picked = opt_pick_text("##cam_key", menu_text(UI_MENU_KEY), kn, pi.keys, &key, menu_text(UI_MENU_KEY_DESC));
    if (key != pi.selected) freecam_path_select(key);
    if (opt_button("##cam_key_go", UI_MENU_KEY_GO, UI_MENU_KEY_GO_DESC) || picked) freecam_path_goto(key);
    if (key + 1 < pi.keys) {   // the last key has nothing after it
        if (opt_button("##cam_key_play", UI_MENU_KEY_PLAY, UI_MENU_KEY_PLAY_DESC)) freecam_path_play_part(key, key + 1);
        if (opt_button("##cam_key_from", UI_MENU_KEY_FROM, UI_MENU_KEY_FROM_DESC)) freecam_path_play_part(key, -1);
        float secs = (float)pi.key[key].seconds;
        char own[48];
        snprintf(own, sizeof own, menu_text(UI_MENU_KEY_TIME_OWN), pi.key[key + 1].at - pi.key[key].at);
        if (opt_slider_text("##cam_key_time", menu_text(UI_MENU_KEY_TIME), &secs, 0, 0, FREECAM_KEY_SECONDS,
                            menu_text(UI_MENU_KEY_TIME_DESC), 0.5f, secs > 0 ? "%.1f s" : own))
            freecam_path_set_seconds(key, secs);
        const char *cn[IM_ARRAYSIZE(curves)];
        for (int i = 0; i < IM_ARRAYSIZE(curves); i++) cn[i] = menu_text(curves[i]);
        int curve = pi.key[key].curve;
        opt_pick_text("##cam_key_curve", menu_text(UI_MENU_KEY_CURVE), cn, IM_ARRAYSIZE(curves), &curve,
                      menu_text(UI_MENU_KEY_CURVE_DESC));
        if (curve != pi.key[key].curve) freecam_path_set_curve(key, curve);
    }
    if (opt_button("##cam_key_set", UI_MENU_KEY_SET, UI_MENU_KEY_SET_DESC)) freecam_path_take_view(key, 0);
    if (opt_button("##cam_key_insert", UI_MENU_KEY_INSERT, UI_MENU_KEY_INSERT_DESC)) freecam_path_take_view(key, 1);
    if (key > 0 && opt_button("##cam_key_up", UI_MENU_KEY_UP, UI_MENU_KEY_UP_DESC)) freecam_path_reorder(key, -1);
    if (key + 1 < pi.keys && opt_button("##cam_key_down", UI_MENU_KEY_DOWN, UI_MENU_KEY_DOWN_DESC)) freecam_path_reorder(key, 1);
    if (opt_button("##cam_key_del", UI_MENU_KEY_DEL, UI_MENU_KEY_DEL_DESC)) freecam_path_drop(key);
}

static void path_whole_rows(const FreecamPathInfo &pi) {
    opt_group(UI_MENU_GRP_WHOLE_PATH);
    // north is -z on the map
    float v[4] = {(float)pi.moved[0], (float)-pi.moved[2], (float)pi.moved[1], (float)pi.moved[3]};
    bool moved = opt_slider_text("##cam_path_east", menu_text(UI_MENU_TP_EAST), &v[0], 0, -500, 500, menu_text(UI_MENU_PATH_MOVE_DESC), 0.5f, "%.1f m");
    moved |= opt_slider_text("##cam_path_north", menu_text(UI_MENU_TP_NORTH), &v[1], 0, -500, 500, menu_text(UI_MENU_PATH_MOVE_DESC), 0.5f, "%.1f m");
    moved |= opt_slider_text("##cam_path_up", menu_text(UI_MENU_TP_HEIGHT), &v[2], 0, -500, 500, menu_text(UI_MENU_PATH_MOVE_DESC), 0.5f, "%.1f m");
    moved |= opt_slider_text("##cam_path_turn", menu_text(UI_MENU_PATH_TURN), &v[3], 0, -180, 180, menu_text(UI_MENU_PATH_TURN_DESC), 1, "%.0f\xC2\xB0");
    if (moved) {
        const double to[4] = {v[0], v[2], -v[1], v[3]};
        freecam_path_move(to);
    }
    if (opt_button("##cam_path_bring", UI_MENU_PATH_BRING, UI_MENU_PATH_BRING_DESC)) freecam_path_bring();
    static ActionNote root_note;
    if (opt_button("##cam_path_root_link", UI_MENU_PATH_ROOT_LINK, UI_MENU_PATH_ROOT_LINK_DESC, action_value(root_note, UI_MENU_PATH_ROOT_SET)))
        action_done(root_note, freecam_path_set_root(1) != 0);
    if (opt_button("##cam_path_root_cam", UI_MENU_PATH_ROOT_CAM, UI_MENU_PATH_ROOT_CAM_DESC)) freecam_path_set_root(2);
}

// Actors that travel along a path of their own (actor_path.c)
static void path_actor_rows(void) {
    if (!actor_path_supported()) return;
    static int whom, ground = 1, walk = 1;
    char names[160];
    const int n = actor_path_count(names, sizeof names);
    opt_group(UI_MENU_GRP_ACTOR_PATHS);
    const char *who[] = {menu_text(UI_MENU_ACTOR_SPAWNED), menu_text(UI_MENU_PATH_LOCK_LINK), menu_text(UI_MENU_ACTOR_CENTRE)};
    opt_pick_text("##act_who", menu_text(UI_MENU_ACTOR_WHO), who, 3, &whom, menu_text(UI_MENU_ACTOR_WHO_DESC));
    if (opt_toggle_text("##act_ground", menu_text(UI_MENU_ACTOR_GROUND), menu_text(UI_MENU_ACTOR_GROUND_DESC), ground != 0)) ground = !ground;
    if (opt_toggle_text("##act_walk", menu_text(UI_MENU_ACTOR_WALK), menu_text(UI_MENU_ACTOR_WALK_DESC), walk != 0)) walk = !walk;
    if (freecam_path_count() < 2) opt_disable_next(UI_FREECAM_PATH_SHORT);
    if (opt_button("##act_give", UI_MENU_ACTOR_GIVE, UI_MENU_ACTOR_GIVE_DESC)) actor_path_give(whom, ground, walk);
    if (!n) return;
    if (opt_button("##act_play", UI_MENU_ACTOR_PLAY, UI_MENU_ACTOR_PLAY_DESC, names)) actor_path_play(!actor_path_playing());
    if (opt_button("##act_forget", UI_MENU_ACTOR_FORGET, UI_MENU_ACTOR_FORGET_DESC)) actor_path_forget();
}

static void rows_camera_paths(void) {
    FreecamPathInfo pi;
    freecam_path_info(&pi);
    opt_group(UI_MENU_GRP_FC_PATHS);
    char pstat[96];
    if (pi.playing) snprintf(pstat, sizeof pstat, menu_text(UI_MENU_FC_PATH_PLAYING), pi.keys, pi.seconds > 0 ? pi.at / pi.seconds * 100 : 0.0);
    else if (pi.keys > 1) snprintf(pstat, sizeof pstat, menu_text(UI_MENU_PATH_TOTAL), pi.keys, pi.seconds);
    else snprintf(pstat, sizeof pstat, menu_text(UI_MENU_FC_PATH_KEYS), pi.keys);
    opt_text_row("##cam_path_stat", menu_text(UI_MENU_FC_PATH), pstat, menu_text(UI_MENU_FC_PATH_NOTE),
                 menu_text(UI_MENU_FC_PATH_DESC), false);
    if (opt_button("##cam_path_add", UI_MENU_CAM_PATH_ADD, UI_MENU_CAM_PATH_ADD_DESC)) freecam_path_add_key();
    if (opt_button("##cam_path_del", UI_MENU_CAM_PATH_DEL, UI_MENU_CAM_PATH_DEL_DESC)) freecam_path_del_last();
    if (opt_button("##cam_path_clr", UI_MENU_CAM_PATH_CLR, UI_MENU_CAM_PATH_CLR_DESC)) freecam_path_clear();
    if (opt_button("##cam_path_play", UI_MENU_CAM_PATH_PLAY, UI_MENU_CAM_PATH_PLAY_DESC)) freecam_path_play(!pi.playing);
    if (pi.keys > 1) {
        if (pi.playing && opt_button("##cam_path_pause", UI_MENU_PATH_PAUSE, UI_MENU_PATH_PAUSE_DESC,
                                     menu_text(pi.paused ? UI_MENU_PATH_PAUSED : UI_MENU_PATH_RUNNING)))
            freecam_path_pause(!pi.paused);
        float at = (float)pi.at;
        if (opt_slider_text("##cam_path_at", menu_text(UI_MENU_PATH_AT), &at, 0, 0, (float)pi.seconds,
                            menu_text(UI_MENU_PATH_AT_DESC), 0.1f, "%.1f s"))
            freecam_path_seek(at);
    }
    opt_slider("TOTK_FREECAM_PATH_DURATION", UI_MENU_CAM_PATH_DUR, 2, 120, UI_MENU_CAM_PATH_DUR_DESC, 1, "%.0f s");
    opt_toggle("TOTK_FREECAM_PATH_LOOP", UI_MENU_CAM_PATH_LOOP, UI_MENU_CAM_PATH_LOOP_DESC);
    opt_toggle("TOTK_FREECAM_PATH_EASE", UI_MENU_CAM_PATH_EASE, UI_MENU_CAM_PATH_EASE_DESC);
    opt_toggle("TOTK_FREECAM_PATH_EVEN", UI_MENU_CAM_PATH_EVEN, UI_MENU_CAM_PATH_EVEN_DESC);
    static const UiTextId ends[] = {UI_MENU_PATH_END_FLY, UI_MENU_PATH_END_HOLD, UI_MENU_PATH_END_GAME};
    opt_choice("TOTK_FREECAM_PATH_END", UI_MENU_PATH_END, ends, 3, UI_MENU_PATH_END_DESC);
    static const UiTextId locks[] = {UI_MENU_OFF, UI_MENU_PATH_LOCK_ROOT, UI_MENU_PATH_LOCK_LINK};
    opt_choice("TOTK_FREECAM_PATH_LOCK", UI_MENU_PATH_LOCK, locks, 3, UI_MENU_PATH_LOCK_DESC);
    opt_toggle("TOTK_FREECAM_PATH_DRAW", UI_MENU_PATH_DRAW, UI_MENU_PATH_DRAW_DESC);
    opt_toggle("TOTK_FREECAM_PATH_BAR", UI_MENU_PATH_BAR, UI_MENU_PATH_BAR_DESC);
    if (pi.keys) {
        path_key_rows(pi);
        path_whole_rows(pi);
    }
    opt_group(UI_MENU_GRP_PATH_FILES);
    path_files_rows();
    path_actor_rows();
}

// ---- over the picture: the path as a line in the world with its numbered keys and its root point
// (TOTK_FREECAM_PATH_DRAW), and a time bar with the keys on it (TOTK_FREECAM_PATH_BAR). Behind the open menu, so the path
// is seen while it is edited, and never in a photo. The line has no depth: it shows through walls and hills. It stays
// away while the path plays, for a clean recording; the bar stays.
static bool path_overlay_live(void) {
    if (freecam_state() == FREECAM_OFF || screenshot_taking() || !freecam_path_count()) return false;
    return cfg_bool("TOTK_FREECAM_PATH_BAR") || cfg_bool("TOTK_FREECAM_PATH_DRAW");
}

struct PathView {   // the camera as freecam.c drive() sets it
    double pos[3], fwd[3], right[3], up[3], zoom;   // zoom: half a picture height over the tangent of half the view angle
    ImVec2 mid;
};

static void path_view(const FreecamTelemetry &tm, ImVec2 o, float w, float h, PathView *v) {
    const double deg = 3.14159265358979323846 / 180.0, yaw = tm.yaw_deg * deg, pitch = tm.pitch_deg * deg;
    const double c = cos(tm.roll_deg * deg), s = sin(tm.roll_deg * deg);
    const double right[3] = {-cos(yaw), 0, sin(yaw)}, up[3] = {-sin(yaw) * sin(pitch), cos(pitch), -cos(yaw) * sin(pitch)};
    v->fwd[0] = sin(yaw) * cos(pitch), v->fwd[1] = sin(pitch), v->fwd[2] = cos(yaw) * cos(pitch);
    for (int k = 0; k < 3; k++) {
        v->pos[k] = tm.pos[k];
        v->right[k] = right[k] * c - up[k] * s;
        v->up[k] = up[k] * c + right[k] * s;
    }
    v->zoom = 0.5 * h / tan(0.5 * deg * (tm.fov_deg > 1 ? tm.fov_deg : 50.0));
    v->mid = ImVec2(o.x + 0.5f * w, o.y + 0.5f * h);
}

struct PathPoint { double x, y, z; };   // right, up and ahead of the camera, metres
static PathPoint path_to_view(const PathView &v, const float at[3]) {
    const double d[3] = {at[0] - v.pos[0], at[1] - v.pos[1], at[2] - v.pos[2]};
    return {d[0] * v.right[0] + d[1] * v.right[1] + d[2] * v.right[2], d[0] * v.up[0] + d[1] * v.up[1] + d[2] * v.up[2],
            d[0] * v.fwd[0] + d[1] * v.fwd[1] + d[2] * v.fwd[2]};
}
static ImVec2 path_to_screen(const PathView &v, const PathPoint &p) {
    return ImVec2(v.mid.x + (float)(p.x / p.z * v.zoom), v.mid.y - (float)(p.y / p.z * v.zoom));
}

static void path_line_draw(const FreecamPathInfo &pi, const PathView &v, ImDrawList *dl, float scale) {
    enum { CAP = (FREECAM_PATH_KEYS - 1) * FREECAM_PATH_FINE + 1 };
    static float line[CAP][3];
    static unsigned have = ~0u;
    const int n = freecam_path_line(line, CAP, &have);
    const double near_m = 0.2;
    static PathPoint at[CAP];
    for (int i = 0; i < n; i++) at[i] = path_to_view(v, line[i]);
    for (int pass = 0; pass < 2; pass++) {   // a dark line under the light one: visible over snow and in a cave
        const ImU32 col = pass ? IM_COL32(255, 214, 90, 230) : IM_COL32(0, 0, 0, 130);
        const float thick = (pass ? 2 : 5) * scale;
        for (int i = 0; i + 1 < n; i++) {
            PathPoint a = at[i], b = at[i + 1];
            if (a.z < near_m && b.z < near_m) continue;
            if (a.z < near_m || b.z < near_m) {   // cut where it passes the camera
                PathPoint &in = a.z < near_m ? a : b;
                const PathPoint &far_end = a.z < near_m ? b : a;
                const double t = (near_m - in.z) / (far_end.z - in.z);
                in = {in.x + (far_end.x - in.x) * t, in.y + (far_end.y - in.y) * t, near_m};
            }
            dl->AddLine(path_to_screen(v, a), path_to_screen(v, b), col, thick);
        }
    }
    for (int i = 0; i < pi.keys && i * FREECAM_PATH_FINE < n; i++) {
        const PathPoint &p = at[i * FREECAM_PATH_FINE];
        if (p.z < 0.5) continue;   // the camera stands on it
        const bool on = i == pi.selected;
        const ImVec2 c = path_to_screen(v, p);
        const float r = (on ? 13 : 10) * scale;
        dl->AddCircleFilled(c, r + 2 * scale, IM_COL32(0, 0, 0, 150));
        dl->AddCircleFilled(c, r, on ? IM_COL32(255, 214, 90, 255) : IM_COL32(245, 245, 245, 235));
        char num[8];
        snprintf(num, sizeof num, "%d", i + 1);
        const ImVec2 sz = ImGui::CalcTextSize(num);
        dl->AddText(ImVec2(c.x - 0.5f * sz.x, c.y - 0.5f * sz.y), IM_COL32(20, 20, 20, 255), num);
    }
    const float rootf[3] = {(float)pi.root[0], (float)pi.root[1], (float)pi.root[2]};
    const PathPoint root = path_to_view(v, rootf);
    if (root.z > 0.5) {   // a diamond, for the point the path turns about
        const ImVec2 c = path_to_screen(v, root);
        const float r = 9 * scale;
        for (int pass = 0; pass < 2; pass++)
            dl->AddQuad(ImVec2(c.x, c.y - r), ImVec2(c.x + r, c.y), ImVec2(c.x, c.y + r), ImVec2(c.x - r, c.y),
                        pass ? IM_COL32(120, 220, 255, 255) : IM_COL32(0, 0, 0, 150), (pass ? 2 : 5) * scale);
    }
}

static void path_bar_draw(const FreecamPathInfo &pi, ImVec2 o, float w, float h, ImDrawList *dl, float scale) {
    if (pi.keys < 2 || !(pi.seconds > 0)) return;
    const float len = w * 0.5f, x = o.x + 0.25f * w, y = o.y + h - 56 * scale;
    const float at = x + len * (float)(pi.at / pi.seconds);
    char text[64];
    snprintf(text, sizeof text, "%.1f / %.1f s", pi.at, pi.seconds);
    const ImVec2 sz = ImGui::CalcTextSize(text);
    dl->AddRectFilled(ImVec2(x - 16 * scale, y - 18 * scale), ImVec2(x + len + 16 * scale, y + 18 * scale + sz.y), IM_COL32(0, 0, 0, 140), 6 * scale);
    dl->AddRectFilled(ImVec2(x, y - 2 * scale), ImVec2(x + len, y + 2 * scale), IM_COL32(255, 255, 255, 90));
    dl->AddRectFilled(ImVec2(x, y - 2 * scale), ImVec2(at, y + 2 * scale), IM_COL32(255, 214, 90, 230));
    for (int i = 0; i < pi.keys; i++) {
        const float k = x + len * (float)(pi.key[i].at / pi.seconds);
        const bool on = i == pi.selected;
        dl->AddLine(ImVec2(k, y - 8 * scale), ImVec2(k, y + 8 * scale), on ? IM_COL32(255, 214, 90, 255) : IM_COL32(255, 255, 255, 220), (on ? 3 : 2) * scale);
    }
    dl->AddCircleFilled(ImVec2(at, y), 7 * scale, IM_COL32(255, 255, 255, 255));
    dl->AddText(ImVec2(x + 0.5f * (len - sz.x), y + 12 * scale), IM_COL32(255, 255, 255, 235), text);
}

static void path_overlay_draw(const MenuTarget *t, float scale) {
    if (!path_overlay_live()) return;
    float r[4] = {0, 0, 1, 1};
    gfx_picture_rect(r);
    const ImVec2 o(r[0] * t->width, r[1] * t->height);
    const float w = r[2] * t->width, h = r[3] * t->height;
    FreecamPathInfo pi;
    freecam_path_info(&pi);
    ImDrawList *dl = ImGui::GetBackgroundDrawList();
    if (cfg_bool("TOTK_FREECAM_PATH_DRAW") && (!pi.playing || pi.paused)) {
        FreecamTelemetry tm;
        PathView v;
        freecam_get_telemetry(&tm);
        path_view(tm, o, w, h, &v);
        path_line_draw(pi, v, dl, scale);
    }
    if (cfg_bool("TOTK_FREECAM_PATH_BAR")) path_bar_draw(pi, o, w, h, dl, scale);
}
