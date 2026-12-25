// A connection to another program of this machine on Linux: a socket with a path (platform.h, "local IPC").
#include "plat_linux.h"
#include <limits.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

// The pointer is the descriptor plus one.
static int descriptor(const PlatIpc *p) { return (int)(intptr_t)p - 1; }

PlatIpc *plat_ipc_connect(const char *name) {
    const char *folders[] = {getenv("DISCORD_IPC_PATH"), getenv("XDG_RUNTIME_DIR"), getenv("TMPDIR"), "/tmp"};
    for (size_t i = 0; i < sizeof folders / sizeof *folders; i++) {
        struct sockaddr_un to = {.sun_family = AF_UNIX};
        if (!folders[i] || !*folders[i]) continue;
        if ((size_t)snprintf(to.sun_path, sizeof to.sun_path, "%s/%s", folders[i], name) >= sizeof to.sun_path) continue;
        int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (fd < 0) return NULL;
        if (!connect(fd, (struct sockaddr *)&to, sizeof to)) return (PlatIpc *)(intptr_t)(fd + 1);
        close(fd);   // a failed connect may leave it unusable
    }
    return NULL;
}

int plat_ipc_read(PlatIpc *p, void *buf, size_t n, uint32_t ms) {
    struct pollfd f = {.fd = descriptor(p), .events = POLLIN};
    int ready = poll(&f, 1, ms < INT_MAX ? (int)ms : INT_MAX);
    if (!ready || (ready < 0 && errno == EINTR)) return 0;
    ssize_t got = ready < 0 ? -1 : recv(f.fd, buf, n, 0);
    return got > 0 ? (int)got : -1;   // nothing although it is ready: the other side has closed it
}

int plat_ipc_write(PlatIpc *p, const void *buf, size_t n) {
    while (n) {
        ssize_t put = send(descriptor(p), buf, n, MSG_NOSIGNAL);
        if (put < 0 && errno != EINTR) return 0;
        if (put > 0) buf = (const char *)buf + put, n -= (size_t)put;
    }
    return 1;
}

void plat_ipc_close(PlatIpc *p) {
    if (p) close(descriptor(p));
}
