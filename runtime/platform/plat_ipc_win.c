// A connection to another program of this machine on Windows: a named pipe (platform.h, "local IPC").
#include "plat_win.h"
#include <stdlib.h>
#include <wchar.h>

struct PlatIpc { HANDLE pipe, end; };   // end: set when a transfer is over; the handle belongs to one thread at a time

PlatIpc *plat_ipc_connect(const char *name) {
    Wide w, path;
    PlatIpc *p = malloc(sizeof *p);
    if (!p || !widen(name, &w) || swprintf(path.s, WIDE_ROOM, L"\\\\.\\pipe\\%ls", w.s) < 0) return free(p), NULL;
    p->pipe = CreateFileW(path.s, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    p->end = p->pipe != INVALID_HANDLE_VALUE ? CreateEventW(NULL, TRUE, FALSE, NULL) : NULL;
    if (p->end) return p;
    if (p->pipe != INVALID_HANDLE_VALUE) CloseHandle(p->pipe);
    free(p);
    return NULL;
}

int plat_ipc_read(PlatIpc *p, void *buf, size_t n, uint32_t ms) {
    OVERLAPPED o = {.hEvent = p->end};
    DWORD got = 0;
    if (!ReadFile(p->pipe, buf, n < 1u << 30 ? (DWORD)n : 1u << 30, NULL, &o) && GetLastError() != ERROR_IO_PENDING) return -1;
    if (WaitForSingleObject(p->end, ms) == WAIT_TIMEOUT) CancelIoEx(p->pipe, &o);   // it may still have arrived just now
    if (GetOverlappedResult(p->pipe, &o, &got, TRUE)) return got ? (int)got : -1;
    return GetLastError() == ERROR_OPERATION_ABORTED ? 0 : -1;
}

int plat_ipc_write(PlatIpc *p, const void *buf, size_t n) {
    for (DWORD put; n; buf = (const char *)buf + put, n -= put) {
        OVERLAPPED o = {.hEvent = p->end};
        if (!WriteFile(p->pipe, buf, n < 1u << 30 ? (DWORD)n : 1u << 30, NULL, &o) && GetLastError() != ERROR_IO_PENDING) return 0;
        if (!GetOverlappedResult(p->pipe, &o, &put, TRUE) || !put) return 0;
    }
    return 1;
}

void plat_ipc_close(PlatIpc *p) {
    if (!p) return;
    CloseHandle(p->pipe);
    CloseHandle(p->end);
    free(p);
}
