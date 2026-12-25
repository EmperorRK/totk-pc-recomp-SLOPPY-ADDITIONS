// Runs runtime/vk_skip.c on lists of shader ids as a player may write them.
// Compile with a runtime file's flags: clang <flags> tests/skip_test.c runtime/vk_skip.c runtime/platform/*.c -o t && ./t 0 (to 3)
#include "vk_skip.h"
#include "host.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { printf("line %d: %s\n", __LINE__, #c); fflush(stdout); _Exit(1); } } while (0)
static char said[1 << 16];
void rt_log(const char *f, ...) { va_list a; va_start(a, f); size_t n = strlen(said); vsnprintf(said + n, sizeof said - n, f, a); strcat(said, "\n"); }
void rt_fatal(const char *f, ...) { va_list a; va_start(a, f); vprintf(f, a); fflush(stdout); _Exit(2); }
static const char *vs, *fs, *cs;
static int asked;
const char *cfg_get(const char *k) { asked++; return !strcmp(k, "TOTK_SKIP_VS") ? vs : !strcmp(k, "TOTK_SKIP_FS") ? fs : !strcmp(k, "TOTK_SKIP_CS") ? cs : (abort(), NULL); }
const uint8_t *gfx_shader_input_id(const GfxShader *s) { return (const uint8_t *)s; }
static const GfxShader *shader(uint64_t id) {
    static uint8_t ids[64][32];
    static int n;
    uint8_t *p = ids[n++ & 63];
    for (int i = 0; i < 8; i++) p[i] = (uint8_t)(id >> (56 - 8 * i));
    return (const GfxShader *)p;
}
static int times(const char *what) { int n = 0; for (const char *p = said; (p = strstr(p, what)); p++) n++; return n; }

int main(int argc, char **argv) {
    int arg = argc > 1 ? atoi(argv[1]) : 0;
    const GfxShader *a = shader(0x75be3722f62cb67eull), *b = shader(0x75be3722f62cb67full), *c = shader(0xF000000000000001ull);
    if (arg == 0) {                                 // nothing listed: read once, silent
        for (int i = 0; i < 9; i++) CHECK(!vksk_draw(a, b) && !vksk_draw(NULL, NULL) && !vksk_dispatch(c));
        CHECK(asked == 3 && !*said);
    } else if (arg == 1) {
        vs = " 75BE3722f62cb67e,,f", fs = "75be", cs = "\t0\t,75be3722f62cb67f ";
        CHECK(vksk_draw(a, NULL) && !vksk_draw(b, NULL) && vksk_draw(c, NULL) && !vksk_draw(NULL, c) && vksk_draw(NULL, b) && vksk_draw(b, a));
        CHECK(!vksk_dispatch(a) && vksk_dispatch(b) && !vksk_dispatch(c) && vksk_dispatch(shader(0x0fffffffffffffffull)) && !vksk_dispatch(NULL));
        CHECK(vksk_dispatch(b) && vksk_draw(a, a));
        CHECK(asked == 3 && times("are skipped") == 5 && times("skipped a draw of vs 75be3722f62cb67e") == 1 && times("skipped a draw of fs") == 1);
        CHECK(times("skipped a dispatch of cs 75be3722f62cb67f") == 1 && times("starts with 75BE3722f62cb67e are") == 1 && !times("ignored"));
    } else if (arg == 2) {                          // not ids: named and left out, the rest counts
        vs = "xyz 75be3722f62cb67e0 75bf g75be 0x75", fs = "", cs = ",, ,";
        CHECK(!vksk_draw(a, a) && vksk_draw(shader(0x75bf000000000000ull), NULL) && !vksk_dispatch(a));
        CHECK(times("ignored") == 4 && times("\"xyz\"") == 1 && times("\"75be3722f62cb67e0\"") == 1 && times("\"0x75\"") == 1 && times("are skipped") == 1);
    } else {
        fs = "00 01 02 03 04 05 06 07 08 09 0a 0b 0c 0d 0e 0f 75";
        CHECK(!vksk_draw(NULL, a) && vksk_draw(NULL, shader(0x0f00000000000000ull)) && times("more than 16") == 1 && times("are skipped") == 16);
    }
    puts("ok");
    return 0;
}
