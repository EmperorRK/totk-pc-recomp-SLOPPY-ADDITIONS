// The log (rt_log and its kin are declared in host.h). It goes to the error output, and in a game run whose error output is
// no file also to logs\totk.log beside totk.exe, so that a player has one to send. What is logged before the file is open
// is kept, for the file and for the loading window.
#ifndef LOGFILE_H
#define LOGFILE_H
#include <stddef.h>

void log_file_open(void);                       // for a game run: the last four logs move up to totk.1.log .. totk.4.log
void log_file_none(void);                       // for any other
size_t log_early(const char **text);            // what was logged until one of them was called
void log_trace_choose(const char *items);       // rt_trace from TOTK_TRACE's value; NULL: nothing
#endif
