// Shared by the platform layer's Windows files only (*_win.c).
#pragma once
#include <windows.h>

#include "platform.h"

// Per-thread handles, made on first use, that a thread of ours gives back when it ends (plat_thread_win.c).
void plat_win_time_thread_end(void);
void plat_win_file_thread_end(void);
// Keeps enough of the calling thread's or fiber's stack back for the crash report of a stack overflow (plat_fault_win.c).
void plat_win_stack_guarantee(void);

static inline uint64_t plat_win_u64(FILETIME t) { return (uint64_t)t.dwHighDateTime << 32 | t.dwLowDateTime; }
static inline int64_t plat_win_unix_seconds(FILETIME t) { return (int64_t)(plat_win_u64(t) / 10000000u) - 11644473600; }

// Paths and other text cross to the system as UTF-16. Both ways end the text and return 0 when it does not fit.
enum { WIDE_ROOM = 2048 };
typedef struct { wchar_t s[WIDE_ROOM]; } Wide;
static inline int widen(const char *s, Wide *w) {
    if (MultiByteToWideChar(CP_UTF8, 0, s, -1, w->s, WIDE_ROOM)) return 1;
    w->s[0] = 0;
    SetLastError(ERROR_FILENAME_EXCED_RANGE);
    return 0;
}
static inline int narrow(const wchar_t *s, int n, char *out, size_t room) {   // n characters, or -1 up to the end
    int counted = n >= 0;   // then the end is ours to write; otherwise it is copied along
    int k = room ? WideCharToMultiByte(CP_UTF8, 0, s, n, out, (int)room - counted, NULL, NULL) : 0;
    if (room && (counted || !k)) out[k] = 0;
    return k != 0;
}
