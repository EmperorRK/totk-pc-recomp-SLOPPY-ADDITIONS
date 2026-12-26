// runtime/textentry_sdl.c: the text entry window for SDL, with the test in SDL's place. What the window shows is kept as
// lines of text, so the test reads it like a player.
#include <SDL3/SDL.h>

#include "cfg.h"
#include "input_sdl.h"
#include "platform/platform.h"
#include "services_check.h"
#include "ui_text.h"
#include MODULE

// ---- SDL
struct SDL_Window { int open; };
struct SDL_Renderer { int open; };
struct SDL_Gamepad { int type, label[4]; };
static SDL_Window game, window;
static SDL_Renderer paint;
static SDL_Gamepad pads[2];
static int no_window, no_paint, pads_there, pad_open, typing, raised, pictures, opened_pads;
static char title[64];
static struct { float x, y; char text[64]; uint8_t ink[3]; } shown[64], next[64];
static struct { SDL_FRect at; uint8_t ink[3]; } fills[8];
static int shown_n, next_n, fills_n, cleared;
static uint8_t ink[3];
int SDL_tolower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
const char *SDL_GetError(void) { return "why"; }
SDL_Window *SDL_CreateWindow(const char *t, int w, int h, uint64_t f) {
    snprintf(title, sizeof title, "%s %dx%d %d", t, w, h, (int)f);
    window.open = !no_window;
    return no_window ? NULL : &window;
}
SDL_Renderer *SDL_CreateRenderer(SDL_Window *w, const char *name) { (void)w, (void)name; paint.open = !no_paint; return no_paint ? NULL : &paint; }
void SDL_DestroyWindow(SDL_Window *w) { if (!w->open || paint.open) rt_fatal("the wrong order"); w->open = 0; }
void SDL_DestroyRenderer(SDL_Renderer *r) { if (!r->open) rt_fatal("closed twice"); r->open = 0; }
SDL_WindowID SDL_GetWindowID(SDL_Window *w) { return w == &window ? 5 : 1; }
bool SDL_StartTextInput(SDL_Window *w) { return typing = w == &window; }
bool SDL_StopTextInput(SDL_Window *w) { (void)w; typing = 0; return true; }
bool SDL_RaiseWindow(SDL_Window *w) { return raised = w == &window; }
static int lists;
SDL_JoystickID *SDL_GetGamepads(int *n) {
    SDL_JoystickID *l = calloc(4, sizeof *l);
    lists++;
    for (int i = 0; i < pads_there; i++) l[i] = 20 + (unsigned)i;
    *n = pads_there;
    return l;
}
void SDL_free(void *p) { lists -= p != NULL; free(p); }
SDL_Gamepad *SDL_GetGamepadFromID(SDL_JoystickID id) { return id >= 20 && id < 22 && pad_open >> (id - 20) & 1 ? &pads[id - 20] : NULL; }
SDL_Gamepad *SDL_OpenGamepad(SDL_JoystickID id) { opened_pads++; return &pads[id - 20]; }
void SDL_CloseGamepad(SDL_Gamepad *g) { opened_pads -= g != NULL; }
SDL_GamepadButtonLabel SDL_GetGamepadButtonLabel(SDL_Gamepad *g, SDL_GamepadButton b) { return (SDL_GamepadButtonLabel)g->label[b]; }
SDL_GamepadType SDL_GetGamepadType(SDL_Gamepad *g) { return (SDL_GamepadType)g->type; }
bool SDL_SetRenderDrawColor(SDL_Renderer *r, uint8_t a, uint8_t b, uint8_t c, uint8_t d) { (void)r; memcpy(ink, (uint8_t[]){a, b, c}, 3); return d == 255; }
bool SDL_SetRenderScale(SDL_Renderer *r, float x, float y) { (void)r; return x == 4 && y == 4; }
bool SDL_RenderClear(SDL_Renderer *r) { if (!r->open) rt_fatal("drawn after closing"); cleared = ink[0]; next_n = fills_n = 0; return true; }
bool SDL_RenderFillRect(SDL_Renderer *r, const SDL_FRect *at) { (void)r; fills[fills_n].at = *at; memcpy(fills[fills_n++].ink, ink, 3); return true; }
bool SDL_RenderDebugText(SDL_Renderer *r, float x, float y, const char *t) {
    (void)r;
    next[next_n].x = x, next[next_n].y = y;
    memcpy(next[next_n].ink, ink, 3);
    snprintf(next[next_n++].text, sizeof next[0].text, "%s", t);
    return true;
}
bool SDL_RenderPresent(SDL_Renderer *r) { (void)r; memcpy(shown, next, sizeof shown); shown_n = next_n; pictures++; return true; }
static const char *line(int y) {                 // what is shown at this height, from its first letter on
    for (int i = 0; i < shown_n; i++) if (shown[i].y == (float)y) return shown[i].text;
    return "(nothing)";
}

// ---- the port
static const char *test;
const char *cfg_get(const char *n) { return !strcmp(n, "TOTK_SWKBD_TEST") ? test : NULL; }
const char *ui_text(UiTextId id) { return id == UI_SWKBD_TITLE ? "Title" : id == UI_SWKBD_PROMPT ? "Prompt" : "?"; }
const char *ui_text_in(const char *l, UiTextId id) {
    if (strcmp(l, "en")) return "?";
    return id == UI_SWKBD_SDL_KEYS_HINT ? "Keys" : id == UI_SWKBD_SDL_PAD_HINT1 ? "%s add %s delete" : id == UI_SWKBD_SDL_PAD_HINT2 ? "%s case %s cancel" : "?";
}
void plat_event_init(PlatEvent *e, int manual, int set) { e->manual = manual; e->set = set; }
void plat_event_set(PlatEvent *e) { e->set = 1; }
static int waits;
void plat_event_wait(PlatEvent *e) { waits++; if (!e->set) rt_fatal("waits for ever"); }
static int without_game;
SDL_Window *gfx_window_sdl(void) { return without_game ? NULL : &game; }
static void (*player)(void);
void gfx_window_sdl_run(void (*fn)(void *), void *arg) { fn(arg); if (box.window && player) player(); }

// ---- the player
static int event(uint32_t type, uint32_t id, int code, const char *text) {
    SDL_Event e = {0};
    e.type = type;
    if (type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) e.gbutton.which = id, e.gbutton.button = (uint8_t)code;
    else e.window.windowID = id;
    if (type == SDL_EVENT_KEY_DOWN) e.key.scancode = (SDL_Scancode)code;
    if (type == SDL_EVENT_TEXT_INPUT) e.text.text = text;
    return swkbd_sdl_event(&e);
}
static void type(const char *text) { SAME(event(SDL_EVENT_TEXT_INPUT, 5, 0, text), 1); }
static void hit(int code) { SAME(event(SDL_EVENT_KEY_DOWN, 5, code, NULL), 1); }
static void push(int button) { SAME(event(SDL_EVENT_GAMEPAD_BUTTON_DOWN, 20, button, NULL), 1); }
enum { S = SDL_GAMEPAD_BUTTON_SOUTH, E = SDL_GAMEPAD_BUTTON_EAST, N = SDL_GAMEPAD_BUTTON_NORTH, START = SDL_GAMEPAD_BUTTON_START, SHOULDER = SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,
       UP = SDL_GAMEPAD_BUTTON_DPAD_UP, DOWN = SDL_GAMEPAD_BUTTON_DPAD_DOWN, L = SDL_GAMEPAD_BUTTON_DPAD_LEFT, R = SDL_GAMEPAD_BUTTON_DPAD_RIGHT };

static TextEntry entry;
static int asking(const char *begins, void (*does)(void)) {
    TextEntry e = {.most = entry.most ? entry.most : 9, .least = entry.least, .digits = entry.digits, .secret = entry.secret, .closed = entry.closed};
    memcpy(e.prompt, entry.prompt, sizeof e.prompt);
    text_type(&e, begins);
    e.fresh = e.n > 0;
    player = does;
    waits = 0;
    const int r = text_ask(&e);
    if (!test && !without_game) SAME(waits, 1);
    CHECK(!window.open && !paint.open && !typing && !opened_pads && !lists, "all is closed");
    entry = e;
    SAME(event(SDL_EVENT_KEY_DOWN, 5, SDL_SCANCODE_A, NULL), 0);   // closed: no event is ours
    SAME(event(SDL_EVENT_GAMEPAD_BUTTON_DOWN, 20, S, NULL), 0);
    return r;
}
static int says(const char *want) {
    char s[3 * TEXT_MOST + 1];
    text_utf8(entry.text, entry.n, s, sizeof s);
    if (strcmp(s, want)) printf("  the text is \"%s\"\n", s);
    return !strcmp(s, want);
}
static void as_new(void) { memset(&entry, 0, sizeof entry); }

static void accepts(void) {
    CHECK(!strcmp(title, "Title 1280x720 0") && typing && raised && pictures == 1 && cleared == 24, "%s", title);
    CHECK(!strcmp(line(4), "Prompt") && !strcmp(line(20), "Horse") && !strcmp(line(116), "Keys"), "%s, %s, %s", line(4), line(20), line(116));
    CHECK(fills_n == 2 && fills[0].at.x == 4 && fills[0].at.y == 20 && fills[0].at.w == 40 && fills[0].at.h == 8 && fills[0].ink[2] == 160, "the first text is marked");
    CHECK(fills[1].at.x == 2 && fills[1].at.y == 38 && fills[1].at.w == 12 && fills[1].at.h == 12 && fills[1].ink[0] == 200, "the letter that is chosen");
    CHECK(shown_n == 43 && !strcmp(line(40), "A") && !strcmp(line(58), "K") && !strcmp(line(76), "U") && !strcmp(line(94), "4") && shown[39].x == 4 + 7 * 14 && !strcmp(shown[39].text, "."), "the letters");
    CHECK(shown[2].ink[0] == 24 && shown[3].ink[0] == 240 && shown[1].ink[0] == 240 && shown[0].ink[0] == 240 && shown[42].ink[0] == 240, "their colours");
    SAME(event(SDL_EVENT_WINDOW_EXPOSED, 5, 0, NULL), 1);
    SAME(pictures, 2);
    SAME(event(SDL_EVENT_WINDOW_EXPOSED, 1, 0, NULL), 0);   // other windows and events
    SAME(event(SDL_EVENT_WINDOW_CLOSE_REQUESTED, 1, 0, NULL), 0);
    SAME(event(SDL_EVENT_TEXT_INPUT, 1, 0, "x"), 0);
    SAME(event(SDL_EVENT_KEY_DOWN, 1, SDL_SCANCODE_ESCAPE, NULL), 0);
    SAME(event(SDL_EVENT_KEY_UP, 5, 0, NULL), 0);
    SAME(pictures, 2);
    hit(SDL_SCANCODE_A);                         // its letter comes as text
    hit(SDL_SCANCODE_RETURN);
}
static void types_(void) {
    type("Z");
    type("elda");
    CHECK(!strcmp(line(20), "Zelda_") && fills_n == 1, "%s", line(20));
    hit(SDL_SCANCODE_BACKSPACE);
    CHECK(!strcmp(line(20), "Zeld_"), "%s", line(20));
    hit(SDL_SCANCODE_KP_ENTER);
}
static void rubs_out(void) { hit(SDL_SCANCODE_BACKSPACE); CHECK(!strcmp(line(20), "_"), "%s", line(20)); hit(SDL_SCANCODE_RETURN); }
static void escapes(void) { hit(SDL_SCANCODE_ESCAPE); }
static void closes(void) { SAME(event(SDL_EVENT_WINDOW_CLOSE_REQUESTED, 5, 0, NULL), 1); }
static void cancels(void) { push(N); }
static void too_short(void) {
    hit(SDL_SCANCODE_BACKSPACE);
    type("ab");
    hit(SDL_SCANCODE_RETURN);
    hit(SDL_SCANCODE_KP_ENTER);
    push(START);
    CHECK(window.open, "two of three");
    push(S);
    push(START);
}
static void with_the_pad(void) {
    static const struct { int button; const char *text; } way[] = {
        {S, "A_"}, {L, 0}, {UP, 0}, {S, "AA_"}, {R, 0}, {S, "AAB_"}, {E, "AA_"}, {DOWN, 0}, {S, "AAL_"}, {SHOULDER, 0}, {S, "AALl_"}, {SHOULDER, 0}, {UP, 0}, {S, "AALlB_"}, {E, 0}, {E, 0}, {E, 0}, {E, 0}, {E, "_"},
        {DOWN, 0}, {L, 0}, {L, 0}, {S, "K_"}, {E, "_"}, {UP, 0}, {R, 0},   // left stops at the start of a row
        {R, 0}, {R, 0}, {R, 0}, {R, 0}, {R, 0}, {R, 0}, {R, 0}, {R, 0}, {S, "J_"}, {R, 0}, {S, "JJ_"}, {DOWN, 0}, {DOWN, 0}, {S, "JJ3_"}, {DOWN, 0}, {S, "JJ33_"}, {L, 0}, {L, 0}, {DOWN, 0}, {S, "JJ33._"},
        {R, 0}, {S, "JJ33.._"}, {DOWN, 0}, {L, 0}, {S, "JJ33..-_"}, {SDL_GAMEPAD_BUTTON_WEST, "JJ33..-_"}, {START, 0}};
    for (size_t i = 0; i < sizeof way / sizeof *way; i++) {
        push(way[i].button);
        if (way[i].text) CHECK(!strcmp(line(20), way[i].text), "step %d: %s, wanted %s", (int)i, line(20), way[i].text);
    }
}
static void small_letters(void) { push(SHOULDER); CHECK(!strcmp(line(40), "a") && !strcmp(line(94), "4"), "%s", line(40)); hit(SDL_SCANCODE_RETURN); }

static char hints[2][64];
static void reads_hints(void) { strcpy(hints[0], line(130)); strcpy(hints[1], line(144)); hit(SDL_SCANCODE_RETURN); }
static void other_pad(void) { event(SDL_EVENT_GAMEPAD_BUTTON_DOWN, 21, R, NULL); reads_hints(); }
static void unknown_pad(void) { event(SDL_EVENT_GAMEPAD_BUTTON_DOWN, 99, R, NULL); reads_hints(); }
static int hinted(void (*player_does)(void), const char *a, const char *b) {
    asking("Horse", player_does);
    const int same = !strcmp(hints[0], a) && !strcmp(hints[1], b);
    if (!same) printf("  the hints are \"%s\", \"%s\"\n", hints[0], hints[1]);
    return same;
}
static char seen[64];
static float marked;
static void looks(void) { strcpy(seen, line(20)); marked = fills_n > 1 ? fills[0].at.w : 0; hit(SDL_SCANCODE_RETURN); }
static void types_more(void) { type("\xc3\xa9"); looks(); }
static void types_long(void) { type("012345678901234567890123456789012345678"); looks(); }

int main(void) {
    CHECK(asking("Horse", accepts) == 1 && says("Horse"), "accepted");
    as_new();
    CHECK(asking("Horse", types_) == 1 && says("Zeld"), "typed");
    as_new();
    CHECK(asking("Horse", rubs_out) == 1 && says(""), "rubbed out");
    as_new();
    SAME(asking("Horse", escapes), 0);
    SAME(asking("Horse", closes), 0);
    SAME(asking("Horse", cancels), 0);
    as_new();
    entry.least = 3;
    CHECK(asking("Horse", too_short) == 1 && says("abA"), "long enough");
    as_new();
    CHECK(asking("Horse", with_the_pad) == 1 && says("JJ33..-"), "with the controller");
    as_new();
    asking("Horse", small_letters);
    asking("Horse", looks);                      // capitals again
    SAME(*line(40), 'A');

    as_new();
    entry.prompt[0] = 'N', entry.prompt[1] = 0xe9;
    asking("Horse", looks);
    CHECK(!strcmp(line(4), "N\xc3\xa9"), "the game's prompt: %s", line(4));
    entry.secret = 1;
    entry.most = 9;
    asking("a\xc3\xa9\xf0\x9f\x90\xb4", looks);
    CHECK(!strcmp(seen, "***") && marked == 24, "a password: %s, %g", seen, marked);
    asking("a\xc3\xa9", types_more);
    CHECK(!strcmp(seen, "*_"), "a password: %s", seen);
    as_new();
    entry.most = 100;
    asking("0123456789012345678901234567890123456789abcdefgh\xc3\xa9", looks);
    CHECK(!strcmp(seen, "0123456789012345678901234567" "89" "abcdefgh\xc3\xa9") && marked == 39 * 8, "the end of a long text: %s, %g", seen, marked);

    asking("01234567890123456789012345678901234567", types_more);
    CHECK(!strcmp(seen, "\xc3\xa9_"), "typing: %s", seen);
    asking("Horse", types_long);
    CHECK(!strcmp(seen, "12345678901234567890123456789012345678_"), "a long text and the cursor: %s", seen);

    CHECK(hinted(reads_hints, "A add B delete", "LB case Y cancel"), "no controller");
    pads_there = 2;
    pads[0] = (SDL_Gamepad){SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO, {[S] = 2, [E] = 1, [N] = 3}};
    pads[1] = (SDL_Gamepad){SDL_GAMEPAD_TYPE_PS5, {[S] = SDL_GAMEPAD_BUTTON_LABEL_CROSS, [N] = SDL_GAMEPAD_BUTTON_LABEL_Y}};
    CHECK(hinted(reads_hints, "B add A delete", "L case X cancel"), "one that we open");
    pad_open = 1;
    CHECK(hinted(reads_hints, "B add A delete", "L case X cancel"), "one that is open");
    pad_open = 3;
    CHECK(hinted(other_pad, "A add B delete", "L1 case Y cancel"), "the one used last");
    CHECK(hinted(unknown_pad, "B add A delete", "L case X cancel"), "a button of none we know");
    static const struct { int type; const char *hint; } types[] = {{SDL_GAMEPAD_TYPE_PS3, "L1 case X cancel"}, {SDL_GAMEPAD_TYPE_PS4, "L1 case X cancel"}, {SDL_GAMEPAD_TYPE_XBOXONE, "LB case X cancel"},
        {SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR, "L case X cancel"}, {SDL_GAMEPAD_TYPE_GAMECUBE, "LB case X cancel"}};
    for (int i = 0; i < 5; i++) {
        pads[0].type = types[i].type;
        CHECK(hinted(reads_hints, "B add A delete", types[i].hint), "kind %d", i);
    }

    as_new();
    test = "ok";
    CHECK(asking("Horse", NULL) == 1 && says("Horse"), "the test's ok");
    pictures = 0;
    test = "cancel";
    SAME(asking("Horse", NULL), 0);
    SAME(pictures, 0);
    test = "";
    SAME(asking("Horse", escapes), 0);
    test = NULL;
    for (int i = 0; i < 3; i++) {                // no window: the text as it is
        without_game = i == 0, no_window = i == 1, no_paint = i == 2;
        log_text[0] = 0;
        CHECK(asking("Horse", NULL) == 1 && says("Horse") && log_has(i ? "no text entry window: why" : "no window to ask in"), "no window %d", i);
        SAME(asking("", NULL), 0);
    }
    DONE("textentry_sdl");
}
