// The performance overlay (TOTK_PERF_OVERLAY) in the top right corner, which the game's own display leaves empty: "fps"
// is one line, "full" a panel with what perfmon.c measures of the PC, the frames and the waits, and how the picture gets
// to the window. Included by menu.cpp, where the third kind stands, "pipeline" (perf_pipeline_draw). While it is off it
// costs one look at the settings' version per picture.

enum { PERF_OFF, PERF_FPS, PERF_FULL, PERF_PIPELINE };
static int g_perf_mode;
static std::atomic<int> g_perf_save;     // a hotkey changed the overlay: the present path writes totk.ini
static float g_perf_bottom;   // where this frame's performance overlay ends (perf_draw), 0 none: the mods list goes under it
static RateMeter g_perf_drawn, g_perf_shown;   // the frames the game draws; the pictures shown, while frame generation adds some
static struct { double drawn, shown; } g_perf_line;   // what the line says; drawn 0: nothing yet

static void perf_pipeline_draw(const MenuTarget *t, float scale);

static int perf_mode_of(const char *s) {
    return !strcmp(s, "pipeline") ? 3 : !strcmp(s, "full") ? 2 : !strcmp(s, "fps") ? 1 : 0;
}

// Tells perfmon.c which graphics card to read: it finds the card's counters by its LUID, NVIDIA's by name and AMD's by
// where it sits on the PCI bus.
static void perf_name_the_card(VkPhysicalDevice card) {
    static bool told;
    if (told) return;
    told = true;
    uint32_t n = 0;
    std::vector<VkExtensionProperties> extensions;
    if (vkEnumerateDeviceExtensionProperties(card, nullptr, &n, nullptr) == VK_SUCCESS) {
        extensions.resize(n);
        if (vkEnumerateDeviceExtensionProperties(card, nullptr, &n, extensions.data()) < 0) n = 0;
        extensions.resize(n);
    }
    const bool says_bus = std::any_of(extensions.begin(), extensions.end(), [](const VkExtensionProperties &e) {
        return !strcmp(e.extensionName, VK_EXT_PCI_BUS_INFO_EXTENSION_NAME);
    });

    VkPhysicalDevicePCIBusInfoPropertiesEXT bus = {};
    bus.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PCI_BUS_INFO_PROPERTIES_EXT;
    VkPhysicalDeviceIDProperties ids = {};
    ids.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES;
    if (says_bus) ids.pNext = &bus;
    VkPhysicalDeviceProperties2 about = {};
    about.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    about.pNext = &ids;
    vkGetPhysicalDeviceProperties2(card, &about);

    VkPhysicalDeviceMemoryProperties memory;
    vkGetPhysicalDeviceMemoryProperties(card, &memory);
    VkDeviceSize own_memory = 0;
    for (const VkMemoryHeap *h = memory.memoryHeaps; h < memory.memoryHeaps + memory.memoryHeapCount; h++)
        if (h->flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) own_memory += h->size;
    perfmon_set_gpu(about.properties.deviceName, ids.deviceLUIDValid ? ids.deviceLUID : nullptr,
                    says_bus ? (int)bus.pciBus : -1, (float)(own_memory / (1024 * 1024)));
}

static void perf_follow_setting(const MenuTarget *t) {
    static unsigned seen = ~0u;
    if (cfg_set_version() == seen) return;
    seen = cfg_set_version();
    const int mode = perf_mode_of(cfg_value("TOTK_PERF_OVERLAY"));
    if (mode == g_perf_mode) return;
    g_perf_mode = mode;
    const bool panel = mode >= PERF_FULL;
    if (panel) perf_name_the_card(t->phys);
    perfmon_mode(panel ? 2 : mode);   // it has no more to measure for the pipeline view than for the panel
    vk_prof_set_enabled(mode == PERF_PIPELINE);
    g_perf_drawn.stop();
    g_perf_line = {};
}

// Once per picture.
static void perf_tick(uint64_t now, const MenuTarget *t) {
    perf_follow_setting(t);
    if (g_perf_mode == PERF_OFF) return;
    if (gfx_frame_gen_live()) g_perf_shown.look(now, gfx_presents_shown());
    else g_perf_shown.stop();
    static uint64_t drawn;
    if (g_perf_mode == PERF_FPS && g_perf_drawn.look(now, ++drawn)) g_perf_line = {g_perf_drawn.rate(), g_perf_shown.rate()};
}

// A menu text with its places filled in.
template <class... Values> static std::string perf_text(UiTextId format, Values... values) {
    char text[128];
    snprintf(text, sizeof text, menu_text(format), values...);
    return text;
}

// Text that ends at the right edge of its column.
static void perf_right(const char *text, bool dim) {
    const float free = ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(text).x;
    if (free > 0) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + free);
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(dim ? ImGuiCol_TextDisabled : ImGuiCol_Text));
    ImGui::TextUnformatted(text);
    ImGui::PopStyleColor();
}

// One number of the panel. widest is the largest it is expected to get: a column is made as wide as its widest number
// from the start, so the panel does not change its size with every measurement (all digits of the font are equally wide).
struct PerfNumber { UiTextId format; float value, widest; };
struct PerfRow {
    const ImVec4 *color;
    UiTextId label;
    std::vector<PerfNumber> numbers;
};

static void perf_table(const char *id, const std::vector<PerfRow> &rows, bool numbers_at_the_edge) {
    size_t columns = 0;
    for (const PerfRow &r : rows) columns = std::max(columns, r.numbers.size());
    if (!ImGui::BeginTable(id, (int)columns + 1, ImGuiTableFlags_SizingFixedFit)) return;
    const float none = ImGui::CalcTextSize(menu_text(UI_MENU_OV_NONE)).x;
    float labels = none;
    for (const PerfRow &r : rows) labels = std::max(labels, ImGui::CalcTextSize(menu_text(r.label)).x);
    if (numbers_at_the_edge) ImGui::TableSetupColumn("##labels", ImGuiTableColumnFlags_WidthStretch);
    else ImGui::TableSetupColumn("##labels", ImGuiTableColumnFlags_WidthFixed, labels);
    for (size_t c = 0; c < columns; c++) {
        float width = none;
        for (const PerfRow &r : rows)
            if (c < r.numbers.size())
                width = std::max(width, ImGui::CalcTextSize(perf_text(r.numbers[c].format, r.numbers[c].widest).c_str()).x);
        ImGui::TableSetupColumn(("##" + std::to_string(c)).c_str(), ImGuiTableColumnFlags_WidthFixed, width);
    }
    for (const PerfRow &r : rows) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextColored(*r.color, "%s", menu_text(r.label));
        for (const PerfNumber &n : r.numbers) {
            ImGui::TableNextColumn();
            const bool unknown = n.value < 0;   // this PC does not tell
            perf_right(unknown ? menu_text(UI_MENU_OV_NONE) : perf_text(n.format, n.value).c_str(), unknown);
        }
    }
    ImGui::EndTable();
}

// The way of the picture to the window: what the game draws and at which size, what enlarges it, and how it is shown.
static std::vector<std::pair<UiTextId, std::string>> perf_picture_lines(const MenuTarget *t) {
    std::vector<std::pair<UiTextId, std::string>> lines;
    unsigned game[2], scene[2];
    res_sizes(game, scene);
    lines.emplace_back(UI_MENU_OV_WINDOW, perf_text(UI_MENU_OV_FMT_SIZE, t->width, t->height));
    lines.emplace_back(UI_MENU_OV_OUTPUT, perf_text(UI_MENU_OV_FMT_SIZE, (unsigned)t->image_w, (unsigned)t->image_h));
    lines.emplace_back(UI_MENU_OV_SCENE, perf_text(UI_MENU_OV_FMT_SCENE, scene[0], scene[1], scene[0] * 100.0 / game[0]));

    if (const int engine = vk_upscaler_running()) {   // only one that really runs, whatever the settings ask for
        const std::string mode = cfg_value("TOTK_DLSS");
        const UiTextId mode_name = mode == "ultra_performance" ? UI_MENU_DLSS_ULTRA
                                   : mode == "performance"     ? UI_MENU_DLSS_PERFORMANCE
                                   : mode == "balanced"        ? UI_MENU_DLSS_BALANCED
                                   : mode == "quality"         ? UI_MENU_DLSS_QUALITY
                                                               : UI_MENU_DLSS_DLAA;
        const UiTextId engine_name = engine == UPSCALER_FSR3   ? UI_MENU_SCENE_UPSCALER_FSR3
                                     : engine == UPSCALER_FSR4 ? UI_MENU_SCENE_UPSCALER_FSR4
                                     : engine == UPSCALER_TAA  ? UI_MENU_SCENE_UPSCALER_TAA
                                                               : UI_MENU_SCENE_UPSCALER_DLSS;
        lines.emplace_back(UI_MENU_OV_UPSCALER, std::string(menu_text(engine_name)) + ", " + menu_text(mode_name));
    }

    // FSR 1 can only enlarge (vk_fsr_record). A picture larger than the window goes through the plain filter also when FSR
    // is set, which the line then says, as it would look like a fault otherwise.
    std::string to_window;
    if (t->scaler == 2) to_window = perf_text(UI_MENU_OV_FMT_FSR, std::clamp(cfg_int("TOTK_SHARPNESS"), 0, 100));
    else if (t->scaler == 0) to_window = menu_text(UI_MENU_OV_SCALE_NONE);
    else {
        const bool larger = t->image_w > (int)t->width || t->image_h > (int)t->height;
        const bool wanted_fsr = t->scaler == 1 && !strcmp(cfg_value("TOTK_UPSCALER"), "fsr");
        to_window = menu_text(larger && wanted_fsr ? UI_MENU_OV_SCALE_DOWN : UI_MENU_OV_SCALE_BILINEAR);
    }
    lines.emplace_back(UI_MENU_OV_SCALING, to_window);

    const double limit = frame_step_limit_hz();
    lines.emplace_back(UI_MENU_OV_LIMIT, limit > 0 ? perf_text(UI_MENU_OV_FPS, limit) : menu_text(UI_MENU_OV_NONE));
    const char *presenting = present_name(gfx_window_present_mode());
    lines.emplace_back(UI_MENU_OV_PRESENT, presenting ? presenting : menu_text(UI_MENU_OV_NONE));
    if (g_perf_shown.rate() > 0) lines.emplace_back(UI_MENU_OV_SHOWN, perf_text(UI_MENU_OV_FPS, g_perf_shown.rate()));
    return lines;
}

static void perf_picture_table(const MenuTarget *t, const ImVec4 &color) {
    const auto lines = perf_picture_lines(t);
    if (!ImGui::BeginTable("##picture", 2, ImGuiTableFlags_SizingFixedFit)) return;
    float widest = 0;
    for (const auto &line : lines) widest = std::max(widest, ImGui::CalcTextSize(line.second.c_str()).x);
    ImGui::TableSetupColumn("##labels", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("##values", ImGuiTableColumnFlags_WidthFixed, widest);
    for (const auto &[label, value] : lines) {
        ImGui::TableNextColumn();
        ImGui::TextColored(color, "%s", menu_text(label));
        ImGui::TableNextColumn();
        perf_right(value.c_str(), false);
    }
    ImGui::EndTable();
}

static void perf_full_draw(const MenuTarget *t, float scale) {
    static const ImVec4 gpu(0.45f, 0.80f, 0.55f, 1), cpu(0.40f, 0.65f, 0.95f, 1), ram(0.85f, 0.55f, 0.80f, 1),
        frames(0.92f, 0.93f, 0.95f, 1), waits(0.87f, 0.58f, 0.30f, 1), picture(0.58f, 0.68f, 0.92f, 1);
    PerfStats s;
    perfmon_snapshot(&s);
    const auto gb = [](float mb) { return mb < 0 ? mb : mb / 1024; };   // below 0 stays "unknown"

    const float margin = 12 * scale;
    ImGui::SetNextWindowPos(ImVec2((float)t->width - margin, margin), ImGuiCond_Always, ImVec2(1, 0));
    ImGui::SetNextWindowBgAlpha(0.55f);
    ImGui::Begin("##perf", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_AlwaysAutoResize);
    ImGuiWindow *const panel = ImGui::GetCurrentWindow();
    if (menu_is_open()) ImGui::BringWindowToDisplayBack(panel);   // the settings stay readable
    else ImGui::BringWindowToDisplayFront(panel);
    ImGui::SetWindowFontScale(0.75f);

    // First of all what runs here, so that a picture of the panel in a report says it.
    const std::string game = std::to_string(rt_game_version / 100) + "." + std::to_string(rt_game_version / 10 % 10) + "." +
                             std::to_string(rt_game_version % 10);
    ImGui::TextDisabled("%s", perf_text(UI_MENU_VERSION, rt_port_label, game.c_str()).c_str());

    perf_table("##machine", {
        {&gpu, UI_MENU_OV_GPU, {{UI_MENU_OV_FMT_PCT, s.gpu_pct, 100}, {UI_MENU_OV_FMT_TEMP, s.gpu_temp_c, 188},
                                {UI_MENU_OV_FMT_POWER, s.gpu_power_w, 888}}},
        {&gpu, UI_MENU_OV_VRAM, {{UI_MENU_OV_FMT_GB, gb(s.vram_used_mb), 888.8f}, {UI_MENU_OV_FMT_GB_OF, gb(s.vram_total_mb), 888.8f},
                                 {UI_MENU_OV_FMT_MHZ, s.gpu_clock_mhz, 8888}}},
        {&cpu, UI_MENU_OV_CPU, {{UI_MENU_OV_FMT_PCT, s.cpu_total_pct, 100}, {UI_MENU_OV_FMT_TEMP, s.cpu_temp_c, 188},
                                {UI_MENU_OV_GAME_PCT, s.cpu_game_pct, 100}}},
        {&ram, UI_MENU_OV_RAM, {{UI_MENU_OV_FMT_GB, gb(s.ram_used_mb), 888.8f}, {UI_MENU_OV_FMT_GB_OF, gb(s.ram_total_mb), 888.8f},
                                {UI_MENU_OV_GAME_GB, gb(s.ram_game_mb), 888.8f}}},
        {&frames, UI_MENU_OV_FPS_LABEL, {{UI_MENU_OV_FMT_FPS, s.fps, 888}, {UI_MENU_OV_LOW1, s.low1_fps, 888},
                                         {UI_MENU_OV_LOW01, s.low01_fps, 888}}},
        {&frames, UI_MENU_OV_FRAME_LABEL, {{UI_MENU_OV_FRAME_MS, s.frame_ms_avg, 888.8f}, {UI_MENU_OV_MAX_MS, s.frame_ms_max, 8888.8f}}},
    }, false);

    // The graph takes the width the tables made. Its own width must not count for the next frame's panel, or the panel
    // could grow but never shrink again.
    const float width_so_far = panel->DC.CursorMaxPos.x;
    ImGui::PlotLines("##ft", s.frame_ms, PERF_HISTORY, 0, nullptr, 0, std::max(s.frame_ms_max, 40.0f), ImVec2(-FLT_MIN, 44 * scale));
    panel->DC.CursorMaxPos.x = width_so_far;

    perf_table("##waits", {
        {&waits, UI_MENU_OV_REPLAY, {{UI_MENU_OV_FMT_MS, s.replay_ms, 888.88f}}},
        {&waits, UI_MENU_OV_GPU_TIME, {{UI_MENU_OV_FMT_MS, s.gpu_ms, 888.88f}}},
        {&waits, UI_MENU_OV_PIPE_WAIT, {{UI_MENU_OV_FMT_MS, s.pipe_wait_ms, 888.88f}}},
        {&waits, UI_MENU_OV_SHADER_WAIT, {{UI_MENU_OV_FMT_MS, s.xlate_ms, 888.88f}}},
        {&waits, UI_MENU_OV_TEX_UPLOADS, {{UI_MENU_OV_PER_FRAME, s.tex_uploads, 888.8f}}},
    }, true);
    perf_picture_table(t, picture);
    for (const char *name : {s.gpu_name, s.cpu_name})
        if (*name) ImGui::TextDisabled("%s", name);
    g_perf_bottom = panel->Pos.y + panel->Size.y;
    ImGui::End();
}

static void perf_line_draw(const MenuTarget *t, float scale) {
    if (g_perf_line.drawn <= 0) return;
    const std::string line = g_perf_line.shown > 0 ? perf_text(UI_PERF_LINE_FPS_GEN, g_perf_line.drawn, g_perf_line.shown)
                                                   : perf_text(UI_PERF_LINE_FPS, g_perf_line.drawn);
    const float margin = 12 * scale, border = 6 * scale;
    const ImVec2 text = ImGui::CalcTextSize(line.c_str());
    const ImVec2 at((float)t->width - margin - text.x - 2 * border, margin);
    const ImVec2 end(at.x + text.x + 2 * border, at.y + text.y + 2 * border);
    ImDrawList *const list = menu_is_open() ? ImGui::GetBackgroundDrawList() : ImGui::GetForegroundDrawList();
    list->AddRectFilled(at, end, IM_COL32(0, 0, 0, 150), 4 * scale);
    list->AddText(ImVec2(at.x + border, at.y + border), IM_COL32(255, 255, 255, 235), line.c_str());
    g_perf_bottom = end.y;
}

static void perf_draw(const MenuTarget *t, float scale) {
    g_perf_bottom = 0;
    switch (g_perf_mode) {
    case PERF_FPS: return perf_line_draw(t, scale);
    case PERF_FULL: return perf_full_draw(t, scale);
    case PERF_PIPELINE: return perf_pipeline_draw(t, scale);
    }
}
