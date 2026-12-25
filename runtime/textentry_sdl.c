// The window of textentry.h for SDL, which has no dialogs: a window that shows the text and a field of letters. The
// keyboard types into it. A controller's cross moves over the letters; its lower button adds one, the right one takes
// the last away, the upper one cancels, the left shoulder changes capitals, Start is OK. The window lives on the thread
// that has all the windows and their events; the game's thread waits. Without a game window the text stays as it began.
//   TOTK_SWKBD_TEST=ok, or cancel: closes the window that way at once
#include <stdio.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "cfg.h"
#include "host.h"
#include "input_sdl.h"
#include "platform/platform.h"
#include "textentry.h"
#include "ui_text.h"

int swkbd_sdl_event(const SDL_Event *event);     // called for every event by gfx_window_sdl.c

static const char letters[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-.";
enum { LETTERS = sizeof letters - 1, ACROSS = 10 };

static struct {
    TextEntry *entry;
    SDL_Window *window;                          // NULL: closed
    SDL_Renderer *paint;
    SDL_Gamepad *pad;                            // the one used last, for the names of its buttons
    SDL_Gamepad *opened;                         // one we opened ourselves
    int at, small;                               // the letter the controller is on; small letters
    int done;                                    // the answer
    PlatEvent closed;
} box;

static char letter(int i) { return box.small ? (char)SDL_tolower(letters[i]) : letters[i]; }

// ---- the picture, drawn with SDL's own font of 8x8 dots four times as large: 40 letters across, 22 lines
enum { ZOOM = 4, DOT = 8, LEFT = 4, FITS = 39 };
typedef enum { PAPER, INK, MARKED, CHOSEN } Colour;
static void colour(Colour c) {
    static const uint8_t rgb[][3] = {{24, 24, 32}, {240, 240, 240}, {64, 96, 160}, {200, 160, 40}};
    SDL_SetRenderDrawColor(box.paint, rgb[c][0], rgb[c][1], rgb[c][2], 255);
}
static void write_line(int y, const char *text) { SDL_RenderDebugText(box.paint, LEFT, (float)y, text); }

static const char *button_name(SDL_GamepadButton button, const char *usual) {
    static const char *const names[] = {[SDL_GAMEPAD_BUTTON_LABEL_A] = "A", [SDL_GAMEPAD_BUTTON_LABEL_B] = "B", [SDL_GAMEPAD_BUTTON_LABEL_X] = "X", [SDL_GAMEPAD_BUTTON_LABEL_Y] = "Y"};
    const unsigned label = box.pad ? SDL_GetGamepadButtonLabel(box.pad, button) : 0;
    return label < SDL_arraysize(names) && names[label] ? names[label] : usual;
}
static const char *shoulder_name(void) {
    const SDL_GamepadType type = box.pad ? SDL_GetGamepadType(box.pad) : SDL_GAMEPAD_TYPE_UNKNOWN;
    if (type >= SDL_GAMEPAD_TYPE_PS3 && type <= SDL_GAMEPAD_TYPE_PS5) return "L1";
    return type >= SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO && type <= SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR ? "L" : "LB";
}

// The end of the text, as much as fits; a star for each character of a password.
static void draw_text(void) {
    const TextEntry *e = box.entry;
    char all[3 * TEXT_MOST + 2];
    const char *from = all;
    int n = 0;
    text_utf8(e->text, e->n, all, sizeof all);
    for (const char *p = all; text_next(&p);) n++;
    if (e->secret) {
        memset(all, '*', (size_t)n);
        all[n] = 0;
    }
    if (!e->fresh) {                             // the cursor
        strcat(all, "_");
        n++;
    }
    for (; n > FITS; n--) text_next(&from);
    if (e->fresh) {
        colour(MARKED);
        SDL_RenderFillRect(box.paint, &(SDL_FRect){LEFT, 20, (float)(n * DOT), DOT});
        colour(INK);
    }
    write_line(20, from);
}

static void draw(void) {
    char line[3 * PROMPT_MOST + 1];
    int n = 0;
    while (box.entry->prompt[n]) n++;
    text_utf8(box.entry->prompt, n, line, sizeof line);
    SDL_SetRenderScale(box.paint, ZOOM, ZOOM);
    colour(PAPER);
    SDL_RenderClear(box.paint);
    colour(INK);
    write_line(4, n ? line : ui_text(UI_SWKBD_PROMPT));
    draw_text();
    for (int i = 0; i < LETTERS; i++) {
        const float x = (float)(LEFT + i % ACROSS * 14), y = (float)(40 + i / ACROSS * 18);
        if (i == box.at) {
            colour(CHOSEN);
            SDL_RenderFillRect(box.paint, &(SDL_FRect){x - 2, y - 2, DOT + 4, DOT + 4});
        }
        colour(i == box.at ? PAPER : INK);
        SDL_RenderDebugText(box.paint, x, y, (char[]){letter(i), 0});
    }
    colour(INK);
    // The font has no letters but the English ones, so the hints are English in every language.
    write_line(116, ui_text_in("en", UI_SWKBD_SDL_KEYS_HINT));
    snprintf(line, sizeof line, ui_text_in("en", UI_SWKBD_SDL_PAD_HINT1), button_name(SDL_GAMEPAD_BUTTON_SOUTH, "A"), button_name(SDL_GAMEPAD_BUTTON_EAST, "B"));
    write_line(130, line);
    snprintf(line, sizeof line, ui_text_in("en", UI_SWKBD_SDL_PAD_HINT2), shoulder_name(), button_name(SDL_GAMEPAD_BUTTON_NORTH, "Y"));
    write_line(144, line);
    SDL_RenderPresent(box.paint);
}

// ---- opening and closing, on the windows' thread
static void close_box(int done) {
    box.done = done;
    if (box.opened) SDL_CloseGamepad(box.opened);
    SDL_StopTextInput(box.window);
    SDL_DestroyRenderer(box.paint);
    SDL_DestroyWindow(box.window);
    box.window = NULL;
    plat_event_set(&box.closed);
}
static void find_pad(void) {
    int n = 0;
    SDL_JoystickID *pads = SDL_GetGamepads(&n);
    if (pads && n > 0 && !(box.pad = SDL_GetGamepadFromID(pads[0]))) box.pad = box.opened = SDL_OpenGamepad(pads[0]);
    SDL_free(pads);
}
static void open_box(void *test) {
    SDL_Window *window = SDL_CreateWindow(ui_text(UI_SWKBD_TITLE), 1280, 720, 0);
    box.paint = window ? SDL_CreateRenderer(window, NULL) : NULL;
    if (!box.paint) {
        rt_log("swkbd: no text entry window: %s", SDL_GetError());
        if (window) SDL_DestroyWindow(window);
        plat_event_set(&box.closed);
        return;
    }
    box.window = window;
    find_pad();
    SDL_StartTextInput(window);
    SDL_RaiseWindow(window);
    draw();
    if (test) close_box(1);
}

// ---- what the player does
static void ok(void) {
    if (box.entry->n >= box.entry->least) close_box(1);
}
static void press(SDL_GamepadButton button) {
    const int column = box.at % ACROSS;
    switch (button) {
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: box.at -= column > 0; break;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: box.at += column < ACROSS - 1 && box.at < LETTERS - 1; break;
    case SDL_GAMEPAD_BUTTON_DPAD_UP: box.at -= box.at >= ACROSS ? ACROSS : 0; break;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: box.at += box.at + ACROSS < LETTERS ? ACROSS : 0; break;
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: box.small = !box.small; break;
    case SDL_GAMEPAD_BUTTON_SOUTH: text_type(box.entry, (char[]){letter(box.at), 0}); break;
    case SDL_GAMEPAD_BUTTON_EAST: text_rub_out(box.entry); break;
    case SDL_GAMEPAD_BUTTON_NORTH: close_box(0); break;
    case SDL_GAMEPAD_BUTTON_START: ok(); break;
    default: break;
    }
}
static void key(SDL_Scancode code) {
    if (code == SDL_SCANCODE_BACKSPACE) text_rub_out(box.entry);
    else if (code == SDL_SCANCODE_ESCAPE) close_box(0);
    else if (code == SDL_SCANCODE_RETURN || code == SDL_SCANCODE_KP_ENTER) ok();
}

// 1 when the event is ours. While the window is open every button of a controller is.
int swkbd_sdl_event(const SDL_Event *event) {
    if (!box.window) return 0;
    const SDL_WindowID own = SDL_GetWindowID(box.window);
    if (event->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
        SDL_Gamepad *pad = SDL_GetGamepadFromID(event->gbutton.which);
        if (pad) box.pad = pad;
        press((SDL_GamepadButton)event->gbutton.button);
    } else if (event->type == SDL_EVENT_TEXT_INPUT && event->text.windowID == own) text_type(box.entry, event->text.text);
    else if (event->type == SDL_EVENT_KEY_DOWN && event->key.windowID == own) key(event->key.scancode);
    else if (event->type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && event->window.windowID == own) close_box(0);
    else if (event->type != SDL_EVENT_WINDOW_EXPOSED || event->window.windowID != own) return 0;
    if (box.window) draw();
    return 1;
}

int text_ask(TextEntry *e) {
    const char *test = cfg_get("TOTK_SWKBD_TEST");
    if (test && !strcmp(test, "cancel")) return 0;
    const int at_once = test && !strcmp(test, "ok");
    memset(&box, 0, sizeof box);
    box.entry = e;
    box.done = e->n > 0;                         // without a window
    if (gfx_window_sdl()) {
        plat_event_init(&box.closed, 1, 0);
        gfx_window_sdl_run(open_box, at_once ? &box : NULL);
        plat_event_wait(&box.closed);
    } else rt_log("swkbd: no window to ask in, the text stays as it is");
    return box.done;
}
