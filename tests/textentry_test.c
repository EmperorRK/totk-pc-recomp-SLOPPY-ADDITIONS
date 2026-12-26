// runtime/textentry.c and runtime/sys_keyboard.c: the rules for a text, and the game's call with every field of its
// request.
#include "system_host.h"
#include "input.h"
#include "textentry.h"
#include "ui_text.h"
#include MODULE

const char *ui_text(UiTextId id) { return id == UI_SWKBD_DEFAULT_NAME ? "Horse" : "?"; }
void input_block(int on) { HAPPENED("block%d ", on); }
static TextEntry asked;                          // as the window got it
static const char *types;                        // what the player types; NULL cancels
int text_ask(TextEntry *e) {
    asked = *e;
    HAPPENED("window%d ", locked);
    if (types) text_type(e, types);
    return types != NULL;
}

// ---- characters
static int units_of(const char *utf8, uint16_t *out) {
    TextEntry e = {.most = TEXT_MOST};
    text_type(&e, utf8);
    memcpy(out, e.text, sizeof e.text);
    return e.n;
}
static void characters(void) {
    char s[32];
    const uint16_t all[] = {'a', 0x7f, 0x80, 0x7ff, 0x800, 0xffff, 0xd800, 0xdc00, 0xdbff, 0xdfff};
    static const char want[] = "a\x7f\xc2\x80\xdf\xbf\xe0\xa0\x80\xef\xbf\xbf\xf0\x90\x80\x80\xf4\x8f\xbf\xbf";
    SAME(text_utf8(all, 10, s, sizeof s), sizeof want - 1);
    CHECK(!strcmp(s, want), "%s", s);
    static const int whole[] = {0, 1, 2, 2, 4, 4, 6, 6, 6, 9, 9, 9, 12, 12, 12, 12, 16, 16, 16, 16, 20};
    SAME(text_utf8(all, 10, s, 0), 0);
    for (int size = 1; size <= 21; size++) {     // cut between characters
        memset(s, '!', sizeof s);
        const int n = whole[size - 1];
        CHECK((int)text_utf8(all, 10, s, (size_t)size) == n && !s[n] && s[size] == '!' && !memcmp(s, want, (size_t)n), "%d bytes: %s", size, s);
    }
    static const uint16_t halves[][2] = {{0xd800, 'x'}, {0xdc00, 0xd800}, {0xd800, 0xdc00}};
    text_utf8(halves[0], 2, s, sizeof s);
    CHECK(!strcmp(s, "\xef\xbf\xbdx"), "a half pair");
    text_utf8(halves[1], 2, s, sizeof s);
    CHECK(!strcmp(s, "\xef\xbf\xbd\xef\xbf\xbd"), "the wrong way round");
    text_utf8(halves[2], 1, s, sizeof s);
    CHECK(!strcmp(s, "\xef\xbf\xbd"), "the end");
    for (uint32_t c = 1; c < 0x110000; c += 1 + c / 64) {   // there and back
        if (c >= 0xd800 && c < 0xe000) continue;
        const uint16_t u[2] = {(uint16_t)(c < 0x10000 ? c : 0xd800 + ((c - 0x10000) >> 10)), (uint16_t)(0xdc00 + (c & 0x3ff))};
        text_utf8(u, c < 0x10000 ? 1 : 2, s, sizeof s);
        const char *p = s;
        CHECK(text_next(&p) == c && !*p && !text_next(&p) && !*p, "%#x", c);
    }
    static const struct { const char *text; uint32_t first; int bytes; } bad[] = {
        {"\x80x", 0xfffd, 1}, {"\xbf\xbf", 0xfffd, 1}, {"\xf8\x80\x80\x80", 0xfffd, 1}, {"\xf8x", 0xfffd, 1}, {"\xffx", 0xfffd, 1}, {"\xc3x", 0xfffd, 1}, {"\xe5\xb0x", 0xfffd, 2}, {"\xf0\x9f\x90x", 0xfffd, 3}, {"\xe5", 0xfffd, 1},
        {"\xed\xa0\x80", 0xfffd, 3}, {"\xed\xb0\x80", 0xfffd, 3}, {"\xf4\x90\x80\x80", 0xfffd, 4}, {"\xc0\x80", 0xfffd, 2}, {"\xc3\xc3\xa9", 0xfffd, 1}};
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
        const char *p = bad[i].text;
        const uint32_t c = text_next(&p);
        CHECK(c == bad[i].first && p == bad[i].text + bad[i].bytes, "bad %d: %#x, %d bytes", (int)i, c, (int)(p - bad[i].text));
    }
}

// ---- rules
static int takes(uint32_t closed, int digits, uint32_t c) { return text_takes(&(TextEntry){.closed = closed, .digits = digits}, c); }
static int is(const TextEntry *e, const char *want) {
    char s[3 * TEXT_MOST + 1];
    text_utf8(e->text, e->n, s, sizeof s);
    const int same = !strcmp(s, want) && !e->text[e->n];
    if (!same) printf("  the text is \"%s\"\n", s);
    return same;
}
static void rules(void) {
    static const char keys[] = " @%/\\5";
    for (int i = 0; i < 6; i++)
        for (int k = 0; k < 6; k++) SAME(takes(1u << (i + 1), 0, (uint8_t)keys[k]), i != k);
    SAME(takes(1, 0, ' '), 1);
    SAME(takes(~0u, 0, 'a') && takes(~0u, 0, 0x5c0f) && takes(~0u, 0, 0x1f434), 1);
    SAME(takes(0, 0, 0) || takes(0, 0, 9) || takes(0, 0, 0x1f) || takes(0, 0, 0x7f), 0);
    SAME(takes(0, 1, '0') && takes(0, 1, '9'), 1);
    SAME(takes(0, 1, '/') || takes(0, 1, ':') || takes(0, 1, 'a') || takes(0, 1, 0x1f434), 0);
    SAME(takes(1u << 6, 0, '0') || takes(1u << 6, 0, '9'), 0);

    TextEntry e = {.most = 5};
    text_type(&e, "ab\x01" "c");
    CHECK(is(&e, "abc") && e.n == 3, "typed");
    text_type(&e, "d\xf0\x9f\x90\xb4x");         // no room for a pair: the end
    CHECK(is(&e, "abcd"), "up to what has no room");
    text_type(&e, "efg");
    CHECK(is(&e, "abcde"), "full");
    text_rub_out(&e);
    CHECK(is(&e, "abcd"), "one less");
    e = (TextEntry){.most = 5, .fresh = 1, .n = 5, .text = u"Horse"};
    text_type(&e, "\n");
    CHECK(is(&e, "Horse") && e.fresh, "what is not taken changes nothing");
    text_type(&e, "\xf0\x9f\x90\xb4z");
    CHECK(is(&e, "\xf0\x9f\x90\xb4z") && e.n == 3 && !e.fresh, "typing replaces the first text");
    text_rub_out(&e);
    text_rub_out(&e);
    CHECK(is(&e, "") && !e.n, "a pair goes as one");
    text_rub_out(&e);
    CHECK(!e.n, "nothing left");
    e = (TextEntry){.most = 1, .fresh = 1, .n = 1, .text = u"A"};
    text_type(&e, "\xf0\x9f\x90\xb4");
    CHECK(is(&e, "A") && e.fresh, "a pair that never fits");
    e = (TextEntry){.most = 5, .fresh = 1, .n = 5, .text = u"Horse"};
    text_rub_out(&e);
    CHECK(is(&e, "") && !e.fresh, "the first text goes at once");
    e.most = 4;
    e.closed = 1 << 2;
    text_put(&e, (const uint16_t[]){'@', 0xdc00, 'a', 0xd800, 'b', 0xd800, 0xdc00, 0xd800}, 8);
    CHECK(is(&e, "ab\xf0\x90\x80\x80") && e.n == 4, "put: no half pairs, no closed keys");
    text_put(&e, u"abcdef", 6);
    CHECK(is(&e, "abcd"), "put: no more than fits");
    text_put(&e, (const uint16_t[]){'a', 'b', 'c', 0xd800, 0xdc00, 'd'}, 6);
    CHECK(is(&e, "abc"), "put: up to the pair");
    text_put(&e, (const uint16_t[]){'a', 0xd800, 0xdc00}, 2);
    CHECK(is(&e, "a"), "put: a half pair at the end");
}

// ---- the game's call
#define SHOW "_ZN2nn5swkbd12ShowKeyboardEPNS0_6StringERKNS0_15ShowKeyboardArgE"
static uint8_t request[0x548], work[0x1000];
static struct { uint16_t before, text[600]; } out;
static uint64_t string[2];
static void put32(int at, int32_t v) { memcpy(request + at, &v, 4); }
static void begin(int most) {                    // as for the horse's name, but `most`
    memset(request, 0, sizeof request);
    memset(&out, 0x55, sizeof out);
    put32(0x3ac, most);
    string[0] = AT(out.text);
    string[1] = sizeof out.text;
    log_text[0] = happened[0] = 0;
    memset(&asked, 0, sizeof asked);
}
static void begins_with(const uint16_t *text, int n, int at) {
    const uint64_t where[2] = {AT(work), sizeof work};
    memset(work, 0, sizeof work);
    memcpy(work + at, text, (size_t)n * 2);
    memcpy(request + (game_version >= 143 ? 0x518 : 0x4d0), where, 16);
    put32(0x3c0, at);
    put32(0x3c4, n);
}
static int got(const char *want) {               // the game's buffer, and nothing written past the text
    uint16_t u[TEXT_MOST + 1];
    const int n = units_of(want, u);
    return !memcmp(out.text, u, (size_t)n * 2 + 2) && out.text[n + 1] == 0x5555 && out.before == 0x5555;
}
static void the_call(void) {
    cpu.x[30] = 0x1ecbf68;
    CHECK(FATAL(CALL(SHOW, 0, AT(request))) && strstr(fatal_text, "main+0x1ecbf64"), "%s", fatal_text);
    CHECK(FATAL(CALL(SHOW, AT(string), 0)), "no request");
    begin(9);
    put32(0x1c, 0x2c);
    types = "Epo@na %\\";
    SAME(CALL(SHOW, AT(string), AT(request)), 0);
    CHECK(got("Epona "), "the horse's name");
    CHECK(did("away block1 window1 block0 back7 ") && !locked, "what happened");
    CHECK(is(&asked, "Horse") && asked.fresh && asked.most == 9 && !asked.least && asked.closed == 0x2c && !asked.digits && !asked.secret && !asked.prompt[0], "what the window got");
    CHECK(strstr(log_text, "main+0x1ecbf64") && log_has("Epona"), "in the log");
    begin(9);
    types = NULL;
    SAME(CALL(SHOW, AT(string), AT(request)), 0x29f);
    CHECK(got("") && log_has("cancelled"), "cancelled: an empty text");

    static const struct { int most, least, want_most, want_least; } limits[] = {{0, 0, 500, 0}, {-1, -1, 500, 0}, {500, 500, 500, 500}, {501, 0, 500, 0}, {1, 2, 1, 1}, {499, 3, 499, 3}};
    for (int i = 0; i < 6; i++) {
        begin(limits[i].most);
        put32(0x3b0, limits[i].least);
        CALL(SHOW, AT(string), AT(request));
        CHECK(asked.most == limits[i].want_most && asked.least == limits[i].want_least, "limits %d: %d to %d", i, asked.least, asked.most);
    }
    begin(9);
    put32(0x3b0, 3);
    types = "ab";
    SAME(CALL(SHOW, AT(string), AT(request)), 0x29f);
    CHECK(got(""), "too short is cancelled");
    types = "abc";
    SAME(CALL(SHOW, AT(string), AT(request)), 0);

    begin(9);
    put32(0, 1);
    put32(0x3b4, 1);
    types = "1a2";
    SAME(CALL(SHOW, AT(string), AT(request)), 0);
    CHECK(got("12") && asked.digits && asked.secret && !asked.n && !asked.fresh, "a number, and none of our name");
    CHECK(!strstr(log_text, "12") && log_has("a password"), "not in the log");
    put32(0, 2);
    CALL(SHOW, AT(string), AT(request));
    CHECK(!asked.digits, "another kind");
}

static void prompts(void) {
    types = "x";
    for (int which = 7; which >= 0; which--) {   // header, guide and sub text, in this order
        begin(9);
        static const struct { int at, most; } field[] = {{0x24, 64}, {0x1a8, 256}, {0xa6, 128}};
        for (int i = 0; i < 3; i++)
            for (int k = 0; k <= field[i].most && which >> i & 1; k++) request[field[i].at + 2 * k] = (uint8_t)((k ? 'A' : 'a') + i);
        CALL(SHOW, AT(string), AT(request));
        const int first = which & 1 ? 0 : which & 2 ? 1 : 2, n = which ? field[first].most : 0;
        CHECK(length(asked.prompt, PROMPT_MOST) == n && (!n || (asked.prompt[0] == 'a' + first && asked.prompt[n - 1] == 'A' + first)), "prompt %d: %d", which, length(asked.prompt, PROMPT_MOST));
    }
}

static void beginnings(void) {
    set("TOTK_SWKBD_ANSWER", "<initial>");
    for (game_version = 121; game_version <= 143; game_version += 22) {
        begin(9);
        begins_with(u"Zelda", 5, 6);
        SAME(CALL(SHOW, AT(string), AT(request)), 0);
        CHECK(got("Zelda") && log_has("own start"), "the game's text");
        begin(3);
        begins_with(u"Zelda", 4, 0);
        CALL(SHOW, AT(string), AT(request));
        CHECK(got("Zel"), "by the rules");
        begin(9);
        begin(9);
        begins_with(u"Zelda", 4, 0);
        CALL(SHOW, AT(string), AT(request));
        CHECK(got("Zeld"), "as many as it says");
        begin(9);
        begins_with(u"Z", 1, 0);
        CALL(SHOW, AT(string), AT(request));
        CHECK(got("Z"), "a short one");
        begin(9);
        begins_with(u"Zelda", 5, 0xff6);
        CALL(SHOW, AT(string), AT(request));
        CHECK(got("Zelda"), "at the very end of the buffer");
        put32(0x3c4, 6);
        CALL(SHOW, AT(string), AT(request));
        CHECK(got("Horse") && log_has("our start"), "past the end");
        put32(0x3c4, 5);
        put32(0x3c0, -2);
        CALL(SHOW, AT(string), AT(request));
        CHECK(got("Horse"), "before the start");
        begins_with(u"Zelda", 5, 0);
        put32(0x3c0, -2);
        ST64(request + (game_version >= 143 ? 0x518 : 0x4d0), AT(work + 2));
        CALL(SHOW, AT(string), AT(request));
        CHECK(got("Horse"), "before the start, where there is a text");
        begins_with(u"", 0, 0);
        CALL(SHOW, AT(string), AT(request));
        CHECK(got("Horse"), "none");
        begins_with(u"", 1, 0);
        CALL(SHOW, AT(string), AT(request));
        CHECK(got("Horse"), "an empty one");
        begins_with(u"Zelda", 5, 0);
        memset(request + (game_version >= 143 ? 0x518 : 0x4d0), 0, 8);
        CALL(SHOW, AT(string), AT(request));
        CHECK(got("Horse"), "no buffer");
    }
    game_version = GAME_VERSION;
    static uint16_t longest[600];
    for (int i = 0; i < 600; i++) longest[i] = 'z';
    begin(0);
    begins_with(longest, 600, 0);
    CALL(SHOW, AT(string), AT(request));
    CHECK(out.text[499] == 'z' && !out.text[500], "500 at most");
}

static void answers(void) {
    begin(9);
    set("TOTK_SWKBD_ANSWER", "Epona");
    SAME(CALL(SHOW, AT(string), AT(request)), 0);
    CHECK(got("Epona") && did("away back7 ") && log_has("TOTK_SWKBD_ANSWER"), "no window");
    set("TOTK_SWKBD_ANSWER", "<cancel>");
    SAME(CALL(SHOW, AT(string), AT(request)), 0x29f);
    begin(9);
    put32(0x1c, 4);
    set("TOTK_SWKBD_ANSWER", "@");
    SAME(CALL(SHOW, AT(string), AT(request)), 0);
    CHECK(got(""), "nothing of it is taken");
    types = "x";
    set("TOTK_SWKBD_ANSWER", "");
    begin(9);
    CALL(SHOW, AT(string), AT(request));
    CHECK(got("x"), "an empty setting is none");
    set("TOTK_SWKBD_ANSWER", "a\xf0\x90\x80\x80z");
    static const struct { int size; const char *want; } sizes[] = {{10, "a\xf0\x90\x80\x80z"}, {9, "a\xf0\x90\x80\x80"}, {8, "a\xf0\x90\x80\x80"}, {6, "a"}, {4, "a"}, {3, ""}, {2, ""}};
    for (int i = 0; i < 7; i++) {
        begin(9);
        string[1] = (uint64_t)sizes[i].size;
        CALL(SHOW, AT(string), AT(request));
        CHECK(got(sizes[i].want), "a buffer of %d bytes", sizes[i].size);
    }
    begin(9);
    string[1] = 1;
    CALL(SHOW, AT(string), AT(request));
    string[0] = 0;
    string[1] = 100;
    SAME(CALL(SHOW, AT(string), AT(request)), 0);
    CHECK(out.text[0] == 0x5555, "no room for anything");
    begin(9);
    request[0x3bd] = 1;
    string[1] = 6;
    CALL(SHOW, AT(string), AT(request));
    CHECK(!strcmp((char *)out.text, "a\xf0\x90\x80\x80"), "UTF-8");
    string[1] = 0;
    out.text[0] = 0x5555;
    CALL(SHOW, AT(string), AT(request));
    CHECK(out.text[0] == 0x5555, "UTF-8 without room");
}

int main(void) {
    characters();
    rules();
    the_call();
    prompts();
    beginnings();
    answers();
    DONE("textentry");
}
