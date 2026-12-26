// Whether the menu is open, and the way of the player's input into Dear ImGui. The window adapters call the menu_event_*
// functions of ui/menu.h on their own thread; the present path hands what came in to ImGui once per picture.
#pragma once
#include "imgui.h"
#include "ui/window_keys.h"

void menu_set_open(bool open);
// Dear ImGui could not be set up: the menu closes and menu_toggle does nothing from now on.
void menu_give_up(void);
bool menu_gave_up(void);
// True once after each opening or closing: ImGui's own idea of what is held has to be dropped.
bool menu_open_changed(void);

void menu_input_feed(ImGuiIO &io);                   // the window's events
void menu_input_feed_pad(ImGuiIO &io, bool fresh);   // the gamepad; fresh: buttons already held do not count as presses
void menu_input_drop(void);                          // forget the window's events

void menu_do(MenuAct act);   // what a key of the port asks for (window_keys.h); any thread
