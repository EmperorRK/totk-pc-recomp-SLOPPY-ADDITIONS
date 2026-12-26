// The input script and its recorder (input_script.h).
//
// Both count time in two ways. Until a save is loaded there are only ticks, 60 to a second of game time since the first
// picture. From then on there is the world's clock in microseconds, which is the same in every run however long the load
// took. A line that begins with @ uses that one, in milliseconds. In a script with such lines the others end when the
// clock starts: they were for the title and the menus.
#include "input_script.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "actor_tools.h"
#include "anim_player.h"
#include "bench_flight.h"
#include "cfg.h"
#include "host.h"
#include "input.h"
#include "input_map.h"
#include "nvn_api.h"
#include "platform/platform.h"
#include "player_cheats.h"
#include "spawner.h"
#include "teleport.h"
#include "true_pause.h"
#include "vk_itemtype.h"
#include "vk_matlayer.h"

static const struct { const char *name; int bit; } button_names[] = {   // recordings list the buttons in this order
    {"A", B_A}, {"B", B_B}, {"X", B_X}, {"Y", B_Y}, {"LCLICK", B_STICK_L}, {"RCLICK", B_STICK_R}, {"L", B_L}, {"R", B_R}, {"ZL", B_ZL},
    {"ZR", B_ZR}, {"PLUS", B_PLUS}, {"MINUS", B_MINUS}, {"LEFT", B_LEFT}, {"UP", B_UP}, {"RIGHT", B_RIGHT}, {"DOWN", B_DOWN}};
enum { BUTTONS = sizeof button_names / sizeof *button_names, LEFT_STICK = BUTTONS, RIGHT_STICK, HELD };
static const char *const stick_names[2] = {"LSTICK", "RSTICK"};

static int32_t whole(double v) { return (int32_t)(v < INT32_MIN ? INT32_MIN : v > INT32_MAX ? INT32_MAX : v); }

// ---- the script

typedef struct Line {
    void (*once)(const struct Line *);   // what a line does that holds nothing
    int held;                            // ... else what it holds: a button, or a stick
    int by_clock, done;
    uint64_t from, length;
    double v[6];
    char text[400];                      // the word, and what follows it
    int rest;                            // where that begins
} Line;
static Line *lines;
static int count, any_by_clock;
static int32_t mouse[2], wheel;          // from MOUSE and WHEEL lines, not taken yet

static const char *rest_of(const Line *l) { return l->text + l->rest; }
static void do_mouse(const Line *l) { for (int i = 0; i < 2; i++) mouse[i] = whole((double)mouse[i] + l->v[i]); }
static void do_wheel(const Line *l) { wheel = whole((double)wheel + l->v[0]); }
static void do_teleport(const Line *l) { freecam_teleport(l->v); }
static void do_camera(const Line *l) { freecam_place(l->v, l->v + 3); }
static void do_goto(const Line *l) { teleport_to((float[3]){(float)l->v[0], (float)l->v[1], (float)l->v[2]}); }
static void do_pause(const Line *l) { (void)l; true_pause_toggle(); }
static void do_flight(const Line *l) { (void)l; bench_flight_toggle(); }
static void do_save(const Line *l) { (void)l; quicksave_request(0); }
static void do_load(const Line *l) { (void)l; quicksave_request(1); }
static void do_path(const Line *l) { freecam_path_command(rest_of(l)); }
static void do_anim(const Line *l) { anim_command(rest_of(l)); }
static void tell_refused(const Line *l, int ok) { if (!ok) rt_log("input: script: refused %s", l->text); }
static void do_spawn(const Line *l) { tell_refused(l, spawner_command(rest_of(l))); }
static void do_actor(const Line *l) { tell_refused(l, actor_tools_command(rest_of(l))); }
static void do_cheat(const Line *l) { tell_refused(l, player_cheats_command(rest_of(l))); }
static int setting(const char *rest, char key[80], char value[96]) {   // key=value or key value, with or without TOTK_
    char name[64];
    if (sscanf(rest, "%63[^= \t]%*[= \t]%95s", name, value) != 2) return 0;
    for (char *c = name; *c; c++) *c = (char)toupper((unsigned char)*c);
    snprintf(key, 80, "%s%s", strncmp(name, "TOTK_", 5) ? "TOTK_" : "", name);
    return 1;
}
static void do_set(const Line *l) {
    char key[80], value[96];
    if (setting(rest_of(l), key, value)) cfg_set(key, value);
}
static int gloss(const char *rest, float *share) {   // <type of item> <percent>; the type, or -1
    char type[32];
    long percent;
    if (sscanf(rest, "%31s %ld", type, &percent) != 2) return -1;
    *share = (float)percent / 100;
    return vk_itemtype_key_of(type);
}
static void do_gloss(const Line *l) {
    float share;
    int type = gloss(rest_of(l), &share);
    vk_matlayer_type_set(type, share);
}
static void do_gloss_pick(const Line *l) { (void)l; vk_itempick_hotkey(); }

enum { TEXT = -1, SETTING = -2, GLOSS = -3 };   // what must follow a word, when it is not that many numbers
static const struct { const char *word; void (*once)(const Line *); int needs; const char *what; } words[] = {
    {"MOUSE", do_mouse, 2, "x y"}, {"WHEEL", do_wheel, 1, "notches"},
    {"TELEPORT", do_teleport, 3, "x y z"}, {"CAMERA", do_camera, 6, "x y z and the target's x y z"},
    {"GOTO", do_goto, 3, "east north height"}, {"PAUSE", do_pause, 0, ""}, {"FLIGHT", do_flight, 0, ""},
    {"QUICKSAVE", do_save, 0, ""}, {"QUICKLOAD", do_load, 0, ""},
    {"SPAWN", do_spawn, TEXT, "an actor"}, {"ACTOR", do_actor, TEXT, "an actor"}, {"SET", do_set, SETTING, "key=value or <setting> <value>"},
    {"PATH", do_path, 0, ""}, {"ANIM", do_anim, 0, ""}, {"GLOSS", do_gloss, GLOSS, "<type> <percent>"},
    {"GLOSSPICK", do_gloss_pick, 0, ""}, {"CHEAT", do_cheat, 0, ""}};

static int numbers(const char *s, double *v, int room) {
    int n = 0;
    for (char *end; n < room; n++, s = end) {
        v[n] = strtod(s, &end);
        if (end == s) break;
    }
    return n;
}

// One line of the file. 1 when it is an event; what is wrong with one that is not goes to the log.
static int read_line(char *s, int number, Line *l) {
    char word[32], key[80], value[96];
    double when, v[7] = {0};
    float share;
    int used = 0;
    s[strcspn(s, "#\r\n")] = 0;
    for (size_t n = strlen(s); n && isspace((unsigned char)s[n - 1]);) s[--n] = 0;
    *l = (Line){.by_clock = *s == '@'};
    s += l->by_clock;
    if (sscanf(s, "%lf %31s%n", &when, word, &used) != 2 || !(when >= 0)) return 0;
    const double unit = l->by_clock ? 1000 : 1;   // milliseconds in the file
    const char *rest = s + used + strspn(s + used, " \t");
    int n = numbers(rest, v, 7);
    l->from = (uint64_t)(when * unit + 0.5);
    l->length = l->by_clock ? 66667 : 4;          // four ticks either way
    l->rest = snprintf(l->text, sizeof l->text, "%s ", word);
    snprintf(l->text + l->rest, sizeof l->text - (size_t)l->rest, "%s", rest);
    memcpy(l->v, v, sizeof l->v);

    for (size_t i = 0; i < sizeof words / sizeof *words; i++) {
        if (strcmp(word, words[i].word)) continue;
        const int needs = words[i].needs;
        l->once = words[i].once;
        // More numbers are no mistake: a recording gives MOUSE and WHEEL a length like all others
        int right = needs == TEXT ? *rest != 0 : needs == SETTING ? setting(rest, key, value)
                    : needs == GLOSS ? gloss(rest, &share) >= 0 : n >= needs;
        if (!right) rt_log("input: script line %d: %s needs %s", number, word, words[i].what);
        return right;
    }
    double length = v[0];
    int found = 0;
    for (int i = 0; i < BUTTONS && !found; i++)
        if (!strcmp(word, button_names[i].name)) l->held = i, found = 1;
    for (int i = 0; i < 2 && !found; i++) {
        if (strcmp(word, stick_names[i])) continue;
        if (n < 2) {
            rt_log("input: script line %d: %s needs x y [hold]", number, word);
            return 0;
        }
        l->held = LEFT_STICK + i;
        length = v[2];
        found = 1;
    }
    if (!found) {
        rt_log("input: script line %d: unknown button %s", number, word);
        return 0;
    }
    if (length > 0) l->length = (uint64_t)(length * unit + 0.5);
    if (l->held < BUTTONS) l->text[l->rest - 1] = 0;   // the log needs no length
    else snprintf(l->text + l->rest, 24, "%d %d", whole(v[0]), whole(v[1]));
    return 1;
}

static void read_script(void) {
    const char *path = cfg_get("TOTK_INPUT_SCRIPT");
    if (!path || !*path) return;
    FILE *f = fopen(path, "r");
    if (!f) {
        rt_log("input: cannot open TOTK_INPUT_SCRIPT %s", path);
        return;
    }
    char text[1024];
    for (int number = 1; fgets(text, sizeof text, f); number++) {
        static const char mark[] = "\xef\xbb\xbf";   // an editor's sign for UTF-8
        char *s = text + (number == 1 && !strncmp(text, mark, 3) ? 3 : 0);
        if (count % 64 == 0) {
            Line *more = realloc(lines, (size_t)(count + 64) * sizeof *lines);
            if (!more) break;
            lines = more;
        }
        if (!read_line(s, number, &lines[count])) continue;
        any_by_clock |= lines[count++].by_clock;
    }
    fclose(f);
    rt_log("input: script %s, %d events", path, count);
}

void script_play(uint64_t *buttons, int32_t left[2], int32_t right[2]) {
    static int read;
    if (!read) read = 1, read_script();
    if (!count) return;
    const uint64_t tick = frame_step_ticks(), picture = __atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED);
    const int64_t clock = frame_step_world_us();
    for (Line *l = lines; l < lines + count; l++) {
        if (l->by_clock ? clock < 0 : any_by_clock && clock >= 0) continue;
        const uint64_t now = l->by_clock ? (uint64_t)clock : tick;
        if (now < l->from || (l->once && l->done)) continue;
        // A game that skipped the whole of a line's time does it late. Not a press by ticks: the next one is close behind.
        if (!l->once && now - l->from >= l->length && (l->done || !l->by_clock)) continue;
        if (!l->done) {
            char at[40];
            if (l->by_clock) snprintf(at, sizeof at, "at %.1f ms", (double)clock / 1000);
            else snprintf(at, sizeof at, "tick %llu", (unsigned long long)tick);
            rt_log("input: script frame %llu %s: %s", (unsigned long long)picture, at, l->text);
        }
        l->done = 1;
        if (l->once) {
            l->once(l);
        } else if (l->held < BUTTONS) {
            *buttons |= 1ull << button_names[l->held].bit;
        } else {
            int32_t *stick = l->held == LEFT_STICK ? left : right;
            for (int i = 0; i < 2; i++) stick[i] = whole(l->v[i]);
        }
    }
}

void script_mouse_take(int32_t moved[2]) {
    memcpy(moved, mouse, sizeof mouse);
    mouse[0] = mouse[1] = 0;
}

int script_mouse_lately(void) {
    static uint64_t last;
    uint64_t now = plat_now_ns();
    if (mouse[0] || mouse[1]) last = now;
    return last && now - last < 100000000;
}

int32_t script_wheel_take(void) {
    int32_t n = wheel;
    wheel = 0;
    return n;
}

// ---- the recording
//
// A line is written when what it holds ends, as only then its length is known.

static FILE *out;
static enum { NOT_ASKED, RECORDS, NOTHING } recording;
static struct { int on; uint64_t tick; int64_t clock; int32_t v[2]; } held[HELD];   // since when, and where a stick is

static void write_line(uint64_t tick, int64_t clock, uint64_t end_tick, int64_t end_clock, const char *what) {
    if (clock >= 0 && end_clock >= clock)
        fprintf(out, "@%.1f %s %.1f\n", (double)clock / 1000, what, end_clock > clock ? (double)(end_clock - clock) / 1000 : 1);
    else fprintf(out, "%llu %s %llu\n", (unsigned long long)tick, what, (unsigned long long)(end_tick > tick ? end_tick - tick : 1));
}

static void write_held(int i, uint64_t tick, int64_t clock) {
    char what[48];
    if (i < BUTTONS) snprintf(what, sizeof what, "%s", button_names[i].name);
    else snprintf(what, sizeof what, "%s %d %d", stick_names[i - LEFT_STICK], held[i].v[0], held[i].v[1]);
    write_line(held[i].tick, held[i].clock, tick, clock, what);
}

static void open_recording(void) {
    const char *path = cfg_get("TOTK_INPUT_RECORD");
    recording = NOTHING;
    if (!path || !*path) return;
    out = fopen(path, "w");
    if (!out) {
        rt_log("input: cannot open TOTK_INPUT_RECORD %s", path);
        return;
    }
    recording = RECORDS;
    fputs("# Recorded input (TOTK_INPUT_RECORD); frame = 60 Hz ticks of game time, @ms = world clock.\n", out);
    atexit(input_record_save);
    rt_log("input: recording to %s", path);
}

void record_play(uint64_t buttons, const int32_t left[2], const int32_t right[2]) {
    static int64_t clock_before = -1;
    if (recording == NOT_ASKED) open_recording();
    if (recording != RECORDS) return;
    const uint64_t tick = frame_step_ticks();
    const int64_t clock = frame_step_world_us();
    const int clock_starts = clock >= 0 && clock_before < 0;   // a line has one kind of time: what is held gets two
    clock_before = clock;
    int wrote = 0;
    for (int i = 0; i < HELD; i++) {
        const int32_t *v = i == LEFT_STICK ? left : i == RIGHT_STICK ? right : (const int32_t[2]){(int32_t)(buttons >> button_names[i].bit & 1), 0};
        const int on = v[0] || v[1];
        if (held[i].on && clock_starts) {
            write_held(i, tick, -1);
            held[i].tick = tick;
            held[i].clock = clock;
            wrote = 1;
        }
        // A stick trembles, so it has moved only when it is well away from where its line has it
        const int moved = abs(v[0] - held[i].v[0]) > 2048 || abs(v[1] - held[i].v[1]) > 2048;
        if (on == held[i].on && !moved) continue;
        if (held[i].on) write_held(i, tick, clock), wrote = 1;
        held[i].on = on;
        held[i].tick = tick;
        held[i].clock = clock;
        memcpy(held[i].v, v, sizeof held[i].v);
    }
    if (wrote) fflush(out);   // the game may crash next
}

static void write_once(const char *what) {
    const uint64_t tick = frame_step_ticks();
    const int64_t clock = frame_step_world_us();
    write_line(tick, clock, tick, clock, what);
    fflush(out);
}
void record_mouse(int32_t dx, int32_t dy) {
    char what[48];
    snprintf(what, sizeof what, "MOUSE %d %d", dx, dy);
    if (recording == RECORDS) write_once(what);
}
void record_wheel(int32_t notches) {
    char what[32];
    snprintf(what, sizeof what, "WHEEL %d", notches);
    if (recording == RECORDS) write_once(what);
}

void record_end(void) {
    for (int i = 0; out && i < HELD; i++)
        if (held[i].on) write_held(i, frame_step_ticks() + 1, frame_step_world_us());
    if (out) fclose(out);
    out = NULL;
    recording = NOTHING;
}
