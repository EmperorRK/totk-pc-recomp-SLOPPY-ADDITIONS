// Motion from a server in the network (motion_server.h). The protocol, as https://v1993.github.io/cemuhook-protocol/
// describes it: little-endian packets over UDP, 16 bytes of header (who, version 1001, size of the rest, CRC-32 of the whole
// with its own place zero, id of the sender), then a message type. A client asks for a controller's data, and the server
// sends every sample until it has not been asked for a while.
#include "motion_server.h"

#include <math.h>

#include "cfg_live.h"
#include "coop_net.h"
#include "host.h"
#include "platform/platform.h"

enum { VERSION_1001 = 1001, HEADER = 16, PAD_DATA = 0x100002, USUAL_PORT = 26760 };
enum { AT_PAD = 20, AT_STATE = 21, AT_NUMBER = 32, AT_ACC = 76, AT_GYRO = 88, CONNECTED = 2, BY_NUMBER = 1 };
enum { LATE = 200 };   // a packet this many numbers behind was overtaken; further behind, the server counts anew
#define ASK_NS 1000000000ull
#define SILENT_NS 2000000000ull
#define LOOK_AGAIN_MS 250
#define MOST_G 100.0f         // the sensors of phones and gamepads end at 16 or 32
#define MOST_TURN 50000.0f    // degrees a second; theirs end at 2000 or 4000

static uint32_t get32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void put32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> 8 * i); }
static float get_float(const uint8_t *p) {
    uint32_t bits = get32(p);
    float v;
    memcpy(&v, &bits, 4);
    return v;
}

static uint32_t checksum(const uint8_t *p, size_t n) {   // with its own four bytes as zero
    uint32_t c = ~0u;
    for (size_t i = 0; i < n; i++) {
        c ^= i >= 8 && i < 12 ? 0 : p[i];
        for (int k = 0; k < 8; k++) c = c >> 1 ^ (c & 1 ? 0xedb88320u : 0);
    }
    return ~c;
}

int motion_server_place(const char *text, MotionServerPlace *out) {
    *out = (MotionServerPlace){.port = USUAL_PORT};
    size_t n = strcspn(text, ":/");
    if (!n || n >= sizeof out->host) return 0;
    for (size_t i = 0; i < n; i++) {
        char c = text[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.' || c == '-' || c == '_')) return 0;
    }
    memcpy(out->host, text, n);
    const char *rest = text + n;
    for (int part = 0; part < 2; part++) {
        if (*rest != ":/"[part]) continue;
        int value = 0, digits = 0;
        for (rest++; *rest >= '0' && *rest <= '9' && digits < 6; rest++, digits++) value = value * 10 + *rest - '0';
        if (!digits || (part ? value < 1 || value > 4 : value < 1 || value > 65535)) return 0;
        *(part ? &out->pad : &out->port) = part ? value - 1 : value;   // players count controllers from 1
    }
    return !*rest;
}

void motion_server_ask(uint8_t out[MOTION_SERVER_ASK_SIZE], uint32_t client, int pad) {
    memset(out, 0, MOTION_SERVER_ASK_SIZE);
    memcpy(out, "DSUC", 4);
    put32(out + 4, VERSION_1001 | (MOTION_SERVER_ASK_SIZE - HEADER) << 16);
    put32(out + 12, client);
    put32(out + 16, PAD_DATA);
    out[20] = BY_NUMBER;
    out[21] = (uint8_t)pad;
    put32(out + 8, checksum(out, MOTION_SERVER_ASK_SIZE));
}

int motion_server_answer(const uint8_t *packet, size_t size, int pad, float acc[3], float gyro[3], uint32_t *number) {
    if (size < MOTION_SERVER_ANSWER_SIZE || memcmp(packet, "DSUS", 4)) return 0;
    uint32_t version = get32(packet + 4) & 0xffff, said = HEADER + (get32(packet + 4) >> 16);
    if (version != VERSION_1001 || said < MOTION_SERVER_ANSWER_SIZE || said > size) return 0;
    if (checksum(packet, said) != get32(packet + 8) || get32(packet + 16) != PAD_DATA) return 0;
    if (packet[AT_PAD] != pad || packet[AT_STATE] != CONNECTED) return 0;
    float a[3], g[3];
    for (int i = 0; i < 3; i++) {
        a[i] = get_float(packet + AT_ACC + 4 * i);
        g[i] = get_float(packet + AT_GYRO + 4 * i);
        // no number, or more than a sensor can say: it would stay in the sums of motion_fusion.c until a restart
        if (!(fabsf(a[i]) <= MOST_G) || !(fabsf(g[i]) <= MOST_TURN)) return 0;
    }
    if (a[0] == 0 && a[1] == 0 && a[2] == 0) return 0;   // there is always gravity: this is no reading
    // Theirs is the gravity as it pulls, in G: at rest on a table y is -1, the right side down makes x positive and the far
    // edge up z. SDL has what holds the controller up, in m/s2, along the same axes.
    for (int i = 0; i < 3; i++) acc[i] = -a[i] * 9.80665f;
    // Theirs in degrees a second: pitch with the far edge going up, yaw to the right, roll to the right. SDL's turns go round
    // x (right), y (up) and z (to the player) as the right hand's fingers do: up, to the left, to the left.
    static const float sign[3] = {1, -1, -1};
    for (int i = 0; i < 3; i++) gyro[i] = sign[i] * g[i] * (float)(M_PI / 180);
    *number = get32(packet + AT_NUMBER);
    return 1;
}

// ---- the connection, on a thread of its own: looking an address up can take seconds

static PlatMutex lock = PLAT_MUTEX_INIT;
static struct {   // under lock
    float acc[3], gyro[3];
    int fresh;
} newest;
static int32_t state;   // MOTION_SERVER_*, atomic

static void set_state(int to) { __atomic_store_n(&state, to, __ATOMIC_RELEASE); }
int motion_server_state(void) { return __atomic_load_n(&state, __ATOMIC_ACQUIRE); }

static void forget_sample(void) {
    plat_mutex_lock(&lock);
    newest.fresh = 0;
    plat_mutex_unlock(&lock);
}

static coop_sock reach(const MotionServerPlace *to) {   // a socket that hears only that address
    struct addrinfo want = {.ai_family = AF_INET, .ai_socktype = SOCK_DGRAM}, *found = NULL;
    char port[8];
    snprintf(port, sizeof port, "%d", to->port);
    if (!coop_net_init() || getaddrinfo(to->host, port, &want, &found) || !found) return COOP_SOCK_BAD;
    coop_sock s = socket(AF_INET, SOCK_DGRAM, 0);
    if (coop_sock_ok(s)) {
        coop_nonblocking(s);
        if (connect(s, found->ai_addr, (socklen_t)found->ai_addrlen)) coop_sock_close(s), s = COOP_SOCK_BAD;
    }
    freeaddrinfo(found);
    return s;
}

static int still_set(const char *text, unsigned *version) {   // motion_server is what it was; most often only the version is looked at
    if (cfg_version() == *version) return 1;
    *version = cfg_version();
    return !strcmp(cfg_value("TOTK_MOTION_SERVER"), text);
}

// Asks and listens until the setting changes.
static void listen_to(coop_sock s, int pad, const char *text, unsigned version) {
    uint8_t ask[MOTION_SERVER_ASK_SIZE], packet[256];
    motion_server_ask(ask, coop_random_id(), pad);
    uint64_t next_ask = 0, last_heard = 0;
    uint32_t last = 0;
    while (still_set(text, &version)) {
        uint64_t now = plat_now_ns();
        if (now >= next_ask) {
            next_ask = now + ASK_NS;
            coop_send(s, (const char *)ask, sizeof ask);   // not there yet: asked again in a second
        }
        if (last_heard && now - last_heard > SILENT_NS) {
            last_heard = 0;
            set_state(MOTION_SERVER_WAITING);
            rt_log("input: the motion server has stopped sending");
        }
        if (!(coop_poll_rw(s, 0, 100) & 1)) continue;
        coop_ssize got = coop_recv(s, (char *)packet, sizeof packet);
        float acc[3], gyro[3];
        uint32_t number;
        if (got < 0) plat_wait_ns(10000000);   // nobody at that port: the answer to our question says so, as an error
        if (got <= 0 || !motion_server_answer(packet, (size_t)got, pad, acc, gyro, &number)) continue;
        if (last_heard && last != number && last - number < LATE) continue;   // a server that does not count sends the same number
        if (!last_heard) {
            rt_log("input: motion comes from the motion server");
            set_state(MOTION_SERVER_SENDS);
        }
        last_heard = now;
        last = number;
        plat_mutex_lock(&lock);
        memcpy(newest.acc, acc, sizeof acc);
        memcpy(newest.gyro, gyro, sizeof gyro);
        newest.fresh = 1;
        plat_mutex_unlock(&lock);
    }
}

static void run(void *unused) {
    (void)unused;
    char before[160] = "";
    for (;;) {
        unsigned version = cfg_version();
        char text[160];
        snprintf(text, sizeof text, "%s", cfg_value("TOTK_MOTION_SERVER"));
        int another = strcmp(text, before) != 0;
        memcpy(before, text, sizeof text);
        if (another) forget_sample();   // the old server's
        MotionServerPlace place;
        coop_sock s = COOP_SOCK_BAD;
        if (!*text) set_state(MOTION_SERVER_OFF);
        else if (motion_server_place(text, &place)) {
            if (another) set_state(MOTION_SERVER_WAITING);
            s = reach(&place);
        }
        if (coop_sock_ok(s)) {
            // Not the address: players post their logs
            if (another) rt_log("input: asking the motion server at port %d for controller %d", place.port, place.pad + 1);
            listen_to(s, place.pad, text, version);
            coop_sock_close(s);
        } else {
            if (*text) set_state(MOTION_SERVER_BAD);
            if (*text && another) rt_log("input: motion_server is no address that can be reached");
            // A name can be found later, when the network is up
            for (int i = 0; i < 20 && still_set(text, &version); i++) plat_wait_ns(LOOK_AGAIN_MS * 1000000ull);
        }
    }
}

int motion_server_on(void) {
    static unsigned known;
    static int on, begun;   // for the gamepad's thread alone
    if (known != cfg_version() + 1) {
        known = cfg_version() + 1;
        on = *cfg_value("TOTK_MOTION_SERVER") != 0;
    }
    if (on && !begun) {
        begun = 1;
        if (!plat_thread_spawn(run, NULL, "motion server", 0)) rt_log("input: no thread for the motion server");
    }
    return on;
}

int motion_server_read(float acc[3], float gyro[3]) {
    plat_mutex_lock(&lock);
    int fresh = newest.fresh;
    newest.fresh = 0;
    memcpy(acc, newest.acc, sizeof newest.acc);
    memcpy(gyro, newest.gyro, sizeof newest.gyro);
    plat_mutex_unlock(&lock);
    return fresh;
}
