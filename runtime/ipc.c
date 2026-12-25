// Messages between the game and the console's services: the kernel calls that carry them, their format, and the service
// manager "sm:" that hands out the services.
//
// Almost everything the game asks of its SDK is answered one level higher, by functions of ours in the SDK's place
// (sys_*.c, ov_*.c). What is left are the services whose SDK code runs as it is. A message is 0x100 bytes in the
// thread's own memory: a head with counts, lists of handles and buffers, and a payload in one of two forms, CMIF or
// TIPC. Something that is not known here stops the game with its name, because an invented answer would only move the
// failure elsewhere.
#include "ipc.h"

#include <stdlib.h>
#include <string.h>

#include "nfp.h"
#include "platform/platform.h"
#include "snd.h"

static const struct { char name[9]; IpcHandler handler; } services[] = {
    {"audren:u", snd_service},
    {"nfp:user", nfp_user_manager_handler},
};

// ---- sessions
uint32_t ipc_session_new(const char *name, IpcHandler handler, void *state, void (*close)(void *state)) {
    IpcSession *s = malloc(sizeof *s);
    if (!s) rt_fatal("ipc: out of memory");
    *s = (IpcSession){name, handler, state, close, 1};
    return kern_handle_new(KERN_SESSION, s);
}

static void leave(IpcSession *s) {
    if (plat_dec32(&s->users)) return;
    if (rt_trace & RT_TRACE_IPC) rt_log("ipc: %s closed", s->name);
    if (s->close) s->close(s->state);
    free(s);
}

void ipc_handle_closed(int kind, void *object) {
    if (kind == KERN_TMEM) free(object);
    else if (kind == KERN_SESSION) leave(object);
    else rt_fatal("ipc: a closed handle of kind %d", kind);
}

// ---- for handlers
static _Thread_local const Cpu *caller;          // the thread's state in the game while its request is worked on

void ipc_backtrace(void) {
    enum { DEEPEST = 24, STACK_MOST = 64 << 20 };
    if (!caller) return;
    char where[160];
    rt_logf("  ipc request from %s\n", ldr_describe(caller->x[30], where, sizeof where));
    uint64_t frame = caller->x[29];              // each frame holds the address of the one before and where it returns to
    for (int i = 0; i < DEEPEST && frame && frame % 8 == 0 && mem_guest_readable(frame, 16); i++) {
        const uint64_t outer = LD64(frame);
        rt_logf("  guest frame %2d: %s\n", i, ldr_describe(LD64(frame + 8), where, sizeof where));
        if (outer <= frame || outer - frame > STACK_MOST) return;
        frame = outer;
    }
}

const void *ipc_arg(const IpcRequest *rq, uint32_t at, uint32_t bytes) {
    if (at > rq->data_size || bytes > rq->data_size - at) {
        ipc_backtrace();
        rt_fatal("ipc: command %u has %u bytes of arguments, %u at %u are wanted", rq->cmd, rq->data_size, bytes, at);
    }
    return rq->data + at;
}

void ipc_out(IpcResponse *rs, const void *p, uint32_t bytes) {
    if (bytes > sizeof rs->data - rs->data_size) rt_fatal("ipc: a reply of more than %zu bytes", sizeof rs->data);
    memcpy(rs->data + rs->data_size, p, bytes);
    rs->data_size += bytes;
}

void *ipc_guest(uint64_t address, uint64_t bytes) {
    if ((!address && bytes) || address > RT_ADDRESS_LIMIT || bytes > RT_ADDRESS_LIMIT - address) {
        ipc_backtrace();
        rt_fatal("ipc: the client's buffer %#llx+%#llx", (unsigned long long)address, (unsigned long long)bytes);
    }
    return (void *)(uintptr_t)address;
}

void ipc_unimplemented(const IpcSession *s, const IpcRequest *rq) {
    rt_logf("ipc: %s command %u: %u bytes, buffers x%u a%u b%u c%u, handles copy %u move %u\n", s->name, rq->cmd, rq->data_size,
            rq->nx, rq->na, rq->nb, rq->nc, rq->ncopy, rq->nmove);
    ipc_backtrace();
    rt_fatal("ipc: %s command %u is not implemented", s->name, rq->cmd);
}

// ---- the format
enum { MESSAGE_WORDS = 0x40 };
enum { CLOSE = 2, REQUEST = 4, CONTROL = 5, REQUEST_WITH_CONTEXT = 6, CONTROL_WITH_CONTEXT = 7, TIPC_CLOSE = 15, TIPC = 16 };   // TIPC + command
#define CMIF_ASKS 0x49434653u                    // "SFCI"
#define CMIF_ANSWERS 0x4f434653u                 // "SFCO"
enum { CMIF_WORDS = 4 };                         // its head: magic, version, command or result, token

// A message is read and written front to back; nothing goes past its end.
typedef struct { uint32_t *word; unsigned at; } Tape;
static uint32_t *step(Tape *t, unsigned words) {
    if (words > MESSAGE_WORDS - t->at) {
        ipc_backtrace();
        rt_fatal("ipc: a message of more than %d bytes", 4 * MESSAGE_WORDS);
    }
    uint32_t *p = t->word + t->at;
    t->at += words;
    return p;
}
static uint32_t bits(uint32_t word, int from, int count) { return word >> from & ((1u << count) - 1); }

static unsigned list_length(unsigned n) {
    if (n > IPC_LISTS) rt_fatal("ipc: a list of %u entries in a message", n);
    return n;
}
static void take_handles(Tape *t, uint32_t *list, unsigned n) {
    for (unsigned i = 0; i < n; i++) list[i] = *step(t, 1);
}
static void take_buffers(Tape *t, IpcBuffer *list, unsigned n) {
    for (unsigned i = 0; i < n; i++) {
        const uint32_t *w = step(t, 3);          // size, address, and what is above their 32 bits
        list[i].size = w[0] | (uint64_t)bits(w[2], 24, 4) << 32;
        list[i].addr = w[1] | (uint64_t)bits(w[2], 28, 4) << 32 | (uint64_t)bits(w[2], 2, 22) << 36;
        list[i].index = i;
    }
}

// Returns the message's type; the payload is the words [*payload, *end).
static unsigned take_message(uint32_t *message, IpcRequest *rq, unsigned *payload, unsigned *end) {
    Tape t = {message, 0};
    const uint32_t *head = step(&t, 2);
    rq->nx = list_length(bits(head[0], 16, 4));
    rq->na = list_length(bits(head[0], 20, 4));
    rq->nb = list_length(bits(head[0], 24, 4));
    const unsigned both_ways = list_length(bits(head[0], 28, 4)), receive = bits(head[1], 10, 4);
    if (bits(head[1], 31, 1)) {                  // handles, and room for the process id, which nobody asks for
        const uint32_t handles = *step(&t, 1);
        rq->ncopy = list_length(bits(handles, 1, 4));
        rq->nmove = list_length(bits(handles, 5, 4));
        if (bits(handles, 0, 1)) step(&t, 2);
        take_handles(&t, rq->copy, rq->ncopy);
        take_handles(&t, rq->move, rq->nmove);
    }
    for (unsigned i = 0; i < rq->nx; i++) {
        const uint32_t *w = step(&t, 2);         // index and size with the address' upper bits between them; the address
        rq->x[i] = (IpcBuffer){w[1] | (uint64_t)bits(w[0], 12, 4) << 32 | (uint64_t)bits(w[0], 6, 6) << 36, bits(w[0], 16, 16), bits(w[0], 0, 6)};
    }
    take_buffers(&t, rq->a, rq->na);
    take_buffers(&t, rq->b, rq->nb);
    step(&t, 3 * both_ways);                     // no service of ours takes these
    *payload = t.at;
    step(&t, bits(head[1], 0, 10));
    *end = t.at;
    rq->nc = list_length(receive < 2 ? 0 : receive == 2 ? 1 : receive - 2);
    for (unsigned i = 0; i < rq->nc; i++) {
        const uint32_t *w = step(&t, 2);
        rq->c[i] = (IpcBuffer){w[0] | (uint64_t)bits(w[1], 0, 16) << 32, bits(w[1], 16, 16), i};
    }
    return bits(head[0], 0, 16);
}

static void put_reply(uint32_t *message, const IpcResponse *rs, int tipc) {
    uint32_t reply[MESSAGE_WORDS] = {0};
    Tape t = {reply, 0};
    uint32_t *head = step(&t, 2);
    head[0] = rs->nxout << 16;
    if (rs->ncopy || rs->nmove) {
        head[1] = 1u << 31;
        *step(&t, 1) = rs->ncopy << 1 | rs->nmove << 5;
        memcpy(step(&t, rs->ncopy), rs->copy, 4 * rs->ncopy);
        memcpy(step(&t, rs->nmove), rs->move, 4 * rs->nmove);
    }
    for (unsigned i = 0; i < rs->nxout; i++) {
        const IpcBuffer *b = &rs->xout[i];
        uint32_t *w = step(&t, 2);
        w[0] = bits(b->index, 0, 6) | bits((uint32_t)(b->addr >> 36), 0, 6) << 6 | bits((uint32_t)(b->addr >> 32), 0, 4) << 12 | (uint32_t)b->size << 16;
        w[1] = (uint32_t)b->addr;
    }
    const unsigned from = t.at;
    if (tipc) *step(&t, 1) = rs->result;
    else {
        step(&t, -t.at % CMIF_WORDS);            // the payload starts at a multiple of 16 bytes of the message
        uint32_t *cmif = step(&t, CMIF_WORDS);
        cmif[0] = CMIF_ANSWERS;
        cmif[2] = rs->result;
    }
    memcpy(step(&t, (rs->data_size + 3) / 4), rs->data, rs->data_size);
    if (!tipc) step(&t, 4);                      // the client counts 16 bytes for the alignment, used or not
    head[1] |= t.at - from;
    memcpy(message, reply, sizeof reply);
}

// ---- requests
// Of the calls every session answers the SDK makes these. A session never turns into a domain, a way to send messages
// for several objects through one handle: the game does without.
static void control(IpcSession *s, const IpcRequest *rq, IpcResponse *rs) {
    enum { CLONE = 2, POINTER_BUFFER_SIZE, CLONE_EX };
    switch (rq->cmd) {
    case CLONE: case CLONE_EX:
        plat_inc32(&s->users);
        rs->move[rs->nmove++] = kern_handle_new(KERN_SESSION, s);
        return;
    case POINTER_BUFFER_SIZE: {
        const uint16_t bytes = 0x8000;           // the client sends more than this as a, not as x
        IPC_OUT(rs, bytes);
        return;
    }
    default:
        ipc_backtrace();
        rt_fatal("ipc: %s: control command %u is not implemented", s->name, rq->cmd);
    }
}

static void answer(IpcSession *s, uint32_t *message) {
    IpcRequest rq = {0};
    IpcResponse rs = {0};
    unsigned at, end;
    const unsigned type = take_message(message, &rq, &at, &end);
    const int tipc = type >= TIPC, controls = type == CONTROL || type == CONTROL_WITH_CONTEXT;
    if (type == CLOSE || type == TIPC_CLOSE) return;   // the client closes its handle next; there is no reply
    if (tipc) rq.cmd = type - TIPC;
    else if (controls || type == REQUEST || type == REQUEST_WITH_CONTEXT) {
        at += -at % CMIF_WORDS;
        if (at + CMIF_WORDS > end || message[at] != CMIF_ASKS) {
            ipc_backtrace();
            rt_fatal("ipc: %s: a request without a CMIF head", s->name);
        }
        rq.cmd = message[at + 2];
        at += CMIF_WORDS;
    } else {
        ipc_backtrace();
        rt_fatal("ipc: %s: message type %u is not implemented", s->name, type);
    }
    rq.data = (const uint8_t *)&message[at];
    rq.data_size = 4 * (end - at);
    (controls ? control : s->handler)(s, &rq, &rs);
    if (rt_trace & RT_TRACE_IPC) {
        char where[160];
        rt_log("ipc: %s %s %u -> %#x (copy %u move %u) from %s", s->name, tipc ? "tipc" : controls ? "control" : "cmd", rq.cmd,
               rs.result, rs.ncopy, rs.nmove, ldr_describe(caller->x[30], where, sizeof where));
    }
    put_reply(message, &rs, tipc);
}

// sm:, the one service with a port of its own.
static void manager(IpcSession *s, const IpcRequest *rq, IpcResponse *rs) {
    enum { REGISTER, GET_SERVICE };
    if (rq->cmd == REGISTER) return;
    if (rq->cmd != GET_SERVICE) ipc_unimplemented(s, rq);
    char name[9] = {0};
    memcpy(name, ipc_arg(rq, 0, 8), 8);
    for (size_t i = 0; i < sizeof services / sizeof *services; i++) {
        if (strcmp(services[i].name, name)) continue;
        rs->move[rs->nmove++] = ipc_session_new(services[i].name, services[i].handler, NULL, NULL);
        rt_log("ipc: opened service %s", name);
        return;
    }
    ipc_backtrace();
    rt_fatal("sm: service \"%s\" is not implemented", name);
}

// ---- kernel calls. Each returns the kernel's result; what else it returns goes to x[1].
enum { BAD_SIZE = 0xca01, BAD_ADDRESS = 0xcc01, BAD_HANDLE = 0xe401 };

static uint32_t connect_to_port(uint64_t x[]) {  // (_, name) -> session
    char name[13] = {0};
    for (unsigned i = 0; i < 12; i++) {
        if (!mem_guest_readable(x[1] + i, 1)) rt_fatal("ipc: the name of a port at %#llx", (unsigned long long)x[1]);
        if (!(name[i] = (char)LD8(x[1] + i))) break;
    }
    if (strcmp(name, "sm:")) {
        ipc_backtrace();
        rt_fatal("ipc: the port \"%s\" is not implemented", name);
    }
    x[1] = ipc_session_new("sm:", manager, NULL, NULL);
    return 0;
}

static uint32_t send_request(uint32_t handle, uint64_t message, uint64_t bytes) {
    IpcSession *s = kern_handle_get(handle, KERN_SESSION);
    if (!s) {
        rt_log("ipc: a request to %#x, which is no session", handle);
        return BAD_HANDLE;
    }
    if (!message || bytes < 4 * MESSAGE_WORDS) rt_fatal("ipc: a message buffer at %#llx of %#llx bytes", (unsigned long long)message, (unsigned long long)bytes);
    plat_inc32(&s->users);                       // another thread may close the handle meanwhile
    answer(s, (uint32_t *)(uintptr_t)message);
    leave(s);
    return 0;
}

static uint32_t lend_memory(uint64_t x[]) {      // (_, address, bytes, permission) -> transfer memory
    enum { PAGE = 0x1000 };
    const uint64_t address = x[1], bytes = x[2];
    if (address % PAGE || address > RT_ADDRESS_LIMIT || bytes > RT_ADDRESS_LIMIT - address) return BAD_ADDRESS;
    if (!bytes || bytes % PAGE) return BAD_SIZE;
    IpcTransferMemory *t = malloc(sizeof *t);
    if (!t) rt_fatal("ipc: out of memory");
    *t = (IpcTransferMemory){address, bytes, (uint32_t)x[3]};
    x[1] = kern_handle_new(KERN_TMEM, t);
    return 0;
}

int ipc_svc(Cpu *c, uint32_t imm) {
    enum { CREATE_TRANSFER_MEMORY = 0x15, CONNECT_TO_NAMED_PORT = 0x1f, SEND_SYNC_REQUEST = 0x21, SEND_SYNC_REQUEST_WITH_USER_BUFFER = 0x22 };
    const Cpu *outer = caller;
    caller = c;
    int ours = 1;
    switch (imm) {
    case CREATE_TRANSFER_MEMORY: c->x[0] = lend_memory(c->x); break;
    case CONNECT_TO_NAMED_PORT: c->x[0] = connect_to_port(c->x); break;
    case SEND_SYNC_REQUEST: c->x[0] = send_request((uint32_t)c->x[0], c->tpidrro, 4 * MESSAGE_WORDS); break;
    case SEND_SYNC_REQUEST_WITH_USER_BUFFER: c->x[0] = send_request((uint32_t)c->x[2], c->x[0], c->x[1]); break;
    default: ours = 0;
    }
    caller = outer;
    return ours;
}
