// The Poses page's rows (Camera): the animation player's list, its controls and the expressions (anim_player.c).
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include <string>
#include <vector>

#include "imgui.h"
#include "ui/option_rows.h"

extern "C" {
#include "anim_player.h"
#include "cfg.h"
#include "ui_text.h"
#include "zgw_play.h"
}

static bool has_word(const char *name, const char *word) {
    size_t n = strlen(word);
    for (; *name; name++)
        if (!strncasecmp(name, word, n)) return true;
    return !n;
}

static size_t first_word(const char *name) { return strcspn(name, "_"); }

void rows_poses(void) {
    if (!anim_available()) return;
    static unsigned seen_body, seen_face;
    static bool listed;
    static std::vector<std::string> kinds;      // the first words several names share, with how many
    static std::vector<const char *> shown;     // the names the kind and the typed text leave
    static int kind, sel, face;
    static char typed[48];
    static std::string chosen;

    const char *const *names, *const *faces;
    unsigned gen, face_gen;
    int n = anim_names(ANIM_BODY, &names, &gen);
    const int nf = anim_names(ANIM_FACE, &faces, &face_gen);
    bool again = !listed || gen != seen_body;
    if (again) {
        listed = true, seen_body = gen;
        kinds.assign(1, menu_text(UI_MENU_ANIM_KIND_ALL));
        kind = 0;
        for (int i = 0, from = 0; i < n; i++) {
            const size_t w = first_word(names[i]);
            if (i + 1 < n && first_word(names[i + 1]) == w && !strncasecmp(names[i], names[i + 1], w)) continue;
            if (i - from >= 3) kinds.emplace_back(names[i], w);
            from = i + 1;
        }
    }
    AnimStatus body, look;
    anim_status(ANIM_BODY, &body);
    anim_status(ANIM_FACE, &look);

    opt_group(UI_MENU_ANIM_GRP_PLAY);
    std::vector<const char *> kind_names;
    for (const std::string &k : kinds) kind_names.push_back(k.c_str());
    const int kind_was = kind;
    if (opt_pick_text("##anim_kind", menu_text(UI_MENU_ANIM_KIND), kind_names.data(), (int)kind_names.size(), &kind,
                      menu_text(UI_MENU_ANIM_KIND_DESC)) || kind != kind_was)
        typed[0] = 0, again = true;   // a chosen kind shows whole
    static char entry[48];
    if (opt_typed_row("##anim_find", UI_MENU_ANIM_FIND, UI_MENU_ANIM_FIND_DESC, typed, OPT_ACCEPT_NAME "_", entry,
                      sizeof entry)) {
        snprintf(typed, sizeof typed, "%s", entry);
        again = true;
    }
    if (again) {
        shown.clear();
        sel = 0;
        for (int i = 0; i < n; i++) {
            const std::string &k = kinds[(size_t)kind];
            if (kind && (first_word(names[i]) != k.size() || strncasecmp(names[i], k.c_str(), k.size()))) continue;
            if (!has_word(names[i], typed)) continue;
            if (chosen == names[i]) sel = (int)shown.size();
            shown.push_back(names[i]);
        }
    }
    const char *none = menu_text(n ? UI_MENU_ANIM_NOT_FOUND : UI_MENU_ANIM_NO_SAVE);
    static char count[48];
    snprintf(count, sizeof count, "%d / %d", shown.empty() ? 0 : sel + 1, (int)shown.size());
    const int was = sel;
    const bool any = !shown.empty();
    if (!any) opt_disable_next(n ? UI_MENU_ANIM_NOT_FOUND : UI_MENU_ANIM_NO_SAVE);
    const bool picked = opt_pick_text("##anim_pick", menu_text(UI_MENU_ANIM_PICK), any ? shown.data() : &none,
                                      any ? (int)shown.size() : 1, &sel, menu_text(UI_MENU_ANIM_PICK_DESC), count);
    if (any) chosen = shown[(size_t)sel];
    if (any && (picked || (sel != was && body.name[0]))) anim_play(ANIM_BODY, chosen.c_str());
    if (!any) opt_disable_next(n ? UI_MENU_ANIM_NOT_FOUND : UI_MENU_ANIM_NO_SAVE);
    if (opt_button("##anim_play", UI_MENU_ANIM_PLAY, UI_MENU_ANIM_PLAY_DESC) && any) anim_play(ANIM_BODY, chosen.c_str());
    if (!body.name[0]) opt_disable_next(UI_MENU_ANIM_NOTHING_PLAYS);
    if (opt_button("##anim_stop", UI_MENU_ANIM_STOP, UI_MENU_ANIM_STOP_DESC, body.name)) anim_stop(ANIM_BODY);
    opt_toggle("TOTK_ANIM_LOOP", UI_MENU_ANIM_LOOP, UI_MENU_ANIM_LOOP_DESC);
    opt_slider("TOTK_ANIM_SPEED", UI_MENU_ANIM_SPEED, 10, 300, UI_MENU_ANIM_SPEED_DESC, 5, "%.0f %%");
    if (!body.name[0]) opt_disable_next(UI_MENU_ANIM_NOTHING_PLAYS);
    if (opt_toggle_text("##anim_pause", menu_text(UI_MENU_ANIM_PAUSE), menu_text(UI_MENU_ANIM_PAUSE_DESC), body.paused != 0))
        anim_pause(!body.paused);
    if (!body.name[0]) opt_disable_next(UI_MENU_ANIM_NOTHING_PLAYS);
    float frame = body.frame;
    if (opt_slider_text("##anim_frame", menu_text(UI_MENU_ANIM_FRAME), &frame, -1, 0, body.frames > 1 ? body.frames : 1,
                        menu_text(UI_MENU_ANIM_FRAME_DESC), 1, "%.0f"))
        anim_set_frame(frame);
    if (!any) opt_disable_next(n ? UI_MENU_ANIM_NOT_FOUND : UI_MENU_ANIM_NO_SAVE);
    if (opt_button("##anim_favorite", UI_MENU_ANIM_FAVORITE, UI_MENU_ANIM_FAVORITE_DESC, cfg_value("TOTK_ANIM_FAVORITE")) && any) {
        cfg_set("TOTK_ANIM_FAVORITE", chosen.c_str());
        opt_save_soon();
    }

    // The game's own first, then every expression; choosing one shows it at once
    static std::vector<const char *> face_names;
    if (face_names.empty() || face_gen != seen_face || (int)face_names.size() != nf + 1) {
        seen_face = face_gen;
        face_names.assign(1, menu_text(UI_MENU_ANIM_FACE_GAME));
        face_names.insert(face_names.end(), faces, faces + nf);
    }
    face_names[0] = menu_text(UI_MENU_ANIM_FACE_GAME);
    if (face >= (int)face_names.size() || (face && strcmp(face_names[(size_t)face], look.name))) {
        face = 0;
        for (int i = 0; look.name[0] && i < nf; i++)
            if (!strcmp(faces[i], look.name)) face = i + 1;
    }
    const int face_was = face;
    if (!nf) opt_disable_next(UI_MENU_ANIM_NO_SAVE);
    const bool face_picked = opt_pick_text("##anim_face", menu_text(UI_MENU_ANIM_FACE), face_names.data(),
                                           (int)face_names.size(), &face, menu_text(UI_MENU_ANIM_FACE_DESC));
    if (nf && (face_picked || face != face_was)) {
        if (face) anim_play(ANIM_FACE, face_names[(size_t)face]);
        else anim_stop(ANIM_FACE);
    }
    opt_toggle("TOTK_ANIM_NO_IDLE", UI_MENU_ANIM_NO_IDLE, UI_MENU_ANIM_NO_IDLE_DESC);

    if (!zgw_poses_available()) return;
    opt_group(UI_MENU_GRP_ZGW_POSES);
    static char label[256], held[16];
    snprintf(held, sizeof held, "%s", zgw_pose_shown());   // it may change under the row
    snprintf(label, sizeof label, held[0] ? "%s: %s" : "%s", menu_text(UI_MENU_ZGW_POSE_FAVORITE), held);
    const bool is = held[0] && zgw_pose_is_favorite(held);
    if (!held[0]) opt_disable_next(UI_MENU_ZGW_POSE_NONE);
    if (opt_toggle_text("##zgw_pose_favorite", label, menu_text(UI_MENU_ZGW_POSE_FAVORITE_DESC), is) && held[0]) {
        zgw_pose_favorite(held, !is);
        opt_save_soon();
    }
    static char favorites[16];
    const int kept = zgw_pose_favorites();
    snprintf(favorites, sizeof favorites, "%d", kept);
    if (kept && opt_button("##zgw_pose_clear", UI_MENU_ZGW_POSE_CLEAR, UI_MENU_ZGW_POSE_CLEAR_DESC, favorites)) {
        cfg_set("TOTK_ZGW_POSES", "");
        opt_save_soon();
    }
}
