"""Check the mouse that turns the game's cameras (runtime/mouse_direct.c, mouse_orbit.c, mouse_cameras.c, mouse_player.c)
without a game: made-up cameras in memory call the hooks as the game's code does, for each game version.

python tests/mouse_direct_check.py --cc clang
    runs the checks, compares the hooks' places with recomp/patches-*.txt, then plants faults in copies of the sources
    and expects the checks to notice each one.
python tests/mouse_direct_check.py --cc clang --against <another runtime folder>
    instead gives both versions the same random play and compares every number the game would get.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import math
import os
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'runtime'
FILES = ('mouse_direct', 'mouse_orbit', 'mouse_cameras', 'mouse_player')
PAGES = {143: 0x3adf000, 121: 0x472b000, 110: 0x472d000}   # the page after the main module

HOST = r'''
#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cfg.h"
#include "host.h"
#include "input.h"
#include "input_map.h"
#include "platform/platform.h"
#define PAGE 0x7003adf000ull
unsigned char fake_main[0x4800000];
const int rt_game_version = GAME;
int mouse_game_object(uint64_t p, uint64_t n);
uint64_t mouse_player_actor(void);

// ---- the rest of the port
static uint64_t now = 1000000000ull, buttons;
static int version = 1, direct = 1, patched = 1, fov_set, aspect_set, realtime = 1, selecting, raw[2], takes, first_steps, menu_steps;
static double hz = 60, sens = 1, aim = 1;
static float page[32] = {0.5f}, speed[2] = {1, 1}, stick_sens = 1, follow;
static int asked_turned, asked_game;
static uint64_t orbit_of;
static char last_log[400], all_logs[1 << 16];   // since the last heard()
static int logs, loud;
static int heard(const char *what) { int is = strstr(all_logs, what) != NULL; all_logs[0] = 0; return is; }
static GuestFn hooks[8];
static jmp_buf fatal; static int fatal_ok;
unsigned cfg_version(void) { return (unsigned)version; }
const char *cfg_get(const char *k) { return !strcmp(k, "TOTK_MOUSE_MODE") ? (direct ? "direct" : "stick") : NULL; }
const char *cfg_value(const char *k) { return cfg_get(k); }
double cfg_double(const char *k) { return !strcmp(k, "TOTK_MOUSE_SENS") ? sens : !strcmp(k, "TOTK_MOUSE_AIM_SCALE") ? aim : 0; }
void first_person_before_camera_step(void) { first_steps++; }
void menu_cam_before_camera_step(void) { menu_steps++; }
void first_person_on_orbit(uint64_t input) { orbit_of = input; }
float first_person_follow_yaw(int turned, int game) { asked_turned = turned; asked_game = game; return follow; }
void world_tune_camera(float s[2]) { s[0] = speed[0]; s[1] = speed[1]; }
float cam_speed_applied(void) { return stick_sens; }
int rt_patch_set(const char *s) { return !strcmp(s, "mouse_direct") ? 0 : !strcmp(s, "fov") ? 1 : !strcmp(s, "aspect") ? 2 : -1; }
int rt_patch_enabled(int s) { return s == 0 ? patched : s == 1 ? fov_set : s == 2 ? aspect_set : 0; }
void *rt_patch_page(void) { return page; }
int frame_step_realtime(void) { return realtime; }
double frame_step_limit_hz(void) { return hz; }
uint64_t input_buttons_last(void) { return buttons; }
int input_direct_mouse_selector_active(void) { return selecting; }
void input_direct_mouse_sample(int on, int32_t *x, int32_t *y) {
    *x = *y = 0;
    if (on) takes++, *x = raw[0], *y = raw[1], raw[0] = raw[1] = 0;
}
uint64_t plat_now_ns(void) { return now; }
void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }
void rt_log(const char *f, ...) {
    va_list a; va_start(a, f); vsnprintf(last_log, sizeof last_log, f, a); va_end(a);
    logs++;
    if (strlen(all_logs) < sizeof all_logs - 500) strcat(all_logs, last_log);
    if (loud) printf("log %.60s\n", last_log);
}
void rt_fatal(const char *f, ...) {
    if (fatal_ok) longjmp(fatal, 1);
    va_list a; va_start(a, f); vprintf(f, a); va_end(a); puts(""); exit(3);
}
void rt_register_host(uint64_t at, GuestFn fn) {
    int n = (int)((at - PAGE - 0xf70) / 16);
    if (at < PAGE + 0xf70 || at > PAGE + 0xfd0 || hooks[n]) { puts("a hook at a strange place"); exit(3); }
    hooks[n] = fn;
}
enum { STATE, LOAD, HAND, ANGLES, BEGIN, ACTIVITY, INPUT };

// ---- the game: its memory
static struct { uint64_t from, size; } memory[32];
static int nmemory;
static void known(const void *p, uint64_t n) { memory[nmemory].from = (uintptr_t)p; memory[nmemory++].size = n; }
int mem_guest_readable(uint64_t p, uint64_t n) {
    for (int i = 0; i < nmemory; i++) if (p >= memory[i].from && p + n <= memory[i].from + memory[i].size) return 1;
    return 0;
}
static _Alignas(16) unsigned char inputs[2][0x800], cams[3][0x800], hands[2][0x100], frame[0x400], scratch[0x1000];
#define AT(p) ((uint64_t)(uintptr_t)(p))
static float rf(uint64_t at) { float f; memcpy(&f, (void *)(uintptr_t)at, 4); return f; }
static uint32_t rw(uint64_t at) { uint32_t f; memcpy(&f, (void *)(uintptr_t)at, 4); return f; }
static void wf(uint64_t at, float f) { memcpy((void *)(uintptr_t)at, &f, 4); }
static void ww(uint64_t at, uint32_t f) { memcpy((void *)(uintptr_t)at, &f, 4); }
static void wq(uint64_t at, uint64_t f) { memcpy((void *)(uintptr_t)at, &f, 8); }
static float vf(const Cpu *c, int r) { float f; memcpy(&f, &c->v[r], 4); return f; }
static void vset(Cpu *c, int r, float f) { c->v[r] = 0; memcpy(&c->v[r], &f, 4); }
static Cpu cpu;

// Link: a link, their actor, its parts and the five layers of its animation
static uint64_t players[2], link_[8], entry[10], actor[70], parts[44], moves[70], layers[5][10];
static void make_player(void) {
    known(fake_main, sizeof fake_main);
#define KNOWN(a) known(a, sizeof a)
    KNOWN(players); KNOWN(link_); KNOWN(entry); KNOWN(actor); KNOWN(parts); KNOWN(moves); KNOWN(layers); KNOWN(inputs);
    wq(AT(fake_main) + 0x3969918, AT(players));
    players[0] = AT(link_);
    wq(AT(link_) + 0x28, AT(entry)); ww(AT(link_) + 0x30, 77);
    wq(AT(entry) + 0x40, AT(actor)); ww(AT(entry) + 0x48, 77);
    actor[0] = AT(fake_main) + 0x100; ww(AT(actor) + 0x24, 6); wq(AT(actor) + 0x228, AT(parts));
    wq(AT(parts) + 0x158, AT(moves));
    moves[0] = AT(fake_main) + 0x200;
    for (int i = 0; i < 5; i++) wq(AT(moves) + 0x1f0 + 8 * (uint64_t)i, AT(layers[i])), ww(AT(layers[i]) + 0x28, 1);
}
static void does(int layer, int what, int kept) { ww(AT(layers[layer]) + 0x28, (uint32_t)what); ww(AT(layers[layer]) + 0x4c, (uint32_t)kept); }

// ---- the game: its camera code, as far as the hooks see it
#define INPUT_X (GAME == 143 ? 9 : 11)
static void camera_input(int in, float x, float y, uint32_t flags) {
    Cpu *c = &cpu;
    c->x[20] = AT(inputs[in]); c->x[21] = flags;
    vset(c, INPUT_X, x); vset(c, 10, y);
    hooks[INPUT](c);
}
// what the game does after the hook: the two numbers with the player's inversion
static void store_input(int in, uint32_t flags) {
    float x = rf(AT(inputs[in]) + 0x420), y = vf(&cpu, 10);
    wf(AT(inputs[in]) + 0x420, flags & 2 ? -x : x);
    wf(AT(inputs[in]) + 0x424, flags & 4 ? -y : y);
}
static uint32_t activity(int in, uint32_t w8) {
    const uint64_t saved = AT(frame) + (GAME == 143 ? 8 : 16);
    cpu.x[20] = AT(inputs[in]); cpu.x[8] = w8; cpu.sp = AT(frame);
    wq(saved, 0x1122334455667788ull); wq(saved + 8, 0x99aabbccddeeff00ull);
    hooks[ACTIVITY](&cpu);
    if ((uint64_t)cpu.v[9] != 0x1122334455667788ull || (uint64_t)cpu.v[8] != 0x99aabbccddeeff00ull) { puts("d9 and d8 are wrong"); exit(3); }
    return (uint32_t)cpu.x[8];
}
static void orbit_begin(int cam, int in) {
    wq(AT(cams[cam]) + 0x20, AT(inputs[in])); wq(AT(cams[cam]) + 8, 0xabcdef12345ull);
    cpu.x[0] = AT(cams[cam]); hooks[BEGIN](&cpu);
    if (cpu.x[8] != 0xabcdef12345ull) { puts("x8 is wrong"); exit(3); }
}
#define PITCH_AT (GAME == 143 ? 0x44u : 0x3cu)
static void orbit_angles(int cam, float *pitch, float *yaw) {
    cpu.x[20] = AT(cams[cam]); cpu.sp = AT(frame);
    wf(AT(frame) + PITCH_AT, *pitch); wf(AT(frame) + PITCH_AT + 4, *yaw);
    hooks[ANGLES](&cpu);
    *pitch = rf(AT(frame) + PITCH_AT); *yaw = rf(AT(frame) + PITCH_AT + 4);
    int reg = GAME == 143 ? 12 : 13;
    if ((uint32_t)cpu.v[reg] != rw(AT(frame) + PITCH_AT) || cpu.v[reg] >> 32) { puts("the pitch's register is wrong"); exit(3); }
}
static void hand(int which, float *x, float *y) {
    const uint32_t stored = GAME == 143 ? 0x48 : GAME == 121 ? 0x18 : 0x10;
    cpu.x[19] = AT(hands[which]); cpu.sp = AT(frame);
    cpu.x[8] = 0xffff000011112222ull; cpu.x[9] = 0xffff000033334444ull;
    ww(AT(frame) + stored, 0); ww(AT(frame) + stored + 4, 0x5a5a5a5a);
    if (GAME == 143) wf(AT(frame) + 0x60, *x); else vset(&cpu, 9, *x);
    vset(&cpu, 15, *y);
    hooks[HAND](&cpu);
    *x = GAME == 143 ? rf(AT(frame) + 0x60) : vf(&cpu, 9); *y = vf(&cpu, 15);
    if (rw(AT(frame) + stored) != (GAME == 143 ? 0x11112222u : 0x33334444u) || rw(AT(frame) + stored + 4) != 0x5a5a5a5a) { puts("the store at Ultrahand is wrong"); exit(3); }
}

// One of the camera loads, by its address and the instruction the game has there. value: what is in memory (of a store:
// in the register). A stick's comes from the input object. The result is what the game goes on with.
static float load(uint32_t site, uint32_t word, int cam, int in, float value) {
    unsigned to = word & 31, base = word >> 5 & 31;
    int scaled = (word & 0x01000000) != 0, is_store = !(word & 0x00400000), is_float = (word & 0x04000000) != 0;
    int64_t offset = scaled ? (int64_t)((word >> 10 & 0xfff) * 4) : (int64_t)((word >> 12 & 0x1ff) ^ 0x100) - 0x100;
    int stick = !is_store && base != 31 && (offset == 0x420 || offset == 0x424);
    Cpu *c = &cpu;
    c->x[19] = AT(cams[cam]);
    if (stick) c->x[base] = AT(inputs[in]);
    else if (base == 31) c->sp = AT(scratch) + 0x800;
    else if (base != 19) c->x[base] = AT(scratch) + 0x800;
    uint64_t at = (base == 31 ? c->sp : c->x[base]) + (uint64_t)offset;
    if (is_store) vset(c, (int)to, value), c->v[to] |= (__uint128_t)7 << 64;
    else if (!stick) wf(at, value);
    c->x[30] = AT(fake_main) + site + 4;
    Cpu was = *c;
    hooks[LOAD](c);
    float got;
    if (is_float) got = vf(c, (int)to);
    else { uint32_t w = (uint32_t)c->x[to]; memcpy(&got, &w, 4); }
    if (is_float && !is_store && c->v[to] >> 32) { puts("a load leaves the rest of its register"); exit(3); }
    if (!is_float && c->x[to] >> 32) { puts("a load leaves the upper half of its register"); exit(3); }
    if (is_store && memcmp(&got, (void *)(uintptr_t)at, 4)) { puts("the store and its register differ"); exit(3); }
    if (is_float) c->v[to] = was.v[to]; else c->x[to] = was.x[to];
    if (memcmp(&was, c, sizeof was)) { puts("a load changes another register"); exit(3); }
    return got;
}

typedef struct { uint32_t at, word; } Site;
typedef struct { const char *camera; int axis; const char *how; Site stick[2], angle[2], squared; } Turn;
static const Turn turns[] = {
TURNS
};
enum { NTURNS = sizeof turns / sizeof *turns };
static int is(const Turn *t, const char *how) { return strstr(t->how, how) != NULL; }
'''

CHECKS = HOST + r'''
static int failed;
#define CHECK(x) do { if (!(x)) { failed++; printf("%d: line %d: %s\n", GAME, __LINE__, #x); } } while (0)
static int near_(float a, float b) { return fabsf(a - b) <= 1e-4f * fmaxf(1, fabsf(b)); }
#define NEAR(a, b) do { float a_ = (a), b_ = (float)(b); if (!near_(a_, b_)) { failed++; printf("%d: line %d: %s is %.7g, not %.7g\n", GAME, __LINE__, #a, a_, b_); } } while (0)
#define STICK_X (0.08 * 30 / 70)    // a count, as the stick that turns the yaw 70 degrees a second by 0.08 degrees
#define STICK_Y (0.08 * 30 / 51)

// A step whose cameras have a hook, so that the mouse stays with the hooks: one of Ultrahand's would not leave the
// camera alone, so this one is the watched read of a camera that is not there.
static const Turn *turn_of(const char *camera, int axis, const char *how) {
    for (int i = 0; i < NTURNS; i++)
        if (!strcmp(turns[i].camera, camera) && turns[i].axis == axis && (*how ? is(&turns[i], how) : !is(&turns[i], "WATCHED") && !is(&turns[i], "RANGE"))) return &turns[i];
    printf("no turn %s %d %s\n", camera, axis, how); exit(3);
}
static void hooked(void) {
    const Turn *t = turn_of("CAM_LOCK_HORSE", 0, "WATCHED");
    load(t->stick[0].at, t->stick[0].word, 2, 1, 0);
}
static void step(int dx, int dy, float x, float y, uint32_t flags) {   // one step of the camera input, with its store
    raw[0] = dx; raw[1] = dy;
    camera_input(0, x, y, flags); store_input(0, flags);
}
static float stick(const Turn *t, int n, int cam) { return load(t->stick[n].at, t->stick[n].word, cam, 0, 0); }
static float angle(const Turn *t, int n, int cam, float v) { return load(t->angle[n].at, t->angle[n].word, cam, 0, v); }
static float game_stick(int axis) { return rf(AT(inputs[0]) + 0x420 + 4 * (uint64_t)axis); }

static void the_input(void) {
    hooked();
    step(100, -50, 0, 0, 0);
    NEAR(vf(&cpu, INPUT_X), 100 * STICK_X / 0.5); NEAR(vf(&cpu, 10), 50 * STICK_Y / 0.5);
    NEAR(game_stick(0), 100 * STICK_X / 0.5);
    CHECK(cpu.v[INPUT_X] >> 32 == 0 && cpu.v[10] >> 32 == 0 && first_steps == 1 && menu_steps == 1);
    CHECK(activity(0, 0xffffff28) == 0xffffff11 && activity(0, 0x28) == 0x28);
    CHECK(input_direct_mouse_active() && input_direct_mouse_enabled());
    hooked(); step(0, 0, 0.3f, -0.4f, 0);
    CHECK(vf(&cpu, INPUT_X) == 0.3f && vf(&cpu, 10) == -0.4f && activity(0, 0x28) == 0x28);
    hooked(); step(1, 0, 0, 0, 0); CHECK(activity(1, 0x28) == 0x28);   // of another object
    const float rates[] = {30, 60, 144, 240};       // the same way of the mouse, whatever the frame rate
    for (int i = 0; i < 4; i++)
        for (int real = 0; real < 2; real++) {
            realtime = real; page[0] = real ? 30 / rates[i] : 99; hz = real ? 1 : rates[i];
            hooked(); step(7, 9, 0, 0, 0);
            NEAR(vf(&cpu, INPUT_X) * 30 / rates[i], 7 * STICK_X); NEAR(vf(&cpu, 10) * 30 / rates[i], -9 * STICK_Y);
        }
    realtime = 0; hz = 0; hooked(); step(7, 9, 0, 0, 0); NEAR(vf(&cpu, INPUT_X), 7 * STICK_X);
    realtime = 1; page[0] = NAN; hooked(); step(7, 9, 0, 0, 0); CHECK(vf(&cpu, INPUT_X) == 0);
    page[0] = 0.5f;
    sens = 2.5; stick_sens = 2; hooked(); step(4, 0, 0, 0, 0); NEAR(vf(&cpu, INPUT_X), 4 * 2.5 * STICK_X / 0.5 / 2);
    sens = 50; stick_sens = 1; hooked(); step(4, 0, 0, 0, 0); NEAR(vf(&cpu, INPUT_X), 4 * 10 * STICK_X / 0.5);
    sens = -1; hooked(); step(4, 0, 0, 0, 0); CHECK(vf(&cpu, INPUT_X) == 0);
    sens = 1;
    speed[0] = 2; speed[1] = 0.25f;                 // cam_speed: both the stick and the mouse
    hooked(); step(0, 0, 0.5f, 0.5f, 0); NEAR(vf(&cpu, INPUT_X), 1); NEAR(vf(&cpu, 10), 0.125);
    orbit_begin(0, 0); step(0, 0, 0.5f, 0.5f, 0); NEAR(vf(&cpu, 10), 0.25);   // that camera squares it
    hooked(); step(10, 10, 0, 0, 0); NEAR(vf(&cpu, INPUT_X), 20 * STICK_X / 0.5); NEAR(vf(&cpu, 10), -2.5 * STICK_Y / 0.5);
    speed[0] = speed[1] = 1;

    int before = takes;                             // when the mouse is not the camera's
    hooked(); step(42, 0, 0, 0, 1); CHECK(takes == before && raw[0] == 42 && !input_direct_mouse_active());
    selecting = 1; hooked(); step(42, 0, 0, 0, 0); CHECK(takes == before && !input_direct_mouse_active()); selecting = 0;
    direct = 0; version++; hooked(); step(42, 0, 0, 0, 0); CHECK(takes == before && !input_direct_mouse_active() && !input_direct_mouse_enabled());
    direct = 1; CHECK(!input_direct_mouse_enabled()); version++; CHECK(input_direct_mouse_enabled());   // looked up at a change
    patched = 0; hooked(); step(42, 0, 0, 0, 0); CHECK(takes == before && !input_direct_mouse_active()); patched = 1;
    hooked(); step(0, 0, 0, 0, 0); CHECK(input_direct_mouse_active());
    now += 149999999; CHECK(input_direct_mouse_active()); now++; CHECK(!input_direct_mouse_active());

    hooked(); step(0, 0, 0, 0, 0);                  // a camera without hooks
    step(5, 0, 0, 0, 0); CHECK(raw[0] == 0 && input_direct_mouse_active());
    step(5, 0, 0, 0, 0); CHECK(raw[0] == 5 && !input_direct_mouse_active() && heard("the camera runs no direct hook; the mouse acts as the right stick"));
    step(5, 0, 0, 0, 0); CHECK(raw[0] == 5);
    hooked(); step(5, 0, 0, 0, 0); CHECK(raw[0] == 0 && input_direct_mouse_active() && heard("runs a direct hook again; the mouse turns it directly"));
}

static void the_player(void) {
    now += 60000000; hooked();
    does(2, 284, 61); step(10, 10, 0, 0, 0);        // an ability, whose camera has other rates
    float ability = GAME == 143;
    NEAR(vf(&cpu, INPUT_X), 10 * STICK_X / 0.5 / (ability ? 0.8 : 1)); NEAR(vf(&cpu, 10), -10 * STICK_Y / 0.5 / (ability ? 1.5 : 1));
    CHECK(mouse_player_actor() == (GAME == 143 ? AT(actor) : 0));
    does(2, 1, 61); does(4, 59, 0); aim = 0.5; buttons = 1ull << B_ZR;
    hooked(); step(10, 0, 0, 0, 0); NEAR(vf(&cpu, INPUT_X), 10 * STICK_X / 0.5 / (ability ? 0.8 : 1));   // a look every 50 ms
    now += 50000000; hooked(); step(10, 0, 0, 0, 0); NEAR(vf(&cpu, INPUT_X), 10 * STICK_X / 0.5 * (GAME == 143 ? 0.5 : 1));
    buttons = 0; hooked(); step(10, 0, 0, 0, 0); NEAR(vf(&cpu, INPUT_X), 10 * STICK_X / 0.5);
    buttons = 1ull << B_ZR; aim = 9; hooked(); step(10, 0, 0, 0, 0); NEAR(vf(&cpu, INPUT_X), 10 * STICK_X / 0.5 * (GAME == 143 ? 3 : 1));
    does(4, 205, 0); now += 50000000; aim = 0; hooked(); step(10, 0, 0, 0, 0); NEAR(vf(&cpu, INPUT_X), 10 * STICK_X / 0.5 * (GAME == 143 ? 0.1 : 1));
    does(4, 1, 0); buttons = 0; aim = 1;
    if (GAME != 143) return;
#define GONE(change, back) do { change; CHECK(mouse_player_actor() == 0); back; CHECK(mouse_player_actor() == AT(actor)); } while (0)
    GONE(ww(AT(entry) + 0x48, 78), ww(AT(entry) + 0x48, 77));
    GONE((ww(AT(entry) + 0x48, ~0u), ww(AT(link_) + 0x30, ~0u)), (ww(AT(entry) + 0x48, 77), ww(AT(link_) + 0x30, 77)));
    GONE(ww(AT(actor) + 0x24, 7), ww(AT(actor) + 0x24, 12));
    GONE(ww(AT(actor) + 0x24, 11), ww(AT(actor) + 0x24, 0));
    GONE(actor[0] = AT(fake_main) + 0x3adf000, actor[0] = AT(fake_main));
    GONE(players[0] = 0, players[0] = AT(link_));
    GONE(wq(AT(link_) + 0x28, AT(entry) + 4), wq(AT(link_) + 0x28, AT(entry)));
    GONE(wq(AT(entry) + 0x40, 0x7000000000), wq(AT(entry) + 0x40, AT(actor)));
    wq(AT(moves) + 0x1f0, 0x7000000000); now += 50000000; does(1, 61, 0); heard(""); hooked(); step(1, 0, 0, 0, 0); does(1, 1, 0); CHECK(heard("player found, using an ability"));   // one layer less
    wq(AT(moves) + 0x1f0, AT(layers[0]));
}

static void the_orbit(void) {
    float p, y;
    memset(cams, 0, sizeof cams);
    uint64_t cam = AT(cams[0]), in = AT(inputs[0]);
    orbit_begin(0, 0); CHECK(orbit_of == in);
    step(100, -50, 0.25f, 0, 0);
    orbit_begin(0, 0); NEAR(game_stick(0), 0.25); CHECK(game_stick(1) == 0);   // its stick has no mouse
    wf(cam + 0xf8, -60); wf(cam + 0xfc, 70); wf(cam + 0x88, 0.3f); wf(cam + 0x10c, 20); wf(cam + 0x120, 40); wf(cam + 0x15c, 24);
    p = 30, y = 40; orbit_angles(0, &p, &y);
    NEAR(p, 30 - 50 * 0.08); NEAR(y, 40 - 100 * 0.08); NEAR(rf(cam + 0x108), 26 - 0.7 * 20); NEAR(rf(cam + 0x120), 32);
    CHECK(asked_turned && !asked_game && rf(cam + 0x15c) == 24);
    orbit_begin(0, 0); p = 30, y = 40; orbit_angles(0, &p, &y); NEAR(y, 40); NEAR(p, 26);   // a step turns it once, the pitch stays
    for (int i = 0; i < 5; i++) { step(0, 0, 0, 0, 0); orbit_begin(0, 0); p = 5, y = 40; orbit_angles(0, &p, &y); NEAR(p, 26); NEAR(y, 40); CHECK(!asked_turned); }
    step(0, 1, 0, 0, 0); orbit_begin(0, 0); p = 5; orbit_angles(0, &p, &y); NEAR(p, 26.08);   // and goes on from there
    step(0, 2000, 0, 0, 0); orbit_begin(0, 0); p = 5; orbit_angles(0, &p, &y); NEAR(p, 70);
    step(0, -4000, 0, 0, 0); orbit_begin(0, 0); p = 5; orbit_angles(0, &p, &y); NEAR(p, -60);
    wf(cam + 0xf8, NAN); step(0, -4000, 0, 0, 0); orbit_begin(0, 0); p = 5; orbit_angles(0, &p, &y); NEAR(p, -89.9);
    wf(cam + 0xf8, 50); wf(cam + 0xfc, -50); step(0, 1000, 0, 0, 0); orbit_begin(0, 0); p = 5; orbit_angles(0, &p, &y); NEAR(p, -9.9);
    wf(cam + 0xf8, -100); wf(cam + 0xfc, 100); step(0, 4000, 0, 0, 0); orbit_begin(0, 0); p = 5; orbit_angles(0, &p, &y); NEAR(p, 89.9);
    step(-2000, 0, 0, 0, 0); orbit_begin(0, 0); y = 170; p = 5; orbit_angles(0, &p, &y); NEAR(y, 170 + 160 - 360);
    speed[0] = 2; speed[1] = 0.5f; step(10, -10, 0, 0, 0); orbit_begin(0, 0); y = 0; p = 5; orbit_angles(0, &p, &y); NEAR(y, -1.6); NEAR(p, 89.5);
    speed[0] = speed[1] = 1; step(0, 100, 0, 0, 0); orbit_begin(0, 0); orbit_angles(0, &p, &y);
    step(1, 1, 0, 0, 6); orbit_begin(0, 0); y = 0; p = 5; orbit_angles(0, &p, &y); NEAR(y, 0.08); NEAR(p, 89.82);   // the player's inversion

    if (GAME == 143) {                              // the distance is the game's while the mouse has the pitch
#define NEXT(state, is_) do { cpu.x[20] = cam; cpu.x[10] = (state); hooks[STATE](&cpu); CHECK(cpu.x[10] == (is_) && cpu.x[8] == rw(cam + 0x188)); } while (0)
        step(0, 0, 0, 0, 0);
        NEXT(4, 3); NEXT(2, 2); NEXT(3, 3); NEXT(5, 5);
        buttons = 1ull << B_ZR; NEXT(4, 4); buttons = 1ull << B_R; NEXT(4, 4); buttons = 0;
        ww(cam + 0x188, 1); NEXT(4, 4); ww(cam + 0x188, 0);
        wq(in + 0x148, 0x20); NEXT(4, 4); wq(in + 0x148, 0); ww(in + 0x15c, 0x40); NEXT(4, 4); ww(in + 0x15c, 0);
        now += 150000000; NEXT(4, 4);
        step(0, 0, 0.1f, 0, 0); NEXT(4, 4); step(0, 0, 0, 0, 1); NEXT(4, 4);
        direct = 0; version++; step(0, 0, 0, 0, 0); NEXT(4, 4); direct = 1; version++; NEXT(4, 3);
    } else CHECK(!hooks[STATE]);

    step(0, 0, 0, 0.5f, 0); orbit_begin(0, 0); p = 5; orbit_angles(0, &p, &y); NEAR(p, 5);   // the stick takes the pitch back
    step(0, 0, 0, 0, 0); orbit_begin(0, 0); p = 6; orbit_angles(0, &p, &y); NEAR(p, 6);
    if (GAME == 143) NEXT(4, 4);
    step(0, 10, 0, 0, 0); orbit_begin(0, 0); p = 6; orbit_angles(0, &p, &y); NEAR(p, 6.8);
    for (int way = 0; way < 2; way++) {             // the game turns the camera: to Link's back, then aiming
        if (way) ww(in + 0x15c, 0x40); else wq(in + 0x148, 0x20);
        step(0, 0, 0, 0, 0); orbit_begin(0, 0); p = 9; orbit_angles(0, &p, &y); NEAR(p, 9); CHECK(asked_game);
        ww(in + 0x15c, 0); wq(in + 0x148, 0);
        wf(cam + 0x108, 3); step(0, 0, 0, 0, 0); orbit_begin(0, 0); p = 1; orbit_angles(0, &p, &y); NEAR(p, 17);   // held where the game left it
    }
    now += 100000000; wf(cam + 0x108, 4); step(0, 0, 0, 0, 0); orbit_begin(0, 0); p = 1; orbit_angles(0, &p, &y); NEAR(p, 17);
    now += 100000001; wf(cam + 0x108, 4); step(0, 0, 0, 0, 0); orbit_begin(0, 0); p = 1; orbit_angles(0, &p, &y); NEAR(p, 18);   // away for a while
    step(10, 0, 0, 0, 0); orbit_begin(0, 0); orbit_begin(1, 0);   // two cameras fade: each gets the step
    p = 1, y = 0; orbit_angles(0, &p, &y); NEAR(y, -0.8); p = 1, y = 0; orbit_angles(1, &p, &y); NEAR(y, -0.8);
    step(10, 0, 0, 0, 0); orbit_begin(0, 0); now += 150000000; y = 0; orbit_angles(0, &p, &y); NEAR(y, 0);   // too old
    step(10, 0, 0, 0, 0); orbit_begin(0, 1); y = 0; orbit_angles(0, &p, &y); NEAR(y, 0);   // another player's input
    direct = 0; version++; orbit_begin(0, 0); direct = 1; version++;   // turned off meanwhile: nothing is held any more
    step(0, 0, 0, 0, 0); orbit_begin(0, 0); p = 2; orbit_angles(0, &p, &y); NEAR(p, 2);
    step(0, 0, 0.5f, 0.25f, 0); wf(in + 0x420, 0.75f); orbit_begin(0, 0); CHECK(game_stick(0) == 0.75f);   // no mouse: nothing changes
    follow = 3; wf(cam + 0x120, 10); y = 359; orbit_angles(0, &p, &y); NEAR(y, 2); NEAR(rf(cam + 0x120), 13); follow = 0;
}

static void the_hand(void) {
    float x = 0.25f, y = 0.5f;
    step(0, 0, 0, 0, 0); hand(0, &x, &y); CHECK(x == 0.25f && y == 0.5f);
    step(20, 10, 0, 0, 1);                          // also while the camera takes no input
    CHECK(raw[0] == 0 && input_direct_mouse_active() && input_camera_context() == INPUT_CAM_ULTRAHAND_OBJECT);
    hand(0, &x, &y); NEAR(x, 0.25 + 20 * 0.01 / 0.5); NEAR(y, 0.5 - 10 * 0.01 / 0.5);
    hand(0, &x, &y); NEAR(x, 0.65);                 // a step moves it once
    x = 0; hand(1, &x, &y); NEAR(x, 0.4);           // another object by itself
    step(20, 10, 0, 0, 6); x = y = 0; hand(0, &x, &y); NEAR(x, -0.4); NEAR(y, 0.2);
    step(-5000, -5000, 0, 0, 0); x = y = 0; hand(0, &x, &y); NEAR(x, -3); NEAR(y, 3);
    direct = 0; version++; step(20, 0, 0, 0, 0); x = 0; hand(0, &x, &y); CHECK(x == 0); direct = 1; version++;

    // Shaken: the right stick goes with the mouse, and the cameras do not see it
    now += 200000000;
#define SWING(d, ms, side) do { now += (ms) * 1000000ull; x = y = 0; hand(0, &x, &y); step(d, 0, 0.5f, 0, 0); if (input_direct_mouse_shake() != (side)) { failed++; printf("%d: line %d: the side is %d\n", GAME, __LINE__, input_direct_mouse_shake()); } } while (0)
    step(0, 0, 0, 0, 0); hand(0, &x, &y); step(0, 0, 0, 0, 0);
    SWING(150, 100, 0); SWING(-150, 100, 0); SWING(150, 100, 1); SWING(-150, 100, -1);
    const Turn *t = turn_of("CAM_AIM", 0, "");
    CHECK(stick(t, 0, 0) == 0);
    SWING(0, 30, -1); SWING(0, 40, 0); CHECK(stick(t, 0, 0) == 0); SWING(0, 40, 0); NEAR(stick(t, 0, 0), 0.5);
    SWING(150, 10, 1); SWING(-150, 60, 1); SWING(-150, 7, -1); SWING(0, 150, 0); SWING(150, 40, 0);   // over after a rest
    SWING(0, 140, 0); SWING(0, 200, 0);
    SWING(150, 10, 0); SWING(-150, 351, 0); SWING(150, 351, 0); SWING(-150, 351, 0);   // too slow
    SWING(0, 140, 0); SWING(0, 140, 0); SWING(0, 140, 0);
    SWING(100, 10, 0); SWING(-100, 40, 0); SWING(100, 40, 0); SWING(-100, 40, 0);   // 8 degrees are no swing
    SWING(-100, 40, 0); SWING(100, 40, 0); SWING(100, 40, 0); SWING(-100, 40, -1);  // two of them are
    direct = 0; version++; step(0, 0, 0, 0, 0); CHECK(input_direct_mouse_shake() == 0); direct = 1; version++;
    now += 200000000; hooked(); step(0, 0, 0, 0, 0); now += 200000000;
}

static void the_cameras(void) {
    memset(cams, 0, sizeof cams); memset(inputs, 0, sizeof inputs);
    uint64_t cam = AT(cams[0]), in = AT(inputs[0]);
    for (int i = 0; i < NTURNS; i++) {
        const Turn *t = &turns[i];
        if (is(t, "RANGE") || !strcmp(t->camera, "CAM_RECALL")) continue;
        const int last = t->stick[1].at != 0, end = t->angle[1].at != 0;
        const float counts = t->axis ? 50 : -100;    // as degrees go: 100 to the right, 50 down
        wf(cam + 0x1ac, 80); wf(cam + 0x1b0, -80);
        hooked(); step(100, 50, 0.25f, -0.5f, 0);
        float all = game_stick(t->axis), pad = t->axis ? -0.5f : 0.25f;
        CHECK(all != pad);
        if (is(t, "WATCHED")) { CHECK(stick(t, 0, 0) == all); continue; }
        wf(cam + 0x160, 10);
        int keeps = is(t, "SQUARED");
        if (last) CHECK(stick(t, 0, 0) == (keeps ? all : pad));
        CHECK(stick(t, last, 0) == (keeps ? all : pad));
        CHECK(angle(t, 0, 1, 10) == 10);            // another camera object
        if (end) NEAR(angle(t, 0, 0, 10), 10 + counts * 0.08);
        NEAR(angle(t, end, 0, 10), 10 + counts * 0.08);
        CHECK(angle(t, end, 0, 10) == 10);
        if (keeps) {
            NEAR(load(t->squared.at, t->squared.word, 0, 0, 2 * all * fabsf(all)), 2 * pad * fabsf(pad));
            NEAR(load(t->squared.at, t->squared.word, 0, 0, 2), 2);
        }
        CHECK(stick(t, last, 0) == (keeps ? all : pad)); CHECK(angle(t, end, 0, 10) == 10);   // the same step again: no second turn
        hooked(); step(0, 0, 0.25f, -0.5f, 0); wf(in + 0x420, 0.75f); wf(in + 0x424, 0.75f);   // no mouse: all as the game has it
        CHECK(stick(t, last, 0) == 0.75f); CHECK(signbit(angle(t, end, 0, -0.0f)));
        hooked(); step(t->axis ? 100 : 0, t->axis ? 0 : 50, 0.25f, -0.5f, 6);   // only the other axis, and both inverted
        CHECK(stick(t, last, 0) == -pad); CHECK(signbit(angle(t, end, 0, -0.0f)));
        hooked(); step(100, 50, 0, 0, 0);
        float rest = stick(t, last, 0);
        if (is(t, "TESTED")) CHECK(rest != 0 && fabsf(rest) < 1e-9f && (rest < 0) == (t->axis == 1));
        else CHECK(rest == (keeps ? game_stick(t->axis) : 0));
        hooked(); step(100, 50, 0, 0, 0); now += 150000000; CHECK(stick(t, last, 0) == game_stick(t->axis)); CHECK(angle(t, end, 0, 10) == 10);
        hooked(); step(100, 50, 0, 0, 1); CHECK(stick(t, last, 0) == game_stick(t->axis));
        direct = 0; version++; hooked(); step(0, 0, 0.5f, 0.5f, 0); CHECK(stick(t, last, 0) == 0.5f && angle(t, end, 0, 10) == 10); direct = 1; version++;
        if (is(t, "LIMITED")) {                     // 0.5 of the 4 degrees fit: the rest stays stick
            wf(cam + 0x160, 79.5f); hooked(); step(0, 50, 0, 0.1f, 0);
            NEAR(stick(t, last, 0), 0.1 - 50 * STICK_Y / 0.5 * 3.5 / 4); NEAR(angle(t, end, 0, 79.5f), 80);
            wf(cam + 0x1ac, NAN); hooked(); step(0, 50, 0, 0.1f, 0); NEAR(stick(t, last, 0), 0.1); NEAR(angle(t, end, 0, 79.5f), 83.5);
        }
        if (!strcmp(t->camera, "CAM_ABILITY")) { ww(in + 0x15c, 0x100); hooked(); step(100, 50, 0, 0, 0); CHECK(stick(t, last, 0) == game_stick(t->axis)); ww(in + 0x15c, 0); }
        const int store = !(t->angle[0].word & 0x400000);
        if (store) { hooked(); step(0, 4000, 0, 0, 0); stick(t, last, 0); NEAR(angle(t, 0, 0, 10), 330 - 360); hooked(); step(0, 0, 0, 0, 0); stick(t, last, 0); CHECK(angle(t, 0, 0, 350) == 350); }
    }
    fatal_ok = 1; int stopped = setjmp(fatal); if (!stopped) load(0x1234, 0xbd400000, 0, 0, 0); CHECK(stopped); fatal_ok = 0;
}

static double aim_of(double cursor, double range, double edge) { return cursor * range + atan(cursor * edge) * 180 / 3.14159265358979; }
static void recall(void) {
    const Turn *r = turn_of("CAM_RECALL", 1, "RANGE");
    uint64_t cam = AT(cams[0]), in = AT(inputs[0]);
    memset(cams, 0, sizeof cams);
    ww(in + 0x15c, 0x100);
    for (int wide = 0; wide < 2; wide++)
        for (int axis = 0; axis < 2; axis++) {
            const Turn *t = turn_of("CAM_RECALL", axis, "");
            double range = axis ? 6 : 9, edge = tan(25 * (wide ? 1.2 : 1) * 3.14159265358979 / 180) * (axis ? 1 : wide ? 2.4 : 16.0 / 9);
            fov_set = aspect_set = wide; page[15] = 1.2f; page[14] = 2.4f;
            if (!wide && !axis) {                   // before its range is known it stays with the stick
                hooked(); step(50, 25, 0, 0, 0); CHECK(stick(t, 0, 0) == game_stick(axis)); CHECK(angle(t, 0, 0, 0.3f) == 0.3f);
            }
            wf(AT(scratch) + 0x800, 9); CHECK(load(r->stick[0].at, r->stick[0].word, 0, 0, 6) == 6);
            wf(cam + 0x1d8 + 4 * (uint64_t)axis, 0.3f);
            hooked(); step(50, 25, 0.125f, 0.125f, 0);
            CHECK(stick(t, 0, 0) == 0.125f);
            double moved = angle(t, 0, 0, 0.3f);
            NEAR(aim_of(moved, range, edge) - aim_of(0.3f, range, edge), axis ? -2 : 4);
        }
    fov_set = aspect_set = 0; ww(in + 0x15c, 0);
    const Turn *t = turn_of("CAM_RECALL", 0, "");
    hooked(); step(50, 25, 0, 0, 0); CHECK(stick(t, 0, 0) == game_stick(0));   // the ability camera, not Recall's
}

static void the_context(void) {
    static const struct { const char *camera; int context; } all[] = {
        {"CAM_AIM", INPUT_CAM_AIM}, {"CAM_LOCK_BOW", INPUT_CAM_AIM}, {"CAM_SCOPE", INPUT_CAM_SCOPE}, {"CAM_PURAH_PAD", INPUT_CAM_SCOPE},
        {"CAM_ABILITY", INPUT_CAM_ABILITY}, {"CAM_RECALL", INPUT_CAM_ABILITY}, {"CAM_LOCK", INPUT_CAM_LOCK_ON}, {"CAM_HORSE", INPUT_CAM_VEHICLE},
        {"CAM_TALK", INPUT_CAM_DISABLED}, {"CAM_TALK_FREE", INPUT_CAM_DISABLED}, {"CAM_CLIMB", INPUT_CAM_FREE_ROAM},
        {"CAM_CLIMB_THING", INPUT_CAM_FREE_ROAM}, {"CAM_WATERFALL", INPUT_CAM_FREE_ROAM}, {"CAM_SHIELD", INPUT_CAM_FREE_ROAM}, {"CAM_WAKEBOARD", INPUT_CAM_FREE_ROAM}};
    now += 200000000;
    CHECK(input_camera_context() == INPUT_CAM_UNCLASSIFIED);
    step(0, 0, 0, 0, 0); CHECK(input_camera_context() == INPUT_CAM_FREE_ROAM);
    step(0, 0, 0, 0, 1); CHECK(input_camera_context() == INPUT_CAM_MENU_WHEEL);
    for (size_t i = 0; i < sizeof all / sizeof *all; i++) {
        step(0, 0, 0, 0, 0); stick(turn_of(all[i].camera, 0, ""), 0, 0); CHECK(input_camera_context() == all[i].context);
        step(0, 0, 0, 0, 1);                        // blocked: a wheel, but not from an aim
        CHECK(input_camera_context() == (all[i].context == INPUT_CAM_AIM || all[i].context == INPUT_CAM_SCOPE ? all[i].context : INPUT_CAM_MENU_WHEEL));
    }
    stick(turn_of("CAM_LOCK_HORSE", 0, "WATCHED"), 0, 0); step(0, 0, 0, 0, 0); CHECK(input_camera_context() == INPUT_CAM_VEHICLE);
    float x = 0, y = 0; stick(turn_of("CAM_AIM", 0, ""), 0, 0); hand(0, &x, &y); CHECK(input_camera_context() == INPUT_CAM_ULTRAHAND_OBJECT);
    patched = 0; CHECK(input_camera_context() == INPUT_CAM_UNCLASSIFIED); patched = 1;
    now += 150000000; CHECK(input_camera_context() == INPUT_CAM_UNCLASSIFIED);
}

static void untaken(void) {     // a camera that has the mouse as stick is named in the log
    const char *line = "took the stick path (no direct camera hook)";
    const Turn *t = turn_of("CAM_LOCK_HORSE", 0, "WATCHED");
    step(1, 0, 0, 0, 0); stick(t, 0, 0); step(0, 0, 0, 0, 0); CHECK(strstr(all_logs, "camera HorseLockOnEmpty") && heard(line));
    hooked(); step(0, 0, 0, 0, 0); CHECK(!heard(line));
    step(1, 0, 0, 0, 0); stick(t, 0, 0); step(1, 0, 0, 0, 0); hooked(); heard(""); step(0, 0, 0, 0, 0); CHECK(strstr(all_logs, "not a watched one") && heard(line));
    t = turn_of("CAM_AIM", 0, ""); step(1, 0, 0, 0, 0); stick(t, 0, 0); angle(t, 0, 0, 1); step(0, 0, 0, 0, 0); CHECK(!heard(line));
    step(1, 0, 0, 0, 0); orbit_begin(0, 0); float p = 0, y = 0; orbit_angles(0, &p, &y); step(0, 0, 0, 0, 0); CHECK(!heard(line));
    int before = logs;
    for (int i = 0; i < 700; i++) { hooked(); step(1, 0, 0, 0, 0); }
    CHECK(logs - before > 20 && logs - before < 40);
    first_steps = menu_steps = 0; now += 200000000;
}

static void selections(void) {
    float at[2] = {0}; int32_t out[2];
    input_direct_mouse_radial(100, 50, 1, at, out); CHECK(out[0] == 16384 && out[1] == -8192);
    input_direct_mouse_radial(0, 0, 1, at, out); CHECK(out[0] == 16384 && out[1] == -8192);
    input_direct_mouse_radial(-50, -25, 2, at, out); CHECK(!out[0] && !out[1]);
    input_direct_mouse_radial(3000, -4000, 1, at, out); CHECK(out[0] == 19660 && out[1] == 26214);
    input_direct_mouse_radial(-120, 0, 1, at, out); CHECK(out[0] == 0);   // it did not go past the rim
    input_direct_mouse_radial(1, 1, 0, at, out); CHECK(!out[0] && !out[1] && !at[1]);
    const uint64_t ms = 1000000; uint64_t t = 1000 * ms;
    InputMouseRow row = {0};
#define ROW(d, later, is_) do { t += (later) * ms; input_direct_mouse_row(d, 1, t, &row, out); if (out[0] != (is_) * 32767 || out[1]) { failed++; printf("%d: line %d: the row has %d\n", GAME, __LINE__, out[0]); } } while (0)
    ROW(31, 0, 0); ROW(0, 100, 0); ROW(1, 1, 1); ROW(0, 31, 1); ROW(0, 1, 0); ROW(64, 1, 0); ROW(1, 30, 0); ROW(1, 1, 1);
    ROW(0, 500, 0); ROW(0, 500, 0); ROW(31, 1, 0); ROW(1, 1, 1); ROW(-1, 1, 0);   // never by itself; back lets go at once
    ROW(-31, 40, -1); ROW(-100000, 40, 0); ROW(-1, 40, -1); ROW(0, 40, 0); ROW(-1, 40, 0);
    ROW(-31, 1, -1); ROW(-90, 40, 0); ROW(0, 40, 0); ROW(-1, 1, -1);      // a flick has one more item at most
    row = (InputMouseRow){0}; ROW(-20, 40, 0); ROW(20, 1, 0); ROW(12, 1, 1);     // turning back starts anew
    input_direct_mouse_row(40, 0, t, &row, out); CHECK(!out[0] && !row.left);
    row = (InputMouseRow){0}; input_direct_mouse_row(8, 4, t, &row, out); CHECK(out[0] == 32767);
}

int main(void) {
    memset(&cpu, 0x5a, sizeof cpu);
    make_player();
    untaken(); the_input(); the_player(); the_orbit(); the_hand(); the_cameras(); recall(); the_context(); selections();
    return failed != 0;
}
'''

TRACE = HOST + r'''
static uint64_t seed;
static unsigned any(unsigned n) { seed = seed * 6364136223846793005ull + 1442695040888963407ull; return (unsigned)((seed >> 33) % n); }
static float real(float low, float high) { return low + (high - low) * (float)any(100001) / 100000; }
static float tilt(void) { return any(2) ? 0 : real(-1, 1); }
static void put(const char *what, float a, float b) { printf("%s %.9g %.9g\n", what, a, b); }
int main(int argc, char **argv) {
    (void)argc; seed = strtoull(argv[1], NULL, 10) * 977 + GAME;
    memset(&cpu, 0x5a, sizeof cpu);
    make_player();
    loud = argc > 2;
    for (int i = 0; i < 3; i++) { wf(AT(cams[i]) + 0xf8, -70); wf(AT(cams[i]) + 0xfc, 60 + 20 * (float)i); wf(AT(cams[i]) + 0x1ac, 40); wf(AT(cams[i]) + 0x1b0, -30); wf(AT(cams[i]) + 0x10c, 5); }
    int camera = 0, in = 0, cam = 0, holds = 0, resting = 0, shaking = 0;
    uint32_t flags = 0;
    float at[2] = {0}; InputMouseRow row = {0};
    for (long n = 0; n < 60000; n++) {
        static const int fps[] = {30, 60, 60, 120, 144, 240};
        static int f = 1;
        if (!any(300)) f = (int)any(6);
        hz = fps[f]; page[0] = 30 / (float)hz; now += (uint64_t)(1e9 / hz) + any(100000);
        if (!any(200)) now += any(400) * 1000000ull;
        if (!any(60)) switch (any(12)) {
            case 0: direct = any(4) != 0; version++; break;
            case 1: patched = any(5) != 0; break;
            case 2: sens = any(4) ? real(0, 4) : (any(2) ? 20 : -1); version++; break;
            case 3: speed[0] = any(2) ? 1 : real(0.1f, 3); speed[1] = any(2) ? 1 : real(0.1f, 3); break;
            case 4: stick_sens = any(2) ? 1 : real(0.5f, 3); break;
            case 5: realtime = (int)any(2); break;
            case 6: fov_set = (int)any(2); aspect_set = (int)any(2); page[15] = real(0.2f, 2.4f); page[14] = real(0.2f, 6); break;
            case 7: flags = (flags ^ 1u << any(3)) & 7; break;
            case 8: aim = real(0, 4); version++; break;
            case 9: buttons = any(2) ? 1ull << B_ZR : any(2) ? 1ull << B_R : 0; break;
            case 10: { int w[] = {1, 59, 61, 205, 284}; for (int i = 0; i < 5; i++) does(i, w[any(5)], w[any(5)]); } break;
            default: ww(AT(entry) + 0x48, any(4) ? 77 : 78);
        }
        if (flags & 1 && !any(20)) flags &= ~1u;
        if (!any(80)) camera = (int)any(4) ? (int)any(NTURNS + 1) : 0;    // 0: the free orbit
        if (!any(150)) in = (int)any(2);
        if (!any(100)) cam = (int)any(3);
        if (!any(200)) holds = !any(4);
        if (!any(50)) resting = !any(3);
        if (!any(100)) shaking = !any(3);
        if (!any(100)) selecting = !any(5);
        if (!any(100)) wq(AT(inputs[in]) + 0x148, any(3) ? 0 : 0x20);
        if (!any(100)) ww(AT(inputs[in]) + 0x15c, any(3) ? 0 : any(2) ? 0x40 : 0x100);
        raw[0] = resting ? 0 : shaking ? (int)(n / 6 % 2 ? -60 : 60) : (int)any(41) - 20;
        raw[1] = resting ? 0 : any(3) ? (int)any(21) - 10 : 0;
        camera_input(in, tilt(), any(4) ? 0 : tilt(), flags);
        put("input", vf(&cpu, INPUT_X), vf(&cpu, 10)); put("stored", rf(AT(inputs[in]) + 0x420), (float)input_direct_mouse_shake());
        store_input(in, flags);
        printf("active %x %d %d %d\n", activity(in, any(0x100)), input_direct_mouse_active(), input_camera_context(), takes);
        raw[0] = raw[1] = 0;
        for (int often = any(8) ? 1 : (int)any(3); often > 0; often--) {
            if (!camera) {
                uint64_t c = AT(cams[cam]);
                follow = any(20) ? 0 : real(-3, 3);
                orbit_begin(cam, in); put("orbit stick", rf(AT(inputs[in]) + 0x420), rf(AT(inputs[in]) + 0x424));
                if (hooks[STATE]) { cpu.x[20] = c; cpu.x[10] = 3 + any(2); ww(c + 0x188, !any(10)); hooks[STATE](&cpu); printf("state %d %d\n", (int)cpu.x[10], (int)cpu.x[8]); }
                // The game's filter gives the pitch inside the step, and what the hook leaves is where the next one starts
                wf(c + 0x88, real(0, 1)); wf(c + 0x120, real(-180, 180)); wf(c + 0x108, real(-60, 60));
                float p = rf(c + 0x108) + (1 - rf(c + 0x88)) * 5, y = rf(c + 0x120);
                orbit_angles(cam, &p, &y); put("orbit", p, y); put("orbit kept", rf(c + 0x108), rf(c + 0x120)); printf("asked %d %d %d\n", asked_turned, asked_game, orbit_of == AT(inputs[in]));
            } else {
                const char *name = turns[camera - 1].camera;
                uint64_t c = AT(cams[cam]);
                wf(c + 0x160, real(-35, 45));
                for (int n = 0; n < 2 * NTURNS; n++) {   // Recall's range first: which one is known before a camera's first read is left open
                    const int i = n % NTURNS;
                    const Turn *t = &turns[i];
                    if (strcmp(t->camera, name) || is(t, "RANGE") != (n < NTURNS)) continue;
                    if (is(t, "RANGE")) wf(AT(scratch) + 0x800, any(10) ? 9 : 0), put(name, load(t->stick[0].at, t->stick[0].word, cam, in, any(10) ? 6 : 0), 0);
                    else for (int k = 0; k < 2; k++) if (t->stick[k].at) put(name, load(t->stick[k].at, t->stick[k].word, cam, in, 0), (float)i);
                    for (int k = 0; k < 2; k++) if (t->angle[k].at && any(20)) put(name, load(t->angle[k].at, t->angle[k].word, cam, in, any(20) ? real(-1, 1) * (strcmp(name, "CAM_RECALL") ? 170 : 1) : -0.0f), (float)(i + 100));
                    if (t->squared.at) put(name, load(t->squared.at, t->squared.word, cam, in, real(-3, 3)), (float)(i + 200));
                }
            }
        }
        if (holds) { float x = tilt(), y = tilt(); hand((int)!any(20), &x, &y); put("hand", x, y); }
        int32_t out[2]; int d = (int)any(81) - 40;
        input_direct_mouse_radial(d, (int)any(81) - 40, any(50) ? 1.5f : 0, at, out); printf("wheel %d %d\n", out[0], out[1]);
        input_direct_mouse_row(any(2) ? d : 0, any(200) ? 1.5f : 0, now, &row, out); printf("row %d %d\n", out[0], out[1]);
        printf("context %d %d\n", input_camera_context(), input_direct_mouse_active());
    }
}
'''

FAULTS = [
    ('mouse_direct', 'the mouse is as fast at every frame rate only on paper', 'rate * length * cam_speed_applied()', 'rate * cam_speed_applied()'),
    ('mouse_direct', 'stick_sens moves the mouse', 'length * cam_speed_applied()', 'length'),
    ('mouse_direct', 'the fixed step is not used', 'hz > 0 ? (float)(30 / hz) : 1', '1'),
    ('mouse_direct', 'a broken step length goes on', 'isfinite(length) && length > 0 ? length : 0', 'length'),
    ('mouse_direct', 'any sensitivity goes', 'between((float)cfg_double("TOTK_MOUSE_SENS"), 0, 10)', '(float)cfg_double("TOTK_MOUSE_SENS")'),
    ('mouse_direct', 'any aim scale goes', 'between((float)cfg_double("TOTK_MOUSE_AIM_SCALE"), 0.1f, 3)', '(float)cfg_double("TOTK_MOUSE_AIM_SCALE")'),
    ('mouse_direct', 'a bow in hand is always aimed', 's->player & PLAYER_BOW && input_buttons_last() & 1ull << B_ZR', 's->player & PLAYER_BOW'),
    ('mouse_direct', 'the ability camera is like the others', '(ability ? 1.5f * 51 : 51)', '51'),
    ('mouse_direct', 'y has no root', 'axis == PITCH && squared ? sqrtf(speed[axis])', '0 ? sqrtf(speed[axis])'),
    ('mouse_direct', 'one count is no input', 'if (moved_input && moved_input == c->x[20])', 'if (0)'),
    ('mouse_direct', 'input stays input', '    moved_input = 0;\n', ''),
    ('mouse_direct', 'a wheel gives the camera the mouse', '!input_direct_mouse_selector_active() && (s->counts || holding)', '(s->counts || holding || input_direct_mouse_selector_active())'),
    ('mouse_direct', 'Ultrahand only with camera input', '(s->counts || holding), &d[0]', 's->counts, &d[0]'),
    ('mouse_direct', 'the setting is read once', 'if ((k & ~1u) != version) {', 'if (!k) {'),
    ('mouse_direct', 'the patch set does not count', 'return (k & 1) && patched();', 'return k & 1;'),
    ('mouse_direct', 'a camera without hooks keeps the mouse', 'return steps_without >= 2;', 'return 0;'),
    ('mouse_direct', 'one step without a hook is enough', 'return steps_without >= 2;', 'return steps_without >= 1;'),
    ('mouse_direct', 'the pad has no inversion', 's.pad[axis] = stick[axis] * sign[axis];', 's.pad[axis] = stick[axis];'),
    ('mouse_direct', 'the degrees have no inversion', 's->degrees[axis] = -way * sign[axis]', 's->degrees[axis] = -way'),
    ('mouse_direct', 'the hand has no inversion', 'between(way * sign[axis] * HAND_A_COUNT', 'between(way * HAND_A_COUNT'),
    ('mouse_direct', 'the degrees have no cam_speed', '* DEGREES_A_COUNT * speed[axis];   // the cameras', '* DEGREES_A_COUNT;   // the cameras'),
    ('mouse_direct', 'the hand moves without end', '-HAND_MOST, HAND_MOST)', '-1e9f, 1e9f)'),
    ('mouse_direct', 'the hand moves twice', '(object != c->x[19] || step != s.number)', '1'),
    ('mouse_direct', 'the second object waits', '(object != c->x[19] || step != s.number)', 'step != s.number'),
    ('mouse_direct', 'the other store at the hand', '.hand_store_reg = 9, .hand_store_sp = 0x10', '.hand_store_reg = 9, .hand_store_sp = 0x18'),
    ('mouse_direct', 'the shake shows in the camera', '    if (s->shaking) s->pad[YAW] = 0;', '    if (0) s->pad[YAW] = 0;'),
    ('mouse_direct', 'the step after a shake shows it', 's->shaking = side || before;', 's->shaking = side != 0;'),
    ('mouse_direct', 'a shake never ends', 'now - s->moved >= REST_NS', '0'),
    ('mouse_direct', 'a side can be too short', '(!s->side || now - s->side_since >= SIDE_NS)', '1'),
    ('mouse_direct', 'turning slowly is shaking', 'now - s->first_turn > SWINGS_WITHIN_NS', '0'),
    ('mouse_direct', 'trembling is shaking', 's->swing < SWING_DEGREES', '0'),
    ('mouse_direct', 'the stick stays tilted', 'else plat_xchg32(&side_now, 0);', 'else (void)0;'),
    ('mouse_direct', 'a wheel ends the aim', 'if (context == INPUT_CAM_SCOPE || context == INPUT_CAM_AIM) return context;', ''),
    ('mouse_direct', 'no wheel is seen', 'if (steps && input_blocked) return INPUT_CAM_MENU_WHEEL;', ''),
    ('mouse_direct', 'the log fills up', '(++steps > 30 && steps % 600)', '(++steps, 0)'),
    ('mouse_direct', 'the point leaves the wheel', 'fmax(hypot(x, y), 1)', '1'),
    ('mouse_direct', 'a flick runs on', 'way && now >= row->until', 'now >= row->until'),
    ('mouse_direct', 'no middle between two pushes', 'row->pushes = 0, row->until = now + push;', 'row->pushes = 0;'),
    ('mouse_direct', 'the way back is counted off', '(row->left * (float)way < 0 ? 0 : row->left)', 'row->left'),
    ('mouse_orbit', 'the pitch it wants is lost', 'guest_f32_set(pitch_at, cam->pitch);', 'guest_f32_set(pitch_at, cam->pitch); guest_f32_set(object + 0x15c, cam->pitch);'),
    ('mouse_orbit', 'the pitch drifts', 'cam->pitch = cam->hold == PITCH_HELD ? cam->pitch : guest_f32(pitch_at);', 'cam->pitch = guest_f32(pitch_at);'),
    ('mouse_orbit', 'the stick never gets the pitch', 'cam->input != s->input || s->pad[PITCH] != 0', 'cam->input != s->input'),
    ('mouse_orbit', 'aiming is not seen', ' || (guest_u32(input + 0x15c) & 0x40) != 0', ''),
    ('mouse_orbit', 'the old pitch comes back after aiming', 'cam->hold == PITCH_FREE ? PITCH_FREE : PITCH_LATER;', 'cam->hold;'),
    ('mouse_orbit', 'a camera from long ago has its pitch', 'cam->hold == PITCH_HELD && now - cam->seen > 100000000', '0'),
    ('mouse_orbit', 'a step turns twice', '&& cam->turned_by[YAW] != s->number', ''),
    ('mouse_orbit', 'an old step turns', 'cam->step_waits && plat_now_ns() - s->when < MOUSE_FRESH_NS && cam', 'cam->step_waits && cam'),
    ('mouse_orbit', 'the mouse is in the stick too', 'if (ours && s.moved)', 'if (0)'),
    ('mouse_orbit', 'the pitch has no limits', 'if (!(isfinite(low) && isfinite(high) && low < high)) low = -90, high = 90;', ''),
    ('mouse_orbit', 'over the top', 'fminf(high, 89.9f)', 'high'),
    ('mouse_orbit', 'the extra pitch counts twice', 'turn_within(cam->pitch - extra_pitch(object))', 'turn_within(cam->pitch)'),
    ('mouse_orbit', 'the distance state while aiming', '!(input_buttons_last() & (1ull << B_ZR | 1ull << B_R))', '1'),
    ('mouse_orbit', 'the distance state in a scene', '== 4 && !forced', '== 4'),
    ('mouse_orbit', 'the view does not follow Link', 'guest_f32_set(object + 0x120, turn_within(guest_f32(object + 0x120) + yaw));', ''),
    ('mouse_cameras', 'a turn is lost to another object', 'mouse_camera(c->x[19])', 'mouse_camera(1)'),
    ('mouse_cameras', 'the mouse stays in the stick', 'float stick = s->pad[axis], mouse', 'float stick = game, mouse'),
    ('mouse_cameras', 'the same step again', 'if (degrees && cam->turned_by[axis] == s->number) degrees = 0;', ''),
    ('mouse_cameras', 'the first read takes the turn', '    if (l->first) return stick;\n', ''),
    ('mouse_cameras', 'the first angle takes the turn', 'if (!l->first) cam->left[t->axis].turn = NULL;', 'cam->left[t->axis].turn = NULL;'),
    ('mouse_cameras', 'the turn stays for later', 'if (!l->first) cam->left[t->axis].turn = NULL;', ''),
    ('mouse_cameras', 'a small turn is no input', 'stick = copysignf(1e-12f, mouse);', ';'),
    ('mouse_cameras', 'past the limit it is lost', 'stick += mouse * (degrees - room) / degrees;', ''),
    ('mouse_cameras', 'the limits do not count', '            degrees = room;\n', ''),
    ('mouse_cameras', 'Recall turns the camera', 'if (recall != (t->camera == CAM_RECALL)) return game;', ''),
    ('mouse_cameras', 'Recall without its range', 'fabsf(cam->range[axis]) >= 1e-4f)) return game;', '1)) return game;'),
    ('mouse_cameras', 'Recall goes the other way', 'recall_edge(axis), -degrees)', 'recall_edge(axis), degrees)'),
    ('mouse_cameras', 'Recall ignores the view', 'page_factor("fov", 60, 2, 1)', '1'),
    ('mouse_cameras', 'Recall ignores the screen', 'page_factor("aspect", 56, 5, 16.0f / 9)', '16.0f / 9'),
    ('mouse_cameras', 'the square is turned in full', 'turn * (pad * fabsf(pad)) / (all * fabsf(all))', 'turn'),
    ('mouse_cameras', 'the old turn of the square', '    cam->squared.turn = NULL;\n', ''),
    ('mouse_cameras', 'a zero loses its sign', '    if (!degrees) return angle;', '    if (0) return angle;'),
    ('mouse_cameras', 'a store beyond half a turn', 'v = remainderf(v, 360)', 'v'),
    ('mouse_cameras', 'offsets have no sign', '(int32_t)(was << 11) >> 23', '(int64_t)(was >> 12 & 0x1ff)'),
    ('mouse_cameras', 'an unknown place is let through', '    rt_fatal("mouse: a camera load at main+%#llx that no table has", (unsigned long long)at);', '    return (Load){versions[v].turns, STICK, 0, 0xbd400000};'),
    ('mouse_player', 'another actor is Link', ' || guest_u32(entry + 0x48) != id', ''),
    ('mouse_player', 'an actor without id', 'id == UINT32_MAX || ', ''),
    ('mouse_player', 'an actor on its way out', 'phase >= 7 && phase <= 11 ? 0 : actor', 'actor'),
    ('mouse_player', 'any memory is an object', 'readable(p, size) && guest_u64(p) - MOD_MAIN_BASE < mouse_places()->main_size', 'readable(p, size)'),
    ('mouse_player', 'pointers are not checked', 'mem_guest_readable(p, size)', '1'),
    ('mouse_player', 'the kept purpose is not looked at', 'if (what == NOTHING) what = guest_u32(layer + 0x4c);', ''),
    ('mouse_player', 'a drawn bow is none', 'what == SHOOTS || what == HAS_DRAWN', 'what == SHOOTS'),
    ('mouse_player', 'Link is looked up every time', 'if (when && now - when < 50000000) return is;', ''),
]


def turns_of(source):
    """The rows of runtime/mouse_cameras.c, for each game version."""
    text = source.read_text(encoding='utf-8')
    return {v: re.findall(r'^    (\{CAM_.*\}),', re.search(r'turns_%d\[\] = \{\n(.*?)\n\};' % v, text, re.S)[1], re.M) for v in PAGES}


def check_places(turns):
    """The patch files bring the game to camera_load at exactly the places of the table, each with its instruction."""
    for version, page in PAGES.items():
        table = [(int(a, 16), int(w, 16)) for row in turns[version] for a, w in re.findall(r'\{0x([0-9a-f]+), 0x([0-9a-f]+)\}', row)]
        patched = {}
        for line in (ROOT / 'recomp' / f'patches-v{version}.txt').read_text(encoding='utf-8').splitlines():
            word = line.split()
            if word[:3] != ['site', 'mouse_direct', 'main']:
                continue
            at, was, now = (int(w, 16) for w in word[3:6])
            distance = (now & 0x3ffffff) - ((now & 0x2000000) << 1)
            if now >> 26 == 0b100101 and at + 4 * distance == page + 0xf80:
                if was >> 21 == 0b10111100010 and was >> 10 & 3 == 3:   # ldr s, [x, #n]!: the set has the addition elsewhere
                    was = 0xbd400000 | was & 0x3ff
                patched[at] = was
        if len(table) != len(patched) or dict(table) != patched:
            raise SystemExit(f'{version}: the places in mouse_cameras.c and recomp/patches-v{version}.txt differ: '
                             + ', '.join(f'{a:x}' for a, _ in set(table) ^ set(patched.items())))


def same(old, new):
    """Two lines of the trace are the same up to the rounding of floats."""
    a, b = old.split(), new.split()
    if old == new:
        return True
    if len(a) != len(b):
        return False
    for x, y in zip(a, b):
        if x == y:
            continue
        try:
            x, y = float(x), float(y)
        except ValueError:
            return False
        if a[0] != 'wheel' and ((x == 0) != (y == 0) or (x < 0) != (y < 0)) or not (math.isclose(x, y, rel_tol=1e-4, abs_tol=1 if a[0] == 'wheel' else 5e-5) or math.isclose(abs(x - y), 360, abs_tol=1e-3)):
            return False
    return True


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--cc', default=os.environ.get('CC', 'clang'))
    parser.add_argument('--against', type=Path)
    args = parser.parse_args()
    turns = turns_of(RUNTIME / 'mouse_cameras.c')
    rows = {v: ',\n'.join('    ' + re.sub(r'^\{(\w+), (\w+), ([^{]*), \{\{', lambda m: f'{{"{m[1]}", {int(m[2] == "PITCH")}, "{m[3]}", {{{{', row) for row in t) for v, t in turns.items()}
    with tempfile.TemporaryDirectory(prefix='totk-mouse-') as temp:
        folder = Path(temp)
        (folder / 'patches.h').write_text('#define RT_PATCH_PAGE 0x7003adf000ull\n')
        (folder / 'layout.h').write_text('extern unsigned char fake_main[];\n#define MOD_MAIN_BASE ((uint64_t)(uintptr_t)fake_main)\n')

        def compiled(name, source, runtime, game):
            out = folder / f'{name}.o'
            done = subprocess.run([args.cc, '-std=gnu11', '-O1', '-march=x86-64-v3', '-Wall', '-Wextra', '-Wno-unused-parameter', '-Wno-ignored-attributes',
                                   '-Wno-missing-field-initializers', '-Wno-unused-function', '-D_GNU_SOURCE', '-D_CRT_SECURE_NO_WARNINGS', f'-DGAME={game}',
                                   '-I', str(folder), '-I', str(runtime), '-c', str(source), '-o', str(out)], capture_output=True, text=True)
            if done.returncode:
                raise SystemExit(f'{name} does not compile:\n{done.stderr[:3000]}')
            return out

        def linked(name, objects):
            exe = folder / f'{name}.exe'
            subprocess.run([args.cc, *map(str, objects), '-o', str(exe), *([] if os.name == 'nt' else ['-lm'])], check=True)
            return exe

        def driver(what, body, runtime, game):
            source = folder / f'{what}{game}.c'
            source.write_text(body.replace('TURNS\n', rows[game] + '\n'), encoding='utf-8')
            return compiled(f'{what}{game}', source, runtime, game)

        with ThreadPoolExecutor(6) as pool:
            if args.against:
                def pair(side):
                    runtime = args.against.resolve() if side == 'old' else RUNTIME
                    sources = [compiled(side + f, runtime / f'{f}.c', runtime, 0) for f in FILES if (runtime / f'{f}.c').exists()]
                    return {g: linked(f'{side}{g}', [driver(side, TRACE, runtime, g), *sources]) for g in PAGES}
                old, new = pool.map(pair, ('old', 'new'))
                jobs = [(g, seed) for g in PAGES for seed in (1, 2)]
                run = lambda job: subprocess.run([str(job[0]), str(job[1])], check=True, capture_output=True, text=True, timeout=300).stdout.splitlines()
                outs = list(pool.map(run, [(exe[g], seed) for g, seed in jobs for exe in (old, new)]))
                for n, (game, seed) in enumerate(jobs):
                    a, b = outs[2 * n], outs[2 * n + 1]
                    differ = [i for i, (x, y) in enumerate(zip(a, b)) if not same(x, y)]
                    print(f'  {game}, play {seed}: {len(a)} and {len(b)} lines, {len(differ)} differ, {sum(x != y for x, y in zip(a, b)) - len(differ)} by rounding')
                    for i in differ[:3]:
                        print(f'    line {i}: old {a[i]}\n    new {b[i]}')
                return

            check_places(turns)
            drivers = dict(zip(PAGES, pool.map(lambda g: driver('checks', CHECKS, RUNTIME, g), PAGES)))
            good = dict(zip(FILES, pool.map(lambda f: compiled(f, RUNTIME / f'{f}.c', RUNTIME, 0), FILES)))

            def passes(name, objects):
                for game in PAGES:
                    done = subprocess.run([str(linked(f'{name}-{game}', [drivers[game], *objects]))], capture_output=True, text=True, timeout=60)
                    if done.returncode:
                        return False, done.stdout or f'{game}: stopped with {done.returncode}'
                return True, ''

            fine, told = passes('checks', good.values())
            if not fine:
                raise SystemExit(told[:3000])

            def noticed(number):
                which, what, right, wrong = FAULTS[number]
                text = (RUNTIME / f'{which}.c').read_text(encoding='utf-8')
                if text.count(right) != 1:
                    return f'fault "{what}": its text is in the source {text.count(right)} times'
                source = folder / f'fault{number}.c'
                source.write_text(text.replace(right, wrong), encoding='utf-8')
                broken = compiled(f'fault{number}', source, RUNTIME, 0)
                return f'fault not noticed: {what}' if passes(f'fault{number}', (good | {which: broken}).values())[0] else None

            missed = [m for m in pool.map(noticed, range(len(FAULTS))) if m]
        if missed:
            raise SystemExit('\n'.join(missed))
        print(f'mouse: checks passed for {", ".join(map(str, PAGES))}, {len(FAULTS)} planted faults noticed')


if __name__ == '__main__':
    main()
