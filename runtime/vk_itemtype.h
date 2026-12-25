// Gloss per type of item: one live value for armor, weapons, the terrain, environment stone and so on (the Materials
// page of the menu, materials.ini type_<name>.gloss). 0 leaves the picture as the game has it, and while every type is
// at 0 nothing here runs in a draw.
//
// What a draw is made of is told by its textures: the game's texture files are named after what they belong to
// (Armor_..., Weapon_..., Wood_..., vk_itemtype_of_name). The renderer knows a loaded texture by its content id
// (vk_texture.c content_id_of), so every TexToGo file the game opens is noted (romfs.c romfs_open) and, once a type is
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
#pragma once
#include <stdint.h>
#include <vulkan/vulkan.h>

// The first eight can be on a character: their number fits the three free bits of VK_ITEM_MARK.
enum {
    VK_ITEM_ARMOR, VK_ITEM_WEAPON, VK_ITEM_ENEMY, VK_ITEM_PEOPLE, VK_ITEM_ITEM, VK_ITEM_OBJECT, VK_ITEM_METAL, VK_ITEM_WOOD,
    VK_ITEM_CLOTH, VK_ITEM_STONE, VK_ITEM_TERRAIN, VK_ITEM_PLANT, VK_ITEM_TYPES, VK_ITEM_NONE = 255,
};
enum { VK_ITEM_MARK = 248, VK_ITEM_MARKS = 8 };

typedef struct VkExec VkExec;
typedef struct VkFxDraw VkFxDraw;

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

int vk_itemtype_on(void);   // 1 while a type is away from 0
int vk_itemtype_draw(VkExec *ex, VkFxDraw *d);

// romfs.c romfs_open: file number index (romfs_with_file) of the RomFS is TexToGo texture rel.
void vk_itemtype_opened(uint64_t index, const char *rel);
// The type of the texture with this content id, VK_ITEM_NONE when no noted file has it (yet). The answer holds while
// vk_itemtype_gen stays the same; never 0.
uint8_t vk_itemtype_of_id(uint64_t content_id);
uint32_t vk_itemtype_gen(void);

// The 1x1 texture that holds type's value for the shader copies (vk_matlayer.c vk_matlayer_own_view).
int vk_itemtype_own_view(int type, VkImageView *view, VkImage *image);

#ifdef __cplusplus
}
#endif
