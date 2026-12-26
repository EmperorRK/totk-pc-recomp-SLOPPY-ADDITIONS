"""Check the input script and its recorder (runtime/input_script.c) without a game.

python tests/input_script_check.py --cc clang
    runs the checks, then plants faults in copies of the source and expects the checks to notice each one.
python tests/input_script_check.py --cc clang --against <runtime folder from before input_script.c>
    instead plays and records the same random scripts with the old code in its input.c, and compares everything.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'runtime'

HOST = r'''
#include <ctype.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bench_flight.h"
#include "cfg.h"
#include "host.h"
#include "input.h"
#include "input_map.h"
#include "nvn_api.h"
#include "platform/platform.h"
#include "true_pause.h"
#include "anim_player.h"
#include "actor_tools.h"
#include "player_cheats.h"
#include "spawner.h"
#include "teleport.h"
GfxStats gfx_counters;
static uint64_t tick, now = 1000000000ull;
static int64_t clock_us = -1;
static char did[1 << 16], told[1 << 16];     // what the script made the game do, and the log
static char script_path[600], record_path[600];
static void add(char *to, const char *f, va_list a) { size_t n = strlen(to); if (n < 65000) vsnprintf(to + n, 65535 - n, f, a); }
static void act(const char *f, ...) { va_list a; va_start(a, f); add(did, f, a); va_end(a); }
void rt_log(const char *f, ...) { va_list a; va_start(a, f); add(told, f, a); va_end(a); strcat(told, "\n"); }
const char *cfg_get(const char *k) { const char *p = !strcmp(k, "TOTK_INPUT_SCRIPT") ? script_path : !strcmp(k, "TOTK_INPUT_RECORD") ? record_path : ""; return *p ? p : NULL; }
void cfg_set(const char *k, const char *v) { act("set %s=%s;", k, v); }
uint64_t frame_step_ticks(void) { return tick; }
int64_t frame_step_world_us(void) { return clock_us; }
uint64_t plat_now_ns(void) { return now; }
int freecam_teleport(const double p[3]) { act("teleport %g %g %g;", p[0], p[1], p[2]); return 1; }
int freecam_place(const double e[3], const double t[3]) { act("camera %g %g %g %g %g %g;", e[0], e[1], e[2], t[0], t[1], t[2]); return 1; }
int teleport_to(const float p[3]) { act("goto %g %g %g;", (double)p[0], (double)p[1], (double)p[2]); return 1; }
void true_pause_toggle(void) { act("pause;"); }
int bench_flight_toggle(void) { act("flight;"); return 1; }
void quicksave_request(int load) { act("quick %d;", load); }
void freecam_path_command(const char *s) { act("path %s;", s); }
void anim_command(const char *s) { act("anim %s;", s); }
int vk_itemtype_key_of(const char *key) { return !strcmp(key, "wood") ? 7 : !strcmp(key, "armor") ? 0 : -1; }
void vk_itempick_hotkey(void) { act("shine;"); }
void vk_matlayer_type_set(int type, float gloss) { act("gloss %d %g;", type, gloss); }
int spawner_command(const char *s) { act("spawn %s;", s); return strncmp(s, "Bad", 3) != 0; }
int actor_tools_command(const char *s) { act("actor %s;", s); return 1; }
int player_cheats_command(const char *s) { act("cheat %s;", s + strspn(s, " ")); return 1; }
SOURCE
void input_record_save(void) { record_end(); }
static void write_file(const char *path, const char *text) { FILE *f = fopen(path, "wb"); fputs(text, f); fclose(f); }
static const char *file(const char *path) { static char all[1 << 20]; FILE *f = fopen(path, "r"); size_t n = f ? fread(all, 1, sizeof all - 1, f) : 0; all[n] = 0; if (f) fclose(f); return all; }
'''

CHECKS = HOST + r'''
static int failed;
#define CHECK(x) do { if (!(x)) { failed++; printf("line %d: %s\n", __LINE__, #x); } } while (0)
static uint64_t b; static int32_t l[2], r[2];
static void play(void) { b = 0; l[0] = 1; l[1] = 2; r[0] = 3; r[1] = 4; did[0] = told[0] = 0; script_play(&b, l, r); }
static void at_tick(uint64_t t) { tick = t; play(); }
static void at_ms(double t) { clock_us = (int64_t)(t * 1000); play(); }
#define DID(x) CHECK(!strcmp(did, x))
static const char script[] = "\xef\xbb\xbf" "10 A\r\n 20 ZL 2 # comment\n# whole line\n\n30 LSTICK -5 70000 3\n31 RSTICK 6 -7\n40 MOUSE 100 -50 9\n40.6 MOUSE 20 5\n41 MOUSE 3 0\n"
    "50 WHEEL -2\n50 MINUS 2\n60 NOPE\n60 LSTICK 5\n60 TELEPORT 1 2\n60 WHEEL\n60 SPAWN\n60 SET x\n-3 B\nfoo A\n70 QUICKSAVE\n71 QUICKLOAD\n72 PAUSE\n73 FLIGHT\n"
    "74 SPAWN Enemy_A count=3 far\n75 ACTOR freeze Bird 1 2\n76 PATH play 1 2 # way\n77 ANIM play  Dance\n78 CHEAT life 5\n79 SET fov=2\n80 SET totk_Sharp 0.5\n81 GOTO 1.5 -2 3\n"
    "82 TELEPORT 1 2 3.5\n83 CAMERA 1 2 3 4 5 6\n83 GLOSS wood -45\n83 GLOSS armor 100\n83 GLOSSPICK\n60 GLOSS jelly 5\n60 GLOSS wood\n84 SPAWN Bad\n85 PLUS 0\n1000 X 5000\n@0 Y 10\n@100 A 50.5\n@200 LSTICK 1 2\n@300 GOTO 9 9 9\n@400 LSTICK 5 5 100\n@450 LSTICK 6 6\n@600 SET a_b = c\n";

int main(int argc, char **argv) {
    (void)argc;
    snprintf(script_path, sizeof script_path, "%s.txt", argv[1]); snprintf(record_path, sizeof record_path, "%s.rec", argv[1]);
    write_file(script_path, script);
    int32_t m[2];
    at_tick(9); CHECK(!b && l[0] == 1 && r[1] == 4);
    CHECK(strstr(told, "line 12: unknown button NOPE") && strstr(told, "LSTICK needs x y") && strstr(told, "TELEPORT needs x y z") && strstr(told, "WHEEL needs") && strstr(told, "SPAWN needs an actor") && strstr(told, "GLOSS needs <type> <percent>") && strstr(told, "SET needs key=value"));
    at_tick(10); CHECK(b == 1ull << B_A && l[0] == 1 && l[1] == 2 && strstr(told, "input: script frame 0 tick 10: A\n"));
    at_tick(13); CHECK(b == 1ull << B_A && !*told); at_tick(14); CHECK(!b);
    at_tick(21); CHECK(b == 1ull << B_ZL); at_tick(22); CHECK(!b);
    at_tick(30); CHECK(l[0] == -5 && l[1] == 70000 && r[0] == 3); at_tick(32); CHECK(l[0] == -5 && r[0] == 6 && r[1] == -7); at_tick(33); CHECK(l[0] == 1 && r[0] == 6);
    CHECK(!script_mouse_lately()); at_tick(40); CHECK(script_mouse_lately()); script_mouse_take(m); CHECK(m[0] == 100 && m[1] == -50);
    at_tick(43); CHECK(script_mouse_lately()); script_mouse_take(m); CHECK(m[0] == 23 && m[1] == 5);   // only once
    script_mouse_take(m); CHECK(!m[0] && !m[1]); at_tick(44); script_mouse_take(m); CHECK(!m[0]);
    now += 99999999; CHECK(script_mouse_lately()); now++; CHECK(!script_mouse_lately());
    at_tick(55); CHECK(!b); CHECK(script_wheel_take() == -2 && script_wheel_take() == 0);
    at_tick(65); CHECK(!b && !*did && l[0] == 1);
    at_tick(70); DID("quick 0;"); at_tick(71); DID("quick 1;"); at_tick(72); DID("pause;"); at_tick(73); DID("flight;");
    at_tick(74); DID("spawn Enemy_A count=3 far;"); at_tick(75); DID("actor freeze Bird 1 2;"); at_tick(76); DID("path play 1 2;"); at_tick(77); DID("anim play  Dance;");
    at_tick(78); DID("cheat life 5;"); at_tick(80); DID("set TOTK_FOV=2;set TOTK_SHARP=0.5;"); at_tick(81); DID("goto 1.5 -2 3;");
    at_tick(83); DID("teleport 1 2 3.5;camera 1 2 3 4 5 6;gloss 7 -0.45;gloss 0 1;shine;"); at_tick(84); DID("spawn Bad;"); CHECK(strstr(told, "refused SPAWN Bad"));
    at_tick(88); CHECK(b == 1ull << B_PLUS); at_tick(90); CHECK(!b && !*did);
    at_tick(1000); CHECK(b == 1ull << B_X);
    at_ms(0); CHECK(b == 1ull << B_Y); at_ms(9.9); CHECK(b == 1ull << B_Y); at_ms(10); CHECK(!b);   // the clock ends what went by ticks
    at_ms(150.4); CHECK(b == 1ull << B_A); at_ms(150.5); CHECK(!b);
    at_ms(310); CHECK(l[0] == 1 && l[1] == 2 && strstr(told, "at 310.0 ms: LSTICK 1 2")); DID("goto 9 9 9;");   // late, once
    at_ms(311); CHECK(l[1] == 2 && !*told && !*did);
    at_ms(460); CHECK(l[0] == 6); at_ms(516.6); CHECK(l[0] == 6); at_ms(516.7); CHECK(l[0] == 1);
    at_ms(700); DID("set TOTK_A_B=c;");

    // The recording
    const int32_t rest[2] = {0, 0};
    tick = 5; clock_us = -1;
    record_play(1ull << B_A, rest, rest); CHECK(strstr(told, "input: recording to"));
    tick = 8; record_play(1ull << B_A | 1ull << B_DOWN | 1ull << 30, (int32_t[2]){32767, 0}, rest);
    tick = 9; record_play(1ull << B_DOWN, (int32_t[2]){32767 - 2048, 0}, rest); CHECK(strstr(file(record_path), "\n5 A 4\n"));
    tick = 9; record_play(1ull << B_DOWN, (int32_t[2]){32767 - 2049, 0}, rest);
    tick = 11; record_mouse(3, -4); record_wheel(-1);
    CHECK(strstr(file(record_path), "\n5 A 4\n8 LSTICK 32767 0 1\n11 MOUSE 3 -4 1\n11 WHEEL -1 1\n"));   // there at once
    tick = 12; clock_us = 500; record_play(1ull << B_DOWN, (int32_t[2]){30718, 0}, (int32_t[2]){0, 1});
    clock_us = 2500; record_play(0, (int32_t[2]){30718, 0}, rest); record_mouse(1, 1);
    clock_us = 3000; record_play(1ull << B_B, (int32_t[2]){30718, 0}, rest); record_play(0, (int32_t[2]){30718, 0}, rest);
    clock_us = 4000; tick = 20; record_play(1ull << B_L, (int32_t[2]){100, 0}, rest);
    clock_us = 5000; record_end();
    static char first[1 << 14]; strcpy(first, file(record_path));
    CHECK(strstr(first, "\n8 DOWN 4\n9 LSTICK 30718 0 3\n@0.5 DOWN 2.0\n@0.5 RSTICK 0 1 2.0\n@2.5 MOUSE 1 1 1.0\n@3.0 B 1.0\n@0.5 LSTICK 30718 0 3.5\n@4.0 L 1.0\n@4.0 LSTICK 100 0 1.0\n"));
    record_end(); record_play(1, rest, rest); record_play(0, rest, rest); record_mouse(1, 1); CHECK(!strcmp(first, file(record_path)));
    return failed != 0;
}
'''

TRACE = HOST + r'''
static uint64_t seed;
static unsigned any(unsigned n) { seed = seed * 6364136223846793005ull + 1442695040888963407ull; return (unsigned)((seed >> 33) % n); }
int main(int argc, char **argv) {
    (void)argc;
    snprintf(script_path, sizeof script_path, "%s.txt", argv[1]); snprintf(record_path, sizeof record_path, "%s.rec", argv[1]);
    seed = strtoull(argv[2], NULL, 10) * 7919;
    static const char *const lines[] = {"A", "ZR 9", "PLUS 0.5", "LSTICK 100 -200", "RSTICK -32767 5 30", "MOUSE 4 -5", "MOUSE 1000 2000 3", "WHEEL 2", "WHEEL -1", "TELEPORT 1 2 3",
        "CAMERA 1 2 3 4 5 6.5", "GOTO 5 6 7", "PAUSE", "FLIGHT", "QUICKSAVE", "QUICKLOAD", "SPAWN A b=1", "SPAWN Bad", "ACTOR log X", "PATH play", "ANIM stop", "GLOSS wood 45", "GLOSS stone 1", "GLOSS armor", "GLOSSPICK", "CHEAT heal", "SET a=b", "SET TOTK_X y",
        "junk", "LSTICK 3", "WHEEL", "DOWN 100", "LCLICK 40 # x", "TELEPORT 1 2"};
    FILE *f = fopen(script_path, "wb");
    const int clocked = any(3) != 0;
    for (int i = 0; i < 1500; i++) fprintf(f, "%s%u.%u %s%s", clocked && any(3) ? "@" : "", any(6000), any(10), lines[any(sizeof lines / sizeof *lines)], any(2) ? "\n" : "\r\n");
    fclose(f);
    uint64_t buttons = 0; int32_t s[2][2] = {{0}};
    const unsigned start = 1000 + any(3000);
    for (unsigned n = 0; n < 20000; n++) {
        tick += any(3); gfx_counters.frames++; now += 16000000;
        if (n >= start) clock_us = clock_us < 0 ? 0 : clock_us + (any(50) ? (int)any(33333) : 300000);
        if (n > start && !any(8000)) clock_us = -1;
        uint64_t b = 0; int32_t l[2] = {0, 0}, r[2] = {0, 0}, m[2];
        script_play(&b, l, r);
        printf("%llx %d %d %d %d", (unsigned long long)b, l[0], l[1], r[0], r[1]);
        if (!any(4)) { printf(" recent %d", script_mouse_lately()); script_mouse_take(m); printf(" mouse %d %d wheel %d", m[0], m[1], script_wheel_take()); }
        printf(" did %s\n", did);
        for (char *t = strtok(told, "\n"); t; t = strtok(NULL, "\n"))
            if (strstr(t, "script frame")) printf("log %.*s\n", (int)(strcspn(strrchr(t, ':') + 2, " ") + (size_t)(strrchr(t, ':') + 2 - t)), t);
        did[0] = told[0] = 0;
        if (!any(5)) buttons ^= 1ull << any(24);
        if (!any(4)) for (int i = 0; i < 2; i++) { int k = (int)any(2); s[k][i] = any(3) ? (int)any(65535) - 32767 : any(2) ? 0 : s[k][i] + (int)any(5000) - 2500; if (abs(s[k][i]) > 32767) s[k][i] = 0; }
        record_play(buttons, s[0], s[1]);
        if (!any(20)) record_mouse((int)any(100), -3);
        if (!any(40)) record_wheel((int)any(5) - 2);
    }
    record_end();
    printf("== recording\n%s", file(record_path));
}
'''

# The names of the code that was in input.c, for --against
OLD = r'''
static void record_end(void) { rec_flush_all(); if (rec) fclose(rec), rec = NULL; rec_state = -1; }
static void script_play(uint64_t *b, int32_t l[2], int32_t r[2]) { script_apply(b, l, r); }
static void record_play(uint64_t b, const int32_t l[2], const int32_t r[2]) { rec_apply(b, l, r); }
static void script_mouse_take(int32_t m[2]) { m[0] = script_mouse[0]; m[1] = script_mouse[1]; script_mouse[0] = script_mouse[1] = 0; }
static int32_t script_wheel_take(void) { int32_t n = script_wheel; script_wheel = 0; return n; }
static int script_mouse_lately(void) { return input_script_mouse_recent(); }
static void record_wheel(int32_t n) { rec_wheel(n); }
static void record_mouse(int32_t x, int32_t y) {
    if (rec_state != 1) return;
    char what[80]; snprintf(what, sizeof what, "MOUSE %d %d", x, y);
    int64_t w = frame_step_world_us(); uint64_t t = frame_step_ticks(); rec_line(t, w, t + 1, w, what); fflush(rec);
}
'''


def old_source(runtime):
    text = (runtime / 'input.c').read_text(encoding='utf-8')

    def part(start, end):
        at = text.index(start)
        return text[at:text.index(end, at)]
    record = part('enum { REC_STICK_STEP', 'void input_direct_mouse_sample(')
    cut = record.index('// Normal shutdown uses plat_exit')
    record = record[:cut] + record[record.index('static void rec_apply('):]
    return (part('typedef struct { uint64_t at, hold; int bit', '// Under lock: the Switch buttons') + part('static void script_apply(', '// TOTK_INPUT_RECORD=<file>') + record
            + part('static void rec_wheel(', 'static float mouse_sens') + part('static uint64_t script_mouse_at;', '// Selector 1 is a radial') + OLD)


FAULTS = [
    ('the sign of UTF-8 stays', '!strncmp(text, mark, 3) ? 3 : 0', '0 ? 3 : 0'),
    ('comments count', 'strcspn(s, "#\\r\\n")', 'strcspn(s, "\\r\\n")'),
    ('times are cut', 'when * unit + 0.5', 'when * unit'),
    ('milliseconds are microseconds', 'l->by_clock ? 1000 : 1;   //', '1;   //'),
    ('a press by the clock has no length', 'l->length = l->by_clock ? 66667 : 4;', 'l->length = 4;'),
    ('a length is ignored', 'if (length > 0) l->length =', 'if (0) l->length ='),
    ('a stick has the length of a button', '        length = v[2];\n', ''),
    ('any number of numbers is enough', ': n >= needs;', ': 1;'),
    ('nothing is an actor', 'needs == TEXT ? *rest != 0', 'needs == TEXT ? 1'),
    ('any type has a gloss', 'gloss(rest, &share) >= 0', '1'),
    ('gloss is no percent', '(float)percent / 100', '(float)percent'),
    ('any setting is one', 'needs == SETTING ? setting(rest, key, value)', 'needs == SETTING ? 1'),
    ('settings need their prefix', 'strncmp(name, "TOTK_", 5) ? "TOTK_" : ""', '""'),
    ('settings have two prefixes', 'strncmp(name, "TOTK_", 5) ? "TOTK_" : ""', '"TOTK_"'),
    ('the ticks go on in the world', 'any_by_clock && clock >= 0', '0'),
    ('the clock starts early', 'clock < 0 : any_by_clock', '0 : any_by_clock'),
    ('things are done at every poll', '(l->once && l->done)', '0'),
    ('what was skipped is lost', '(l->done || !l->by_clock)', '1'),
    ('what was skipped by ticks comes late', '(l->done || !l->by_clock)', 'l->done'),
    ('a press is a poll too long', 'now - l->from >= l->length', 'now - l->from > l->length'),
    ('the log has every poll', '        l->done = 1;\n', ''),
    ('the sticks are swapped', 'l->held == LEFT_STICK ? left : right', 'l->held == LEFT_STICK ? right : left'),
    ('one way of the mouse is lost', 'whole((double)mouse[i] + l->v[i])', 'whole(l->v[i])'),
    ('the mouse stays', '    mouse[0] = mouse[1] = 0;\n', ''),
    ('the wheel stays', '    wheel = 0;\n', ''),
    ('the mouse is forgotten at once', 'last && now - last < 100000000', 'mouse[0] || mouse[1]'),
    ('save and load are swapped', 'quicksave_request(0)', 'quicksave_request(1)'),
    ('nobody hears of a refusal', 'if (!ok) rt_log', 'if (0) rt_log'),
    ('a stick at rest is written', 'if (held[i].on) write_held(i, tick, clock), wrote = 1;', 'write_held(i, tick, clock), wrote = 1;'),
    ('trembling makes lines', '> 2048 || abs(v[1]', '> 0 || abs(v[1]'),
    ('a slow stick stands still', '> 2048 || abs(v[1]', '> 9000 || abs(v[1]'),
    ('what is held at the start of the clock has one time', 'if (held[i].on && clock_starts)', 'if (0)'),
    ('a line can have no length', 'end_clock > clock ? (double)(end_clock - clock) / 1000 : 1)', '(double)(end_clock - clock) / 1000)'),
    ('no length in ticks', '(end_tick > tick ? end_tick - tick : 1)', '(end_tick - tick)'),
    ('a crash loses the last lines', '    if (wrote) fflush(out);', '    if (0) fflush(out);'),
    ('the mouse is written later', 'clock, what);\n    fflush(out);', 'clock, what);'),
    ('the end loses what is held', '        if (held[i].on) write_held(i, frame_step_ticks()', '        if (0) write_held(i, frame_step_ticks()'),
    ('the recording goes on after its end', '    out = NULL;\n    recording = NOTHING;', '    out = fopen(cfg_get("TOTK_INPUT_RECORD"), "a");'),
]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--cc', default=os.environ.get('CC', 'clang'))
    parser.add_argument('--against', type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='totk-script-') as temp:
        folder = Path(temp)
        source = (RUNTIME / 'input_script.c').read_text(encoding='utf-8')

        (folder / 'vulkan').mkdir()   # two of the headers name a few of its types
        (folder / 'vulkan/vulkan.h').write_text('#pragma once\ntypedef void *VkCommandBuffer, *VkDevice, *VkImage, *VkImageView, *VkPipeline, *VkBuffer, *VkDescriptorSet;\ntypedef int VkFormat;\n')

        def build(name, body, code):
            main, exe = folder / f'{name}.c', folder / f'{name}.exe'
            main.write_text(body.replace('SOURCE\n', code + '\n'), encoding='utf-8')
            done = subprocess.run([args.cc, '-std=gnu11', '-O1', '-Wall', '-Wextra', '-Wno-unused-parameter', '-Wno-unused-function', '-Wno-ignored-attributes',
                                   '-D_GNU_SOURCE', '-D_CRT_SECURE_NO_WARNINGS', '-Dstrcasecmp=_stricmp' if os.name == 'nt' else '-DNO', '-I', str(RUNTIME), '-I', str(folder), str(main), '-o', str(exe)],
                                  capture_output=True, text=True)
            if done.returncode:
                raise SystemExit(f'{name} does not compile:\n{done.stderr[:3000]}')
            return exe

        with ThreadPoolExecutor(6) as pool:
            if args.against:
                exes = list(pool.map(lambda a: build(*a), [('old', TRACE, old_source(args.against)), ('new', TRACE, source)]))
                seeds = range(1, 9)

                def run(job):
                    exe, seed = job
                    return subprocess.run([str(exe), str(folder / f'{exe.stem}{seed}'), str(seed)], check=True, capture_output=True, text=True, timeout=120).stdout.split('== recording\n')
                outs = list(pool.map(run, [(exe, seed) for seed in seeds for exe in exes]))
                for seed in seeds:
                    old, new = outs[2 * seed - 2], outs[2 * seed - 1]
                    a, b = old[0].splitlines(), new[0].splitlines()
                    differ = [(x, y) for x, y in zip(a, b) if x != y]
                    # What is cut as the clock starts may be written in another order
                    ra, rb = sorted(old[1].splitlines()), sorted(new[1].splitlines())
                    print(f'  script {seed}: {len(a)} and {len(b)} lines of play, {len(differ)} differ; {len(ra)} and {len(rb)} recorded lines, {len(set(ra) ^ set(rb))} differ')
                    for x, y in differ[:3]:
                        print(f'    old {x[:200]}\n    new {y[:200]}')
                    for x in sorted(set(ra) ^ set(rb))[:6]:
                        print('    ' + ('old ' if x in ra else 'new ') + x)
                return
            exe = build('checks', CHECKS, source)
            done = subprocess.run([str(exe), str(folder / 'checks')], capture_output=True, text=True, timeout=60)
            if done.returncode:
                raise SystemExit(done.stdout + f'stopped with {done.returncode}')

            def noticed(number):
                what, right, wrong = FAULTS[number]
                if source.count(right) != 1:
                    return f'fault "{what}": its text is in the source {source.count(right)} times'
                exe = build(f'fault{number}', CHECKS, source.replace(right, wrong))
                return None if subprocess.run([str(exe), str(folder / f'fault{number}')], capture_output=True, timeout=60).returncode else f'fault not noticed: {what}'
            missed = [m for m in pool.map(noticed, range(len(FAULTS))) if m]
        if missed:
            raise SystemExit('\n'.join(missed))
        print(f'input script: checks passed, {len(FAULTS)} planted faults noticed')


if __name__ == '__main__':
    main()
