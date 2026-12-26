// The Windows window and those who listen to its messages. gfx_window_win.c owns it and offers every message to
// input_window_msg first, then to menu_window_msg. 1: the message is done with, and *res is the answer.
#pragma once
#include <windows.h>

HWND gfx_window_handle(void);   // gfx_window_win.c; NULL before there is a window. Any thread
int input_window_msg(HWND window, UINT message, WPARAM w, LPARAM l, LRESULT *res);   // input_win.c
int menu_window_msg(HWND window, UINT message, WPARAM w, LPARAM l, LRESULT *res);    // ui/menu_win.cpp
