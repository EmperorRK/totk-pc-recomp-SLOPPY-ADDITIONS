// The material layer: what a surface is made of, per pixel, for the shading that replaces the game's (cel_off.frag)
// and for our own passes (reflections).
//
// The game's G-buffer tells little about a surface: a material type per draw (cloth, metals, hair, skin, eyes) and a
// smoothness channel that on characters carries painted highlight strokes. The layer adds a mark of our own: one byte
// per pixel in blue of the object-class target (G-buffer slot 0), a channel the game leaves 0. A G-buffer draw one of
// whose material textures is on the layer's list is recorded with a copy of its fragment shader that also writes the
// list's mark for that texture (vk_matlayer_draw, a row of vk_fx_hooks): the draw itself leaves the mark, on exactly
// the pixels it shades, without redrawing the geometry.
//
// The mark: 0 nothing known (the shading does what it did without the layer). Else bits 3..7 name the kind (0..31)
// and bits 0..2 the gloss, 1 (matt) to 7 (mirror); gloss 0 leaves the gloss to the kind. 248 to 255 name no kind but a
// type of item whose gloss the player set (vk_itemtype.h VK_ITEM_MARK), 144 to 146 a surface the player picked.
//
// A material map gives the mark per texel instead: material-maps/<texture name>.tga (or <16-digit id>.tga) beside
// totk.ini, uncompressed 24- or 32-bit, laid out like the texture it belongs to (any size). Red is the kind times
// 255/31, green the gloss times 255/7, alpha 0 where the list's mark (or none) stands instead. The marking copy then
// also samples the map where the shader samples that texture, at the same coordinates and with the same sampler.
//
// The two skin maps the setup makes (zgw-face.tga, zgw-body.tga; tools/zgw_matmaps.py) hold the gloss finer: blue is 255
// and green runs over the roughness 0.73 to 0.34. Their marks are VK_MATL_FINE_SKIN + 48 * (kind - 6) + 0..47, in the
// range of kinds that have no meaning of their own (19..30), and material.glsl reads them back as skin and thin skin.
// The marking copy makes this code after sampling, so the map's filter never blends two codes into another kind.
// Such a map holds the kinds 6 and 7 and nothing else: any other red would come out as a wrong kind.
//
// A texture is named by its content id (VkTexImage.content_id, vk_texture.c content_id_of), which is the same in
// every run.
#pragma once
#include <stdint.h>
#include <vulkan/vulkan.h>

enum {
    VK_MATL_KIND_KEEP = 0,      // the kind the game's G-buffer tells; the mark sets the gloss alone
    VK_MATL_KIND_CLOTH = 1,
    VK_MATL_KIND_LEATHER = 2,
    VK_MATL_KIND_SILK = 3,
    VK_MATL_KIND_METAL = 4,
    VK_MATL_KIND_FUR = 5,       // fur and velvet: a soft sheen toward the edges
    VK_MATL_KIND_SKIN = 6,
    VK_MATL_KIND_THIN_SKIN = 7, // thin skin (ears, nose wings, fingers): glows where the sun is behind it
    VK_MATL_KIND_RUBBER = 8,    // matte-satin elastic rubber, non-metal
    VK_MATL_KIND_LATEX = 9,     // mirror-glossy tight specular + crisp rim, non-metal
    VK_MATL_KIND_PLASTIC = 10,  // smooth synthetic glossy plastic, non-metal
    VK_MATL_KIND_GEM = 11,      // gems and crystal: mirror-smooth with coloured Fresnel sparkle
    VK_MATL_KIND_GLASS = 12,    // glass and lenses: ultra-smooth with crisp pure-white Fresnel
    VK_MATL_KIND_SCALES = 13,   // scales and chitin: glossy non-metal with coloured grazing sheen
    VK_MATL_KIND_WET = 14,      // wet surfaces: tight white clearcoat + subtle wet darkening
    VK_MATL_KIND_STONE = 15,    // stone and rock: very rough dry matte diffuse
    VK_MATL_KIND_BONE = 16,     // bone and ivory: smooth organic matte-satin
    VK_MATL_KIND_EMISSIVE = 17, // self-lit glowing trim and runes
    VK_MATL_KIND_HAIR = 18,     // character hair: live tuning row (not stored as a G-buffer mark)
    VK_MATL_KIND_COUNT = 19,
};
enum { VK_MATL_FINE_SKIN = 152, VK_MATL_FINE_LEVELS = 48 };
#define VK_MATL_MARK(kind, gloss) ((uint8_t)(((kind) & 31) << 3 | ((gloss) & 7)))

// Live PBR profile for one material kind (uploaded to the 32x3 RGBA32F GPU LUT when changed in the Materials menu,
// persisted in materials.ini beside totk.ini).
typedef struct VkMatlProfile {
    float rough;       // base GGX roughness (0.04..1.0)
    float metallic;    // 0 dielectric, 1 metal
    float f0;          // dielectric F0 reflectance (0.0..0.25)
    float coat;        // clearcoat strength (0..1); on Hair: strand highlight scale
    float coat_rough;  // clearcoat roughness (0.02..0.6); on Hair: white lobe scale
    float sheen;       // grazing sheen / rim strength (0..1)
    float sheen_pow;   // grazing tightness (1..8)
    float sheen_tint;  // 0 white rim, 1 albedo-tinted
    float diff_mul;    // diffuse brightness / wet darkening (0.5..1.2)
    float emissive;    // self-lit glow boost (0..2.0)
    float ssr;         // SSR reflectivity multiplier (0..1)
    float sss_boost;   // subsurface wrap / backlit translucency scale (0..1.5)
} VkMatlProfile;

typedef struct GfxShader GfxShader;
typedef struct VkExec VkExec;
typedef struct VkFxDraw VkFxDraw;

// 1 while the list holds a texture: the G-buffer draws are checked against it.
int vk_matlayer_on(void);
// The draw hook (vk_pass.c vk_fx_hooks): swaps the fragment shader of a listed G-buffer draw for its marking copy.
int vk_matlayer_draw(VkExec *ex, VkFxDraw *d);
void vk_matlayer_scan_draw(VkExec *ex, const GfxShader *fs);
// The mark of the texture with this content id; 0 when it is not on the list.
uint8_t vk_matlayer_mark(uint64_t content_id);
// 1 + the index of the texture's material map, 0 none.
uint8_t vk_matlayer_map(uint64_t content_id);

// Texture handles whose id (low 20 bits) is at least VK_MATL_OWN_ID name a texture of ours, not a slot of the game's
// texture pool (vk_texdesc.c): VK_MATL_MAP_ID + n is material map n, VK_MATL_TYPE_ID + t the value of
// item type t (vk_itemtype.h; ids from 0xffefc to 0xffefe are free), VK_MATL_PICK_ID + l - 1 that of level l of the picked
// surfaces (vk_itempick.h). VK_MATL_LUT_ID is the live 32x4 RGBA32F profile LUT,
// VK_MATL_SUN_ID the lighting target's full-size copy with the detailed character shadows (vk_hwrt.c char_frame),
// VK_MATL_AMB_ID the characters' ambient light from the world light probes (vk_hwrt.c char_ambient).
enum { VK_MATL_OWN_ID = 0xffee0, VK_MATL_PICK_ID = VK_MATL_OWN_ID, VK_MATL_TYPE_ID = 0xffef0, VK_MATL_MAP_ID = 0xfff00, VK_MATL_MAPS = 254,
       VK_MATL_LUT_ID = 0xfffff, VK_MATL_SUN_ID = 0xffffe, VK_MATL_AMB_ID = 0xffeff };
// A survey numbers textures with every mark up to 254 (TOTK_MATL_SURVEY), so the item types stay out of it.
int vk_matlayer_survey(void);
// The view and image of own id (including VK_MATL_LUT_ID); 0 when it has none (not loaded, or failed).
int vk_matlayer_own_view(int id, VkImageView *view, VkImage *image);
// Live 32x4 RGBA32F profile LUT image view for compute shaders (vk_ssrt.c); 0 if unavailable. Rows 0 to 2 hold the kinds'
// profiles, row 3 in x the gloss of item types 0 to 7 (vk_itemtype.h VK_ITEM_MARK) and of the picked levels from 8.
int vk_matlayer_lut_view(VkImageView *view);
// A shader's reflection text with one more combined texture: binding nb at this texture handle (gfx_reflect.c slot_of
// makes the slot of it). malloc'd; NULL when res has no texture list.
char *vk_matlayer_reflection(const char *res, uint32_t nb, int handle);
// Sets item type type's gloss (vk_itemtype.h) in every shader. Saved with the profiles.
void vk_matlayer_type_set(int type, float gloss);

// Live material profile accessors (Materials menu page + materials.ini).
VkMatlProfile vk_matlayer_profile_get(int kind);
VkMatlProfile vk_matlayer_profile_default(int kind);
void vk_matlayer_profile_set(int kind, const VkMatlProfile *p);
void vk_matlayer_profile_reset(int kind);   // kind < 0 resets all materials
void vk_matlayer_profile_save(void);
int vk_matlayer_debug_get(void);
void vk_matlayer_debug_set(int on);
// The material view's legend. vk_matlayer_debug_kinds: a bit per kind that a surface drawn in the last frames has, bit 0 for
// a gloss without a material; -1 while the view is not on the picture (switched off, or cel shading on). The draws tell it, so
// a surface that something else covers counts too, and so do the other characters around Link.
int vk_matlayer_debug_kinds(void);
uint32_t vk_matlayer_debug_color(int kind);   // as it looks on the screen, about: 0xAABBGGRR
void vk_matlayer_debug_gloss(void);           // vk_itemtype_draw: the draw just seen by vk_matlayer_draw got a gloss
