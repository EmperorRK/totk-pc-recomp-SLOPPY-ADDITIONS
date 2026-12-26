// The crash report: what a player's log says when the game dies, enough to find the place in a build of our own.
#ifndef CRASH_H
#define CRASH_H

void crash_reports_on(void);
int probe_crash(int kind);              // --probe-crash-*: dies on purpose, for a look at the report
enum { CRASH_IN_LIBRARY, CRASH_NOWHERE, CRASH_IN_OURS, CRASH_TWO_AT_ONCE };
#endif
