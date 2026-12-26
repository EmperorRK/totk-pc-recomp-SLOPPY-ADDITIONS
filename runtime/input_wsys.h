// Keyboard and mouse, between input.c, which mixes them with the gamepads, and the window they come from: input_win.c on
// Windows, input_sdl.c with SDL's window. What does not depend on the window system is in input_mouse.c.
//
// "Held": the pointer is hidden and kept inside the window, and moving the mouse turns the camera.
#pragma once
#include <stdint.h>

// ---- for the rest of the port: any thread
int ikb_foreground(void);                          // the game's window is in front, so keys are meant for it
int ikb_down(int key);                             // KEY_* (input_map.h), the mouse buttons too
int ikb_escape(void);                              // Escape, which has no KEY_*
int ikb_captured(void);                            // the mouse is held
unsigned ikb_capture_generation(void);             // goes up each time the mouse is taken hold of
void ikb_mouse_take(int32_t *dx, int32_t *dy);     // counts moved since the last call, while held; down is positive
uint32_t ikb_mouse_travel(void);                   // counts moved in all, held or not, in any direction
int32_t ikb_wheel_take(void);                      // whole notches turned since the last call, away from the player positive
// The pointer in the picture area of the window, 0 to 1 from the top left corner. 0 when it is not over it or the
// window is not in front.
int ikb_pointer(float *nx, float *ny);
void ikb_pointer_set(float nx, float ny);          // puts it there; only while the window is in front
void ikb_cursor_update(void);                      // input_cursor_allowed may have changed its mind
void ikb_menu_closed(void);                        // hold the mouse again if Escape, opening the menu, let it go

int input_cursor_allowed(void);                    // input.c: nothing on screen needs the pointer, and the mouse may be held

void cursor_art(uint32_t *argb, int size, int *hot);   // cursor_art.c: the port's own pointer, size x size pixels

// ---- for the two back ends, on the window's thread: the player's wishes about holding the mouse
void mouse_wish_escape(void);     // Escape was pressed (not a repeat): let go, until the menu it opens closes
void mouse_wish_key(void);        // the cursor key: let go, or take hold again
void mouse_wish_outside(void);    // a click on the window's frame: let go
void mouse_wish_inside(void);     // the window came back or was clicked in: hold
int mouse_wished_free(void);
int cursor_art_size(double scale);   // the size for the port's own pointer on a screen of that scale, 1 at 96 dots an inch
// What the back end did about it. Taking hold drops what was moved before.
void mouse_is_held(int held);
// What the mouse did. Parts of a count and of a notch are kept until they make a whole one.
void mouse_moved(double dx, double dy);
void mouse_wheeled(double turned);   // in 1/120 notch, away from the player positive
