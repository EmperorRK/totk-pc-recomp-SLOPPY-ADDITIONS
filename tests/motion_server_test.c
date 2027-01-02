// Motion from a server in the network (runtime/motion_server.c): its packets, the address, and a made-up server on this
// computer. Built and run by tests/motion_server_check.py.
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include MODULE

static coop_mutex set_lock = COOP_MUTEX_INIT;
static char setting[200];
static int32_t version = 1;
static char told[1 << 14];
unsigned cfg_version(void) { return (unsigned)__atomic_load_n(&version, __ATOMIC_ACQUIRE); }
const char *cfg_value(const char *k) {   // as the real one: what it returns stays valid
    static char kept[64][200];
    static int next;
    (void)k;
    coop_mutex_lock(&set_lock);
    char *v = strcpy(kept[next++ % 64], setting);
    coop_mutex_unlock(&set_lock);
    return v;
}
static void set(const char *v) {
    coop_mutex_lock(&set_lock);
    strcpy(setting, v);
    coop_mutex_unlock(&set_lock);
    __atomic_add_fetch(&version, 1, __ATOMIC_ACQ_REL);
}
void rt_log(const char *f, ...) {
    char line[300];
    va_list a;
    va_start(a, f);
    vsnprintf(line, sizeof line, f, a);
    va_end(a);
    coop_mutex_lock(&set_lock);
    strcat(strcat(told, line), "\n");
    coop_mutex_unlock(&set_lock);
}
static coop_mutex module_lock = COOP_MUTEX_INIT;
void plat_mutex_lock(PlatMutex *m) { (void)m; coop_mutex_lock(&module_lock); }
void plat_mutex_unlock(PlatMutex *m) { (void)m; coop_mutex_unlock(&module_lock); }
uint64_t plat_now_ns(void) { return (uint64_t)(coop_mono_s() * 1e9); }
static void nap(int ms) {
#ifdef _WIN32
    Sleep((DWORD)ms);
#else
    usleep((useconds_t)ms * 1000);
#endif
}
void plat_wait_ns(uint64_t ns) { nap((int)(ns / 1000000)); }
static PlatThreadFn body;
static COOP_THREAD thread(void *u) { body(u); return 0; }
static int threads;
int plat_thread_spawn(PlatThreadFn f, void *a, const char *n, size_t s) { (void)n; (void)s; body = f; threads++; return coop_thread_start(thread, a); }

static int failed;
#define CHECK(ok) do { if (!(ok)) { printf("line %d: %s\n", __LINE__, #ok); failed = 1; } } while (0)
static int near3(const float *v, double x, double y, double z) { return fabs(v[0] - x) < 1e-3 && fabs(v[1] - y) < 1e-3 && fabs(v[2] - z) < 1e-3; }

static void put_float(uint8_t *p, float v) { memcpy(p, &v, 4); }
static void seal(uint8_t *p, size_t n) { put32(p + 8, 0); put32(p + 8, checksum(p, n)); }
static void sample(uint8_t p[100], int pad, uint32_t number, const float v[6]) {
    memset(p, 0, 100);
    memcpy(p, "DSUS", 4);
    p[4] = 0xe9, p[5] = 3, p[6] = 84;
    put32(p + 16, 0x100002);
    p[20] = (uint8_t)pad, p[21] = 2, p[31] = 1;
    put32(p + 32, number);
    for (int i = 40; i < 76; i++) p[i] = 0x80;   // sticks, triggers, touches: not motion
    for (int i = 0; i < 6; i++) put_float(p + 76 + 4 * i, v[i]);
    seal(p, 100);
}

static void packets(void) {
    CHECK(checksum((const uint8_t *)"12345678\0\0\0\0", 12) == 0xfaf6ef1fu);   // as zlib.crc32 has it
    uint8_t ask[28];
    motion_server_ask(ask, 0x01020304, 2);
    static const uint8_t right[28] = {'D', 'S', 'U', 'C', 0xe9, 3, 12, 0, 0, 0, 0, 0, 4, 3, 2, 1, 2, 0, 16, 0, 1, 2};
    CHECK(get32(ask + 8) == checksum(ask, 28));
    put32(ask + 8, 0);
    CHECK(!memcmp(ask, right, 28));

    static const float flat[6] = {0, -1, 0, 0, 0, 0}, moving[6] = {0.25f, -0.5f, 0.75f, 90, 180, 45};
    uint8_t p[120] = {0};
    float a[3], g[3];
    uint32_t number = 0;
    // On a table, face up: SDL's accelerometer shows what holds it, upwards
    sample(p, 0, 7, flat);
    CHECK(motion_server_answer(p, 100, 0, a, g, &number) && number == 7 && near3(a, 0, 9.80665, 0) && near3(g, 0, 0, 0));
    sample(p, 3, 8, moving);
    CHECK(motion_server_answer(p, 100, 3, a, g, &number) && near3(a, -2.45166, 4.90333, -7.35499) && near3(g, M_PI / 2, -M_PI, -M_PI / 4));
    CHECK(motion_server_answer(p, 120, 3, a, g, &number));    // more than was said is not looked at
    CHECK(!motion_server_answer(p, 99, 3, a, g, &number) && !motion_server_answer(p, 100, 2, a, g, &number));
    static const struct { int at; uint8_t to; } spoilt[] = {{3, 'C'}, {4, 0xea}, {6, 83}, {6, 85}, {16, 1}, {21, 1}, {79, 0x7f}, {98, 0xff}};
    for (unsigned i = 0; i < sizeof spoilt / sizeof *spoilt; i++) {
        sample(p, 3, 8, moving);
        p[spoilt[i].at] = spoilt[i].to;
        if (spoilt[i].at == 79) p[78] = 0x80;     // infinite
        if (spoilt[i].at == 98) p[99] = 0x7f;     // no number
        seal(p, 16u + p[6]);
        if (motion_server_answer(p, 100, 3, a, g, &number)) { printf("byte %d as %d is taken\n", spoilt[i].at, spoilt[i].to); failed = 1; }
    }
    // as much as a sensor can say, and more: 3e38 would be infinite in m/s2
    static const struct { int at; float to; int taken; } strong[] = {
        {1, 99, 1}, {1, 101, 0}, {2, -101, 0}, {0, 3e38f, 0}, {4, -49000, 1}, {4, 51000, 0}, {5, -51000, 0}, {3, 3e38f, 0}};
    for (unsigned i = 0; i < sizeof strong / sizeof *strong; i++) {
        float v[6];
        memcpy(v, moving, sizeof v);
        v[strong[i].at] = strong[i].to;
        sample(p, 3, 8, v);
        if (motion_server_answer(p, 100, 3, a, g, &number) != strong[i].taken) { printf("%g at %d\n", strong[i].to, strong[i].at); failed = 1; }
    }
    sample(p, 3, 8, moving);
    p[90] ^= 1;
    CHECK(!motion_server_answer(p, 100, 3, a, g, &number));
    sample(p, 3, 8, (const float[6]){0, 0, 0, 1, 1, 1});
    CHECK(!motion_server_answer(p, 100, 3, a, g, &number));
}

static void places(void) {
    MotionServerPlace m;
    CHECK(motion_server_place("192.168.1.20", &m) && !strcmp(m.host, "192.168.1.20") && m.port == 26760 && m.pad == 0);
    CHECK(motion_server_place("my-phone.lan:5000/4", &m) && !strcmp(m.host, "my-phone.lan") && m.port == 5000 && m.pad == 3);
    CHECK(motion_server_place("10.0.0.2/2", &m) && m.port == 26760 && m.pad == 1);
    static const char *const bad[] = {"", ":5", "/1", "a:", "a:0", "a:65536", "a:5x", "a/0", "a/5", "a/", "a b", "a:5/1/1", "a/1:5", "a:9999999999", "a%n"};
    for (unsigned i = 0; i < sizeof bad / sizeof *bad; i++) if (motion_server_place(bad[i], &m)) { printf("\"%s\" is taken\n", bad[i]); failed = 1; }
    char lengthy[200];
    memset(lengthy, 'a', 199), lengthy[199] = 0;
    CHECK(!motion_server_place(lengthy, &m));
}

static coop_sock server;
static struct sockaddr_in client;
static int asked(int ms) {   // waits for a question; the controller it is about, -1 for none
    uint8_t q[64];
    socklen_t n = sizeof client;
    if (!(coop_poll_rw(server, 0, ms) & 1)) return -1;
    int got = (int)recvfrom(server, (char *)q, sizeof q, 0, (struct sockaddr *)&client, &n);
    return got == 28 && !memcmp(q, "DSUC", 4) ? q[21] : -2;
}
static void say(coop_sock from, int pad, uint32_t number, float pitch) {
    uint8_t p[100];
    sample(p, pad, number, (const float[6]){0, -1, 0, pitch, 0, 0});
    sendto(from, (const char *)p, 100, 0, (const struct sockaddr *)&client, sizeof client);
}
static float heard(void) {   // the newest pitch in degrees, -1000 for none
    float a[3], g[3];
    for (int i = 0; i < 30; i++, nap(5)) if (motion_server_read(a, g)) return g[0] * (float)(180 / M_PI);
    return -1000;
}
static int is(float a, float b) { return fabsf(a - b) < 0.01f; }
static int becomes(int s, int ms) { for (; ms > 0 && motion_server_state() != s; ms -= 10) nap(10); return motion_server_state() == s; }
static int count(const char *what) { int n = 0; coop_mutex_lock(&set_lock); for (const char *p = told; (p = strstr(p, what)); p++) n++; coop_mutex_unlock(&set_lock); return n; }

static void talk(void) {
    CHECK(!motion_server_on() && !threads && motion_server_state() == MOTION_SERVER_OFF);   // off: no thread, nothing sent
    server = coop_listen_udp(0, 1);
    struct sockaddr_in at;
    socklen_t n = sizeof at;
    getsockname(server, (struct sockaddr *)&at, &n);
    char place[64];
    snprintf(place, sizeof place, "127.0.0.1:%d/2", ntohs(at.sin_port));
    set(place);
    CHECK(motion_server_on() && motion_server_on() && threads == 1);
    CHECK(asked(1000) == 1 && motion_server_state() == MOTION_SERVER_WAITING);
    say(server, 1, 1000, 10);
    CHECK(is(heard(), 10) && becomes(MOTION_SERVER_SENDS, 100));
    float a[3], g[3];
    CHECK(!motion_server_read(a, g));                       // each sample once
    say(server, 1, 1002, 12), nap(20), say(server, 1, 1001, 11);
    CHECK(is(heard(), 12) && is(heard(), -1000));           // overtaken on the way
    say(server, 1, 1002, 13);
    CHECK(is(heard(), 13));                                 // the server does not count
    say(server, 1, 5, 14);
    CHECK(is(heard(), 14));                                 // it was started again
    say(server, 0, 6, 15);
    CHECK(is(heard(), -1000));                              // another controller
    coop_sock other = coop_listen_udp(0, 1);
    say(other, 1, 7, 16);
    CHECK(is(heard(), -1000));                              // somebody else
    set(place);                                             // another setting changed: no new start
    nap(150);
    say(server, 1, 8, 17);
    CHECK(is(heard(), 17) && count("asking the motion server") == 1 && count("motion comes") == 1);
    struct sockaddr_in was = client;
    CHECK(asked(1500) == 1 && was.sin_port == client.sin_port);   // asks again, as the server forgets those who do not
    CHECK(becomes(MOTION_SERVER_WAITING, 3000) && count("has stopped") == 1);
    while (asked(0) >= 0) {}
    say(server, 1, 3, 18);                                  // back, and it counts from the start
    CHECK(is(heard(), 18) && count("motion comes") == 2);
    say(server, 1, 9, 19), nap(150);
    set("not an address!");
    CHECK(becomes(MOTION_SERVER_BAD, 1000) && is(heard(), -1000));   // nothing left of the old one
    set("");
    CHECK(becomes(MOTION_SERVER_OFF, 1000) && !motion_server_on());
    while (asked(0) >= 0) {}
    CHECK(asked(1300) == -1);                               // nothing is sent any more
    CHECK(!strstr(told, "127.0.0.1"));                      // players post their logs
}

int main(void) {
    packets();
    places();
    if (!failed) talk();
    return failed;
}
