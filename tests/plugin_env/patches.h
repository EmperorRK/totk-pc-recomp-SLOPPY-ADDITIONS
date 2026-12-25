// What the build would have written for the two made up plugins of tests/plugin_env_check.c
#pragma once
#include <stdint.h>
extern char sum_want[2][65];     // the hashes of the plugins' code, which the check fills in
#define WORD(off) (0x5A000000u ^ (uint32_t)(off))
#define RT_PLUGIN_COUNT 2
#define RT_PLUGINS(X) X(0, "plugin0", 4, sum_want[0]) X(1, "plugin1", 5, sum_want[1])
#define RT_PLUGIN_WRITES(X) \
    X(0, "main", 0x1004, WORD(0x1004), 0x14000001u, 0) X(0, "main", 0xE000, WORD(0xE000), 0x14000002u, 0) \
    X(0, "main", 0x19010, WORD(0x19010), 0x77u, 0) X(1, "main", 0x2008, WORD(0x2008), 0x14000003u, 0) \
    X(1, "subsdk0", 0x5020, 0, 0, 1)
#define RT_PLUGIN_ROOTS(X) X("plugin0", 0x40) X("plugin0", 0x80) X("plugin0", 0xFC0) X("plugin1", 0x44) X("gone", 0) X("plugin1", 0xC0)
