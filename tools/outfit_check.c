// Reads an outfit outside the game, for tools that handle shared outfits (the Discord forum's bot, scripts): an outfit
// card's picture (PNG, JPEG, BMP) or a text holding an OUTFIT1: code, with the same reader the game uses
// (runtime/outfit_code.c).
//
//   outfit_check <file> [--actors <list>]...
//
// Each --actors list is a text file with one actor name per line (the Pack/Actor/<name>.pack.zs files of a game or a
// mod); with lists, a piece in none of them makes the outfit "missing piece". Without a list the pieces are not
// looked up.
//
// Prints one line of JSON: {"ok", "why", "bad", "from", "pieces", "dyes", "dye", "looks", "look", "zgw", "game", "day",
// "name", "by", "note", "code"}. "from" is "picture" or "text"; "code" is the outfit's code as Copy its code makes it.
// Exit status 0 when ok, 1 when there is no outfit or a piece is missing, 2 on a usage error.
//
// Build: clang -O2 -I runtime -I runtime/third_party/stb tools/outfit_check.c runtime/outfit_code.c -o outfit_check
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "outfit_code.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#include "stb_image.h"

#define FILE_MAX (32u << 20)

static char **g_names;
static size_t g_n, g_cap;

static int cmp_str(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

static int load_list(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        size_t n = strcspn(line, "\r\n");
        line[n] = 0;
        if (!n) continue;
        if (g_n == g_cap) {
            size_t cap = g_cap ? g_cap * 2 : 4096;
            char **grown = realloc(g_names, cap * sizeof *g_names);
            if (!grown) {
                fclose(f);
                return 0;
            }
            g_names = grown, g_cap = cap;
        }
        if (!(g_names[g_n++] = strdup(line))) {
            fclose(f);
            return 0;
        }
    }
    fclose(f);
    return 1;
}

static int known(const char *name) {
    return bsearch(&name, g_names, g_n, sizeof *g_names, cmp_str) != NULL;
}

// A JSON string: quotes, backslashes and control characters escaped, other bytes (UTF-8) as they are.
static void json_str(const char *s) {
    putchar('"');
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (*p == '"' || *p == '\\') printf("\\%c", *p);
        else if (*p < 0x20) printf("\\u%04x", *p);
        else putchar(*p);
    }
    putchar('"');
}

static unsigned char *read_file(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    unsigned char *buf = malloc(FILE_MAX + 1);
    *n = buf ? fread(buf, 1, FILE_MAX + 1, f) : 0;
    fclose(f);
    if (buf && *n > FILE_MAX) {
        free(buf);
        return NULL;
    }
    return buf;
}

static int refuse(const char *why, const char *bad) {
    printf("{\"ok\":false,\"why\":");
    json_str(why);
    printf(",\"bad\":");
    json_str(bad);
    printf("}\n");
    return 1;
}

int main(int argc, char **argv) {
    const char *file = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--actors") && i + 1 < argc) {
            if (!load_list(argv[++i])) {
                fprintf(stderr, "outfit_check: cannot read %s\n", argv[i]);
                return 2;
            }
        } else if (!file) {
            file = argv[i];
        } else {
            fprintf(stderr, "usage: outfit_check <file> [--actors <list>]...\n");
            return 2;
        }
    }
    if (!file) {
        fprintf(stderr, "usage: outfit_check <file> [--actors <list>]...\n");
        return 2;
    }
    qsort(g_names, g_n, sizeof *g_names, cmp_str);

    size_t n = 0;
    unsigned char *data = read_file(file, &n);
    if (!data) return refuse("unreadable", file);
    static Outfit o;
    const char *from = "text";
    int w = 0, h = 0, ch = 0;
    stbi_uc *px = n < 0x7fffffff ? stbi_load_from_memory(data, (int)n, &w, &h, &ch, 4) : NULL;
    if (px) {
        from = "picture";
        if (!outfit_from_picture(px, w, h, &o)) {
            stbi_image_free(px);
            return refuse("no outfit", "");
        }
        stbi_image_free(px);
    } else {
        data[n] = 0;   // read_file left room for it
        if (!outfit_from_text((const char *)data, n, &o)) return refuse("no outfit", "");
    }
    free(data);

    const char *bad = "";
    for (int p = 0; p < ARMOR_PARTS && g_n; p++)
        if (o.actor[p][0] && !known(o.actor[p]) && !bad[0]) bad = o.actor[p];
    static char code[OUTFIT_TEXT_MAX];
    if (!outfit_text(&o, code, sizeof code)) code[0] = 0;

    printf("{\"ok\":%s,\"why\":", bad[0] ? "false" : "true");
    json_str(bad[0] ? "missing piece" : "");
    printf(",\"bad\":");
    json_str(bad);
    printf(",\"from\":\"%s\",\"pieces\":[", from);
    for (int p = 0; p < ARMOR_PARTS; p++) {
        if (p) putchar(',');
        json_str(o.actor[p]);
    }
    printf("],\"dyes\":%s,\"dye\":[%d,%d,%d],\"looks\":%s,\"look\":[%d,%d,%d,%d]", o.dyes ? "true" : "false",
           o.dye[0], o.dye[1], o.dye[2], o.looks ? "true" : "false", o.look[0], o.look[1], o.look[2], o.look[3]);
    printf(",\"zgw\":%s,\"game\":%d,\"day\":%d,\"name\":", o.zgw ? "true" : "false", o.game, o.day);
    json_str(o.name);
    printf(",\"by\":");
    json_str(o.by);
    printf(",\"note\":");
    json_str(o.note);
    printf(",\"code\":");
    json_str(code);
    printf("}\n");
    return bad[0] ? 1 : 0;
}
