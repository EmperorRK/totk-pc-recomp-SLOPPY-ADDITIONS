// The Look presets page, included by ui/menu.cpp: the files of look-presets/, and the presets that switch by themselves
// (look_presets.c).

static const char *look_area_text(int area) {
    static const UiTextId names[LOOK_SLOTS] = {UI_MENU_LOOK_FALLBACK, UI_MENU_LOOK_SURFACE, UI_MENU_LOOK_SURFACE,
                                               UI_MENU_LOOK_SKY, UI_MENU_LOOK_DEPTHS, UI_MENU_LOOK_CAVE, UI_MENU_LOOK_SHRINE};
    return menu_text(area == LOOK_AREA_NONE ? UI_MENU_LOOK_NO_WORLD : names[area]);
}

// A part of the world's preset: "none" and the files of the folder.
static void look_slot_row(int slot, UiTextId label, UiTextId desc, const char *const *names, int n) {
    const char *values[LOOK_FILES + 1], *shown[LOOK_FILES + 1];
    values[0] = "none";
    shown[0] = menu_text(slot == LOOK_FALLBACK ? UI_MENU_LOOK_OWN : UI_MENU_LOOK_AS_FALLBACK);
    for (int i = 0; i < n; i++) values[i + 1] = shown[i + 1] = names[i];
    // two entries would make the row a switch that a stray click turns: the list is right for any number
    opt_choice_list(look_slot_keys[slot], label, values, shown, n + 1, desc, -1,
                    look_slot_missing(slot) ? menu_text(UI_MENU_LOOK_MISSING) : nullptr);
}

static void tab_looks(float scale) {
    static char files[LOOK_FILES][LOOK_NAME], last[LOOK_NAME];
    static int n = -1, sel;
    static double listed;
    static uint64_t delete_until, folder_failed;
    opt_begin("##looks", scale);
    if (n < 0 || ImGui::GetTime() - listed > 2) {   // a file dropped into the folder shows up without a restart
        n = look_preset_list(files, LOOK_FILES);
        listed = ImGui::GetTime();
    }
    const char *names[LOOK_FILES];
    for (int i = 0; i < n; i++) names[i] = files[i];
    if (sel >= n) sel = 0;

    opt_group(UI_MENU_GRP_LOOK_FILES);
    if (n > 0) {
        if (opt_pick_text("##look_load", menu_text(UI_MENU_LOOK_LOAD), names, n, &sel, menu_text(UI_MENU_LOOK_LOAD_DESC)) &&
            look_preset_load(files[sel])) {
            snprintf(last, sizeof last, "%s", files[sel]);
            if (cfg_bool("TOTK_LOOK_AUTO")) look_preview_set(1);   // show what was loaded, not the mix over it
            listed = -10;
        }
    } else {
        opt_text(UI_MENU_LOOK_NO_FILES);
    }
    char fresh[LOOK_NAME], typed[LOOK_NAME];
    bool saved = false;
    next_free_name("look %02d", files[0], sizeof files[0], n, fresh, sizeof fresh);
    if (fresh[0] && opt_button("##look_save", UI_MENU_LOOK_SAVE, UI_MENU_LOOK_SAVE_DESC, fresh))
        saved = look_preset_save(fresh) != 0, snprintf(last, sizeof last, "%s", fresh);
    if (opt_typed_row("##look_save_as", UI_MENU_LOOK_SAVE_AS, UI_MENU_LOOK_SAVE_AS_DESC, "", " -", typed,
                      sizeof typed) && look_preset_name_ok(typed))
        saved = look_preset_save(typed) != 0, snprintf(last, sizeof last, "%s", typed);
    if (last[0]) {
        if (opt_button("##look_save_over", UI_MENU_LOOK_SAVE_OVER, UI_MENU_LOOK_SAVE_OVER_DESC, last))
            saved = look_preset_save(last) != 0;
        const bool sure = plat_now_ns() < delete_until;
        if (opt_button("##look_delete", UI_MENU_LOOK_DELETE, UI_MENU_LOOK_DELETE_DESC,
                       sure ? menu_text(UI_MENU_LOOK_AGAIN) : last)) {
            delete_until = sure ? 0 : plat_now_ns() + 4000000000ull;
            if (sure) {
                look_preset_delete(last);
                last[0] = 0;
                listed = -10;
            }
        }
    }
    if (saved) {
        n = look_preset_list(files, LOOK_FILES);
        for (int i = 0; i < n; i++)
            if (!strcasecmp(files[i], last)) sel = i;
        for (int i = 0; i < n; i++) names[i] = files[i];
    }
    if (opt_button("##look_folder", UI_MENU_LOOK_FOLDER, UI_MENU_LOOK_FOLDER_DESC,
                   plat_now_ns() < folder_failed ? menu_text(UI_MENU_ACTION_FAILED) : "")) {
        char dir[PLAT_PATH_MAX];
        if (!look_preset_folder(dir, sizeof dir) || !plat_open_folder(dir)) folder_failed = plat_now_ns() + 3000000000ull;
    }
    opt_toggle("TOTK_LOOK_WEATHER", UI_MENU_LOOK_WEATHER, UI_MENU_LOOK_WEATHER_DESC);

    opt_group(UI_MENU_GRP_LOOK_AUTO);
    opt_toggle("TOTK_LOOK_AUTO", UI_MENU_LOOK_AUTO, UI_MENU_LOOK_AUTO_DESC);
    if (cfg_bool("TOTK_LOOK_AUTO")) {
        char where[96], mix[512];
        const int area = look_auto_area(), min = look_auto_minutes();
        if (area == LOOK_AREA_NONE || min < 0) snprintf(where, sizeof where, "%s", look_area_text(area));
        else snprintf(where, sizeof where, "%s, %02d:%02d", look_area_text(area), min / 60, min % 60);
        look_auto_mix(mix, sizeof mix, menu_text(UI_MENU_LOOK_OWN));
        opt_text_row("##look_where", menu_text(UI_MENU_LOOK_WHERE), where, "", menu_text(UI_MENU_LOOK_WHERE_DESC), false);
        opt_text_row("##look_mix", menu_text(UI_MENU_LOOK_MIX), mix, "", menu_text(UI_MENU_LOOK_MIX_DESC), false);
        const char *const what[] = {menu_text(UI_MENU_LOOK_LIVE), menu_text(UI_MENU_LOOK_OWN),
                                    menu_text(UI_MENU_LOOK_FALLBACK), menu_text(UI_MENU_LOOK_DAY),
                                    menu_text(UI_MENU_LOOK_NIGHT), menu_text(UI_MENU_LOOK_SKY),
                                    menu_text(UI_MENU_LOOK_DEPTHS), menu_text(UI_MENU_LOOK_CAVE),
                                    menu_text(UI_MENU_LOOK_SHRINE)};
        static_assert(sizeof what / sizeof *what == 2 + LOOK_SLOTS, "one entry per slot");
        int now = look_preview(), was = now;
        if (opt_pick_text("##look_preview", menu_text(UI_MENU_LOOK_PREVIEW), what, 2 + LOOK_SLOTS, &now,
                          menu_text(UI_MENU_LOOK_PREVIEW_DESC)) || now != was)
            look_preview_set(now);
    }
    look_slot_row(LOOK_FALLBACK, UI_MENU_LOOK_FALLBACK, UI_MENU_LOOK_FALLBACK_DESC, names, n);

    opt_group(UI_MENU_GRP_LOOK_CLOCK);
    look_slot_row(LOOK_DAY, UI_MENU_LOOK_DAY, UI_MENU_LOOK_DAY_DESC, names, n);
    look_slot_row(LOOK_NIGHT, UI_MENU_LOOK_NIGHT, UI_MENU_LOOK_NIGHT_DESC, names, n);
    static char clock[48][6];
    static const char *clocks[48];
    for (int i = 0; i < 48 && !clocks[i]; i++) {
        snprintf(clock[i], sizeof clock[i], "%02d:%02d", i / 2 % 24, i % 2 * 30);
        clocks[i] = clock[i];
    }
    opt_choice_list("TOTK_LOOK_DAY_START", UI_MENU_LOOK_DAY_START, clocks, clocks, 48, UI_MENU_LOOK_DAY_START_DESC);
    opt_choice_list("TOTK_LOOK_NIGHT_START", UI_MENU_LOOK_NIGHT_START, clocks, clocks, 48, UI_MENU_LOOK_NIGHT_START_DESC);
    opt_slider("TOTK_LOOK_FADE", UI_MENU_LOOK_FADE, 0, 180, UI_MENU_LOOK_FADE_DESC, 5, "%.0f min");

    opt_group(UI_MENU_GRP_LOOK_AREAS);
    look_slot_row(LOOK_SKY, UI_MENU_LOOK_SKY, UI_MENU_LOOK_SKY_DESC, names, n);
    look_slot_row(LOOK_DEPTHS, UI_MENU_LOOK_DEPTHS, UI_MENU_LOOK_DEPTHS_DESC, names, n);
    look_slot_row(LOOK_CAVE, UI_MENU_LOOK_CAVE, UI_MENU_LOOK_CAVE_DESC, names, n);
    look_slot_row(LOOK_SHRINE, UI_MENU_LOOK_SHRINE, UI_MENU_LOOK_SHRINE_DESC, names, n);
    opt_slider("TOTK_LOOK_AREA_FADE", UI_MENU_LOOK_AREA_FADE, 0, 10, UI_MENU_LOOK_AREA_FADE_DESC, 0.5f, "%.1f s");
    opt_end();
}
