// What the files of the settings (cfg*.c) share with each other. Everybody else uses cfg.h.
#pragma once
#include <stddef.h>

#include "cfg.h"

#define CFG_PREFIX "TOTK_"
#define CFG_PREFIX_LEN 5

// cfg_table.c
typedef struct { const char *key, *section; } CfgName;
extern const CfgMeta cfg_rows[];
extern const int cfg_row_count;
extern const CfgName cfg_names[];
extern const int cfg_name_count;

// cfg.c: what the player set, the environment before totk.ini, or NULL. Nobody's default is in it.
const char *cfg_raw(const char *name);

// cfg_device.c. The default this machine has for a key (without TOTK_), over the table's; NULL for none.
const char *cfg_device_default(const char *key);
// Finds out which machine it is and logs what follows from it. Once, after totk.ini is read.
void cfg_device_init(void);

// Letters as totk.ini means them, whatever the C library's language says.
static inline char cfg_upper(char c) { return c >= 'a' && c <= 'z' ? (char)(c - 32) : c; }
static inline char cfg_lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
// 1 when the n letters at a are the word b, in any case.
static inline int cfg_same(const char *a, size_t n, const char *b) {
    size_t i = 0;
    while (i < n && b[i] && cfg_upper(a[i]) == cfg_upper(b[i])) i++;
    return i == n && !b[i];
}
