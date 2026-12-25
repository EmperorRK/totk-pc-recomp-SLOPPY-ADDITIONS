// The animation player (anim_player.c): Link, or the model a mod gives him, does one of his own animations or holds an
// expression while the game runs on.
#pragma once
#ifdef __cplusplus
extern "C" {
#endif

enum { ANIM_BODY, ANIM_FACE, ANIM_PARTS };
#define ANIM_NAME 96

int anim_available(void);                       // 1 when this build has the hook site (game 1.2.1 and 1.4.3)
// The names of the animations the game has loaded for the player, sorted; kept until the second change of the list after
// the call. *generation counts the changes. 0 before a save is loaded. The menu's thread only.
int anim_names(int part, const char *const **names, unsigned *generation);

typedef struct AnimStatus {
    char name[ANIM_NAME];   // what plays, "" for the game's own animation
    float frame, frames;    // the frame shown and the last one; 0 until the game has taken it
    int paused, missing;    // missing: the player has no animation of this name now
} AnimStatus;

// Any thread. The game takes a change at its next step of the player's animation.
int anim_play(int part, const char *name);      // 1 when taken: the name is not empty and fits
void anim_stop(int part);                       // back to the game's own
void anim_pause(int on);                        // the body's; the face goes on
void anim_set_frame(float frame);               // the body's; pauses it there
void anim_status(int part, AnimStatus *out);
void anim_pose(const char *name);               // a pose held while the player stands still, "" for none; a chosen animation
                                                // (anim_play) goes before it
void anim_hotkey(void);                         // plays the favorite (TOTK_ANIM_FAVORITE), or stops what plays
void anim_command(const char *line);            // the input script's ANIM line (docs/controls.md)
void anim_live(void);                           // once per input poll: follows TOTK_ANIM_NO_IDLE

#ifdef __cplusplus
}
#endif
