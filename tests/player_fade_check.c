// Runs runtime/player_fade.c player_fade_patch_byml on ActiveCameraAlphaParam tables (BYML, decoded from the player's
// game; none is in the repository). Each must have Radius and Height changed to 0 and no other byte touched, and every
// cut-short copy of it must be refused or left alone, never read past its end (tests/player_fade_check.py).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "player_fade.h"

static unsigned char *slurp(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *p = len > 0 ? malloc((size_t)len) : NULL;
    if (p && fread(p, 1, (size_t)len, f) != (size_t)len) p = (free(p), NULL);
    fclose(f);
    *n = (size_t)len;
    return p;
}

int main(int argc, char **argv) {
    int bad = 0;
    for (int a = 1; a < argc; a++) {
        size_t n;
        unsigned char *orig = slurp(argv[a], &n), *p = orig ? malloc(n) : NULL;
        if (!p) {
            printf("%s: cannot read\n", argv[a]);
            bad++;
            continue;
        }
        memcpy(p, orig, n);
        float was[2] = {-1, -1};
        int r = player_fade_patch_byml(p, n, was);
        size_t changed = 0;
        for (size_t i = 0; i < n; i++) changed += p[i] != orig[i];
        int ok = r == 2 && changed > 0 && changed <= 8 && was[0] > 0 && was[1] > 0;
        float again[2];
        ok = ok && player_fade_patch_byml(p, n, again) == 2 && again[0] == 0 && again[1] == 0;
        // every shorter copy: refused (-1/0) or patched only inside its bytes; ASan or a crash catches an overread
        for (size_t cut = 0; cut < n && ok; cut++) {
            unsigned char *q = malloc(cut ? cut : 1);
            memcpy(q, orig, cut);
            float w[2];
            int rc = player_fade_patch_byml(q, cut, w);
            if (rc == 2 && cut < 16) ok = 0;
            free(q);
        }
        printf("%s: radius %.3f height %.3f -> 0, %zu bytes changed%s\n", argv[a], was[0], was[1], changed,
               ok ? "" : "  FAILED");
        bad += !ok;
        free(orig);
        free(p);
    }
    return bad != 0;
}
