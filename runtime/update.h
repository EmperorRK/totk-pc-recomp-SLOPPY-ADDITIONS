// In-game updates (update.c): the General tab's Updates rows and the automatic update at start.
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// build-cache/update/status.json's "state" (installer/selfupdate.py). UPDATE_NONE: no file yet (never checked).
typedef enum {
    UPDATE_NONE,
    UPDATE_CHECKING,
    UPDATE_CURRENT,
    UPDATE_AVAILABLE,
    UPDATE_DOWNLOADING,
    UPDATE_STAGING,
    UPDATE_READY,
    UPDATE_INSTALLING,
    UPDATE_ERROR,
    UPDATE_UNSUPPORTED,
} UpdateState;

typedef struct {
    UpdateState state;
    int running;     // a command is at work (checking, downloading, staging) and wrote within the last minute
    int full_only;   // the newer release needs the full setup (no download this update can use)
    int installed;   // the release status.json was staging (ready, installing) is the one running now: this is the
                     // first start after an in-game update, until the next check writes the file again
    uint64_t done, size;   // downloading: bytes so far and in all
    uint64_t written;      // when the command wrote it, unix seconds
    char local[64], latest[64], url[512], error[320];
} UpdateStatus;

int update_launcher_managed(void);          // 1 under RecompLauncher (RECOMPLAUNCHER=1): it installs every release
int update_supported(void);                 // 1 when the install has the setup's build kit with installer/selfupdate.py
                                            // and RecompLauncher did not start the game
void update_status(UpdateStatus *out);      // the last status.json, read again at most twice a second
int update_run(const char *command);        // "check" or "prepare" in the background; 1 when it started
int update_install_arm(void);               // the next window close installs the staged release (update_on_exit); 1 ok
int update_on_exit(void);                   // gfx_window_closed: 1 when the install was started (no restart then)
void update_boot(void);                     // rt_boot: auto_update's install of a staged release, else its check
void update_tick(void);                     // every present: the toasts when a background download is ready and at
                                            // the first start after an update
// build-cache/update/notes.txt (installer/selfupdate.py write_notes): the changes of every release after the one the
// last check started from, newest first, read again at most once a second. Returns the UTF-8 text, in a buffer that
// stays valid (its contents change when the file does), or NULL when there is none or it names no release as new as
// this build; top gets the newest release it names. Present thread only.
const char *update_notes(char *top, size_t cap);

#ifdef __cplusplus
}
#endif
