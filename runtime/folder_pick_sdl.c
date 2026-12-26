// folder_pick.h with SDL's dialogs: the desktop's own through its portal, or zenity. SDL answers through the event loop
// of the window's thread, so that thread opens them (gfx_window_sdl_run).
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>

#include <SDL3/SDL.h>

#include "folder_pick.h"
#include "host.h"
#include "input_sdl.h"

typedef struct {
    FolderPickDone done;
    void *ctx;
    int file;                        // a file is wanted, one of type
    SDL_DialogFileFilter type;       // its texts are the two below; SDL reads them until the dialog has closed
    char name[128], patterns[128];
    char start[PATH_MAX];
} Request;

static void SDLCALL answered(void *arg, const char *const *paths, int filter) {
    (void)filter;
    Request *r = arg;
    if (!paths) rt_log("folder_pick: the folder dialog failed (%s)", SDL_GetError());
    r->done(paths ? *paths : NULL, r->ctx);   // an empty list: cancelled
    free(r);
}

static void open_dialog(void *arg) {
    Request *r = arg;
    const char *start = r->start[0] ? r->start : NULL;
    if (r->file) SDL_ShowOpenFileDialog(answered, r, gfx_window_sdl(), &r->type, 1, start, false);
    else SDL_ShowOpenFolderDialog(answered, r, gfx_window_sdl(), start, false);
}

static void begin(const char *start, const char *name, const char *patterns, FolderPickDone done, void *ctx) {
    Request *r = calloc(1, sizeof *r);
    if (!r) {
        done(NULL, ctx);
        return;
    }
    r->done = done, r->ctx = ctx, r->file = patterns != NULL;
    if (patterns) {
        snprintf(r->name, sizeof r->name, "%s", name ? name : "");
        snprintf(r->patterns, sizeof r->patterns, "%s", patterns);
        r->type = (SDL_DialogFileFilter){r->name, r->patterns};
    }
    // The portal needs a full path; without one that exists the desktop chooses
    if (start && *start && !realpath(start, r->start)) r->start[0] = 0;
    gfx_window_sdl_run(open_dialog, r);
}

void folder_pick(const char *start, FolderPickDone done, void *ctx) { begin(start, NULL, NULL, done, ctx); }

void file_pick(const char *start, const char *name, const char *patterns, FolderPickDone done, void *ctx) {
    begin(start, name, patterns && *patterns ? patterns : "*", done, ctx);
}
