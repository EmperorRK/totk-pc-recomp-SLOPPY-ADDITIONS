// The Shader manager page, included by ui/menu.cpp: groups of the game's own shaders off and on while the game runs
// (shader_groups.c). Nothing here is a setting: every group is on again at the next start.

struct ShaderRow {
    ShaderGroup group;            // SG_NONE: a heading
    UiTextId label, desc;
};

static const ShaderRow kShaderRows[] = {
    {SG_NONE, UI_MENU_GRP_SHD_WORLD, UI_TEXT_COUNT},
    {SG_GRASS, UI_MENU_SHD_GRASS, UI_MENU_SHD_GRASS_DESC},
    {SG_FLOWERS, UI_MENU_SHD_FLOWERS, UI_MENU_SHD_FLOWERS_DESC},
    {SG_TREES, UI_MENU_SHD_TREES, UI_MENU_SHD_TREES_DESC},
    {SG_WATER, UI_MENU_SHD_WATER, UI_MENU_SHD_WATER_DESC},
    {SG_NONE, UI_MENU_GRP_SHD_AIR, UI_TEXT_COUNT},
    {SG_RAIN, UI_MENU_SHD_RAIN, UI_MENU_SHD_RAIN_DESC},
    {SG_SNOW, UI_MENU_SHD_SNOW, UI_MENU_SHD_SNOW_DESC},
    {SG_CLOUDS, UI_MENU_SHD_CLOUDS, UI_MENU_SHD_CLOUDS_DESC},
    {SG_MIST, UI_MENU_SHD_MIST, UI_MENU_SHD_MIST_DESC},
    {SG_FOG_VOLUME, UI_MENU_SHD_FOG_VOLUME, UI_MENU_SHD_FOG_VOLUME_DESC},
    {SG_STARS, UI_MENU_SHD_STARS, UI_MENU_SHD_STARS_DESC},
    {SG_NONE, UI_MENU_GRP_SHD_FX, UI_TEXT_COUNT},
    {SG_GLOOM, UI_MENU_SHD_GLOOM, UI_MENU_SHD_GLOOM_DESC},
    {SG_FIRE, UI_MENU_SHD_FIRE, UI_MENU_SHD_FIRE_DESC},
    {SG_FAR_LIGHTS, UI_MENU_SHD_FAR_LIGHTS, UI_MENU_SHD_FAR_LIGHTS_DESC},
    {SG_SPLASH, UI_MENU_SHD_SPLASH, UI_MENU_SHD_SPLASH_DESC},
    {SG_PARTICLES, UI_MENU_SHD_PARTICLES, UI_MENU_SHD_PARTICLES_DESC},
    {SG_NONE, UI_MENU_GRP_SHD_LIGHT, UI_TEXT_COUNT},
    {SG_CEL, UI_MENU_SHD_CEL, UI_MENU_SHD_CEL_DESC},
    {SG_REFLECTION, UI_MENU_SHD_REFLECTION, UI_MENU_SHD_REFLECTION_DESC},
    {SG_LAMPS, UI_MENU_SHD_LAMPS, UI_MENU_SHD_LAMPS_DESC},
    {SG_NONE, UI_MENU_GRP_SHD_CAMERA, UI_TEXT_COUNT},
    {SG_LENS_FLARE, UI_MENU_SHD_LENS_FLARE, UI_MENU_SHD_LENS_FLARE_DESC},
    {SG_BLOOM, UI_MENU_SHD_BLOOM, UI_MENU_SHD_BLOOM_DESC},
};

static void tab_shaders(float scale) {
    // the index of all rows runs this function too, without a page on screen: that must not read the archives
    if (!opt_capturing()) shader_groups_watch();
    const int state = shader_groups_state();
    opt_begin("##shaders", scale);
    int off = 0;
    for (const ShaderRow &r : kShaderRows) off += r.group != SG_NONE && shader_group_off(r.group);
    char value[96];
    snprintf(value, sizeof value, menu_text(UI_MENU_SHD_OFF_COUNT), off);
    if (opt_button("##shd_reset", UI_MENU_SHD_RESET, UI_MENU_SHD_RESET_DESC, value)) shader_groups_reset();
    if (state == SG_READING) opt_text(UI_MENU_SHD_READING);
    else if (state == SG_FAILED) opt_text(UI_MENU_SHD_FAILED, true);
    for (const ShaderRow &r : kShaderRows) {
        if (r.group == SG_NONE) {
            opt_group(r.label);
            continue;
        }
        static char ids[SG_COUNT][32];
        char *id = ids[r.group];
        if (!id[0]) snprintf(id, sizeof ids[0], "##shd_%s", shader_group_word(r.group));
        const bool on = !shader_group_off(r.group);
        if (state == SG_READY)
            snprintf(value, sizeof value, menu_text(UI_MENU_SHD_FOUND), menu_text(on ? UI_MENU_ON : UI_MENU_OFF),
                     shader_group_found(r.group), shader_group_drawn(r.group));
        else snprintf(value, sizeof value, "%s", menu_text(on ? UI_MENU_ON : UI_MENU_OFF));
        if (state == SG_READY && !shader_group_found(r.group)) opt_disable_next(UI_MENU_SHD_NONE);
        if (opt_toggle_text(id, menu_text(r.label), menu_text(r.desc), on, value)) shader_group_set(r.group, on);
    }
    opt_end();
}
