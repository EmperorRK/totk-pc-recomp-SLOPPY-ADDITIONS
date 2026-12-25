// Discord Rich Presence: while TOTK_DISCORD_RPC is on, the player's Discord status says that they play, which game
// update and port version, whether ZGW runs, and since when. It goes over the local pipe of a Discord client on this
// machine (platform.h plat_ipc_*, frames in discord_wire.c); nothing is sent while the setting is off, its default.
//
// TOTK_DISCORD_APP_ID is the application whose name and pictures Discord shows, TOTK_DISCORD_IMAGE the key of its
// picture, TOTK_DISCORD_ZGW_IMAGE the picture of a run with ZGW. The id is never logged.
//
// One host thread owns everything. Twice a second it compares what the status should be with what the client was told:
//   - off: no connection. Discord removes the status when the connection ends, so ending the process needs no call.
//   - another application id: a new connection, because the handshake names the application.
//   - another picture, or ZGW found after the first status: the status again, on the same connection.
//   - nothing changed for a minute: the status again, which also shows whether the client is still there.
// In between it reads what the client sent, so its pings are answered and its pipe never fills up.
//
// --probe-discord shows the status for ten seconds without the game and whatever the setting says.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "discord_wire.h"
#include "host.h"
#include "mods.h"
#include "platform/platform.h"

enum { LOOK_MS = 500, ANSWER_MS = 2000, REPEAT_MS = 60000, RETRY_MS = 15000, PIPES = 10 };

// ---- what to show
typedef struct { char app[24], image[64], zgw_image[64]; } Settings;

static int is_id(const char *s) { return *s && strlen(s) <= 20 && strspn(s, "0123456789") == strlen(s); }

static int is_key(const char *s) {   // what Discord's developer pages accept as the name of a picture
    static const char ok[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-";
    return *s && strlen(s) < sizeof((Settings *)0)->image && strspn(s, ok) == strlen(s);
}

// One setting into out. A value Discord cannot take is replaced by the default, and the log says so (without the value).
static void setting(const char *key, int (*good)(const char *), char *out, size_t cap) {
    const char *v = cfg_value(key);
    if (!good(v)) {
        v = cfg_meta(key)->def;
        rt_log("discord: %s is not something Discord accepts; the default is used", key + strlen("TOTK_"));
    }
    snprintf(out, cap, "%s", v);
}

static Settings settings_now(void) {
    Settings s = {0};
    setting("TOTK_DISCORD_APP_ID", is_id, s.app, sizeof s.app);
    setting("TOTK_DISCORD_IMAGE", is_key, s.image, sizeof s.image);
    setting("TOTK_DISCORD_ZGW_IMAGE", is_key, s.zgw_image, sizeof s.zgw_image);
    return s;
}

// The status as Discord's SET_ACTIVITY command. 0 when it does not fit out.
static int status_json(char *out, size_t cap, const char *image, int zgw) {
    static uint32_t serial;   // the presence thread or the probe, never both
    char details[128], hover[128];
    int v = rt_game_version;
    snprintf(details, sizeof details, "Game %d.%d.%d \xc2\xb7 Recomp %s", v / 100, v / 10 % 10, v % 10, rt_port_label);
    snprintf(hover, sizeof hover, "%sTotK Recomp %s", zgw ? "ZGW \xc2\xb7 " : "", rt_port_label);
    unsigned long long since = (plat_unix_time_ns() - plat_process_uptime_ns()) / 1000000000u;
    int n = snprintf(out, cap, "{\"cmd\":\"SET_ACTIVITY\",\"nonce\":\"%u\",\"args\":{\"pid\":%u,\"activity\":{\"details\":",
                     ++serial, plat_process_id());
    if (n < 0 || (size_t)n >= cap) return 0;
    size_t at = (size_t)n;
    if (!discord_json_string(out, cap, &at, details)) return 0;
    n = snprintf(out + at, cap - at, "%s,\"timestamps\":{\"start\":%llu},\"assets\":{\"large_image\":\"%s\",\"large_text\":",
                 zgw ? ",\"state\":\"ZGW\"" : "", since, image);
    if (n < 0 || (size_t)n >= cap - at) return 0;
    at += (size_t)n;
    if (!discord_json_string(out, cap, &at, hover)) return 0;
    n = snprintf(out + at, cap - at, "}}}}");
    return n > 0 && (size_t)n < cap - at;
}

// ---- the connection
typedef struct {
    PlatIpc *pipe;        // NULL: none
    DiscordDecoder in;
} Client;

static void hang_up(Client *c) {
    if (c->pipe) plat_ipc_close(c->pipe);
    c->pipe = NULL;
}

static int say(Client *c, uint32_t op, const char *text) {
    uint8_t frame[DISCORD_TEXT_KEEP + 16];
    size_t n = discord_encode(frame, sizeof frame, op, text);
    if (n && plat_ipc_write(c->pipe, frame, n)) return 1;
    hang_up(c);
    return 0;
}

// Reads what the client sent and answers its pings, until a message came (1; its text is in c->in) or ms passed (0). A
// client that said goodbye, left or sent nonsense is hung up on (0, c->pipe NULL).
static int hear(Client *c, uint32_t ms) {
    uint64_t end = plat_now_ms() + ms;
    while (c->pipe) {
        uint8_t piece[512];
        uint64_t now = plat_now_ms();
        // Never past the end of a frame: what follows one stays in the pipe for the next call
        size_t left = c->in.seen < 8 ? 8 - c->in.seen : c->in.length + 8 - c->in.seen;
        if (!left) left = 8;
        int n = plat_ipc_read(c->pipe, piece, left < sizeof piece ? left : sizeof piece, end > now ? (uint32_t)(end - now) : 0);
        if (n < 0) return hang_up(c), 0;
        if (!n) {
            if (plat_now_ms() >= end) return 0;
            continue;
        }
        size_t used;
        DiscordStep step = discord_decode(&c->in, piece, (size_t)n, &used);
        if (step == DISCORD_LOST) return hang_up(c), 0;
        if (step == DISCORD_NEED_MORE) continue;
        if (c->in.op == DISCORD_MESSAGE) return 1;
        if (c->in.op == DISCORD_PING) say(c, DISCORD_PONG, c->in.text);
        else if (c->in.op == DISCORD_BYE) hang_up(c);
    }
    return 0;
}

// Connects to the first client that accepts the application. Each client (Discord, its test versions, several users)
// listens on the first free one of ten names.
static int call(Client *c, const char *app) {
    char hello[96];
    snprintf(hello, sizeof hello, "{\"v\":1,\"client_id\":\"%s\"}", app);
    for (int i = 0; i < PIPES; i++) {
        char name[24];
        snprintf(name, sizeof name, "discord-ipc-%d", i);
        *c = (Client){.pipe = plat_ipc_connect(name)};
        if (c->pipe && say(c, DISCORD_HELLO, hello) && hear(c, ANSWER_MS)) return 1;
        hang_up(c);
    }
    return 0;
}

static int show(Client *c, const Settings *s, int zgw) {
    char json[1024];
    return status_json(json, sizeof json, zgw ? s->zgw_image : s->image, zgw) && say(c, DISCORD_MESSAGE, json);
}

// ---- the presence thread
static void presence(void *arg) {
    (void)arg;
    static Client client;
    Settings want = settings_now(), told = {0};
    unsigned read_at = cfg_set_version();
    int told_zgw = -1, said_alone = 0;
    uint64_t call_at = 0, show_at = 0;
    for (;; plat_sleep_ms(LOOK_MS)) {
        unsigned version = cfg_set_version();
        if (version != read_at) want = settings_now(), read_at = version, call_at = 0, said_alone = 0;
        if (!cfg_bool("TOTK_DISCORD_RPC")) {
            hang_up(&client);
            continue;
        }
        if (client.pipe) {
            while (hear(&client, 0)) {}   // answers to the status: nothing in them is needed
            if (!client.pipe) rt_log("discord: the client is gone; trying again"), call_at = plat_now_ms() + RETRY_MS;
            else if (strcmp(want.app, told.app)) hang_up(&client), call_at = 0;
        }
        if (!client.pipe) {
            if (plat_now_ms() < call_at) continue;
            if (!call(&client, want.app)) {
                call_at = plat_now_ms() + RETRY_MS;
                if (!said_alone) rt_log("discord: no client is running; trying again every %d s while the setting is on", RETRY_MS / 1000);
                said_alone = 1;
                continue;
            }
            rt_log("discord: connected");
            said_alone = 0, show_at = 0;
        }
        int zgw = mods_zgw_on();   // 0 until the mods are read, which can be after the first status
        if (zgw != told_zgw || memcmp(&want, &told, sizeof want)) show_at = 0;
        if (plat_now_ms() < show_at) continue;
        if (show(&client, &want, zgw)) {
            told = want, told_zgw = zgw, show_at = plat_now_ms() + REPEAT_MS;
        } else {
            hang_up(&client);
            call_at = plat_now_ms() + RETRY_MS;
            rt_log("discord: the connection broke; trying again");
        }
    }
}

void discord_init(void) {
    if (!plat_thread_spawn(presence, NULL, "discord", 0)) rt_log("discord: cannot start the presence thread");
}

// ---- --probe-discord. TOTK_DISCORD_PROBE_ZGW=1 shows the status of a run with ZGW, as no mods are read here.
int probe_discord(void) {
    static Client client;
    const char *z = getenv("TOTK_DISCORD_PROBE_ZGW");
    Settings s = settings_now();
    if (!call(&client, s.app)) {
        fprintf(stderr, "discord: probe skipped: no client on discord-ipc-0..%d\n", PIPES - 1);
        return 0;
    }
    int ok = show(&client, &s, z && *z == '1') && hear(&client, ANSWER_MS);
    if (!ok) fprintf(stderr, "FAIL discord: the status was not answered\n");
    else fprintf(stderr, "discord: the status shows for ten seconds, then the connection closes\n");
    if (ok) plat_sleep_ms(10000);
    hang_up(&client);
    fprintf(stderr, "discord: probe %s\n", ok ? "passed" : "FAILED");
    return !ok;
}
