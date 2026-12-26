// The translator's processes (runtime/gfx_translator.c), with made-up ones: how many run at once, that each request gets
// its own answer however it is cut into pieces, what happens when one ends or cannot be started; and what is asked.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "platform/platform.h"

struct PlatChild { char out[70000]; size_t n, at; int busy; };
static int32_t alive, most_alive, started, stopped, writes, fail_start, dies, piece = 1 << 20, waits;
#define CHECK(x) ((x) ? (void)0 : (printf("line %d, step %d: %s\n", __LINE__, step, #x), fflush(stdout), exit(1)))
static int step;
static const char *me;
static PlatChild *t_start(const char *exe, const char *arg, uint32_t *err) {
    CHECK(!strcmp(exe, me) && !strcmp(arg, "--serve"));
    if (fail_start) return *err = 5, NULL;
    int32_t n = plat_inc32(&alive);
    if (n > most_alive) most_alive = n;
    plat_inc32(&started);
    return calloc(1, sizeof(PlatChild));
}
static int t_write(PlatChild *c, const void *p, size_t n) {     // answers "ok <line>", with \r as Windows does
    plat_inc32(&writes);
    if (dies == 1) return 0;
    if (n == 1 && *(const char *)p == '\n') return memcpy(c->out + c->n, "\r\n", 2), c->n += 2, 1;
    CHECK(c->at == c->n && !plat_xchg32(&c->busy, 1)), c->at = 0;
    if (waits) plat_sleep_ms(1);
    memcpy(c->out, "ok ", 3), memcpy(c->out + 3, p, n), c->n = 3 + n;
    return 1;
}
static long t_read(PlatChild *c, void *to, size_t cap) {
    if (dies == 2 || c->at == c->n) return 0;
    size_t n = c->n - c->at;
    if (n > cap) n = cap;
    if (n > (size_t)piece) n = (size_t)piece;
    memcpy(to, c->out + c->at, n);
    if ((c->at += n) == c->n) plat_xchg32(&c->busy, 0);
    return (long)n;
}
static void t_stop(PlatChild *c) { plat_dec32(&alive), plat_inc32(&stopped); if (dies > 0) dies = 0; free(c); }
#define plat_child_start t_start
#define plat_child_write t_write
#define plat_child_read t_read
#define plat_child_stop t_stop
#include "gfx_translator.c"

void rt_log(const char *f, ...) { (void)f; }
uint64_t perf_begin(void) { return 9; }
void perf_end(int kind, uint64_t at) { CHECK(kind == PERF_XLATE && at == 9); }
static const char *procs;
const char *cfg_get(const char *name) { CHECK(!strcmp(name, "TOTK_XLATE_PROCS")); return procs; }

static void many(void *arg) {
    char line[60], reply[80], want[80];
    for (int i = 0; i < 40; i++) {
        snprintf(line, sizeof line, "%d of %d", i, (int)(intptr_t)arg), snprintf(want, sizeof want, "ok %s", line);
        CHECK(gfxtr_ask(line, reply, sizeof reply) && !strcmp(reply, want));
    }
}
static void crowd(void) {
    PlatThread *t[12];
    most_alive = alive;
    for (int i = 0; i < 12; i++) t[i] = plat_thread_new(many, (void *)(intptr_t)i, "t");
    for (int i = 0; i < 12; i++) plat_thread_join(t[i]);
}

int main(int argc, char **argv) {
    (void)argc, me = argv[0];
    char reply[100], *q;
    step = 1;                           // none there
    CHECK(!gfxtr_ask("x", reply, sizeof reply) && !n_all && !n_idle);
    gfxtr_open("no/such/translator_test"), CHECK(!gfxtr_ask("x", reply, sizeof reply) && !started && !gfxtr_asked());
    gfxtr_open(argv[0]), fail_start = 1, CHECK(!gfxtr_ask("x", reply, sizeof reply) && !n_all), fail_start = 0;

    step = 2;                           // answers, whole and in pieces, longer than there is room for
    for (piece = 1; piece < 40; piece++) CHECK(gfxtr_ask("hello", reply, sizeof reply) && !strcmp(reply, "ok hello"));
    CHECK(started == 1 && alive == 1 && gfxtr_asked() == 39 && n_all == 1 && n_idle == 1);
    static char big[60001];
    memset(big, 'b', 60000), piece = 1 << 20;
    CHECK(gfxtr_ask(big, reply, sizeof reply) && strlen(reply) == 99 && !strncmp(reply, "ok bbb", 6) && gfxtr_ask("next", reply, sizeof reply) && !strcmp(reply, "ok next"));
    CHECK(gfxtr_ask("", reply, sizeof reply) && !strcmp(reply, "ok "));

    step = 3;                           // one that ends is replaced, once
    for (int how = 1; how < 3; how++) {
        int s = started;
        dies = how, CHECK(gfxtr_ask("again", reply, sizeof reply) && !strcmp(reply, "ok again") && started == s + 1 && alive == 1);
    }
    dies = -1, piece = 0, started = 0;  // reads nothing for ever
    CHECK(!gfxtr_ask("x", reply, sizeof reply) && started == 1 && !alive && !n_all && !n_idle), dies = 0, piece = 1 << 20;

    step = 4;                           // how many
    static const struct { const char *s; int n; } set[] = {{NULL, 2}, {"", 2}, {"0", 1}, {"-3", 1}, {"5", 5}, {"32", 32}, {"99", 32}};
    for (int i = 0; i < 7; i++) procs = set[i].s, CHECK(gfxtr_most() == set[i].n);
    procs = NULL, waits = 1, crowd(), CHECK(most_alive == 2 && alive == 2 && n_all == 2 && n_idle == 2);
    gfxtr_limit(7), crowd(), CHECK(most_alive == 7 && alive == n_all && n_idle == n_all);
    gfxtr_limit(3), CHECK(alive == 3 && n_idle == 3), gfxtr_limit(-1), CHECK(alive == 1);
    gfxtr_limit(100), CHECK(limit == 32), crowd(), CHECK(most_alive > 7);
    PlatThread *t[4];                   // lowered while they work
    for (int i = 0; i < 4; i++) t[i] = plat_thread_new(many, (void *)(intptr_t)i, "t");
    plat_sleep_ms(5), gfxtr_limit(0);
    for (int i = 0; i < 4; i++) plat_thread_join(t[i]);
    CHECK(alive <= 2 && alive == n_all && n_idle == n_all);

    step = 5;                           // requests
    static uint8_t control[GFXPR_CONTROL], key[32] = {0xab, 1}, c1[3] = {0, 0x9f, 255};
    GfxProgram p = {.stage = GFX_STAGE_VS, .c1_len = 3, .control = control, .c1 = c1};
    GfxShaderAnswers a = {0};
#define KEY "ab01000000000000000000000000000000000000000000000000000000000000"
#define IS(p, a, text) (q = gfxtr_request(p, a, key, "D:\\a \"b\"/x.code", "o"), strcmp(q, text) ? puts(q), 0 : (free(q), 1))
#define HEAD(s) "{\"job\":{\"key\":\"" KEY "\",\"stage\":\"" s "\",\"debug\":false,\"code\":\"D:\\\\a \\\"b\\\"/x.code\",\"c1\":\"009fff\""
#define TAIL "},\"out\":\"o\"}"
    control[0x718] = 1, control[0x748] = 8, control[0x74c] = 4, control[0x750] = 1;
    CHECK(IS(&p, NULL, HEAD("vs") TAIL));
#define NONE ",\"tex\":{},\"img\":{},\"attr\":{},\"fout\":{},\"shared\":0"
    CHECK(IS(&p, &a, HEAD("vs") NONE TAIL));
    a.mvprev = 1, CHECK(IS(&p, &a, HEAD("vs") NONE ",\"mvprev\":true" TAIL)), p.stage = GFX_STAGE_FS, CHECK(IS(&p, &a, HEAD("ps") NONE ",\"early_fragment_tests\":true" TAIL));
    control[0x718] = 2, CHECK(IS(&p, NULL, HEAD("ps") TAIL)), p.stage = GFX_STAGE_CS, control[0x718] = 1;
    CHECK(IS(&p, NULL, HEAD("cs") ",\"local\":[8,4,1]" TAIL) && IS(&p, &a, HEAD("cs") NONE ",\"local\":[8,4,1]" TAIL));
    a = (GfxShaderAnswers){.tex_type = {1, 0, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11}, .img_type = {[1] = 4, [30] = 8, [31] = 200}, .img_format = {[1] = 10, [30] = 77}, .attr_type = {[3] = 1, [31] = 2},
                           .frag_out_type = {2, 0, 0, 0, 0, 0, 0, 1}, .local = {0, 6, 0}, .shared_bytes = 4000000000u};
    CHECK(IS(&p, &a, HEAD("cs") ",\"tex\":{\"0\":\"1d\",\"2\":\"1darray\",\"3\":\"buffer\",\"4\":\"2d\",\"5\":\"2darray\",\"6\":\"2dms\",\"7\":\"2dmsarray\",\"8\":\"3d\",\"9\":\"cube\",\"10\":\"cubearray\"},"
        "\"img\":{\"1\":{\"type\":\"2d\",\"fmt\":\"R32Float\"},\"30\":{\"type\":\"3d\",\"fmt\":\"R8G8B8A8Unorm\"}},\"attr\":{\"3\":\"sint\",\"31\":\"uint\"},\"fout\":{\"0\":\"uint\",\"7\":\"sint\"},\"shared\":4000000000,\"local\":[0,6,0]" TAIL));
    gfxtr_host(&(GfxHost){0, 1, 16, {64, 128, 8}, 9});
#define HOST(g) ",\"softfloat64\":true,\"sbuf_align\":16,\"subgroup\":" g ",\"gather_bias\":9,\"zero_locals\":true"
    p.stage = GFX_STAGE_VS, CHECK(IS(&p, NULL, HEAD("vs") HOST("64") TAIL)), p.stage = GFX_STAGE_FS, control[0x718] = 0, CHECK(IS(&p, NULL, HEAD("ps") HOST("128") TAIL));
    p.stage = GFX_STAGE_CS, CHECK(IS(&p, NULL, HEAD("cs") ",\"local\":[8,4,1]" HOST("8") TAIL));
    q = gfxtr_request(&p, NULL, key, "\x01 ~\x7f \xd0\x96 \xe2\x82\xac \xf0\x9f\x98\x80 \xc3", "x");
    CHECK(strstr(q, "\"code\":\"\\u0001 ~\\u007f \\u0416 \\u20ac \\ud83d\\ude00 \\u0003\",")), free(q);
    static uint8_t much[50000];
    p.c1 = much, p.c1_len = sizeof much, q = gfxtr_request(&p, NULL, key, "x", "y"), CHECK(strlen(q) > 100000 && q[strlen(q) - 1] == '}'), free(q);
    memset(much, 'k', sizeof much), p.c1_len = 0;
    for (int n = 3700; n < 4100; n++) much[n] = 0, q = gfxtr_request(&p, NULL, key, (char *)much, "y"), CHECK(strstr(q, "k\",\"c1\":\"\",\"local\":[8,4,1],\"soft") && !strcmp(q + strlen(q) - 11, &"},\"out\":\"y\"}"[1])), free(q), much[n] = 'k';
    gfxtr_limit(-1), end(take()), n_all = 0, CHECK(!alive);
    printf("ok\n");
    return 0;
}
