// Runs runtime/sound_mutes.c's scan on a decoded sound-link table (a file from the player's game, under build/) and
// prints what each mute would change. Built and run by tests/sound_mutes_check.py; exits 1 when a mute finds nothing.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#include "sound_mutes.h"

void rt_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    putchar('\n');
}
int cfg_bool(const char *name) { return getenv(name) != NULL; }
unsigned cfg_version(void) { return 1; }

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    FILE *f = fopen(argv[1], "rb");
    if (!f) return 2;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *d = malloc((size_t)n);
    if (!d || fread(d, 1, (size_t)n, f) != (size_t)n) return 2;
    fclose(f);
    int counts[SOUND_MUTE_COUNT];
    int found = sound_mutes_scan(d, (size_t)n, counts);
    printf("pickup %d, talk %d, action %d, pouch-full %d\n", counts[0], counts[1], counts[2], counts[3]);
    for (int i = 0; i < SOUND_MUTE_COUNT; i++)
        if (!counts[i]) found = 0;
    return found ? 0 : 1;
}
