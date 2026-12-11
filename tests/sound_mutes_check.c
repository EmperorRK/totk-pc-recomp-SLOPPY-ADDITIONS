// Runs runtime/sound_mutes.c's patch on a decoded sound-link table (a file from the player's game, under build/) and
// prints what each mute changes. Built and run by tests/sound_mutes_check.py; exits 1 when a mute finds nothing or
// the patch changes other bytes.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sound_mutes.h"

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    FILE *f = fopen(argv[1], "rb");
    if (!f) return 2;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *d = malloc((size_t)n), *orig = malloc((size_t)n);
    if (!d || !orig || fread(d, 1, (size_t)n, f) != (size_t)n) return 2;
    fclose(f);
    memcpy(orig, d, (size_t)n);
    // Off: nothing may change. All on: exactly one 4-byte field per found call changes, and a second pass over the
    // patched table finds the same calls.
    unsigned char off[SOUND_MUTE_COUNT] = {0}, all[SOUND_MUTE_COUNT] = {1, 1, 1, 1, 1};
    int counts[SOUND_MUTE_COUNT], again[SOUND_MUTE_COUNT];
    int ok = sound_mutes_patch(d, (size_t)n, off, counts) && !memcmp(orig, d, (size_t)n);
    sound_mutes_patch(d, (size_t)n, all, counts);
    long changed = 0;
    for (long i = 0; i < n; i += 4) changed += memcmp(orig + i, d + i, n - i < 4 ? (size_t)(n - i) : 4) != 0;
    int total = 0;
    for (int i = 0; i < SOUND_MUTE_COUNT; i++) {
        total += counts[i];
        if (!counts[i]) ok = 0;
    }
    sound_mutes_patch(d, (size_t)n, off, again);
    if (changed != total || memcmp(counts, again, sizeof counts)) ok = 0;
    printf("pickup %d, talk %d, action %d, pouch-full %d, dialogue %d; %ld fields change with all on\n", counts[0],
           counts[1], counts[2], counts[3], counts[4], changed);
    return ok ? 0 : 1;
}
