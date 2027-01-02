// Gloss per type of item: one live value for armor, weapons, the terrain, environment stone and so on (the Materials
// page of the menu, materials.ini type_<name>.gloss). 0 leaves the picture as the game has it, and while every type is
// at 0 nothing here runs in a draw.
//
// What a draw is made of is told by its textures: the game's texture files are named after what they belong to
// (Armor_..., Weapon_..., Wood_..., vk_itemtype_of_name). The renderer knows a loaded texture by its content id
// (vk_texture.c content_id_of), so every TexToGo file the game opens is noted but the baked light (romfs.c romfs_open) and, once a type is
// in use, a worker thread computes the id such a file's texture will have. The files the player's mods serve count the
// same way, and nothing has to be made beforehand. The terrain is one draw that samples arrays of over a hundred ground
// types; it is known by those.
//
// The value works in the G-buffer (vk_itemtype_draw, a row of vk_fx_hooks): a draw of a type in use is recorded with a
// copy of its fragment shader that moves the smoothness it writes (slot 3 alpha, bits 2..7) toward glossy or toward
// rough. The game's own light and every pass of ours that reads the smoothness follow. The copy samples the value from
// a texture, so one copy per shader serves every type and moving a slider builds nothing.
//
// Characters shade differently with cel shading off: there the smoothness is ignored where strokes are painted into it,
// and an outfit's shine comes from its material mark (vk_matlayer.h). So the copy also writes a mark of its own on
// character pixels that have none, VK_ITEM_MARK + type, and material.glsl reads the type's value from row 3 of the
// profile table. A pixel with an outfit's mark counts as armor. Hair, skin and eyes keep their own settings.
//
// Single surfaces can have a value of their own, picked by aiming at them (vk_itempick.h). They go the same way with a
// texture and marks of their own, VK_ITEM_PICK_MARK + level - 1, whose gloss stands in row 3 from column 8.
//
// The same copies mark enemies and things to pick up for their outline (vk_outline.h), in the alpha of slot 0.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <vulkan/vulkan.h>

// The first eight can be on a character: their number fits the three free bits of VK_ITEM_MARK.
enum {
    VK_ITEM_ARMOR, VK_ITEM_WEAPON, VK_ITEM_ENEMY, VK_ITEM_PEOPLE, VK_ITEM_ITEM, VK_ITEM_OBJECT, VK_ITEM_METAL, VK_ITEM_WOOD,
    VK_ITEM_CLOTH, VK_ITEM_STONE, VK_ITEM_TERRAIN, VK_ITEM_PLANT, VK_ITEM_TYPES, VK_ITEM_NONE = 255,
};
enum { VK_ITEM_LINE_ENEMY = 65, VK_ITEM_LINE_ITEM = 66 };   // slot 0 alpha; the game writes 0 and 1 there (outline.comp)
enum { VK_ITEM_MARK = 248, VK_ITEM_MARKS = 8, VK_ITEM_PICK_MARK = 144 };   // 144 to 151: kind 18, which no pixel is marked with

typedef struct VkExec VkExec;
typedef struct VkFxDraw VkFxDraw;
typedef struct GfxShader GfxShader;

#ifdef __cplusplus
extern "C" {
#endif

// The type a texture file belongs to by its name (with or without folder and .txtg), VK_ITEM_NONE when it tells none.
int vk_itemtype_of_name(const char *name);

// -1 (rough) .. 0 (as the game has it) .. 1 (mirror).
float vk_itemtype_gloss(int type);
void vk_itemtype_set(int type, float gloss);   // live; vk_matlayer_profile_save writes it to materials.ini
const char *vk_itemtype_key(int type);         // "stone": its name in materials.ini after "type_"
int vk_itemtype_key_of(const char *key);       // -1 for no type's name

void vk_itemtype_outline(int enemies, int items);   // which of them get marked: enemies, items with weapons

int vk_itemtype_on(void);   // 1 while a type is away from 0 or outlined, or a surface is picked
int vk_itemtype_draw(VkExec *ex, VkFxDraw *d);
int vk_itemtype_can(const GfxShader *fs);   // whether a surface drawn with fs can take a gloss
void vk_itemtype_picks_changed(void);       // the list of vk_itempick.c changed

// romfs.c romfs_open: file number index (romfs_with_file) of the RomFS is TexToGo texture rel.
void vk_itemtype_opened(uint64_t index, const char *rel);
// The type of the texture with this content id in the low four bits (15 when no noted file has it (yet)), its level when it
// was picked above them. The answer holds while vk_itemtype_gen stays the same; the generation is never 0.
uint8_t vk_itemtype_of_id(uint64_t content_id);
uint32_t vk_itemtype_gen(void);
void vk_itemtype_learn(void);   // read the noted files even with every type at 0: a picked surface wants its name
int vk_itemtype_learned(void);   // 1 once every file noted so far was read
// A readable name of the texture's file: 0 when none is known (yet), 2 when the texture is somebody's skin, hair or eyes,
// which take no gloss from here, else 1.
int vk_itemtype_name_of_id(uint64_t content_id, char *out, size_t cap);
// The same from a file's name and type ("CmnTex_Builparts_GateBridge_Floor_A_Alb": "Builparts Gate Bridge Floor A"); 1 for
// skin, hair and eyes.
int vk_itemtype_readable(const char *file, int type, char *out, size_t cap);

// The 1x1 texture that holds a type's value for the shader copies, from VK_ITEM_TYPES on a picked level's less one
// (vk_matlayer.c vk_matlayer_own_view).
int vk_itemtype_own_view(int value, VkImageView *view, VkImage *image);

#ifdef __cplusplus
}
#endif
