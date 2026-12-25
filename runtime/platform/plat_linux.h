// Shared by the platform layer's Linux files only (*_linux.c); included first, so the system headers declare everything.
#pragma once
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#include "platform.h"

// A signal stack for the calling thread, so faults are still handled when its own stack is used up (plat_thread_linux.c).
void plat_linux_signal_stack(void);
// The bytes a thread's stack needs beside the room its function gets.
size_t plat_linux_stack_extra(void);
// The first number in a small file of /proc or /sys; 0 when there is none.
int plat_linux_read_number(const char *path, uint64_t *value);
// Starts a program (a path, or a name to look for) in a session of its own, with no descriptor of ours; folder may be NULL.
// 1 when it runs. Nobody has to wait for it (plat_process_linux.c).
int plat_linux_start_apart(const char *program, char *const *argv, const char *folder);
