// The settings menu's camera (menu_cam.c): while the menu is open in play, the picture shows Link from a set place.
#pragma once
#include <stdint.h>
struct Cpu;
#ifdef __cplusplus
extern "C" {
#endif

int  menu_cam_available(void);             // 1 when this build has the camera's hook (freecam.c; 1.2.1 and 1.4.3)
int  menu_cam_hook(uint64_t cam);          // freecam_hook, the free camera off: 1 when it placed the camera this frame
void menu_cam_before_camera_step(void);    // mouse_direct.c camera_input: gives the game its own camera back to orbit from
void menu_cam_guest(struct Cpu *c);        // ov_input.c npad_states: how far the view is free of walls
void menu_cam_portrait(int on);            // an outfit card is being made: Link from the front in the middle, whatever the settings
int  menu_cam_hides_hud(void);             // the game's HUD goes while the camera is there (freecam.c freecam_hide_hud_active)
float menu_cam_blur(float *focus_m);       // vk_dof.c: 0..1, and the distance that stays sharp; 0 when there is none
int  menu_cam_blur_set(void);              // the settings ask for blur at all

#ifdef __cplusplus
}
#endif
