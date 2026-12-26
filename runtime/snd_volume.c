// The player's volumes: all sound (TOTK_VOLUME, percent, 0 to 200), music, effects and voices (TOTK_VOLUME_MUSIC, _SFX,
// _VOICE, 0 to 100), and silence behind other windows (TOTK_BG_MUTE).
//
// What a voice plays is known by its ADPCM coefficients or by where its samples lie (audio_cat.c). Neither changes while
// a buffer plays, so each buffer is classified once.
#include "snd_volume.h"

#include <string.h>

#include "audio_cat.h"
#include "cfg.h"
#include "gfx.h"
#include "host.h"

enum { KINDS = AUDIO_CAT_VOICE + 1 };

static struct {
    unsigned version;                     // of the settings these were read from
    int read, mute_behind;
    float player, kind[KINDS];
} set;

static float percent(const char *name, double most) {
    double v = cfg_double(name);
    return (float)((v < 0 ? 0 : v > most ? most : v) / 100);
}

static void follow_settings(void) {
    unsigned now = cfg_version();
    if (set.read && now == set.version) return;
    set.read = 1;
    set.version = now;
    set.player = percent("TOTK_VOLUME", 200);
    set.mute_behind = cfg_int("TOTK_BG_MUTE") != 0;
    set.kind[AUDIO_CAT_MUSIC] = percent("TOTK_VOLUME_MUSIC", 100);
    set.kind[AUDIO_CAT_SFX] = percent("TOTK_VOLUME_SFX", 100);
    set.kind[AUDIO_CAT_VOICE] = percent("TOTK_VOLUME_VOICE", 100);
}

float snd_volume_player(void) {
    follow_settings();
    return set.player;
}

int snd_volume_wants_silence(void) {
    follow_settings();
    return set.mute_behind && !gfx_window_focused();
}

// For the log: what was classified since the last line, by which means, and how long it took.
static struct { uint64_t kind[KINDS], by_table, by_address, unknown, ns, due; } count;

static void report(void) {
    const uint64_t minute = 60000000000ull, now = kern_now_ns();
    if (!count.due) count.due = now + minute;
    if (now < count.due) return;
    rt_log("audio: categories over the last minute: %llu wave buffers, music %llu, sfx %llu, voice %llu; by coefficients "
           "%llu, by address %llu, unmatched (played as sfx) %llu; %.1f us classifying",
           (unsigned long long)(count.by_table + count.by_address + count.unknown), (unsigned long long)count.kind[AUDIO_CAT_MUSIC],
           (unsigned long long)count.kind[AUDIO_CAT_SFX], (unsigned long long)count.kind[AUDIO_CAT_VOICE],
           (unsigned long long)count.by_table, (unsigned long long)count.by_address, (unsigned long long)count.unknown, (double)count.ns / 1000);
    audio_cat_log_tables();
    memset(&count, 0, sizeof count);
    count.due = now + minute;
}

static int classify(uint64_t address, uint64_t coefficients, uint64_t coefficient_bytes) {
    int kind = coefficients ? audio_cat_lookup_coef(coefficients, coefficient_bytes) : AUDIO_CAT_UNKNOWN;
    if (kind != AUDIO_CAT_UNKNOWN) {
        count.by_table++;
        return kind;
    }
    kind = audio_cat_lookup(address);
    if (kind != AUDIO_CAT_UNKNOWN) {
        count.by_address++;
        return kind;
    }
    count.unknown++;
    return AUDIO_CAT_SFX;
}

float snd_volume_voice(SndVoice *v) {
    if (!audio_cat_active()) return 1.0f;
    follow_settings();
    report();
    const uint64_t address = v->slot[v->now].b.address, coefficients = v->tail.extra_address;
    if (!v->kind || v->kind_address != address || v->kind_table != coefficients) {
        const uint64_t begun = kern_now_ns();
        v->kind = (uint8_t)classify(address, v->head.format == SND_ADPCM ? coefficients : 0, v->tail.extra_size);
        v->kind_address = address;
        v->kind_table = coefficients;
        count.kind[v->kind]++;
        count.ns += kern_now_ns() - begun;
    }
    return set.kind[v->kind];
}
