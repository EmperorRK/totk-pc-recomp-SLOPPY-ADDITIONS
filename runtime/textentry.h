// Typing a text for the game, in place of the console's keyboard: the text with its rules (textentry.c), and the window
// it is typed in (textentry_win.c for Windows, textentry_sdl.c elsewhere). The game asks for one in sys_keyboard.c.
#pragma once
#include <stddef.h>
#include <stdint.h>

enum { TEXT_MOST = 500, PROMPT_MOST = 256 };     // UTF-16 units

typedef struct {
    uint16_t text[TEXT_MOST + 1];                // what stands there now; a zero follows it
    int n;
    int fresh;                                   // still the text it began with: typing replaces it
    int least, most;                             // units the game wants
    int digits;                                  // only these
    int secret;                                  // a password: not to be shown or logged
    uint32_t closed;                             // keys the game does not want: bit 1 space, 2 @, 3 %, 4 /, 5 backslash, 6 digits
    uint16_t prompt[PROMPT_MOST + 1];            // what is asked for
} TextEntry;

// The window: shows the text and has the player change it. Called on the game's thread, returns when it is closed: 1 when
// the player is done, 0 when cancelled.
int text_ask(TextEntry *e);

int text_takes(const TextEntry *e, uint32_t character);
void text_type(TextEntry *e, const char *utf8);  // at the end, up to the first character that has no room
void text_rub_out(TextEntry *e);                 // the last character, or all of a fresh text
void text_put(TextEntry *e, const uint16_t *units, int n);   // instead of all there is, by the same rules

// Between UTF-16 and UTF-8. A half pair and what is not UTF-8 become U+FFFD.
size_t text_utf8(const uint16_t *units, int n, char *out, size_t size);   // whole characters and a zero; without the zero
uint32_t text_next(const char **utf8);           // takes one character off; 0 at the end
