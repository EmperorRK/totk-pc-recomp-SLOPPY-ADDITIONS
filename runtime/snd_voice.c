// A voice of the sound renderer: buffers in, one frame of samples out.
//
// Rendering is the only thing that moves a voice. A frame first works out which source samples it needs (positions),
// then pulls them out of the queue in runs (pull: whole stretches of one buffer at a time), then interpolates. The
// number of samples pulled is what the voice has played, so the sound and the counts the game reads cannot disagree.
#include "snd_voice.h"

#include <math.h>
#include <string.h>

#include "snd_fx.h"

int snd_buffer_empty(const SndBuffer *b) { return !b->address || !b->size || b->end <= b->start; }

// ---- what the game sends
SndFilter snd_filter_from_q14(const void *wire) {
    SndFilterQ14 q;
    memcpy(&q, wire, sizeof q);
    SndFilter f = {.on = q.on};
    for (int i = 0; i < 3; i++) f.b[i] = q.b[i] / 16384.0f;
    for (int i = 0; i < 2; i++) f.a[i] = q.a[i] / 16384.0f;
    return f;
}

void snd_voice_update(SndVoice *v, const SndVoiceHead *head, const SndFilter filters[2], const SndVoiceTail *tail) {
    if (head->is_new || !head->in_use) memset(v, 0, sizeof *v);
    v->head = *head;
    v->tail = *tail;
    memcpy(v->filter, filters, sizeof v->filter);
    if (!head->in_use) return;
    switch (head->play) {
    case SND_PLAY: v->state = SND_PLAYING; break;
    case SND_PAUSE: v->state = SND_PAUSED; break;
    default: if (v->state != SND_IDLE) v->state = SND_STOPPING;
    }
    for (int i = 0; i < SND_SLOTS; i++) {
        if (tail->buffers[i].taken) continue;
        v->slot[i].b = tail->buffers[i];
        v->slot[i].sent = 1;
    }
    v->flush += tail->flush_count;
    v->flush_from = tail->buffer_index;
}

// ---- the queue
static void next_round(SndVoice *v, uint64_t at) {
    v->at = at;
    v->adpcm.ready = 0;
}

// Slot s is over, played or not, and the voice goes on to the next one.
static void leave_slot(SndVoice *v, unsigned s) {
    v->slot[s].queued = 0;
    v->done++;
    v->now = (v->now + 1) % SND_SLOTS;
    v->rounds = 0;
    next_round(v, 0);
}

// Passes over buffers without samples; the last buffer of a stream is often one. Returns 1 when one of them ended a
// stream. An endless loop over nothing stays where it is and keeps the voice silent, as on the console.
static int leave_empty(SndVoice *v, SndTally *t) {
    while (v->slot[v->now].queued) {
        const SndBuffer *b = &v->slot[v->now].b;
        if (!snd_buffer_empty(b) || snd_buffer_endless(b)) return 0;
        const int last = b->last_of_stream;
        leave_slot(v, v->now);
        t->empty++;
        if (last) {
            v->played = 0;
            return 1;
        }
    }
    return 0;
}

void snd_voice_begin(SndVoice *v, SndTally *t) {
    if (!v->head.in_use) return;
    for (unsigned i = v->flush_from; v->flush; v->flush--, i++) {
        const unsigned s = i % SND_SLOTS;
        v->slot[s].sent = 0;
        if (!v->slot[s].queued) continue;
        leave_slot(v, s);
        t->flushed++;
    }
    if (v->state == SND_STOPPING) {       // all that is queued counts as played
        for (int i = 0; i < SND_SLOTS; i++) {
            v->slot[i].sent = 0;
            if (!v->slot[i].queued) continue;
            leave_slot(v, (unsigned)i);
            t->stopped++;
        }
        v->rounds = 0;
        next_round(v, 0);
        v->played = 0;
        v->part = 0;
        v->state = SND_IDLE;
    }
    if (v->state != SND_PLAYING) return;
    for (unsigned i = 0; i < SND_SLOTS; i++) {
        if (!v->slot[i].sent) continue;
        v->slot[i].sent = 0;
        v->slot[i].queued = 1;
        if (!snd_buffer_empty(&v->slot[i].b)) t->begun++;
        if (i == v->now) {
            v->rounds = 0;
            next_round(v, 0);
        }
    }
    leave_empty(v, t);
}

// ---- decoding: n samples of buffer b from sample `from` on, one row per channel
static const uint8_t *bytes_at(uint64_t address) { return (const uint8_t *)(uintptr_t)address; }

static void decode_pcm(const SndBuffer *b, int format, int channels, uint64_t from, int n, float *const out[]) {
    static const uint8_t width_of[] = {[SND_PCM8] = 1, [SND_PCM16] = 2, [SND_PCM24] = 3, [SND_PCM32] = 4, [SND_FLOAT] = 4};
    const unsigned width = format < (int)sizeof width_of ? width_of[format] : 0;
    const uint64_t have = width ? b->size / width : 0;
    const size_t stride = (size_t)width * (size_t)channels;
    for (int c = 0; c < channels; c++) {
        const uint64_t end = have > (uint64_t)c ? (have - (uint64_t)c + (uint64_t)channels - 1) / (uint64_t)channels : 0;   // of this channel
        const int in = end <= from ? 0 : end - from < (uint64_t)n ? (int)(end - from) : n;
        const uint8_t *p = bytes_at(b->address) + from * stride + (size_t)c * width;
        float *restrict o = out[c];
        switch (format) {
        case SND_PCM8:
            for (int i = 0; i < in; i++, p += stride) o[i] = (float)(int8_t)*p / 128.0f;
            break;
        case SND_PCM16:
            for (int i = 0; i < in; i++, p += stride) {
                int16_t s;
                memcpy(&s, p, 2);
                o[i] = (float)s / 32768.0f;
            }
            break;
        case SND_PCM24:
            for (int i = 0; i < in; i++, p += stride)
                o[i] = (float)((int32_t)((uint32_t)p[0] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 24) >> 8) / 8388608.0f;
            break;
        case SND_PCM32:
            for (int i = 0; i < in; i++, p += stride) {
                int32_t s;
                memcpy(&s, p, 4);
                o[i] = (float)s / 2147483648.0f;
            }
            break;
        case SND_FLOAT:
            for (int i = 0; i < in; i++, p += stride) memcpy(&o[i], p, 4);
        }
        memset(o + in, 0, (size_t)(n - in) * sizeof *o);   // the range the game gave is longer than its data
    }
}

// The next n samples of Nintendo's ADPCM. Frames are 8 bytes: predictor and scale, then 14 samples of 4 bits, the high half
// first. Past the end of the data the last sample stands. out NULL: decoded only for what follows.
static void decode_adpcm_on(SndVoice *v, const SndBuffer *b, const int16_t coef[16], int n, float *out) {
    const uint8_t *data = bytes_at(b->address);
    int32_t y1 = v->adpcm.y1, y2 = v->adpcm.y2;
    uint64_t next = v->adpcm.next;
    for (int i = 0; i < n;) {
        const uint8_t *frame = data + next / 14 * 8;
        const int first = (int)(next % 14), stop = n - i < 14 - first ? first + n - i : 14;
        const uint64_t have = next / 14 * 8 < b->size ? b->size - next / 14 * 8 : 0;
        int readable = have > 1 ? (int)(have >= 8 ? 14 : (have - 1) * 2) : 0;
        if (readable > stop) readable = stop;
        int k = first;
        if (k < readable) {
            const int scale = 1 << (frame[0] & 15), pair = frame[0] >> 4 & 7;
            const int64_t c1 = coef[2 * pair], c2 = coef[2 * pair + 1];
            for (; k < readable; k++, i++) {
                const int nibble = k & 1 ? (int8_t)(frame[1 + k / 2] << 4) >> 4 : (int8_t)frame[1 + k / 2] >> 4;
                int64_t y = ((int64_t)(nibble * scale) * 2048 + 1024 + c1 * y1 + c2 * y2) >> 11;
                y2 = y1;
                y1 = y > INT16_MAX ? INT16_MAX : y < INT16_MIN ? INT16_MIN : (int32_t)y;
                if (out) out[i] = (float)y1 / 32768.0f;
            }
        }
        for (; k < stop; k++, i++)
            if (out) out[i] = (float)y1 / 32768.0f;
        next += (uint64_t)(stop - first);
    }
    v->adpcm.y1 = (int16_t)y1;
    v->adpcm.y2 = (int16_t)y2;
    v->adpcm.next = next;
}

static void decode_adpcm(SndVoice *v, const SndBuffer *b, uint64_t from, int n, float *out) {
    if (v->head.channels != 1 || !v->tail.extra_address || v->tail.extra_size < 32) {
        memset(out, 0, (size_t)n * sizeof *out);
        return;
    }
    const int16_t *coef = (const int16_t *)(uintptr_t)v->tail.extra_address;
    if (!v->adpcm.ready) {
        // A sample depends on the two before it. The game may send those with the buffer; without them the last two of the
        // buffer before go on, and decoding begins at the frame boundary, a few samples early.
        v->adpcm.ready = 1;
        v->adpcm.mark_set = 0;
        if (b->context_address && b->context_size >= 6) {
            const int16_t *context = (const int16_t *)(uintptr_t)b->context_address;
            v->adpcm.y1 = context[1];
            v->adpcm.y2 = context[2];
            v->adpcm.next = (uint64_t)b->start;
        } else
            v->adpcm.next = (uint64_t)b->start - (uint64_t)b->start % 14;
    }
    if (from > v->adpcm.next) decode_adpcm_on(v, b, coef, (int)(from - v->adpcm.next), NULL);
    // On the way past the loop's start, keep what a later round begins with.
    if (b->loop && !v->adpcm.mark_set && b->loop_start >= 0 && (uint64_t)b->loop_start >= from && (uint64_t)b->loop_start < from + (uint64_t)n) {
        const int before = (int)((uint64_t)b->loop_start - from);
        decode_adpcm_on(v, b, coef, before, out);
        v->adpcm.mark_set = 1;
        v->adpcm.mark_y1 = v->adpcm.y1;
        v->adpcm.mark_y2 = v->adpcm.y2;
        out += before;
        n -= before;
    }
    decode_adpcm_on(v, b, coef, n, out);
}

// Back to the start of the loop. Only a buffer with a context starts the same way each time, so only there the mark holds.
static void loop_back(SndVoice *v, const SndBuffer *b) {
    const int inside = b->loop_start > b->start && b->loop_start < b->end;
    v->rounds++;
    next_round(v, inside ? (uint64_t)(b->loop_start - b->start) : 0);
    if (inside && b->context_address && b->context_size >= 6 && v->adpcm.mark_set) {
        v->adpcm.ready = 1;
        v->adpcm.y1 = v->adpcm.mark_y1;
        v->adpcm.y2 = v->adpcm.mark_y2;
        v->adpcm.next = (uint64_t)b->loop_start;
    }
}

// Plays the next n source samples into the rows, silence where the queue has none. *over: the stream ended in this
// frame; what the game queued behind its end starts with the next frame.
static void pull(SndVoice *v, float *const rows[], int channels, int n, int *over, SndTally *t) {
    float *to[SND_CHANNELS];
    for (int c = 0; c < channels; c++) to[c] = rows[c];
    while (n > 0) {
        if (!*over && leave_empty(v, t)) *over = 1;
        const SndBuffer *b = &v->slot[v->now].b;
        if (*over || !v->slot[v->now].queued || snd_buffer_empty(b)) {
            for (int c = 0; c < channels; c++) memset(to[c], 0, (size_t)n * sizeof(float));
            return;
        }
        const uint64_t length = (uint64_t)((int64_t)b->end - b->start), left = length - v->at;
        const int run = left < (uint64_t)n ? (int)left : n;
        const uint64_t from = (uint64_t)b->start + v->at;
        if (channels && v->head.format == SND_ADPCM) {
            decode_adpcm(v, b, from, run, to[0]);
            for (int c = 1; c < channels; c++) memset(to[c], 0, (size_t)run * sizeof(float));
        } else if (channels)
            decode_pcm(b, v->head.format, channels, from, run, to);
        for (int c = 0; c < channels; c++) to[c] += run;
        n -= run;
        v->at += (uint64_t)run;
        v->played += (uint64_t)run;
        if (v->at < length) return;
        if (b->loop && (b->loop_count < 0 || v->rounds < b->loop_count)) {
            loop_back(v, b);
            continue;
        }
        const int last = b->last_of_stream;
        leave_slot(v, v->now);
        if (last) {
            v->played = 0;
            *over = 1;
        } else if (leave_empty(v, t))     // now, not with the next sample: the game waits for these buffers
            *over = 1;
    }
}

// ---- one frame
// The position of each output sample among the source samples; returns how many source samples they move on.
static int positions(double *part, double step, int32_t *index, double *parts, int n) {
    double p = *part;
    int whole = 0;
    for (int i = 0; i < n; i++) {
        index[i] = whole;
        parts[i] = p;
        p += step;
        if (p >= 1.0) {
            const int moved = (int)p;
            p -= moved;
            whole += moved;
        }
    }
    *part = p;
    return whole;
}

int snd_voice_render(SndVoice *v, int rate, float out[SND_CHANNELS][SND_FRAME_MAX], int frames, SndVoiceRoom *room, SndTally *t) {
    enum { ROOM = sizeof room->source[0] / sizeof(float) };
    if (!v->head.in_use || v->state != SND_PLAYING || !v->head.rate) return 0;
    double step = v->head.rate * (v->head.pitch > 0 ? (double)v->head.pitch : 1.0) / rate;
    if (!(step < 1 << 20)) step = 1 << 20;   // no sound is meant to move this fast; it keeps the sample counts in range
    const int heard = v->slot[v->now].queued;
    if (!heard) {                         // it waits for a buffer, and its clock goes on
        positions(&v->part, step, room->index, room->part, frames);
        return 0;
    }
    const int channels = v->head.channels <= SND_CHANNELS ? (int)v->head.channels : 0;
    float *rows[SND_CHANNELS];
    for (int c = 0; c < SND_CHANNELS; c++) rows[c] = room->source[c];
    int over = 0;
    for (int at = 0, n; at < frames; at += n) {
        // as many output samples as the room holds source samples for: normally the whole frame
        n = step < 1 ? ROOM - 4 : (int)((ROOM - 4) / step);
        n = n < 1 ? 1 : n > frames - at ? frames - at : n;
        const int straight = step == 1.0 && v->part == 0;   // each output sample is a source sample
        int whole = positions(&v->part, step, room->index, room->part, n);
        if (whole > ROOM - 2) {           // n is 1: this sample and the one after it, then past the rest
            pull(v, rows, channels, 1, &over, t);
            whole--;
            SndVoice peek = *v;
            SndTally none = {0};
            int peek_over = over;
            float *after[SND_CHANNELS];
            for (int c = 0; c < SND_CHANNELS; c++) after[c] = rows[c] + 1;
            pull(&peek, after, channels, 1, &peek_over, &none);
            for (int c = 0; c < channels; c++) out[c][at] = (float)(rows[c][0] + (rows[c][1] - rows[c][0]) * room->part[0]);
            for (int k; whole; whole -= k) {
                k = whole < ROOM ? whole : ROOM;
                pull(v, rows, channels, k, &over, t);
            }
            continue;
        }
        pull(v, rows, channels, whole, &over, t);
        if (straight) {
            for (int c = 0; c < channels; c++) memcpy(out[c] + at, rows[c], (size_t)n * sizeof(float));
            continue;
        }
        // The last output sample may lie between the last source sample and the next frame's first: look at that one
        // through a copy of the voice.
        SndVoice peek = *v;
        SndTally none = {0};
        int peek_over = over;
        float *after[SND_CHANNELS];
        for (int c = 0; c < SND_CHANNELS; c++) after[c] = rows[c] + whole;
        pull(&peek, after, channels, 2, &peek_over, &none);
        for (int c = 0; c < channels; c++) {
            const float *restrict s = rows[c];
            const int32_t *restrict index = room->index;
            const double *restrict part = room->part;
            float *restrict o = out[c] + at;
            for (int i = 0; i < n; i++) o[i] = (float)(s[index[i]] + (s[index[i] + 1] - s[index[i]]) * part[i]);
        }
    }
    for (int f = 0; f < 2; f++) {
        if (!v->filter[f].on) continue;
        for (int c = 0; c < channels; c++) snd_filter(v->filter[f].b, v->filter[f].a, v->filter_z[f][c], out[c], out[c], frames);
    }
    return channels;
}
