// Outfit codes and the strip in a picture (runtime/outfit_code.c): clang -std=gnu11 -Iruntime tests/outfit_code_test.c -o
// <out> && <out>. With a folder as argument it also writes card.ppm there and, given a second argument, reads that PPM back
// (a picture recompressed by another program). Opens no game and reads no game files.
#include "../runtime/outfit_code.c"

#include <stdio.h>

static int fails, checks;
static void check(int ok, const char *what) {
    checks++;
    if (!ok) fails++, printf("FAIL %s\n", what);
}
static int same(const Outfit *a, const Outfit *b) { return !memcmp(a, b, sizeof *a); }

// The picture at another size, each pixel the mean of what it covers
static uint8_t *scaled(const uint8_t *in, int w, int h, int nw, int nh) {
    uint8_t *out = malloc((size_t)nw * (size_t)nh * 4);
    for (int y = 0; y < nh; y++)
        for (int x = 0; x < nw; x++)
            for (int k = 0; k < 4; k++) {
                int64_t s = 0, n = 0;
                for (int j = 0; j < 4; j++)
                    for (int i = 0; i < 4; i++, n++)
                        s += in[((size_t)((4 * y + j) * h / (4 * nh)) * (size_t)w + (size_t)((4 * x + i) * w / (4 * nw))) * 4 + (size_t)k];
                out[((size_t)y * (size_t)nw + (size_t)x) * 4 + (size_t)k] = (uint8_t)(s / n);
            }
    return out;
}

int main(int argc, char **argv) {
    static Outfit o, r;
    strcpy(o.actor[0], "Armor_1152_Head"), strcpy(o.actor[1], "Armor_001_Upper"), strcpy(o.actor[2], "Armor_022_Lower");
    o.dyes = 1, o.dye[0] = 15, o.dye[1] = 7, o.dye[2] = 1;
    o.looks = 1, o.look[0] = 17, o.look[1] = 0, o.look[2] = -1, o.look[3] = 3;
    o.zgw = 1, o.game = 143, o.day = 20812;
    strcpy(o.name, "Night walk"), strcpy(o.by, "Zo\xc3\xab"), strcpy(o.note, "Looks best at dusk.");

    char text[OUTFIT_TEXT_MAX], msg[2000];
    size_t n = outfit_text(&o, text, sizeof text);
    check(n > 40 && n == strlen(text) && outfit_from_text(text, n, &r) && same(&o, &r), "a code reads back whole");
    printf("%zu characters: %s\n", n, text);
    snprintf(msg, sizeof msg, "my new outfit OUTFIT1: soon\n```%.30s\n%s```\nhave fun with it", text, text + 30);
    check(outfit_from_text(msg, strlen(msg), &r) && same(&o, &r), "found in a chat message, over a line break, with words after it");
    memcpy(msg, text, n + 1), memcpy(msg, "outfit1:", 8);
    check(outfit_from_text(msg, n, &r) && same(&o, &r), "a prefix in small letters");
    int slipped = 0;
    for (size_t i = 8; i < n; i++) {
        memcpy(msg, text, n + 1);
        msg[i] = msg[i] == 'A' ? 'B' : 'A';
        if (outfit_from_text(msg, n, &r) && !same(&o, &r)) slipped++;
    }
    check(!slipped, "one wrong character never gives another outfit");
    for (size_t i = 0; i < n - 1; i++)
        if (outfit_from_text(text, i, &r)) slipped++;
    check(!slipped, "a cut code is refused");

    Outfit m = o;
    m.dyes = 0, m.looks = 0;
    memset(m.dye, 0, sizeof m.dye);
    for (int k = 0; k < ARMOR_LOOKS; k++) m.look[k] = -1;
    n = outfit_text(&m, text, sizeof text);
    check(outfit_from_text(text, n, &r) && same(&m, &r), "without dyes and body colors");
    m = o, strcpy(m.actor[1], "../x");
    n = outfit_text(&m, text, sizeof text);
    check(!outfit_from_text(text, n, &r), "an actor name with a path in it is refused");
    m = o, strcpy(m.name, "a\n1 b");
    n = outfit_text(&m, text, sizeof text);
    check(outfit_from_text(text, n, &r) && !strcmp(r.name, "a 1 b"), "a line break in a name becomes a space");
    memset(&m, 0, sizeof m);
    n = outfit_text(&m, text, sizeof text);
    check(!outfit_from_text(text, n, &r), "an outfit without a piece is refused");
    m = o;
    for (int p = 0; p < ARMOR_PARTS; p++) memset(m.actor[p], 'A' + p, ARMOR_ACTOR - 1);
    memset(m.name, 'n', OUTFIT_NAME - 1), memset(m.by, 'b', OUTFIT_BY - 1), memset(m.note, 't', OUTFIT_NOTE - 1);
    n = outfit_text(&m, text, sizeof text);
    check(n && outfit_from_text(text, n, &r) && same(&m, &r), "the longest outfit fits");

    // ---- pictures
    const Outfit *who[2] = {&o, &m};
    static const int sizes[] = {514, 771, 800, 1080, 1920};
    static const int to[] = {400, 550, 640, 777, 1500};
    for (int q = 0; q < 2; q++)
        for (int s = 0; s < 5; s++) {
            int w = sizes[s], add = outfit_strip_height(who[q], w), h = w * 7 / 5 + add;
            uint8_t *px = malloc((size_t)w * (size_t)h * 4);
            for (int i = 0; i < w * h; i++) px[i * 4] = (uint8_t)(i * 7), px[i * 4 + 1] = (uint8_t)(i / w), px[i * 4 + 2] = (uint8_t)(i ^ i >> 9), px[i * 4 + 3] = 255;
            check(!outfit_from_picture(px, w, h, &r), "a picture without a strip gives nothing");
            check(outfit_strip_draw(who[q], px, w, h) && outfit_from_picture(px, w, h, &r) && same(who[q], &r), "a strip reads back");
            if (!q && w == 771) printf("strip: %d of %d pixels high at width %d\n", add, h, w);
            for (int t = 0; t < 5; t++) {
                int nh = (int)((int64_t)h * to[t] / w);
                uint8_t *small = scaled(px, w, h, to[t], nh);
                char what[96];
                snprintf(what, sizeof what, "a strip of %d wide scaled to %d", w, to[t]);
                check(outfit_from_picture(small, to[t], nh, &r) && same(who[q], &r), what);
                free(small);
            }
            if (argc > 1 && !q && w == 771) {
                char path[600];
                snprintf(path, sizeof path, "%s/card.ppm", argv[1]);
                FILE *f = fopen(path, "wb");
                if (f) {
                    fprintf(f, "P6\n%d %d\n255\n", w, h);
                    for (int i = 0; i < w * h; i++) fwrite(px + i * 4, 1, 3, f);
                    fclose(f);
                }
            }
            free(px);
        }
    for (int a = 2; a < argc; a++) {
        FILE *f = fopen(argv[a], "rb");
        int w = 0, h = 0;
        if (f && fscanf(f, "P6 %d %d 255", &w, &h) == 2 && fgetc(f) != EOF) {
            uint8_t *px = malloc((size_t)w * (size_t)h * 4);
            for (int i = 0; i < w * h; i++) px[i * 4 + 3] = 255, fread(px + i * 4, 1, 3, f);
            check(outfit_from_picture(px, w, h, &r) && same(&o, &r), argv[a]);
            free(px);
        } else check(0, "the given PPM opens");
        if (f) fclose(f);
    }
    printf("%d of %d checks passed\n", checks - fails, checks);
    return fails != 0;
}
