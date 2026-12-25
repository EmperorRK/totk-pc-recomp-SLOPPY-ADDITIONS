// The layer between the runtime and the operating system. Runtime code includes this file and asks the system for nothing
// by itself (tools/check_platform.py). Each part is described in its own header; the code is in plat_<part>.c where it is
// the same everywhere, plat_<part>_win.c and plat_<part>_linux.c. Unless a header says otherwise, any thread may call
// anything at any time.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <time.h>

#include "api_fp.h"
#include "api_sync.h"
#include "api_time.h"
#include "api_thread.h"
#include "api_memory.h"
#include "api_file.h"
#include "api_process.h"
#include "api_system.h"
