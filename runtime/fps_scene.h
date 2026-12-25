// Frame limits of their own for the game's menus and cutscenes (fps_scene.c).
#pragma once

enum { FPS_SCENE_PLAY, FPS_SCENE_MENU, FPS_SCENE_CUTSCENE };

void fps_scene_guest(void);           // once per game pad read (ov_input.c npad_states): what is on screen now
double fps_scene_limit(double hz);    // the limit for it, at most hz; any thread
int movie_playing(void);              // ov_movie.c: a pre-rendered movie is being decoded
