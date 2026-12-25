// Full PBR material profile per 5-bit kind (0..31) + 3-bit gloss (0..7) packed in vk_matlayer.h.
// Values are read live from the 32x4 RGBA32F GPU LUT (vk_matlayer.c) so the Materials settings page
// updates every material in real time without recompiling shaders.
struct MatProfile {
    float rough;       // base GGX roughness
    float metallic;    // 0 dielectric, 1 metal
    float f0;          // dielectric F0 reflectance (head-on reflectivity)
    float coat;        // clearcoat layer strength (0..1)
    float coat_rough;  // clearcoat GGX roughness
    float sheen;       // grazing sheen / rim strength
    float sheen_pow;   // grazing tightness (2 = wide fur/velvet, 5 = narrow silk/rim)
    float sheen_tint;  // 0 = white rim (latex/glass/wet), 1 = albedo-tinted (silk/fur/scales)
    float diff_mul;    // diffuse multiplier (<1 for wet darkening)
    float emissive;    // self-lit glow boost
    float ssr;         // SSR reflectivity multiplier (0..1) for ssrt_apply.comp
    float sss_boost;   // subsurface wrap / scatter multiplier
};

// Skin marked by a material map carries its gloss finer than the three bits other kinds have: with seven levels two areas
// of a face that differ a little fall on different levels, and the highlight steps along their border. Marks 152 to 199
// are skin (kind 6) and 200 to 247 thin skin (kind 7), each with 48 levels (vk_matlayer.h VK_MATL_FINE_SKIN).
bool material_fine_skin(int mark) { return mark >= 152 && mark < 248; }

// Marks 248 to 255 name no material but a type of item whose gloss the player set (vk_itemtype.h VK_ITEM_MARK), 144 to 151 a
// surface the player picked, by its level (vk_itempick.h).
bool material_item_mark(int mark) { return mark >= 248 || (mark >= 144 && mark < 152); }
int material_kind(int mark) { return material_item_mark(mark) ? 0 : material_fine_skin(mark) ? 6 + (mark - 152) / 48 : mark >> 3; }

// The gloss set for the pixel's type of item, -1 (rough) to 1 (mirror), 0 as it is: row 3 of the LUT. A pixel with a
// material mark is part of an outfit, type 0. Skin and hair have settings of their own.
float material_item_gloss(sampler2D lut, int mark) {
    int kind = material_kind(mark);
    if (mark == 0 || kind == 6 || kind == 7 || kind == 18) return 0.0;
    return texelFetch(lut, ivec2(mark >= 248 ? mark - 248 : material_item_mark(mark) ? mark - 136 : 0, 3), 0).x;
}
float material_item_rough(float rough, float gloss) {
    return gloss == 0.0 ? rough : gloss > 0.0 ? mix(rough, min(rough, 0.08), gloss) : mix(rough, 1.0, -gloss);
}

MatProfile material_profile_lut(sampler2D lut, int mark, float original_rough, float original_metal) {
    bool fine = material_fine_skin(mark);
    int kind = clamp(material_kind(mark), 0, 31);
    int gloss = material_item_mark(mark) ? 0 : mark & 7;
    float item = material_item_mark(mark) ? 0.0 : material_item_gloss(lut, mark);   // an item mark's reader applies it
    if (kind == 0) {
        float r = gloss > 0 ? mix(0.95, 0.12, float(gloss - 1) / 6.0) : original_rough;
        r = material_item_rough(r, item);
        return MatProfile(r, original_metal, 0.04, 0.0, 0.10, 0.0, 5.0, 0.0, 1.0, 0.0, 0.0, 0.0);
    }
    vec4 r0 = texelFetch(lut, ivec2(kind, 0), 0);
    vec4 r1 = texelFetch(lut, ivec2(kind, 1), 0);
    vec4 r2 = texelFetch(lut, ivec2(kind, 2), 0);
    float rough = r0.x;
    if (fine || gloss > 0) {
        float g_rough = fine ? mix(0.73, 0.34, float((mark - 152) % 48) / 47.0) : mix(0.95, 0.12, float(gloss - 1) / 6.0);
        // Skin maps encode local T-zone/lip gloss around default skin roughness (0.60); shift by the user's slider
        // offset so moving Skin / Thin skin Roughness works live while keeping relative nose/lip oiliness intact.
        rough = (kind == 6 || kind == 7) ? clamp(g_rough + (r0.x - 0.60), 0.04, 1.0) : g_rough;
    }
    float ssr = r2.z;
    if (item != 0.0) {   // a glossier outfit also reflects more of the surroundings, a duller one less
        rough = material_item_rough(rough, item);
        ssr = item > 0.0 ? ssr + item * (1.0 - ssr) * smoothstep(0.35, 0.9, 1.0 - rough) : ssr * (1.0 + item);
    }
    return MatProfile(rough, r0.y, r0.z, r0.w, r1.x, r1.y, r1.z, r1.w, r2.x, r2.y, ssr, r2.w);
}
