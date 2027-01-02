// Runs stdin through runtime/redact.c for tests/redact_check.py: redact_check [<value> <tag>]...
#include <assert.h>
#include <stdio.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

#include "redact.h"

static void put(void *out, const char *text, size_t n) { fwrite(text, 1, n, out); }

int main(int argc, char **argv) {
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    static char text[1 << 20];
    size_t n = fread(text, 1, sizeof text, stdin);
    assert(redact_private_setting("COOP_PASSWORD") && redact_private_setting("COOP_HOST"));
    assert(redact_private_setting("COOP") && redact_private_setting("COOP_PORT"));
    assert(redact_private_setting("COOP_NAME") && !redact_private_setting("COOP_NAME_COLOR"));
    assert(redact_private_setting("MOTION_SERVER") && !redact_private_setting("MOTION"));
    redact_reset();
    for (int i = 1; i + 1 < argc; i += 2) redact_add(argv[i], argv[i + 1]);
    redact_text(put, stdout, text, n);
    return 0;
}
