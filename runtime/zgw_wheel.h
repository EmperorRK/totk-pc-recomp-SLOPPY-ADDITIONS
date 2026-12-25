#pragma once
#include <stddef.h>
#include <stdint.h>

// zgw_wheel.c: ZGW's pose menu on the ability wheel, a patch of the Mods tab (mods.c MOD_PATCH_POSE_WHEEL).
// Once per pad read, after every other gate: b the buttons the game is about to get, play 0 while the port's menu or a
// text entry has the input.
void zgw_wheel_input(uint64_t *b, int play);
// zgw_logo.c: an icon file with ZGW's logo from the unpacked textures of ZGW's title screen, in the frame of one of ZGW's
// unpacked pose pictures. malloc'd; NULL when either is not what it knows. The name is as long as the pose picture's.
#define ZGW_LOGO_NAME "ZGW_PoseWheel_Logo_001"
uint8_t *zgw_logo_icon(const uint8_t *title, size_t title_n, const uint8_t *frame, size_t frame_n, size_t *out_n);
void zgw_wheel_logo_ready(void);   // rom_made.c: the icon file is served as UI/Tex/Icon/<ZGW_LOGO_NAME>.bntx
