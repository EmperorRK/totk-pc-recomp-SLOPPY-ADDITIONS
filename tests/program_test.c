// The names of shaders (runtime/gfx_program.c) against the same bytes put together plainly and hashed in one; which answers
// count; the uses, from memory, from the files read at the start and from single files; and requests that are kept.
// With a folder that has totk_xlate.exe and shader-cache in it: that the names of all shaders in there come out again.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gfx_store.h"
#include "host.h"
#include "platform/platform.h"

static int file_reads;
static uint8_t *t_read(int kind, const uint8_t name[32], int where, uint64_t *size) { return plat_inc32(&file_reads), gfxst_read(kind, name, where, size); }
#define gfxst_read t_read
#include "gfx_program.c"
#undef gfxst_read

#define CHECK(x) ((x) ? (void)0 : (printf("line %d, step %d: %s\n", __LINE__, step, #x), fflush(stdout), exit(1)))
static int step;
int vk_memx_mode = 1;
void vk_memx_bad(const char *f, int l, size_t n) { (void)f, (void)l, (void)n; }
void rt_log(const char *f, ...) { (void)f; }
static const char *own_id;
const char *cfg_get(const char *name) { CHECK(!strcmp(name, "TOTK_XLATE_ID")); return own_id; }

static uint8_t buf[70000], *at;
static void add(const void *p, size_t n) { memcpy(at, p, n), at += n; }
static void add32(uint32_t v) { add(&v, 4); }
static void done(uint8_t out[32]) { sha256(buf, (size_t)(at - buf), out), at = buf; }
static int hashes(const uint8_t is[32]) { uint8_t want[32]; done(want); return !memcmp(is, want, 32); }

static int wait_read(void) {
    for (int i = 0; i < 2000 && !__atomic_load_n(&all_read, __ATOMIC_ACQUIRE); i++) plat_sleep_ms(5);
    return all_read;
}

static int real(const char *dir) {      // written on a device that wants storage buffers aligned to 16 bytes
    char path[700];
    size_t n, same = 0, used = 0, there = 0;
    snprintf(path, sizeof path, "%s/shader-cache", dir), gfxst_open(path);
    snprintf(path, sizeof path, "%s/totk_xlate.exe", dir), gfxpr_open(path);
    CHECK(wait_read()), gfxpr_host(&(GfxHost){.float64 = 1, .sbuf_align = 16, .subgroup = {32, 32, 32}});
    uint8_t (*id)[32] = gfxst_names(GFXST_INPUTS, &n), out[32];
    for (size_t i = 0; i < n; i++) {
        GfxProgram p;
        GfxShaderAnswers a;
        GfxUse u;
        uint8_t *f = gfxpr_kept(id[i], &p, &a);
        CHECK(f);
        if (gfxpr_use(p.hash, &u)) used++, gfxpr_input_id(&p, &a, &u, out), same += !memcmp(out, id[i], 32);
        free(f);
        gfxpr_key(id[i], out), there += gfxst_has(GFXST_SPIRV, out) && gfxst_has(GFXST_REFLECTION, out);
    }
    printf("%zu requests, the use of %zu known, %zu named as before, %zu with their shader\n", n, used, same, there);
    return n && used == n && same == n && there == n ? 0 : 1;
}

int main(int argc, char **argv) {
    if (argc > 1) return real(argv[1]);
    static uint8_t control[GFXPR_CONTROL], code[5000], other[5000];
    char dir[600], exe[700], id_file[700], cache[700], hex[80], path[1200];
    uint8_t out[32], t[32], e[GFXPR_ANSWERS], e2[GFXPR_ANSWERS];
    at = buf;
    snprintf(dir, sizeof dir, "%s/program_test_%u", getenv("TEMP") ? getenv("TEMP") : "/tmp", (unsigned)plat_now_ns());
    plat_file_mkdir_p(dir);
    snprintf(exe, sizeof exe, "%s/x.y.exe", dir), snprintf(id_file, sizeof id_file, "%s/x.y.id", dir), snprintf(cache, sizeof cache, "%s/cache", dir);
    for (size_t i = 0; i < sizeof code; i++) code[i] = (uint8_t)(i * 31 >> 3), other[i] = (uint8_t)(i * 77 >> 4);
    for (size_t i = 0; i < sizeof control; i++) control[i] = (uint8_t)(i * 13 >> 2);

    step = 1;                           // who translates
    gfxpr_open(exe), memset(t, 0, 32), CHECK(!memcmp(translator, t, 32) && !all_read);
    plat_file_write(exe, "exe", 3), gfxpr_open(exe), sha256("exe", 3, t), CHECK(!memcmp(translator, t, 32));
    sha256("any", 3, t), gfxst_hex(t, hex), strcat(hex, " \r\n\t");
    plat_file_write(id_file, hex, 68), gfxpr_open(exe), CHECK(!memcmp(translator, t, 32));
    hex[66] = 'x', plat_file_write(id_file, hex, 68), gfxpr_open(exe), sha256("exe", 3, t), CHECK(!memcmp(translator, t, 32));
    plat_file_write(id_file, hex, 63), gfxpr_open(exe), CHECK(!memcmp(translator, t, 32));
    sha256("own", 3, t), gfxst_hex(t, hex), own_id = hex, gfxpr_open(exe), CHECK(!memcmp(translator, t, 32));
    own_id = "words", sha256("words", 5, t), gfxpr_open(exe), CHECK(!memcmp(translator, t, 32));
    strcat(hex, "0"), own_id = hex, sha256(hex, 65, t), gfxpr_open(exe), CHECK(!memcmp(translator, t, 32));
    own_id = "", sha256("exe", 3, t), gfxpr_open(exe), CHECK(!memcmp(translator, t, 32));
    snprintf(path, sizeof path, "%s/a.b", dir), plat_file_mkdir_p(path), strcat(path, "/x"), plat_file_write(path, "bare", 4);
    gfxpr_open(path), sha256("bare", 4, t), CHECK(!memcmp(translator, t, 32));
    gfxst_hex(t, hex), hex[0] ^= 1, strcat(path, ".id"), plat_file_write(path, hex, 64), path[strlen(path) - 3] = 0;
    gfxpr_open(path), t[0] ^= 0x10, CHECK(!memcmp(translator, t, 32));

    snprintf(path, sizeof path, "%s/none.exe", dir), gfxpr_open(path), memset(t, 0, 32), CHECK(!memcmp(translator, t, 32));

    step = 2;                           // for what device
    static const struct { GfxHost h; const char *text; } host[] = {
        {{1, 0, 0, {32, 32, 32}, 0}, NULL}, {{0, 0, 0, {32, 32, 32}, 0}, "TKHO f64=0 sbuf=0 sg=32,32,32"}, {{1, 1, 0, {32, 32, 32}, 0}, "TKHO f64=1 sbuf=0 sg=32,32,32 zero_locals"},
        {{1, 0, 16, {32, 32, 32}, 0}, "TKHO f64=1 sbuf=16 sg=32,32,32"}, {{1, 0, 0, {16, 32, 32}, 0}, "TKHO f64=1 sbuf=0 sg=16,32,32"}, {{1, 0, 0, {32, 64, 32}, 0}, "TKHO f64=1 sbuf=0 sg=32,64,32"},
        {{1, 0, 0, {32, 32, 8}, 0}, "TKHO f64=1 sbuf=0 sg=32,32,8"}, {{1, 0, 0, {32, 32, 32}, 8}, "TKHO f64=1 sbuf=0 sg=32,32,32 gather=8"},
        {{0, 1, 4096, {128, 128, 128}, 9}, "TKHO f64=0 sbuf=4096 sg=128,128,128 gather=9 zero_locals"}};
    for (int i = 0; i < 9; i++) {
        memcpy(t, translator, 32), gfxpr_host(&host[i].h);
        if (host[i].text) add(t, 32), add(host[i].text, strlen(host[i].text)), done(t);
        CHECK(!memcmp(translator, t, 32));
    }

    step = 3;                           // programs
    GfxProgram p, q;
    static const struct { int stage; uint32_t c1, length; uint64_t size; int ok; } prog[] = {
        {GFX_STAGE_VS, 100, 200, 200, 1}, {GFX_STAGE_FS, 0x30, 0x31, 5000, 1}, {GFX_STAGE_CS, 1, 1, 1, 1}, {GFX_STAGE_CS, 0, 40, 40, 1}, {GFX_STAGE_VS, 5000, 5000, 5000, 1}, {GFX_STAGE_FS, 700, 3000, 3001, 1},
        {GFX_STAGE_GS, 100, 200, 200, 0}, {-1, 100, 200, 200, 0}, {GFX_STAGE_VS, 100, 200, 199, 0}, {GFX_STAGE_VS, 201, 200, 200, 0}, {GFX_STAGE_FS, 0, 0x30, 200, 0}, {GFX_STAGE_CS, 0, 0, 200, 0}};
    for (int i = 0; i < 12; i++) {
        memcpy(control + 0x700, &prog[i].c1, 4), memcpy(control + 0x704, &prog[i].length, 4);
        CHECK((gfxpr_make(&p, prog[i].stage, control, code, prog[i].size, NULL) == NULL) == prog[i].ok);
        CHECK(gfxpr_make(&q, prog[i].stage, control, NULL, prog[i].size, NULL));
        if (!prog[i].ok) continue;
        CHECK(p.stage == prog[i].stage && p.length == prog[i].length && p.c1_len == prog[i].length - prog[i].c1 && p.control == control && p.code == code && p.c1 == code + prog[i].c1);
        uint64_t length = p.length;
        for (int k = 0; k < 2; k++) {
            add32((uint32_t)p.stage), add(control, sizeof control), add(&length, 8), add(code, p.length), add32(p.c1_len), add(k ? other : p.c1, p.c1_len);
            CHECK(hashes(k ? q.hash : p.hash)), CHECK(!gfxpr_make(&q, prog[i].stage, control, code, prog[i].size, other) && q.c1 == other);
        }
    }

    step = 4;                           // answers: where each lies, and which count
    GfxShaderAnswers a = {0}, b;
    for (int i = 0; i < 32; i++) a.tex_type[i] = (uint8_t)(1 + i), a.img_type[i] = (uint8_t)(40 + i), a.img_format[i] = (uint8_t)(80 + i), a.attr_type[i] = (uint8_t)(120 + i);
    for (int i = 0; i < 8; i++) a.frag_out_type[i] = (uint8_t)(160 + i);
    a.local[0] = 0x1234, a.local[1] = 0x5678, a.local[2] = 0x9abc, a.shared_bytes = 0x11223344, a.depth_minus_w = 1, a.mvprev = 1;
    gfxpr_pack(&a, e);
    for (int i = 0; i < 136; i++) CHECK(e[i] == (i < 128 ? 1 + i % 32 + i / 32 * 40 - (i / 32 ? 1 : 0) : 160 + i - 128));
    CHECK(!memcmp(e + 136, "\x34\x12\x78\x56\xbc\x9a\x44\x33\x22\x11\x81", 11));
    memset(&b, 0xff, sizeof b), gfxpr_unpack(e, &b), CHECK(!memcmp(&a, &b, sizeof a));
    b.mvprev = 0, gfxpr_pack(&b, e2), CHECK(e2[146] == 1), gfxpr_unpack(e2, &a), CHECK(!a.mvprev && a.depth_minus_w == 1), a.mvprev = 1;
    gfxpr_pack(NULL, e2);
    for (int i = 0; i < 147; i++) CHECK(!e2[i]);
    uint32_t dice = 1;
    for (int r = 0; r < 200; r++) {
        dice = dice * 1664525 + 1013904223;
        GfxUse u = {r ? dice : 0, dice * 77, (dice >> 9 & 255) | (r & 1 ? 0xff00 : 0)};
        memcpy(e2, e, sizeof e);
        for (int i = 0; i < 136; i++)
            if (!((i < 96 ? u.slots : i < 128 ? u.attrs : u.fouts) >> i % 32 & 1)) e2[i] = 0;
        e2[146] = 0x80;
        gfxpr_input_id(&p, &a, &u, out), add("TKSI", 4), add32(1), add(p.hash, 32), add(e2, 147), CHECK(hashes(out));
    }
    gfxpr_key(p.hash, out), add("TKSK", 4), add32(4), add(translator, 32), add(p.hash, 32), CHECK(hashes(out));
    gfxpr_working_key(&p, &a, out), add("TKSP", 4), add32(4), add(translator, 32), add(p.hash, 32), add(e, 147), CHECK(hashes(out));

    step = 5;                           // uses
    GfxUse u = {1, 2, 3}, v;
    uint8_t h[32] = {5};
    gfxst_open(cache), own_id = "t";
    CHECK(!gfxpr_use(h, &v) && file_reads == 1 && !gfxpr_use(h, &v) && file_reads == 1);
    gfxpr_use_is(h, &u, 0), CHECK(gfxpr_use(h, &v) && v.slots == 1 && v.attrs == 2 && v.fouts == 3 && file_reads == 1);
    gfxpr_forget(), CHECK(!gfxpr_use(h, &v) && file_reads == 2);
    for (int i = 0; i < 300; i++) h[0] = (uint8_t)i, h[1] = (uint8_t)(i >> 8), u.slots = (uint32_t)i, gfxpr_use_is(h, &u, 1);
    u.slots = 1000, h[0] = 7, h[1] = 0, gfxpr_use_is(h, &u, 1), u.slots = 1001, gfxpr_use_is(h, &u, 0), CHECK(gfxpr_use(h, &v) && v.slots == 1001);
    use_name(h, out), add("TKSU", 4), add(translator, 32), add(h, 32), CHECK(hashes(out));
    uint64_t size;
    uint8_t *f = gfxst_read(GFXST_USE, out, 3, &size);
    CHECK(size == 20 && !memcmp(f, "TKUM\1\0\0\0\xe8\3\0\0\2\0\0\0\3\0\0\0", 20)), free(f);
    memcpy(t, "TKUM\1\0\0\0\xe8\3\0\0\2\0\0\0\3\0\0\0", 20);
    for (int i = 0; i < 3; i++) t[i == 2 ? 30 : i * 4]++, h[0] = (uint8_t)(20 + i), use_name(h, out), gfxst_write(GFXST_USE, out, t, i == 2 ? 19 : 20), t[i == 2 ? 30 : i * 4]--;    // three bad ones
    for (int whole = 0; whole < 2; whole++) {
        gfxpr_forget(), file_reads = 0;
        if (whole) read_uses(NULL), CHECK(all_read && by_name.n == 297);
        for (int i = 0; i < 310; i++) {
            int is = i < 300 && (i < 20 || i > 22);
            h[0] = (uint8_t)i, h[1] = (uint8_t)(i >> 8), memset(&v, 0, sizeof v);
            CHECK(gfxpr_use(h, &v) == is && (!is || (v.slots == (i == 7 ? 1000u : (uint32_t)i) && v.fouts == 3)) && file_reads == (whole ? 0 : i + 1));
            CHECK(gfxpr_use(h, &v) == is && file_reads == (whole ? 0 : i + 1));
        }
    }
    for (int i = 300; i < 303; i++) h[0] = (uint8_t)i, h[1] = 1, gfxpr_use_is(h, &u, 1), CHECK(gfxpr_use(h, &v));
    gfxpr_forget(), h[0] = (uint8_t)300, CHECK(gfxpr_use(h, &v) && v.slots == 1001);
    own_id = "t", gfxpr_open(exe), CHECK(wait_read());

    step = 6;                           // kept requests
    static const uint32_t c1 = 900, length = 1000;
    memcpy(control + 0x700, &c1, 4), memcpy(control + 0x704, &length, 4);
    for (int k = 0; k < 3; k++) {
        const GfxShaderAnswers *with = k ? &a : NULL;
        memset(h, 50 + k, 32), CHECK(!gfxpr_kept(h, &q, &b));
        CHECK(!gfxpr_make(&p, k ? GFX_STAGE_FS : GFX_STAGE_CS, control, code, sizeof code, k == 2 ? other : NULL) && gfxpr_keep(h, &p, with));
        f = gfxst_read(GFXST_INPUTS, h, 3, &size);
        uint32_t head[5];
        memcpy(head, f + 4, 20), CHECK(!memcmp(f, "TKSI", 4) && head[0] == 1 && head[1] == (uint32_t)p.stage && head[2] == 1000 && head[3] == 100 && head[4] == sizeof a);
        CHECK(size == 24 + sizeof a + 0x880 + 1100 && !memcmp(f + 24 + sizeof a, control, 0x880) && !memcmp(f + 24 + sizeof a + 0x880, code, 1000) && !memcmp(f + size - 100, p.c1, 100));
        CHECK((memset(&b, 0, sizeof b), !memcmp(f + 24, with ? with : &b, sizeof a)));
        uint8_t *kept = gfxpr_kept(h, &q, &b);
        CHECK(kept && !memcmp(q.hash, p.hash, 32) && !memcmp(q.c1, p.c1, 100) && !memcmp(&b, f + 24, sizeof b) && q.code > kept), free(kept);
        gfxst_path(GFXST_INPUTS, h, path, sizeof path);
        CHECK(plat_file_write(path, "?", 1) && gfxpr_keep(h, &p, with) && plat_file_size(path) == 1);      // one that is there stays
        for (int i = 0; i < 24; i += 4) f[i]++, plat_file_write(path, f, size), f[i]--, CHECK(!gfxpr_kept(h, &q, &b) || i == 8);
        for (uint64_t n = 0; n < size; n += 101) plat_file_write(path, f, n), CHECK(!gfxpr_kept(h, &q, &b));
        for (int i = 0; i < 2; i++) f[12] = (uint8_t)(f[12] + (i ? 2 : -1)), f[16] = (uint8_t)(f[16] + (i ? -2 : 1)), plat_file_write(path, f, size), CHECK(!gfxpr_kept(h, &q, &b));
        plat_file_delete(path), free(f);
    }
    printf("ok\n");
    return 0;
}
