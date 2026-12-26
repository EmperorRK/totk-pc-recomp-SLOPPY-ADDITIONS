// The log, and what goes into it. It is the standard error output, and in a game run also logs/totk.log next to the program (logfile.c).
#pragma once
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

void rt_log(const char *format, ...) __attribute__((format(printf, 1, 2)));    // a line of its own, "[host] " before it
void rt_logf(const char *format, ...) __attribute__((format(printf, 1, 2)));   // only the text: a line in parts
void rt_vlogf(const char *format, va_list arguments);
void rt_log_raw(const char *text, size_t n);
const char *rt_log_path(void);    // NULL if there is no file

// What TOTK_TRACE names, as bits of rt_trace
extern unsigned rt_trace;
enum {
    RT_TRACE_SVC = 1 << 0,
    RT_TRACE_HOSTCALL = 1 << 1,
    RT_TRACE_IPC = 1 << 2,
    RT_TRACE_FS = 1 << 3,
    RT_TRACE_GFX = 1 << 4,
    RT_TRACE_PERF = 1 << 5,
    RT_TRACE_SCHED = 1 << 6,
    RT_TRACE_AUDIO = 1 << 7,
    RT_TRACE_PRESENT = 1 << 8,
    // These have no name there
    RT_TRACE_HOSTCOUNT = 1 << 9,   // host functions are only counted (hostfn_count)
    RT_TRACE_PLUGIN = 1 << 10,     // a plugin starts, and its SVCs go through rt_plugin_svc (plugin_env.c)
};
