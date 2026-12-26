// One playing sound of the renderer (snd_voice.c): the queue of up to four sample buffers the game fills, the position in
// it, and the samples of one render frame out of it.
#pragma once
#include "snd_wire.h"

enum { SND_CHANNELS = 6, SND_FRAME_MAX = 1024 };   // channels of a voice, samples of a render frame at most
enum { SND_SLOTS = 4 };

typedef struct {                          // how sounds came and went, over all voices
    uint64_t begun;                       // buffers with samples that a playing voice took up
    uint64_t stopped, empty, flushed;     // buffers given back unplayed: by Stop, without samples, by a flush
} SndTally;

typedef struct {
    SndVoiceHead head;                    // what the game last sent
    SndVoiceTail tail;
    SndFilter filter[2];

    enum { SND_IDLE, SND_PLAYING, SND_PAUSED, SND_STOPPING } state;   // STOPPING lasts until the next frame begins
    struct {
        SndBuffer b;
        uint8_t sent, queued;             // sent: it joins the queue at the next frame that finds the voice playing
    } slot[SND_SLOTS];
    uint32_t flush;                       // buffers the game took back since the last frame, from slot flush_from on
    unsigned flush_from;

    unsigned now;                         // the slot that plays
    uint64_t at;                          // samples of its range played in this round
    double part;                          // position between two source samples, 0 to 1
    int32_t rounds;                       // loops done
    uint64_t played;
    uint32_t done;                        // buffers finished; both numbers go back to the game

    struct {
        int16_t y1, y2;                   // the last two samples decoded
        uint8_t ready, mark_set;          // ready: the fields below belong to the buffer in slot `now`
        int16_t mark_y1, mark_y2;         // y1 and y2 where the loop starts
        uint64_t next;                    // the sample decoded next
    } adpcm;
    float filter_z[2][SND_CHANNELS][2];

    uint64_t kind_address, kind_table;    // the buffer and coefficients that snd_volume.c classified last
    uint8_t kind;                         // their category; 0: not yet
} SndVoice;

// `filters` in REV15's form for every revision (snd_filter_from_q14).
void snd_voice_update(SndVoice *v, const SndVoiceHead *head, const SndFilter filters[2], const SndVoiceTail *tail);
SndFilter snd_filter_from_q14(const void *wire);
void snd_voice_begin(SndVoice *v, SndTally *t);   // at the start of every frame: flushes, stops, new buffers

// The voice's next `frames` samples at `rate`, and moves it on by as much. Returns the channels written to out, 0 when
// the voice has nothing to give (it still keeps time). `room` is scratch memory of the caller.
typedef struct { float source[SND_CHANNELS][4096]; int32_t index[SND_FRAME_MAX]; double part[SND_FRAME_MAX]; } SndVoiceRoom;
int snd_voice_render(SndVoice *v, int rate, float out[SND_CHANNELS][SND_FRAME_MAX], int frames, SndVoiceRoom *room, SndTally *t);

int snd_buffer_empty(const SndBuffer *b);         // nothing to play: finished as soon as it is its turn
static inline int snd_buffer_endless(const SndBuffer *b) { return b->loop && b->loop_count < 0; }
