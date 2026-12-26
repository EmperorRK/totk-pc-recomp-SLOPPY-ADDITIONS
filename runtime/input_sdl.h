// The SDL window and those who listen to its events, everywhere but on Windows. gfx_window_sdl.c owns it and passes every
// event to input_sdl_event first, then to menu_sdl_event. The window's own thread, unless it says "any thread".
#pragma once
#include <SDL3/SDL.h>

#ifdef __cplusplus
extern "C" {
#endif

// gfx_window_sdl.c, any thread
SDL_Window *gfx_window_sdl(void);         // NULL before there is a window
double gfx_window_sdl_density(void);      // pixels in one of SDL's window units, in which it reports the mouse
void gfx_window_sdl_run(void (*fn)(void *arg), void *arg);   // has the window's thread do something, and waits for it

// input_sdl.c
void input_sdl_window(SDL_Window *w);     // the window is there
void input_sdl_event(const SDL_Event *e);
void input_sdl_idle(void);                // now and then without an event

// ui/menu_sdl.cpp
void menu_sdl_event(const SDL_Event *e);

#ifdef __cplusplus
}
#endif
