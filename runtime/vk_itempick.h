// Glossy surfaces the player picked by aiming: the gloss key (TOTK_GLOSS_PICK_KEY / _PAD, input.c) steps the surface in
// the middle of the picture through satin, polished and wet and back to the game's own look. A picked surface is one
// colour texture, named by its content id (vk_texture.c content_id_of), so every place the game uses it follows. It is
// the mechanism of the gloss per type of item (vk_itemtype.h) with a value of its own: the entry of one texture wins
// over the value of its type. The list is glossy-surfaces.txt beside totk.ini, a line "<16-digit id> <level> <name>" each.
//
// The ground is one draw that blends all ground types, so there is no single texture to pick: the key steps the
// "terrain" type instead.
//
// What is in the middle is found with the game's own draws. For one frame every G-buffer draw is recorded twice: first
// cut down to the middle pixel inside an occlusion query, then as always. The last draw that left a sample there is what
// the player sees. The first draw writes what the second would write there, so the picture stays the same, and
// nothing is recorded in any other frame.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <vulkan/vulkan.h>

enum { VK_PICK_NONE, VK_PICK_SATIN, VK_PICK_POLISHED, VK_PICK_WET, VK_PICK_LEVELS };
enum { VK_PICKS_MAX = 256 };

typedef struct { uint64_t id; int level; char name[96]; } VkItemPick;   // name: readable, "" when not known (yet)
typedef struct GfxShader GfxShader;
typedef struct VkExec VkExec;

#ifdef __cplusplus
extern "C" {
#endif

void vk_itempick_load(void);                       // once, before the first draw (vk_matlayer.c init)
int vk_itempick_list(VkItemPick *out, int cap);    // in the order they were picked
void vk_itempick_set(uint64_t id, int level);      // live and saved; VK_PICK_NONE takes the surface off the list
void vk_itempick_clear(void);
int vk_itempick_level(uint64_t id);                // VK_PICK_NONE when id is not on the list
int vk_itempick_any(void);
float vk_itempick_value(int level);                // the gloss of a level, as vk_itemtype_gloss

void vk_itempick_hotkey(void);                     // the key was pressed; any thread
void vk_itempick_tick(void);                       // every present, on the replay thread

// The picking frame. note: a G-buffer draw of texture id (0: none the list can hold) and type; its number for begin and
// end around the one-pixel draw, 0 when it is not counted.
int vk_itempick_armed(void);
uint32_t vk_itempick_note(const VkExec *ex, uint64_t id, int type, const GfxShader *fs);
void vk_itempick_begin(VkCommandBuffer cb, uint32_t n);
void vk_itempick_end(VkCommandBuffer cb, uint32_t n);

#ifdef __cplusplus
}
#endif
