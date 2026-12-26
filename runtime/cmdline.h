// The command line of totk.exe: where the game's files are, and what to do with them. `totk.exe --help` prints the list.
#ifndef CMDLINE_H
#define CMDLINE_H
#include "host.h"

typedef struct {
    const char *name;           // "--selftest"; NULL: play
    int (*run)(void);           // gives the exit code; NULL: start the game
    int kind;
    const char *does;
} Mode;
enum { MODE_PLAY,               // the game for a player
       MODE_START,              // the game's start or a part of it: needs the profile and the place the game's loader wants
       MODE_PROBE };            // a test of ours

// NULL: it makes no sense (said on the error output). Paths, seconds, the picture and the plugin folder go to c.
const Mode *cmdline_read(int argc, char **argv, RtConfig *c);

// Where the files are when the command line does not say. Each: the setting (TOTK_EXEFS, TOTK_ROMFS, TOTK_PROFILE_DIR), which
// counts from exe's folder; or a folder beside exe if it looks right; or what c has, the place the build was made with. So an
// installed game can be moved.
void cmdline_folders(const char *exe, RtConfig *c);
#endif
