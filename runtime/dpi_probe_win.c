// --probe-dpi: does Windows leave our pixels alone? On a screen set to 150 % it tells a program that has not declared
// itself aware of that a smaller screen, and blows its picture up again. totk.manifest declares "per monitor, version 2";
// this shows what came of it, and the sizes the game will see. Needs no game files and no graphics card.
#include <stdio.h>
#include <windows.h>

#include "host.h"

int probe_dpi(void) {
    const struct { DPI_AWARENESS_CONTEXT is; const char *name; } kinds[] = {
        {DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2, "per-monitor aware v2"},      // the one we need
        {DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE, "per-monitor aware v1"},
        {DPI_AWARENESS_CONTEXT_SYSTEM_AWARE, "system aware"},
        {DPI_AWARENESS_CONTEXT_UNAWARE, "unaware"},
        {DPI_AWARENESS_CONTEXT_UNAWARE_GDISCALED, "unaware"},
    };
    enum { KINDS = sizeof kinds / sizeof *kinds };
    const DPI_AWARENESS_CONTEXT ours = GetThreadDpiAwarenessContext();
    int kind = 0;
    while (kind < KINDS && !AreDpiAwarenessContextsEqual(ours, kinds[kind].is)) kind++;
    const unsigned dpi = GetDpiForSystem();
    printf("dpi: awareness %s\ndpi: system dpi %u (scale %u%%)\n", kind < KINDS ? kinds[kind].name : "invalid", dpi, dpi * 100 / USER_DEFAULT_SCREEN_DPI);

    MONITORINFO screen = {.cbSize = sizeof screen};
    const int found = GetMonitorInfoW(MonitorFromWindow(NULL, MONITOR_DEFAULTTOPRIMARY), &screen);
    const RECT r = screen.rcMonitor;
    if (found)
        printf("dpi: primary monitor %ldx%ld at %ld,%ld; screen metrics %dx%d\n", r.right - r.left, r.bottom - r.top, r.left, r.top,
               GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
    const char *const fault = kind ? "FAIL (the process is not per-monitor aware v2)" : found ? NULL : "FAIL (Windows names no primary monitor)";
    printf("probe-dpi: %s\n", fault ? fault : "PASS");
    return fault != NULL;
}
