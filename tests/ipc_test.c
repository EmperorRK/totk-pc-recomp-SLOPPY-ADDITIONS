// Messages to the console's services, written word by word as the game's SDK does.
#include "services_check.h"
#include MODULE

static struct { int kind; void *object; } handles[64];
static uint32_t handle_count = 1;
uint32_t kern_handle_new(int kind, void *object) { handles[handle_count].kind = kind, handles[handle_count].object = object; return handle_count++; }
void *kern_handle_get(uint32_t h, int kind) { return h < 64 && handles[h].kind == kind ? handles[h].object : NULL; }
static void close_handle(uint32_t h) { const int kind = handles[h].kind; handles[h].kind = 0; ipc_handle_closed(kind, handles[h].object); }
int mem_guest_readable(uint64_t a, uint64_t n) { (void)n; return a > 0xffff; }
const char *ldr_describe(uint64_t a, char *text, int n) { snprintf(text, (size_t)n, "at %llx", (unsigned long long)a); return text; }
void rt_logf(const char *f, ...) {
    char line[300];
    va_list a;
    va_start(a, f);
    vsnprintf(line, sizeof line, f, a);
    va_end(a);
    rt_log("%s", line);
}

// The service under both names: it keeps the request and gives the reply set before.
static IpcRequest seen;
static uint8_t arguments[256];
static IpcResponse reply;
static int calls, closed;
static void (*meanwhile)(void);
static void on_close(void *state) { SAME(*(int *)state, 7); closed++; }
void snd_service(IpcSession *s, const IpcRequest *rq, IpcResponse *rs) {
    (void)s;
    calls++;
    seen = *rq;
    memcpy(arguments, rq->data, rq->data_size);
    *rs = reply;
    if (meanwhile) meanwhile();
}
void nfp_user_manager_handler(IpcSession *s, const IpcRequest *rq, IpcResponse *rs) { (void)rs; ipc_unimplemented(s, rq); }

static _Alignas(16) uint32_t message[0x40];
static Cpu cpu;
static uint64_t svc(uint32_t imm, uint64_t x0, uint64_t x1, uint64_t x2, uint64_t x3) {
    cpu.tpidrro = (uintptr_t)message;
    cpu.x[0] = x0, cpu.x[1] = x1, cpu.x[2] = x2, cpu.x[3] = x3;
    SAME(ipc_svc(&cpu, imm), 1);
    return cpu.x[0];
}
static uint64_t request(uint32_t h) { return svc(0x21, h, 0, 0, 0); }
static void put(int n, ...) {             // n words, the rest is rubbish
    va_list a;
    va_start(a, n);
    for (int i = 0; i < 0x40; i++) message[i] = i < n ? va_arg(a, uint32_t) : 0xdddddddd;
    va_end(a);
}
static uint32_t get_service(uint32_t sm, const char *name) {
    uint32_t w[2] = {0};
    memcpy(w, name, strlen(name));
    put(10, 4, 10, 0, 0, 0x49434653, 0, 1, 0, w[0], w[1]);
    SAME(request(sm), 0);
    return message[3];
}

static uint32_t sm;
static void test_manager(void) {
    SAME(svc(0x1f, 0, (uintptr_t)"sm:", 0, 0), 0);
    sm = (uint32_t)cpu.x[1];
    CHECK(FATAL(svc(0x1f, 0, (uintptr_t)"fsp:", 0, 0)) && strstr(fatal_text, "\"fsp:\""), "another port: %s", fatal_text);
    CHECK(FATAL(svc(0x1f, 0, 0x100, 0, 0)), "a name that cannot be read");
    put(10, 4, 10, 0, 0, 0x49434653, 0, 0, 0, 0, 0);   // register: an empty reply
    SAME(request(sm), 0);
    static const uint32_t empty[0x40] = {0, 10, 0, 0, 0x4f434653};   // 2 words to align, 4 of head, 4 to spare
    CHECK(!memcmp(message, empty, sizeof empty), "the reply to register: %x %x %x %x %x", message[0], message[1], message[2], message[3], message[4]);
    const uint32_t h = get_service(sm, "audren:u");
    CHECK(message[1] == ((1u << 31) | 8) && message[2] == 1 << 5 && message[4] == 0x4f434653 && message[6] == 0, "the reply with a handle: %x %x", message[1], message[2]);
    CHECK(kern_handle_get(h, KERN_SESSION) != NULL, "no session");
    put(4, 16 + 1, 2, 0x72647561, 0x753a6e65);        // the same in the other form
    SAME(request(sm), 0);
    CHECK(message[1] == ((1u << 31) | 1) && message[2] == 1 << 5 && message[4] == 0 && kern_handle_get(message[3], KERN_SESSION), "TIPC: %x %x", message[1], message[2]);
    CHECK(FATAL(get_service(sm, "time:u")) && strstr(fatal_text, "\"time:u\""), "an unknown service: %s", fatal_text);
    CHECK(FATAL(({ put(10, 4, 10, 0, 0, 0x49434653, 0, 2, 0, 0, 0); request(sm); })), "an unknown command");
    CHECK(FATAL(({ put(8, 4, 6, 0, 0, 0x49434653, 0, 1, 0); request(sm); })), "a name that is not there");
    const uint32_t nfp = get_service(sm, "nfp:user");
    log_text[0] = 0;
    CHECK(FATAL(({ put(11, 4, 11, 0, 0, 0x49434653, 0, 77, 0, 1, 2, 3); request(nfp); })) && strstr(fatal_text, "nfp:user command 77"), "%s", fatal_text);
    CHECK(log_has("20 bytes"), "what the unknown command came with");
}

static void test_request(void) {
    const uint32_t h = get_service(sm, "audren:u");
    memset(&reply, 0, sizeof reply);
    reply.result = 0x1234, reply.data_size = 5, memcpy(reply.data, "hello", 5);
    reply.ncopy = 1, reply.copy[0] = 0xc0, reply.nmove = 2, reply.move[0] = 0xd0, reply.move[1] = 0xd1;
    reply.nxout = 1, reply.xout[0] = (IpcBuffer){0x3a987654321, 0x123, 9};
    put(33, 6u | 1 << 16 | 2 << 20 | 1 << 24 | 1u << 28, 9u | 4 << 10 | 1u << 31, 1u | 2 << 1 | 1 << 5, 0x11111111, 0x22222222, 0xa1, 0xa2, 0xb1,   // pid and handles
        5u | 0x2a << 6 | 0x7 << 12 | 0x40u << 16, 0x89abcdef,                                       // x
        0x1000, 0x80000001, 0x30000000u | 0x2000000 | 5 << 2 | 1, 0x10, 0x2000, 0,                  // a
        0x20, 0x3000, 0x3ffffcu | 2, 1, 2, 3,                                                       // b, and one both ways
        0xeeeeeeee, 0xeeeeeeee, 0x49434653, 0, 42, 0, 0x64636261, 0x68676665, 0xffffffff,            // aligned to word 24
        0x5000, 0x80600001);                                                                        // c
    SAME(request(h), 0);
    CHECK(seen.cmd == 42 && seen.data_size == 12 && !memcmp(arguments, "abcdefgh\xff\xff\xff\xff", 12), "command %u with %u bytes", seen.cmd, seen.data_size);
    CHECK(seen.ncopy == 2 && seen.copy[0] == 0xa1 && seen.copy[1] == 0xa2 && seen.nmove == 1 && seen.move[0] == 0xb1, "handles");
    CHECK(seen.nx == 1 && seen.x[0].addr == (0x2a7ull << 32 | 0x89abcdef) && seen.x[0].size == 0x40 && seen.x[0].index == 5, "x %llx", (unsigned long long)seen.x[0].addr);
    CHECK(seen.na == 2 && seen.a[0].addr == (0x53ull << 32 | 0x80000001) && seen.a[0].size == 0x200001000 && seen.a[1].addr == 0x2000 && seen.a[1].size == 0x10 && seen.a[1].index == 1, "a %llx", (unsigned long long)seen.a[0].addr);
    CHECK(seen.nb == 1 && seen.b[0].addr == (0xfffffull << 36 | 0x3000) && seen.b[0].size == 0x20, "b %llx", (unsigned long long)seen.b[0].addr);
    CHECK(seen.nc == 2 && seen.c[0].addr == 0x100005000 && seen.c[0].size == 0x8060 && seen.c[1].index == 1, "c %llx", (unsigned long long)seen.c[0].addr);
    static const uint32_t want[] = {1 << 16, 1u << 31 | 14, 1 << 1 | 2 << 5, 0xc0, 0xd0, 0xd1, 9u | 0x3a << 6 | 9 << 12 | 0x123u << 16, 0x87654321,
                                    0x4f434653, 0, 0x1234, 0, 0x6c6c6568, 0x6f, 0, 0, 0, 0, 0};
    for (int i = 0; i < 0x40; i++) {
        const uint32_t w = i < 19 ? want[i] : 0;
        if (i == 1) CHECK((message[1] & 0x3ff) == 10, "%u words of payload", message[1] & 0x3ff);   // 4 + 2 + 4 to spare
        else CHECK(message[i] == w, "word %d of the reply: %x, wanted %x", i, message[i], w);
    }
    // The other form: no alignment, and the result comes first. And a buffer of the client's own.
    static uint32_t own[0x40];
    put(4, 16 + 9, 1u, 0x55, 0);
    memcpy(own, message, sizeof own);
    reply.nxout = reply.ncopy = reply.nmove = 0;
    SAME(svc(0x22, (uintptr_t)own, 0x100, h, 0), 0);
    CHECK(seen.cmd == 9 && seen.data_size == 4 && arguments[0] == 0x55 && !seen.nc, "TIPC command %u, %u bytes", seen.cmd, seen.data_size);
    CHECK(own[0] == 0 && own[1] == 3 && own[2] == 0x1234 && own[3] == 0x6c6c6568 && own[4] == 0x6f && !own[5], "the TIPC reply: %x %x %x", own[1], own[2], own[3]);
    CHECK(FATAL(svc(0x22, (uintptr_t)own, 0xff, h, 0)) && strstr(fatal_text, "message buffer"), "a buffer too small");
    SAME(svc(0x21, 60, 0, 0, 0), 0xe401);
    static const uint32_t receive[][2] = {{0, 0}, {1, 0}, {2, 1}, {3, 1}, {10, 8}};
    for (int i = 0; i < 5; i++) {
        put(3, 16 + 1, receive[i][0] << 10, 0);
        request(h);
        SAME(seen.nc, receive[i][1]);
    }
    // Refused by name.
    static const uint32_t bad[][3] = {{4, 8, 0}, {4 | 9 << 16, 8, 0}, {16 | 9u << 28, 0, 0}, {16, 11 << 10, 0}, {16, 1u << 31, 9 << 1}, {16, 1u << 31, 9 << 5}, {16, 63, 0}, {3, 0, 0}, {4, 5, 0}};
    for (int i = 0; i < 9; i++) CHECK(FATAL(({ put(8, bad[i][0], bad[i][1], bad[i][2], 0, i == 0 ? 0 : 0x49434653, 0, 0, 0); request(h); })), "message %d", i);
    reply.data_size = 0x100;
    CHECK(FATAL(({ put(2, 16, 0); request(h); })), "a reply that does not fit");
    reply.data_size = 0;
    const int before = calls;
    put(2, 2, 0);
    SAME(request(h), 0);
    put(2, 15, 0);
    SAME(request(h), 0);
    CHECK(calls == before && message[0] == 15, "a farewell gets no reply");
}

static uint32_t mine;
static void close_mine(void) { meanwhile = NULL; close_handle(mine); SAME(closed, 0); }
static void test_sessions(void) {
    static int state = 7;
    uint32_t h = ipc_session_new("mine", snd_service, &state, on_close);
    put(8, 5, 6, 0, 0, 0x49434653, 0, 3, 0);
    SAME(request(h), 0);
    SAME(message[8], 0x8000);
    SAME(message[1] & 0x3ff, 11);
    for (uint32_t clone = 2; clone <= 4; clone += 2) {
        put(9, clone == 2 ? 5 : 7, 7, 0, 0, 0x49434653, 0, clone, 0, 0);
        SAME(request(h), 0);
        const uint32_t copy = message[3];
        CHECK(copy != h && kern_handle_get(copy, KERN_SESSION) == kern_handle_get(h, KERN_SESSION), "a clone is the same object");
        close_handle(h);
        SAME(closed, 0);
        h = copy;
    }
    close_handle(h);
    SAME(closed, 1);
    closed = 0;
    mine = ipc_session_new("mine", snd_service, &state, on_close);
    meanwhile = close_mine;               // by another thread, while the request is worked on: it lives until the reply
    put(2, 16, 0);
    SAME(request(mine), 0);
    SAME(closed, 1);
    CHECK(FATAL(({ put(8, 5, 6, 0, 0, 0x49434653, 0, 0, 0); request(sm); })), "a domain");
    CHECK(FATAL(ipc_handle_closed(1, NULL)), "a handle of another kind");
}

static void test_lent_memory(void) {
    SAME(svc(0x15, 0, 0x5000, 0x3000, 1), 0);
    const IpcTransferMemory *t = kern_handle_get((uint32_t)cpu.x[1], KERN_TMEM);
    CHECK(t && t->addr == 0x5000 && t->size == 0x3000 && t->perm == 1, "the memory");
    close_handle((uint32_t)cpu.x[1]);
    static const struct { uint64_t address, bytes, want; } all[] = {
        {0x5001, 0x1000, 0xcc01}, {0x5001, 0, 0xcc01}, {0x5000, 0, 0xca01}, {0x5000, 0x1001, 0xca01}, {0x5000, -0x1000ull, 0xcc01},
        {1ull << 39, 0x1000, 0xcc01}, {(1ull << 39) - 0x1000, 0x1000, 0}, {(1ull << 39) - 0x1000, 0x2000, 0xcc01},
    };
    for (size_t i = 0; i < sizeof all / sizeof *all; i++) CHECK(svc(0x15, 0, all[i].address, all[i].bytes, 0) == all[i].want, "memory %zu: %llx", i, (unsigned long long)cpu.x[0]);
    SAME(ipc_svc(&cpu, 0x16), 0);
}

static void test_help(void) {             // what handlers call
    IpcRequest rq = {.data = arguments, .data_size = 8};
    CHECK(ipc_arg(&rq, 4, 4) == arguments + 4 && FATAL(ipc_arg(&rq, 5, 4)) && FATAL(ipc_arg(&rq, 0xfffffffe, 4)), "arguments");
    IpcResponse rs = {.data_size = 0xfe};
    CHECK(FATAL(ipc_out(&rs, arguments, 3)), "too much to answer");
    ipc_out(&rs, arguments, 2);
    SAME(rs.data_size, 0x100);
    CHECK(ipc_guest(0, 0) == NULL && FATAL(ipc_guest(0, 1)) && FATAL(ipc_guest(-16ull, 32)) && FATAL(ipc_guest((1ull << 39) - 1, 2)) && ipc_guest((1ull << 39) - 1, 1), "buffers");
    log_text[0] = 0;
    caller = NULL;
    ipc_backtrace();
    CHECK(!log_text[0], "%s", log_text);
    static uint64_t frames[6];            // three frames, the last points to itself
    frames[0] = (uintptr_t)&frames[2], frames[1] = 0xaaa, frames[2] = (uintptr_t)&frames[4], frames[3] = 0xbbb, frames[4] = (uintptr_t)&frames[4], frames[5] = 0xccc;
    Cpu c = {.x = {[29] = (uintptr_t)frames, [30] = 0x999}};
    caller = &c;
    ipc_backtrace();
    CHECK(strstr(log_text, "from at 999") && strstr(log_text, " 0: at aaa") && strstr(log_text, " 1: at bbb") && strstr(log_text, " 2: at ccc") && !strstr(log_text, " 3: "), "%s", log_text);
    caller = NULL;
}

int main(void) {
    test_manager();
    test_request();
    test_sessions();
    test_lent_memory();
    test_help();
    DONE("ipc");
}
