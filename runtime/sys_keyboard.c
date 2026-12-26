// nn::swkbd::ShowKeyboard: the game asks the player for a text. The console would open its keyboard over the game; here
// text_ask (textentry.h) opens a window. The game does this in one place, where a horse gets its name: at most 9
// characters, no @, % or backslash, and nothing to begin with, so our default name is offered, which a controller can
// accept.
//
// The game's thread waits for the answer, as on the console. It gives its core up meanwhile, so that the others go on,
// and the game reads no input until the window is closed and every button let go.
//
//   TOTK_SWKBD_ANSWER=<text>, or <cancel>, or <initial> for the text it begins with: answers without a window
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "input.h"
#include "platform/platform.h"
#include "textentry.h"
#include "ui_text.h"

// The game's request. Its ShowKeyboardArg is the keyboard's settings, then the address and size of a work buffer,
// which holds the text to begin with. The settings grew in the SDK of 1.4.3, behind all the fields that are read here.
enum { TYPE = 0, CLOSED_KEYS = 0x1c, HEADER = 0x24, SUB_TEXT = 0xa6, GUIDE = 0x1a8, MOST = 0x3ac, LEAST = 0x3b0, PASSWORD = 0x3b4, IN_UTF8 = 0x3bd, BEGINS_AT = 0x3c0, BEGINS_WITH = 0x3c4,
       WORK = 0x4d0, WORK_143 = 0x518 };
enum { NUMBER_PAD = 1 };                         // TYPE
enum { CANCELLED = 0x29f };

static int length(const uint16_t *units, int most) {
    int n = 0;
    while (n < most && units[n]) n++;
    return n;
}

static void read_prompt(TextEntry *e, uint64_t request) {
    static const struct { int at, most; } text[] = {{HEADER, 64}, {GUIDE, 256}, {SUB_TEXT, 128}};
    int n = 0;
    for (int i = 0; i < 3 && !n; i++) {
        const uint16_t *from = (const uint16_t *)(uintptr_t)(request + (uint64_t)text[i].at);
        n = length(from, text[i].most);
        memcpy(e->prompt, from, (size_t)n * 2);
    }
}

// The text to begin with; 0 when the game has none and it is ours.
static int read_beginning(TextEntry *e, uint64_t request) {
    const uint64_t work = request + (RT_V143 ? WORK_143 : WORK), buffer = LD64(work), size = LD64(work + 8);
    const int64_t at = (int32_t)LD32(request + BEGINS_AT), units = (int32_t)LD32(request + BEGINS_WITH);
    const int inside = buffer && at >= 0 && (uint64_t)(at + 2 * units) <= size;
    const uint16_t *text = (const uint16_t *)(uintptr_t)(buffer + (uint64_t)at);
    const int n = inside ? length(text, (int)units) : 0;
    if (n) text_put(e, text, n);
    else text_type(e, ui_text(UI_SWKBD_DEFAULT_NAME));
    e->fresh = e->n > 0;
    return n > 0;
}

// The game's String: a buffer and its size in bytes.
static void answer(uint64_t string, const TextEntry *e, int n, int utf8) {
    const uint64_t to = LD64(string), size = LD64(string + 8);
    if (!to) return;
    if (utf8) {
        text_utf8(e->text, n, (char *)(uintptr_t)to, size);
        return;
    }
    if (size < 2) return;
    const uint64_t room = size / 2 - 1;
    if ((uint64_t)n > room) {
        n = (int)room;
        if (n && e->text[n - 1] >> 10 == 0xd800 >> 10) n--;   // no half of a pair
    }
    memcpy((void *)(uintptr_t)to, e->text, (size_t)n * 2);
    ST16(to + 2 * (uint64_t)n, 0);
}

static int ask(TextEntry *e, const char *ready) {
    if (!ready || !*ready) {
        input_block(1);
        const int done = text_ask(e);
        input_block(0);
        return done;
    }
    if (!strcmp(ready, "<cancel>")) return 0;
    if (strcmp(ready, "<initial>")) {
        text_put(e, NULL, 0);
        text_type(e, ready);
    }
    return 1;
}

// Result ShowKeyboard(String *out, const ShowKeyboardArg &)
static void show_keyboard(Cpu *c) {
    static PlatMutex one = PLAT_MUTEX_INIT;      // one keyboard at a time
    const uint64_t string = arg_x(c, 0), request = arg_x(c, 1);
    char from[96], prompt[3 * PROMPT_MOST + 1], text[3 * TEXT_MOST + 1];
    ldr_describe(c->x[30] - 4, from, sizeof from);
    if (!string || !request) rt_fatal("nn::swkbd::ShowKeyboard from %s: an argument is missing", from);
    const int most = (int32_t)LD32(request + MOST), least = (int32_t)LD32(request + LEAST);
    TextEntry e = {.most = most > 0 && most < TEXT_MOST ? most : TEXT_MOST, .closed = LD32(request + CLOSED_KEYS),
                   .digits = LD32(request + TYPE) == NUMBER_PAD, .secret = LD32(request + PASSWORD) != 0};
    e.least = least < 0 ? 0 : least < e.most ? least : e.most;
    read_prompt(&e, request);
    const int own = read_beginning(&e, request), utf8 = LD8(request + IN_UTF8) != 0;
    const char *ready = cfg_get("TOTK_SWKBD_ANSWER");
    int away = kern_core_away();
    plat_mutex_lock(&one);
    const int done = ask(&e, ready) && e.n >= e.least;
    plat_mutex_unlock(&one);
    kern_core_back(&away);
    answer(string, &e, done ? e.n : 0, utf8);
    text_utf8(e.prompt, length(e.prompt, PROMPT_MOST), prompt, sizeof prompt);
    text_utf8(e.text, e.n, text, sizeof text);
    rt_log("swkbd: %s asks \"%s\", %d to %d units, closed keys %#x, %s start, answer in %s%s: %s%s", from, prompt, e.least, e.most, e.closed,
           own ? "own" : "our", utf8 ? "UTF-8" : "UTF-16", ready && *ready ? " (TOTK_SWKBD_ANSWER)" : "", done ? "" : "cancelled",
           !done ? "" : e.secret ? "a password" : text);
    ret_x(c, done ? 0 : CANCELLED);
}

HOST_OVERRIDE("_ZN2nn5swkbd12ShowKeyboardEPNS0_6StringERKNS0_15ShowKeyboardArgE", show_keyboard);
