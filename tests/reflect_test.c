// What a translated shader reads and writes (runtime/gfx_reflect.c): small texts and modules whose answers are known, and
// the same ones cut off or damaged, which must not be taken.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gfx_reflect.h"

#define CHECK(x) ((x) ? (void)0 : (printf("line %d, step %d: %s\n", __LINE__, step, #x), fflush(stdout), exit(1)))
static int step;
static GfxReflection r;

static uint32_t mod[400];
static uint64_t n_mod;
static void op(int code, int len, ...) {
    __builtin_va_list a;
    __builtin_va_start(a, len);
    mod[n_mod++] = (uint32_t)len << 16 | (uint32_t)code;
    for (int i = 1; i < len; i++) mod[n_mod++] = __builtin_va_arg(a, uint32_t);
    __builtin_va_end(a);
}
static void begin(uint32_t bound) { n_mod = 5, mod[0] = 0x07230203, mod[1] = 0x10300, mod[2] = 0, mod[3] = bound, mod[4] = 0; }
static int read(const char *text) { gfxre_free(&r); return gfxre_read(&r, mod, n_mod, text, strlen(text)); }

int main(void) {
    step = 1;                           // formats
    CHECK(!gfxre_format(0) && !gfxre_format(40) && !gfxre_format(-1));
    static const struct { int code; const char *name; } known[] = {{1, "R8Unorm"}, {5, "R16Float"}, {10, "R32Float"}, {11, "R32Uint"}, {17, "R16G16Float"}, {25, "R8G8B8A8Unorm"},
                                                                   {29, "R16G16B16A16Float"}, {34, "R32G32B32A32Float"}, {37, "R10G10B10A2Unorm"}, {39, "R11G11B10Float"}};
    for (int i = 0; i < 10; i++) CHECK(!strcmp(gfxre_format(known[i].code), known[i].name));

    step = 2;                           // a text with everything
    begin(10);
    static const char all[] = "\n{ \"key\": \"a\\\"}\\\\\", \"stage\" : \"ps\",\"notes\":[\"x]\", {\"cbufs\":[1]}, [] , null,true,-1.5E+3],"
        "\"cbufs\":[{\"binding\":3,\"slot\":4,\"handle\":7},{\"binding\":70000,\"more\":{\"slot\":9}}],"
        "\"sbufs\":[{\"slot\":2,\"binding\":5,\"cb_slot\":1,\"cb_offset\":160,\"flags\":1},{}],"
        "\"textures\":[{\"binding\":1,\"type\":259,\"format\":\"R32Float\",\"flags\":8,\"cbuf_slot\":2,\"handle\":8,\"array\":3,\"separate\":false},"
        "{\"handle\":7,\"cbuf_slot\":null},{\"handle\":71},{\"handle\":72},{\"handle\":8,\"cbuf_slot\":1},{\"handle\":16474,\"separate\":true},{\"handle\":89,\"separate\":true},{\"handle\":345,\"separate\":true},{\"handle\":346,\"separate\":true}],"
        "\"images\":[{\"handle\":72,\"format\":\"R11G11B10Float\"},{\"handle\":89,\"format\":\"Unknown\"},{\"handle\":71},{\"handle\":90,\"format\":null}],"
        "\"mvprev_banks\": 4294967295 ,\"tex_queried\":[0,31,33,-3,\"5\"],\"img_queried\":[ 4 ],\"frag_out_map\":0}\r\n\t ";
    CHECK(read(all) && r.stage == GFX_STAGE_FS && r.n[0] == 2 && r.n[1] == 2 && r.n[2] == 9 && r.n[3] == 4);
    const GfxShaderRes *u = r.res[GFX_RES_UBO], *s = r.res[GFX_RES_SSBO], *t = r.res[GFX_RES_TEX], *m = r.res[GFX_RES_IMG];
    CHECK(u[0].binding == 3 && u[0].slot == 4 && u[0].count == 1 && !u[0].cbuf_slot && !u[0].handle && u[1].binding == 4464 && u[1].slot == -1);
    CHECK(s[0].slot == 2 && s[0].binding == 5 && s[0].cbuf_slot == 1 && s[0].handle == 160 && s[0].flags == 1 && s[0].count == 1 && s[1].slot == -1 && s[1].cbuf_slot == -1 && !s[1].flags);
    CHECK(t[0].binding == 1 && t[0].type == 259 && t[0].format == 10 && t[0].flags == 8 && t[0].cbuf_slot == 2 && t[0].handle == 8 && t[0].count == 3 && !t[0].separate && t[0].slot == 0);
    static const int slots[] = {0, -1, 31, -1, -1, 0, -1, 127, -1};
    for (int i = 0; i < 9; i++) CHECK(t[i].slot == slots[i] && t[i].count == (i ? 1 : 3) && t[i].separate == (i > 4) && (i == 0 || i == 4 || t[i].cbuf_slot == -1));
    CHECK(t[5].handle == 16474 && m[0].slot == 0 && m[0].format == 39 && m[1].slot == 8 && !m[1].format && m[2].slot == -1 && m[3].slot == -1);
    CHECK(r.use.slots == (1u | 1u << 31 | 1u << 4) && !r.use.attrs && r.mvprev_banks != 0);
    CHECK(r.local[0] == 1 && r.local[1] == 1 && r.local[2] == 1);

    step = 3;                           // cut off, or with zeros in it, at every place
    size_t n = strlen(all);
    char *cut = malloc(n + 1);
    for (size_t i = 0; i < n; i++) {
        memcpy(cut, all, n + 1), cut[i] = 0;
        CHECK(!gfxre_read(&r, mod, n_mod, cut, n) && !r.res[0] && !r.res[3] && !r.n[2]);
        CHECK(gfxre_read(&r, mod, n_mod, cut, i) == (i >= n - 4)), gfxre_free(&r);       // spaces at the end may go
    }
    free(cut);
    static const char *const wrong[] = {"", " ", "[]", "{}", "{\"stage\":\"gs\"}", "{\"stage\":1}", "{\"stage\":\"vs\"", "{\"stage\":\"vs\"}}", "{\"stage\":\"vs\",}", "{\"stage\" \"vs\"}", "{\"stage\":\"vs\" \"a\":1}",
        "{\"stage\":\"vs\",\"a\":}", "{\"stage\":\"vs\",\"a\":[1 2]}", "{\"stage\":\"vs\",\"a\":[1,]}", "{\"stage\":\"vs\",\"a\":[1}}", "{\"stage\":\"vs\",\"cbufs\":[1]}", "{\"stage\":\"vs\",\"cbufs\":{}}", "{\"stage\":\"vs\",\"a\":\"x}",
        "{\"stage\":\"vs\",\"a\":\"x\\", "{\"stage\":\"vs\",a:1}", "{,\"stage\":\"vs\"}", "x{\"stage\":\"vs\"}", "{\"stage\":\"vs\",\"a\":#}", "{\"stage\":\"vs\"} x",
        "{\"stage\":\"vs\",\"a\":[[[[[[[[[[[[[[[[[[[[[[[[[1]]]]]]]]]]]]]]]]]]]]]]]]]}"};
    for (size_t i = 0; i < sizeof wrong / sizeof *wrong; i++) step = 100 + (int)i, CHECK(!read(wrong[i]));
    CHECK(read("{\"stage\":\"vs\"}") && r.stage == GFX_STAGE_VS && read("{\"stage\":\"cs\",\"cbufs\":[]}") && r.stage == GFX_STAGE_CS && !r.n[0]);

    step = 4;                           // many of a kind
    char many[20000] = "{\"stage\":\"cs\",\"images\":[";
    for (int i = 0; i < 300; i++) sprintf(many + strlen(many), "%s{\"binding\":%d}", i ? "," : "", i);
    strcat(many, "]}"), CHECK(read(many) && r.n[3] == 300);
    for (int i = 0; i < 300; i++) CHECK(r.res[3][i].binding == i);

    step = 5;                           // the module
    begin(100);
    op(16, 6, 1, 17, 8, 4, 2), op(16, 3, 1, 7), op(16, 6, 1, 18, 9, 9, 9), op(16, 3, 1, 17);
    op(71, 4, 20, 30, 0), op(71, 4, 21, 30, 31), op(71, 4, 21, 31, 2), op(71, 4, 22, 30, 36), op(71, 4, 23, 30, 5), op(71, 4, 24, 30, 6), op(71, 4, 25, 30, 7), op(71, 4, 26, 30, 9), op(71, 4, 27, 11, 0), op(71, 4, 28, 30, 8);
    op(21, 4, 1, 32, 1), op(21, 4, 2, 32, 0), op(22, 3, 3, 32), op(23, 4, 4, 3, 4), op(23, 4, 5, 1, 2), op(28, 4, 6, 5, 90), op(30, 3, 7, 4);
    op(32, 4, 11, 1, 4), op(32, 4, 12, 3, 2), op(32, 4, 13, 1, 6), op(32, 4, 14, 3, 7), op(32, 4, 15, 2, 3), op(32, 4, 16, 1, 1);
    op(59, 4, 11, 20, 1), op(59, 4, 12, 21, 3), op(59, 4, 11, 22, 1), op(59, 4, 13, 23, 1), op(59, 4, 14, 24, 3), op(59, 4, 15, 25, 2), op(59, 4, 16, 26, 1), op(59, 4, 11, 27, 1), op(59, 5, 12, 28, 3, 50);
    static const char vs[] = "{\"stage\":\"vs\"}", fs[] = "{\"stage\":\"ps\"}", cs[] = "{\"stage\":\"cs\"}";
    CHECK(read(vs) && r.in_mask == (1u | 1u << 5 | 1u << 9) && r.out_mask == (1u << 31 | 1u << 6 | 1u << 8));
#define IO(x, t, c, p) (x.type == t && x.comps == c && x.packed == p)
    CHECK(IO(r.in[0], GFX_TYPE_FLOAT, 4, 0) && IO(r.in[5], GFX_TYPE_SINT, 2, 0) && IO(r.in[9], GFX_TYPE_SINT, 1, 0) && IO(r.out[31], GFX_TYPE_UINT, 1, 1) && IO(r.out[6], 0, 4, 0) && IO(r.out[8], GFX_TYPE_UINT, 1, 0));
    CHECK(r.local[0] == 8 && r.local[1] == 4 && r.local[2] == 2 && r.use.attrs == r.in_mask && !r.use.fouts);
    CHECK(read(fs) && !r.use.attrs && r.use.fouts == 1u << 6 && read(cs) && !r.use.attrs && !r.use.fouts);

    step = 6;                           // modules that are not whole
    for (uint64_t i = 0, whole = n_mod, start = 5; i <= whole; i++) {
        n_mod = i, start = 5;
        while (start < i) start += mod[start] >> 16;
        CHECK(read(vs) == (start == i && i >= 5));
    }
    mod[5] = 0, CHECK(!read(vs)), begin(10), mod[0]++, CHECK(!read(vs)), mod[0]--, CHECK(read(vs));
    for (int i = 5; i < 20; i++) mod[i] = 0;
    n_mod = 20, CHECK(!read(vs));

    step = 7;                           // ids past the end of what a table holds
    begin(4000000), op(71, 4, 3000000, 30, 1), op(21, 4, 2000000, 32, 1), op(23, 4, 4, 2000000, 3), op(32, 4, 5, 1, 4), op(32, 4, 2500000, 1, 4), op(71, 4, 8, 30, 2), op(71, 4, 9, 30, 3);
    op(59, 4, 5, 8, 1), op(59, 4, 5, 3000000, 1), op(59, 4, 2500000, 9, 1);
    CHECK(read(vs) && r.in_mask == 4 && IO(r.in[2], 0, 3, 0));
    begin(5), op(71, 4, 4, 30, 1), op(32, 4, 3, 1, 200), op(59, 4, 3, 4, 1), op(71, 4, 5, 30, 1), op(59, 4, 3, 5, 1), op(59, 1), op(71, 2, 4), CHECK(read(vs) && r.in_mask == 2 && IO(r.in[1], 0, 4, 0));
    gfxre_free(&r), gfxre_free(&r), CHECK(!r.res[0]);
    printf("ok\n");
    return 0;
}
