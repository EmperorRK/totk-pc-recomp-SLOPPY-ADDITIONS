// The services of the console that the game reaches by messages (ipc.c). The game's SDK builds a message in its thread's
// memory and calls the kernel; a handler here gets it taken apart and fills in the reply. Everything runs on the calling
// thread.
#pragma once
#include <stdint.h>

#include "host.h"

enum { IPC_LISTS = 8 };                          // entries at most in each list of a message, the kernel's limit for handles
typedef struct { uint64_t addr, size; unsigned index; } IpcBuffer;

typedef struct {
    unsigned cmd;
    const uint8_t *data;                         // the arguments (ipc_arg)
    uint32_t data_size;
    uint32_t copy[IPC_LISTS], move[IPC_LISTS];   // handles
    unsigned ncopy, nmove;
    IpcBuffer a[IPC_LISTS], b[IPC_LISTS];        // memory of the client: a to read, b to write
    IpcBuffer x[IPC_LISTS], c[IPC_LISTS];        // the same for small data: x to read, c to write
    unsigned na, nb, nx, nc;
} IpcRequest;

typedef struct {
    uint32_t result;
    uint8_t data[0x100];                         // ipc_out
    uint32_t data_size;
    uint32_t copy[IPC_LISTS], move[IPC_LISTS];
    unsigned ncopy, nmove;
    IpcBuffer xout[IPC_LISTS];                   // which of the c buffers were written, with that entry's index
    unsigned nxout;
} IpcResponse;

// An object the game talks to. The handle a service gives out keeps it alive, and so does every copy the game makes of
// the handle; when the last one is closed, close(state) is called.
typedef struct IpcSession IpcSession;
typedef void (*IpcHandler)(IpcSession *s, const IpcRequest *rq, IpcResponse *rs);
struct IpcSession {
    const char *name;
    IpcHandler handler;
    void *state;
    void (*close)(void *state);
    volatile int32_t users;
};
uint32_t ipc_session_new(const char *name, IpcHandler handler, void *state, void (*close)(void *state));   // returns a handle

// For handlers. All of these stop the game when the client's message does not hold what is asked for.
const void *ipc_arg(const IpcRequest *rq, uint32_t at, uint32_t bytes);
void ipc_out(IpcResponse *rs, const void *p, uint32_t bytes);
#define IPC_ARG(rq, T, at) (*(const T *)ipc_arg((rq), (at), sizeof(T)))
#define IPC_OUT(rs, v) ipc_out((rs), &(v), sizeof(v))
void *ipc_guest(uint64_t address, uint64_t bytes);            // memory the client named, for the host
__attribute__((noreturn)) void ipc_unimplemented(const IpcSession *s, const IpcRequest *rq);
void ipc_backtrace(void);                        // logs where in the game the request comes from; nothing outside of one

// What a KERN_TMEM handle stands for: memory the game lends to a service.
typedef struct { uint64_t addr, size; uint32_t perm; } IpcTransferMemory;
