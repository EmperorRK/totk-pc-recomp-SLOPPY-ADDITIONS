// The few names of SDL3 that the modules under test use; the tests play the part of SDL itself.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#define SDLCALL
#define SDL_INIT_AUDIO 0x10u
#define SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK 0xffffffffu
enum { SDL_AUDIO_F32 = 0x8120 };
typedef uint32_t SDL_AudioDeviceID;
typedef struct { int format, channels, freq; } SDL_AudioSpec;
typedef struct SDL_AudioStream SDL_AudioStream;
typedef void (*SDL_AudioStreamCallback)(void *user, SDL_AudioStream *stream, int bytes, int total);
bool SDL_InitSubSystem(uint32_t what);
void SDL_QuitSubSystem(uint32_t what);
uint32_t SDL_WasInit(uint32_t what);
const char *SDL_GetError(void);
void SDL_free(void *p);
SDL_AudioDeviceID *SDL_GetAudioPlaybackDevices(int *count);
const char *SDL_GetAudioDeviceName(SDL_AudioDeviceID id);
bool SDL_GetAudioDeviceFormat(SDL_AudioDeviceID id, SDL_AudioSpec *spec, int *frames);
SDL_AudioStream *SDL_OpenAudioDeviceStream(SDL_AudioDeviceID id, const SDL_AudioSpec *spec, SDL_AudioStreamCallback callback, void *user);
SDL_AudioDeviceID SDL_GetAudioStreamDevice(SDL_AudioStream *stream);
bool SDL_PauseAudioStreamDevice(SDL_AudioStream *stream);
bool SDL_ResumeAudioStreamDevice(SDL_AudioStream *stream);
void SDL_DestroyAudioStream(SDL_AudioStream *stream);
bool SDL_PutAudioStreamData(SDL_AudioStream *stream, const void *data, int bytes);

// What runtime/textentry_sdl.c uses, for tests/textentry_sdl_test.c.
typedef struct SDL_Window SDL_Window;
typedef struct SDL_Renderer SDL_Renderer;
typedef struct SDL_Gamepad SDL_Gamepad;
typedef uint32_t SDL_WindowID, SDL_JoystickID;
typedef struct { float x, y, w, h; } SDL_FRect;
typedef enum { SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_BUTTON_WEST, SDL_GAMEPAD_BUTTON_NORTH, SDL_GAMEPAD_BUTTON_START = 6, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER = 9,
               SDL_GAMEPAD_BUTTON_DPAD_UP = 11, SDL_GAMEPAD_BUTTON_DPAD_DOWN, SDL_GAMEPAD_BUTTON_DPAD_LEFT, SDL_GAMEPAD_BUTTON_DPAD_RIGHT } SDL_GamepadButton;
typedef enum { SDL_GAMEPAD_BUTTON_LABEL_UNKNOWN, SDL_GAMEPAD_BUTTON_LABEL_A, SDL_GAMEPAD_BUTTON_LABEL_B, SDL_GAMEPAD_BUTTON_LABEL_X, SDL_GAMEPAD_BUTTON_LABEL_Y, SDL_GAMEPAD_BUTTON_LABEL_CROSS } SDL_GamepadButtonLabel;
typedef enum { SDL_GAMEPAD_TYPE_UNKNOWN, SDL_GAMEPAD_TYPE_STANDARD, SDL_GAMEPAD_TYPE_XBOX360, SDL_GAMEPAD_TYPE_XBOXONE, SDL_GAMEPAD_TYPE_PS3, SDL_GAMEPAD_TYPE_PS4, SDL_GAMEPAD_TYPE_PS5,
               SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO, SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT, SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT, SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR,
               SDL_GAMEPAD_TYPE_GAMECUBE } SDL_GamepadType;
typedef enum { SDL_SCANCODE_A = 4, SDL_SCANCODE_RETURN = 40, SDL_SCANCODE_ESCAPE, SDL_SCANCODE_BACKSPACE, SDL_SCANCODE_KP_ENTER = 88 } SDL_Scancode;
enum { SDL_EVENT_WINDOW_EXPOSED = 0x204, SDL_EVENT_WINDOW_CLOSE_REQUESTED = 0x210, SDL_EVENT_KEY_DOWN = 0x300, SDL_EVENT_KEY_UP, SDL_EVENT_TEXT_INPUT = 0x303, SDL_EVENT_GAMEPAD_BUTTON_DOWN = 0x651 };
typedef union {
    uint32_t type;
    struct { uint32_t type; SDL_WindowID windowID; } window;
    struct { uint32_t type; SDL_WindowID windowID; SDL_Scancode scancode; } key;
    struct { uint32_t type; SDL_WindowID windowID; const char *text; } text;
    struct { uint32_t type; SDL_JoystickID which; uint8_t button; } gbutton;
} SDL_Event;
#define SDL_arraysize(a) (sizeof(a) / sizeof *(a))
int SDL_tolower(int c);
SDL_Window *SDL_CreateWindow(const char *title, int w, int h, uint64_t flags);
SDL_Renderer *SDL_CreateRenderer(SDL_Window *w, const char *name);
void SDL_DestroyWindow(SDL_Window *w);
void SDL_DestroyRenderer(SDL_Renderer *r);
SDL_WindowID SDL_GetWindowID(SDL_Window *w);
bool SDL_StartTextInput(SDL_Window *w);
bool SDL_StopTextInput(SDL_Window *w);
bool SDL_RaiseWindow(SDL_Window *w);
SDL_JoystickID *SDL_GetGamepads(int *count);
SDL_Gamepad *SDL_GetGamepadFromID(SDL_JoystickID id);
SDL_Gamepad *SDL_OpenGamepad(SDL_JoystickID id);
void SDL_CloseGamepad(SDL_Gamepad *g);
SDL_GamepadButtonLabel SDL_GetGamepadButtonLabel(SDL_Gamepad *g, SDL_GamepadButton b);
SDL_GamepadType SDL_GetGamepadType(SDL_Gamepad *g);
bool SDL_SetRenderDrawColor(SDL_Renderer *r, uint8_t red, uint8_t green, uint8_t blue, uint8_t alpha);
bool SDL_SetRenderScale(SDL_Renderer *r, float x, float y);
bool SDL_RenderClear(SDL_Renderer *r);
bool SDL_RenderFillRect(SDL_Renderer *r, const SDL_FRect *at);
bool SDL_RenderDebugText(SDL_Renderer *r, float x, float y, const char *text);
bool SDL_RenderPresent(SDL_Renderer *r);
