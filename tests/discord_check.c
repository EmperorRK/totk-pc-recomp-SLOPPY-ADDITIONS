// The Discord presence against a pretended client in memory, with an emulated clock (tests/discord_check.py builds it
// with runtime/discord_rpc.c and, but for the comparison with an older version, runtime/discord_wire.c). No real client
// is contacted: plat_ipc_* are this file's. With an argument it only prints what the client was sent.
#include <setjmp.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "platform/platform.h"

void discord_init(void);

// ---- the emulated machine
static uint64_t now_ms, stop_ms;
static jmp_buf stopped;
static PlatThreadFn thread_fn;
static unsigned version = 1;
static int on = 1, zgw;
static const char *app = "1234567890", *image = "picture", *zgw_image = "zgw_picture";
static CfgMeta meta;
static char logged[4096];

uint64_t plat_now_ns(void) { return now_ms * 1000000u; }
uint64_t plat_unix_time_ns(void) { return (1800000000ull * 1000 + now_ms) * 1000000u; }
uint64_t plat_process_uptime_ns(void) { return now_ms * 1000000u; }
uint32_t plat_process_id(void) { return 4242; }
int plat_thread_spawn(PlatThreadFn fn, void *arg, const char *name, size_t stack) {
    (void)arg, (void)name, (void)stack;
    return thread_fn = fn, 1;
}
unsigned cfg_set_version(void) { return version; }
int cfg_bool(const char *key) { return !strcmp(key, "TOTK_DISCORD_RPC") && on; }
const char *cfg_value(const char *key) {
    return strstr(key, "APP_ID") ? app : strstr(key, "ZGW") ? zgw_image : image;
}
const CfgMeta *cfg_meta(const char *key) {
    meta.def = strstr(key, "APP_ID") ? "99" : "default_picture";
    return &meta;
}
int mods_zgw_on(void) { return zgw; }
const int rt_game_version = 143;
const char rt_port_label[] = LABEL;
void rt_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    size_t n = strlen(logged);
    vsnprintf(logged + n, sizeof logged - n, fmt, ap);
    va_end(ap);
    strncat(logged, "\n", sizeof logged - strlen(logged) - 1);
}

// ---- the pretended client: listens on one pipe name, answers hello and status, and does what the case asks for
struct PlatIpc { int open; };
static struct PlatIpc line;
static int listens_on = 3, calls, hellos, statuses, pongs, hangups, piece = 1 << 20, silent_hello, silent;
static uint8_t to_game[1 << 16], from_game[1 << 16];
static size_t to_n, to_at, from_n;
static char last[4096], last_hello[256], last_pong[256];
static int print;

static void reply(uint32_t op, const char *text) {
    uint32_t n = (uint32_t)strlen(text);
    memcpy(to_game + to_n, &op, 4), memcpy(to_game + to_n + 4, &n, 4), memcpy(to_game + to_n + 8, text, n);
    to_n += 8 + n;
}

PlatIpc *plat_ipc_connect(const char *name) {
    calls++;
    if (atoi(name + strlen("discord-ipc-")) != listens_on) return NULL;
    to_n = to_at = from_n = 0;
    return line.open = 1, &line;
}
int plat_ipc_read(PlatIpc *p, void *buf, size_t n, uint32_t ms) {
    if (!p->open) return -1;
    if (to_at == to_n) return now_ms += ms, 0;
    if (n > to_n - to_at) n = to_n - to_at;
    if (n > (size_t)piece) n = (size_t)piece;
    memcpy(buf, to_game + to_at, n), to_at += n;
    return (int)n;
}
int plat_ipc_write(PlatIpc *p, const void *buf, size_t n) {
    if (!p->open) return 0;
    memcpy(from_game + from_n, buf, n), from_n += n;
    for (;;) {
        uint32_t op, len;
        if (from_n < 8) return 1;
        memcpy(&op, from_game, 4), memcpy(&len, from_game + 4, 4);
        if (from_n < 8 + len) return 1;
        char text[4096] = {0};
        memcpy(text, from_game + 8, len);
        memmove(from_game, from_game + 8 + len, from_n -= 8 + len);
        if (print) printf("%llu %u %s\n", (unsigned long long)now_ms, op, text);
        if (op == 0) {
            hellos++, strcpy(last_hello, text);
            if (!silent_hello) reply(1, "{\"cmd\":\"DISPATCH\",\"evt\":\"READY\"}");
        } else if (op == 1) {
            statuses++, strcpy(last, text);
            if (!silent) reply(1, "{\"cmd\":\"SET_ACTIVITY\"}");
        } else if (op == 4) {
            pongs++, strcpy(last_pong, text);
        }
    }
}
void plat_ipc_close(PlatIpc *p) { hangups += p->open, p->open = 0; }

// ---- cases: event(t) runs each time the thread sleeps
static void (*event)(void);
void plat_sleep_ms(uint32_t ms) {
    now_ms += ms;
    if (event) event();
    if (now_ms >= stop_ms) longjmp(stopped, 1);
}

static int checks, failed;
#define CHECK(c, what) do { checks++; if (!(c)) failed++, printf("FAIL discord: %s\n", what); } while (0)

// Each case is a process of its own (the thread keeps its state in statics)
static void play(uint64_t ms, void (*ev)(void)) {
    stop_ms = ms, event = ev;
    discord_init();
    if (!setjmp(stopped)) thread_fn(NULL);
}

static void ev_usual(void) {
    if (now_ms == 5000) zgw = 1;
    if (now_ms == 20000) image = "other", zgw_image = "other_zgw", version++;
}
static void ev_ping(void) {
    if (now_ms == 3000) piece = 3, reply(3, "are you there");
}
static void ev_unrelated(void) {
    if (now_ms % 1000 == 0) version++;
}
static void ev_app(void) {
    if (now_ms == 10000) app = "555", version++;
}
static void ev_off(void) {
    if (now_ms == 10000) on = 0, version++;
    if (now_ms == 20000) on = 1, version++;
}
static void ev_bye(void) {
    if (now_ms == 10000) reply(2, "{}");
}
static size_t cut;
static void ev_cut(void) {   // half a frame, and its rest 5 s later: the connection stays
    if (now_ms == 3000) reply(3, "slow"), cut = to_n, to_n -= 7;
    if (now_ms == 8000) to_n = cut;
}
static void ev_nonsense(void) {
    if (now_ms == 3000) memset(to_game + to_n, 0xff, 8), to_n += 8;
}

int main(int argc, char **argv) {
    const char *c = argc > 1 ? argv[1] : "";
    if (!strcmp(c, "print")) {
        print = 1;
        play(130000, ev_usual);
        return 0;
    }
    if (!strcmp(c, "usual")) {
        play(130000, ev_usual);
        CHECK(hellos == 1 && hangups == 0, "one connection for the whole run");
        CHECK(!strcmp(last_hello, "{\"v\":1,\"client_id\":\"1234567890\"}"), "the handshake names the application");
        CHECK(statuses == 4, "a status at the start, for ZGW, for the picture, and after a minute");
        CHECK(strstr(last, "\"state\":\"ZGW\"") && strstr(last, "other_zgw") && strstr(last, "\"pid\":4242") &&
              strstr(last, "\"start\":1800000000}"), "what the status says");
        CHECK(!strstr(logged, "1234567890"), "the id is not logged");
    } else if (!strcmp(c, "ping")) {
        play(6000, ev_ping);
        CHECK(pongs == 1 && !strcmp(last_pong, "are you there"), "a ping in pieces is answered with its own text");
        CHECK(hangups == 0, "the connection stays");
    } else if (!strcmp(c, "unrelated")) {
        play(30000, ev_unrelated);
        CHECK(hellos == 1 && statuses == 1, "other settings do not touch the connection");
    } else if (!strcmp(c, "app")) {
        play(15000, ev_app);
        CHECK(hellos == 2 && strstr(last_hello, "\"555\"") && statuses == 2, "another application connects again");
    } else if (!strcmp(c, "off")) {
        play(15000, ev_off);
        CHECK(hangups == 1 && statuses == 1, "switched off: the connection ends");
        play(25000, ev_off);
        CHECK(hellos == 2 && statuses == 2, "switched on again");
    } else if (!strcmp(c, "bye")) {
        play(20000, ev_bye);
        CHECK(hangups == 1 && hellos == 1, "goodbye ends the connection and the next try waits");
        play(40000, NULL);
        CHECK(hellos >= 2, "it tries again");
    } else if (!strcmp(c, "alone")) {
        listens_on = 99;
        play(60000, NULL);
        CHECK(calls >= 30 && calls <= 50, "ten names every 15 s");
        CHECK(strstr(logged, "no client") && !strstr(strstr(logged, "no client") + 1, "no client"), "said once");
    } else if (!strcmp(c, "mute")) {
        silent_hello = 1;
        play(20000, NULL);
        CHECK(statuses == 0 && hangups >= 1, "a program that does not answer the handshake gets no status");
    } else if (!strcmp(c, "cut")) {
        play(12000, ev_cut);
        CHECK(pongs == 1 && !strcmp(last_pong, "slow") && hellos == 1, "a frame that arrives in two parts is kept");
    } else if (!strcmp(c, "nonsense")) {
        play(6000, ev_nonsense);
        CHECK(hangups == 1, "an impossible length ends the connection");
    } else if (!strcmp(c, "bad")) {
        app = "12\"34", image = "a b";
        play(3000, NULL);
        CHECK(strstr(last_hello, "\"99\"") && strstr(last, "default_picture"), "bad settings: the defaults");
        CHECK(!strstr(logged, "12\"34"), "the bad id is not logged");
    } else if (!strcmp(c, "label")) {   // built with a label that holds a quote and a backslash
        play(3000, NULL);
        CHECK(strstr(last, "a\\\"b\\\\c"), "the label is escaped");
    } else {
        return 2;
    }
    printf("%s: %d checks, %d failed\n", c, checks, failed);
    return failed != 0;
}
