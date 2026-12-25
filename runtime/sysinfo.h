// What a bug report needs to know about the PC (sysinfo.c): the settings menu's "Copy system info" and "Open log
// folder", and the problem report.
#pragma once
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// The operating system, the CPU, the memory, the GPU with its driver, and every setting that has a value, a line each.
// In English like the log: it is for us, not for the player. What does not fit in n is cut off. Returns the length.
int sysinfo_text(char *buf, size_t n);
// The CPU's name as it gives it ("AMD Ryzen 7 7800X3D 8-Core Processor"), "" for one without.
void sysinfo_cpu_name(char *out, size_t n);
// The folder this run's log is in, or that of totk.exe when it writes none. 0 when neither is known.
int sysinfo_log_folder(char *out, size_t n);

#ifdef __cplusplus
}
#endif
