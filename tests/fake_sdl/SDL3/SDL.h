// The few names of SDL3 that runtime/snd_out.c uses, for tests/sound_out_test.c, which plays the part of SDL itself.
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
