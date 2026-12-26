// The text of totk.ini: taking it apart, and changing single settings in it (cfg_ini.c). No files and no settings here.
#pragma once
#include <stddef.h>

typedef struct { const char *at; size_t n; } IniSpan;   // n bytes at at, without a 0 after them

// One line. text is what counts of it: without a byte order mark at the start of the file, blanks around it, the line's
// end, and what follows a 0 byte.
typedef struct {
    IniSpan whole;   // with everything
    IniSpan end;     // "\n", "\r", "\r\n", or empty where the file stops
    IniSpan text;
    int number;      // from 1
} IniLine;
typedef struct { const char *file, *at, *stop; int number; } IniReader;
IniReader ini_reader(const char *file, size_t size);
int ini_next(IniReader *r, IniLine *out);   // 0 after the last

enum { INI_NOTHING, INI_SECTION, INI_SETTING, INI_BROKEN };   // blank, a comment or an open [; [name]; key = value; none of these
// What a line says. key: the name in [], or a setting's name without TOTK_. value: without the quotes around it.
int ini_read(const IniLine *l, IniSpan *key, IniSpan *value);

// A setting to change: value NULL takes its lines out. section: where a line goes that the file does not have yet, in
// lower case, or NULL for its end.
typedef struct { const char *key, *value, *section; } IniChange;   // key: upper case, no TOTK_, each at most once
// The file with these changes, for free(); *out_size gets its length. NULL: out of memory. Every other line stays as it is.
char *ini_edit(const char *file, size_t size, const IniChange *changes, int n, size_t *out_size);
