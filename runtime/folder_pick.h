// The operating system's own dialogs to choose a folder or a file, for the pages of the settings menu that need one (it
// has no text entry). folder_pick_win.cpp shows them on Windows, folder_pick_sdl.c elsewhere.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// The answer: a path in UTF-8, or NULL when the player chose none or no dialog could be shown.
typedef void (*FolderPickDone)(const char *path, void *ctx);

// Both return at once and answer once, from another thread. start is where the dialog opens; it may be relative or not
// exist. The caller has at most one dialog open.
void folder_pick(const char *start, FolderPickDone done, void *ctx);
// An existing file whose name ends as one of patterns ("zip;7z;rar"); name says what they are, in the dialog's list.
void file_pick(const char *start, const char *name, const char *patterns, FolderPickDone done, void *ctx);

#ifdef __cplusplus
}
#endif
