// The settings menu's background image (General tab, "Menu background"): a picture from the backgrounds folder next to
// totk.exe, drawn full-screen behind the menu window while the menu is open. See menu_bg.cpp.
#pragma once

#include "ui/menu.h"

enum { MENU_BG_MAX_FILES = 64 };

// The image files (.png, .jpg, .jpeg, .bmp, .tga) in the backgrounds folder, by name, at most max; makes the folder when
// it is missing so the player finds where the pictures go. Returns how many.
int menu_bg_list(char names[][128], int max);
// Called once per open menu frame between ImGui::NewFrame and ImGui::Render: starts or finishes loading the chosen
// picture and adds it, fitted and dimmed, to the background draw list. Draws nothing while menu_bg is off or the
// picture is still loading.
void menu_bg_frame(const MenuTarget *t);
// 1 while a picture is drawn this frame.
int menu_bg_shown(void);
// The last load's error for the menu ("" when it loaded or nothing was chosen).
const char *menu_bg_error(void);
// Frees the texture; called before the Dear ImGui Vulkan back end shuts down (menu.cpp vk_down).
void menu_bg_release(void);

// A PNG, JPG, BMP or TGA file's bytes as RGBA8, and the mean of a picture's pixels at another size: free() the result, NULL
// on failure. Any thread.
unsigned char *menu_image_load(const unsigned char *data, size_t n, int *w, int *h);
unsigned char *menu_image_shrink(const unsigned char *rgba, int w, int h, int to_w, int to_h);

// The textures of the views over the inventory (menu.cpp, armor_effects_ui.cpp): uploaded when changed, and again after
// the Vulkan backend restarts.
enum MenuTextureId { MENU_TEX_ARMOR, MENU_TEX_ART, MENU_TEX_EFFECTS, MENU_TEX_OUTFITS, MENU_TEX_COUNT };
VkDescriptorSet menu_texture(MenuTextureId id, const MenuTarget *t, const unsigned char *pixels, int width, int height, bool changed);
