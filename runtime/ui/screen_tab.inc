// The rows about the size and the shape of the picture and what it is drawn with: window, game resolution, HUD width,
// scaling, shadows, grass, draw distance, graphics card. Included by menu.cpp, whose pages call them; the lists are built
// with choices.h.

static void row_window_size(void) {
    // A game that fills the screen has no window to size: the rows stay, greyed out, and say why.
    const bool no_window = gfx_cfg_fullscreen() != 0;
    PixelSize monitor, in_use;
    const bool known = gfx_window_monitor_size(&monitor.w, &monitor.h) != 0;
    const bool set = PixelSize::read(cfg_value("TOTK_WINDOW_SIZE"), in_use);
    Choices list;
    for (const PixelSize &s : window_sizes(known ? &monitor : nullptr, set ? &in_use : nullptr)) s.add_to(list);
    if (no_window) opt_disable_next(UI_MENU_WINDOW_SIZE_FULLSCREEN);
    opt_choice_list("TOTK_WINDOW_SIZE", UI_MENU_WINDOW_SIZE, list.values(), list.names(), list.count(), UI_MENU_WINDOW_SIZE_DESC);
    // any other size typed in; gfx_present.c takes 640x360 to 7680x4320
    if (no_window) opt_disable_next(UI_MENU_WINDOW_SIZE_FULLSCREEN);
    char typed[24];
    if (opt_typed_row("##window_size_typed", UI_MENU_WINDOW_SIZE_TYPED, UI_MENU_WINDOW_SIZE_TYPED_DESC,
                      cfg_value("TOTK_WINDOW_SIZE"), "x", typed, sizeof typed))
        set_typed_size("TOTK_WINDOW_SIZE", typed, 640, 360, 7680, 4320);
}

// The usual sizes of each shape of screen. Another shape than 16:9 moves the camera and the HUD (resolution.c res_init)
// and takes a layout the setup makes per shape (installer/screens.py ASPECT_SIZES); any shape from 4:3 to 32:9 has one
// (cfg_device.c cfg_shape_size), so other sizes can be typed in.
static void row_output_res(void) {
    static const PixelSize sizes[] = {
        {1280, 720}, {1600, 900}, {1920, 1080}, {2560, 1440}, {3200, 1800}, {3840, 2160},                  // 16:9
        {2560, 1080}, {3440, 1440}, {3840, 1600}, {5120, 2160}, {3840, 1080}, {5120, 1440}, {7680, 2160},  // 21:9, 32:9
        {1280, 800}, {1680, 1050}, {1920, 1200}, {2560, 1600},                                             // 16:10
        {1920, 1280}, {2160, 1440}, {2256, 1504}, {2880, 1920}, {3000, 2000},                              // 3:2
        {1440, 1080}, {1600, 1200}, {2048, 1536}, {2732, 2048},                                            // 4:3
        {2340, 1080}, {3120, 1440}, {2400, 1080}, {3200, 1440},                                            // phones
    };
    Choices list;
    for (const PixelSize &s : sizes) s.add_to(list);
    const int need = ROMFS_NEED_LAYOUT | ROMFS_NEED_SHAPED_PROMPTS;   // what the shape itself asks for (ui/menu_folders.h)
    const char *note = nullptr;
    if (folders_missing(need)) {
        const int state = folders_state(need);
        note = menu_text(!state      ? UI_MENU_OUTPUT_RES_NO_LAYOUT
                         : state > 0 ? UI_MENU_OUTPUT_RES_PREPARING
                                     : UI_MENU_SHAPE_PREPARE_FAILED);
    }
    opt_choice_list("TOTK_OUTPUT_RES", UI_MENU_OUTPUT_RES, list.values(), list.names(), list.count(), UI_MENU_OUTPUT_RES_DESC,
                    -1, note);
    folders_retry("##shape_prepare", need);
    // any other size typed in, in the range resolution.c read_output takes
    char typed[24];
    if (opt_typed_row("##output_res_typed", UI_MENU_OUTPUT_RES_TYPED, UI_MENU_OUTPUT_RES_TYPED_DESC,
                      cfg_value("TOTK_OUTPUT_RES"), "x", typed, sizeof typed))
        set_typed_size("TOTK_OUTPUT_RES", typed, 1280, 720, 7680, 4320);
}

// Only in a picture wider than 16:9. The shape compared is the one its layout is made for, so a 21:9 cap stays in the
// list at a resolution a little wider than 21:9.
static void row_hud_width(void) {
    PixelSize picture;
    if (!PixelSize::read(cfg_value("TOTK_OUTPUT_RES"), picture) || picture.w < 0 || picture.h <= 0) return;
    unsigned shape[2] = {(unsigned)picture.w, (unsigned)picture.h};
    cfg_shape_size(shape[0], shape[1], shape);
    const std::vector<std::string> caps = hud_width_caps(shape[0], shape[1]);
    if (caps.empty()) return;
    Choices list;
    list.add("full", menu_text(UI_MENU_HUD_WIDTH_FULL));
    for (const std::string &cap : caps) list.add(cap, cap);
    opt_choice_list("TOTK_HUD_WIDTH", UI_MENU_HUD_WIDTH, list.values(), list.names(), list.count(), UI_MENU_HUD_WIDTH_DESC);
}

// Why this PC cannot use an engine. FSR 4 comes with a library of its own; the others share their wording.
static UiTextId upscaler_reason(int engine, int missing) {
    const bool file = missing == UPSCALER_MISSING_DLL;
    if (engine != UPSCALER_FSR4) return file ? UI_MENU_SCENE_UPSCALER_NO_DLSS_DLL : UI_MENU_SCENE_UPSCALER_NO_DLSS_GPU;
    if (missing == UPSCALER_MISSING_OS) return UI_MENU_SCENE_UPSCALER_NO_FSR4_OS;
    return file ? UI_MENU_SCENE_UPSCALER_NO_FSR4_DLL : UI_MENU_SCENE_UPSCALER_NO_FSR4_GPU;
}

// What enlarges the 3D scene (vk_dlaa.c). One that this PC cannot run is not offered, unless totk.ini names it, and the
// note says why it is not. That FSR 4 is for Windows only is said just to who asked for it. Returns the name in effect.
static const char *row_scene_upscaler(void) {
    static const struct { const char *name; int engine; UiTextId shown; } engines[] = {
        {"off", UPSCALER_OFF, UI_MENU_SCENE_UPSCALER_OFF},    {"dlss", UPSCALER_DLSS, UI_MENU_SCENE_UPSCALER_DLSS},
        {"fsr3", UPSCALER_FSR3, UI_MENU_SCENE_UPSCALER_FSR3}, {"fsr4", UPSCALER_FSR4, UI_MENU_SCENE_UPSCALER_FSR4},
        {"taa", UPSCALER_TAA, UI_MENU_SCENE_UPSCALER_TAA},
    };
    const std::string set = cfg_scene_upscaler();
    std::string why_not;
    Choices list;
    for (const auto &e : engines) {
        const int missing = vk_upscaler_missing(e.engine);
        const bool asked_for = set == e.name;
        if (!missing || asked_for) list.add(e.name, menu_text(e.shown));
        if (!missing || (missing == UPSCALER_MISSING_OS && !asked_for)) continue;
        if (!why_not.empty()) why_not += "; ";
        why_not += menu_text(upscaler_reason(e.engine, missing));
    }
    opt_choice_list("TOTK_SCENE_UPSCALER", UI_MENU_SCENE_UPSCALER, list.values(), list.names(), list.count(),
                    UI_MENU_SCENE_UPSCALER_DESC, list.find(set), why_not.empty() ? nullptr : why_not.c_str());
    return cfg_scene_upscaler();   // the row may just have changed it
}

static void row_render_scale(void) {
    Choices list;
    list.add("game", menu_text(UI_MENU_RENDER_SCALE_GAME));
    for (const char *percent : {"50", "67", "75", "100", "125", "150", "200"}) list.add(percent, std::string(percent) + " %");
    opt_choice_list("TOTK_RENDER_SCALE", UI_MENU_RENDER_SCALE, list.values(), list.names(), list.count(),
                    UI_MENU_RENDER_SCALE_DESC);
    // any percentage resolution.c read_share takes (25..400), typed or stepped; "game" shows and steps from the game's
    // own 83 % (5/6), so a step from it moves to 82 or 84 % rather than to the bottom of the range
    const char *rs = cfg_value("TOTK_RENDER_SCALE");
    opt_number_entry("##render_scale_exact", "TOTK_RENDER_SCALE", UI_MENU_RENDER_SCALE_EXACT,
                     UI_MENU_RENDER_SCALE_EXACT_DESC, 25, 400, strcmp(rs, "game") ? atoi(rs) : 83, "%d %%");
}

static void row_shadow_res(void) {
    Choices list;
    list.add("game", menu_text(UI_MENU_SHADOW_RES_GAME));
    list.add({"256", "512", "768", "1024", "1536", "2048"});
    opt_choice_list("TOTK_SHADOW_RES", UI_MENU_SHADOW_RES, list.values(), list.names(), list.count(), UI_MENU_SHADOW_RES_DESC);
}

// The three settings that multiply one of the game's own numbers say what comes out: "1920 (2x)", "240 m (1.5x)".
static void row_shadow_scale(void) {
    Choices list;
    for (int times = 1; times <= 4; times++)
        list.add(std::to_string(times), std::to_string(960 * times) + " (" + std::to_string(times) + "x)");
    opt_choice_list("TOTK_SHADOW_SCALE", UI_MENU_SHADOW_SCALE, list.values(), list.names(), list.count(),
                    UI_MENU_SHADOW_SCALE_DESC);
}

static Choices reaches(double metres, std::initializer_list<int> percents) {
    Choices list;
    for (const int percent : percents) {
        char shown[32];
        snprintf(shown, sizeof shown, "%.0f m (%gx)", metres * percent / 100, percent / 100.0);
        list.add(std::to_string(percent), shown);
    }
    return list;
}

static void row_shadow_range(void) {
    const Choices list = reaches(160, {100, 150, 200, 300});
    opt_choice_list("TOTK_SHADOW_RANGE", UI_MENU_SHADOW_RANGE, list.values(), list.names(), list.count(),
                    UI_MENU_SHADOW_RANGE_DESC);
}

static void row_grass_range(void) {
    const Choices list = reaches(62.5, {50, 100, 150, 200, 300, 400});
    opt_choice_list("TOTK_GRASS_RANGE", UI_MENU_GRASS_RANGE, list.values(), list.names(), list.count(), UI_MENU_GRASS_RANGE_DESC);
}

// TOTK_DRAW_DISTANCE (draw_distance.c): the static actors' draw radii and the LOD middle band, with the actor heaps
// grown to hold the extra actors (heap_growth.c res_heapdef_build)
static void row_draw_distance(void) {
    Choices list;
    list.add("off", menu_text(UI_MENU_OFF));
    list.add("subtle", menu_text(UI_MENU_DRAW_DISTANCE_SUBTLE));
    list.add("balanced", menu_text(UI_MENU_DRAW_DISTANCE_BALANCED));
    list.add("extended", menu_text(UI_MENU_DRAW_DISTANCE_EXTENDED));
    opt_choice_list("TOTK_DRAW_DISTANCE", UI_MENU_DRAW_DISTANCE, list.values(), list.names(), list.count(),
                    UI_MENU_DRAW_DISTANCE_DESC);
}

// The languages this build of the game has texts for (ui_text_game_langs), each by its own name. A code that is not in the
// list, as older versions wrote ("en") or as another build has ("fr-CA"), shows as the first one with the same menu
// language.
static void row_game_lang(void) {
    // On 1.2.1, expose Portuguese (Brazil) in the selector when the user imported 1.4.3's USpt archive.
    int lang_ver = (rt_game_version < 143 && ov_pt_br_pack_path(NULL, 0)) ? 143 : rt_game_version;
    UiGameLang game[16];
    const int n = ui_text_game_langs(lang_ver, game, (int)std::size(game));
    const std::string set = cfg_value("TOTK_LANG");
    Choices list;
    list.add("", menu_text(UI_MENU_GAME_LANG_AUTO));
    int alike = -1;
    for (int i = 0; i < n; i++) {
        if (alike < 0 && !strcmp(ui_text_lang(set.c_str()), ui_text_lang(game[i].code))) alike = list.count();
        list.add(game[i].code, menu_text(game[i].name));
    }
    const int exact = list.find(set);
    opt_choice_list("TOTK_LANG", UI_MENU_GAME_LANG, list.values(), list.names(), list.count(), UI_MENU_GAME_LANG_DESC,
                    exact >= 0 ? exact : alike);
}

// The PC's graphics cards, in the order TOTK_GPU_INDEX counts them (vk_device.c pick_device). Asked for once: a card does
// not come or go while the game runs.
static const std::vector<std::string> &graphics_cards(void) {
    static const std::vector<std::string> cards = [] {
        std::vector<std::string> names;
        const MenuTarget *t = menu_target();
        uint32_t n = 0;
        if (!t || vkEnumeratePhysicalDevices(t->instance, &n, nullptr) != VK_SUCCESS) return names;
        std::vector<VkPhysicalDevice> devices(n);
        if (vkEnumeratePhysicalDevices(t->instance, &n, devices.data()) < 0) return names;
        devices.resize(n);
        for (VkPhysicalDevice d : devices) {
            VkPhysicalDeviceProperties p;
            vkGetPhysicalDeviceProperties(d, &p);
            names.push_back(p.deviceName);
        }
        return names;
    }();
    return cards;
}

static void row_gpu(void) {
    Choices list;
    list.add("", menu_text(UI_MENU_GPU_AUTO));
    for (const std::string &card : graphics_cards()) list.add(std::to_string(list.count() - 1), card);
    opt_choice_list("TOTK_GPU_INDEX", UI_MENU_GPU, list.values(), list.names(), list.count(), UI_MENU_GPU_DESC);
}

// The name the menu gives a way of presenting (the values of TOTK_VK_PRESENT); null for one it does not know.
static const char *present_name(const char *mode) {
    const std::string m = mode;
    if (m == "fifo") return menu_text(UI_MENU_PRESENT_VSYNC);
    if (m == "adaptive") return menu_text(UI_MENU_PRESENT_ADAPTIVE);
    if (m == "mailbox") return menu_text(UI_MENU_PRESENT_MAILBOX);
    if (m == "immediate") return menu_text(UI_MENU_PRESENT_IMMEDIATE);
    return nullptr;
}

// A driver need not offer the mode the setting asks for: then the row's note names the one in use. Null while the two are
// the same, and before there is a picture.
static const char *present_note(void) {
    const char *in_use = gfx_window_present_mode();
    const char *name = strcmp(in_use, cfg_value("TOTK_VK_PRESENT")) ? present_name(in_use) : nullptr;
    if (!name) return nullptr;
    static char note[96];
    snprintf(note, sizeof note, menu_text(UI_MENU_PRESENT_IN_USE), name);
    return note;
}
