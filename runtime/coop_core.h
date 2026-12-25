// Where the rest of the runtime and online co-op meet: what our game, renderer and menu call in the co-op files, and what they
// offer those in return. With co-op off every call is quick and answers as the game is without it. C and C++.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "char_model.h"   // who the player is drawn as: works without co-op too

#ifdef __cplusplus
extern "C" {
#endif

struct Cpu;
struct VkExec;

// ---- at the start
void coop_strike_start(void);      // boot.c, after the patches: blows from other players go through the game's own damage step
void coop_patches_start(void);   // coop.c, before the guest starts: the patched places off where online co-op is not offered
void coop_romfs_overlay(void);     // romfs.c: this session's versions of the menus that must not stop the game
// Memory for what goes on round the other players, in KiB: resolution.c adds it to the game's heaps. own: what that heap grew
// by already; shipped: how large the game makes it.
uint64_t coop_tex_heap_kib(uint64_t own, uint64_t shipped);
uint64_t coop_actor_heap_kib(uint64_t shipped);

// ---- while playing
int coop_quicksave_want(int want);  // quicksave.c: want, or 0 in a session, whose players a loaded save would leave behind
unsigned coop_down_token(void);     // input.c: not 0 while Link lies down and waits for help; he takes no buttons then

// ---- the menu (menu.cpp)
void coop_menu_tab(float scale);         // coop_menu.cpp: the rows of the Online tab,
void coop_menu_players(float scale);     // its Players,
void coop_menu_trade(float scale);       // Trading
void coop_menu_connection(float scale);  // and Connection pages
int coop_menu_overlay_begin(void);  // coop_overlay.cpp, each frame: is there anything to draw over the game?
void coop_menu_overlay_draw(uint32_t width, uint32_t height, float scale, const char **shot);   // *shot: a picture to take

// ---- the picture (coop_view.c): where the players' names go and what hides them
void coop_view_draw(struct VkExec *ex);   // vk_exec_draw.c: a draw is ready; its camera
void coop_view_pass(struct VkExec *ex);   // vk_passes.c: a pass is about to begin; the depth of the one before is complete
// gfx_present.c: the part (cx, cy, cw, ch) of the game's w x h picture went to the rectangle to of the sw x sh window.
void coop_view_shown(int w, int h, int cx, int cy, int cw, int ch, const int to[4], int sw, int sh);
int vk_exec_upd_read(const struct VkExec *ex, uint64_t a, void *out, size_t n);   // vk_ubupdate.c: n bytes at a as the
                                                                                  // next draw finds them; 0: as in memory

// ---- the player (mouse_direct.c)
uint64_t mouse_player_actor(void);               // Link's actor, every pointer on the way checked; 0 without one (game thread)
int mouse_game_object(uint64_t p, uint64_t n);   // can n bytes be read at p, and are they an object of the game's own classes?

// ---- the game's files (romfs.c)
const char *romfs_mod_file(const char *rel);     // a mod's file for rel; NULL without one
// rel as the game would get it (malloc'd, *n bytes; NULL: not there, logged with keeps, what stays as it was), and *base, the
// mod's file it came from. Then a changed version to serve in its place, which is freed: kept in <profile>/<sub>; 1 when done.
void *romfs_read_served(const char *rel, void **base, size_t *n, const char *keeps);
int romfs_serve_generated(const char *rel, void *base, void *out, size_t out_n, const char *sub, const char *what, const char *keeps);

#ifdef __cplusplus
}
#endif
