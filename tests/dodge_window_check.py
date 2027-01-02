"""Check the perfect dodge window (runtime/dodge_window.c) with a made-up attack manager and no game.

python tests/dodge_window_check.py --cc clang
    runs the checks, then plants faults in copies of the source and expects the checks to notice each one.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess
import tempfile

RUNTIME = Path(__file__).resolve().parents[1] / 'runtime'

HOST = r'''
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "cpu.h"
#include "host.h"
#include "platform/platform.h"
static int64_t now;
static uint64_t actor[200], parts[200];
static uint32_t body;   // what Link's body does
int64_t frame_step_world_us(void) { return now; }
uint64_t frame_player_actor(void) { return (uint64_t)actor; }
int link_verbs(uint32_t v[2]) { v[0] = body, v[1] = 0x39; return body != 0; }
void rt_log(const char *f, ...) { (void)f; }
void plat_mutex_lock(PlatMutex *m) { (void)m; }
int plat_mutex_trylock(PlatMutex *m) { (void)m; return 1; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }

#include "hostfn.h"
static int version = 121;
#define rt_game_version version
static double window = 100;
static int slowdown = 1, slowed, fits = 1, dodged;   // dodged: how many the made-up game was told of
static uint64_t manager[2200], player[700], record[8], sensor = 77, list_at, slow_at, slows[3];   // slows: the manager of slow motion
static float entries[2][17][20];
double cfg_double(const char *k) { (void)k; return window; }
int cfg_bool(const char *k) { (void)k; return slowdown; }
int plat_mem_readable(uint64_t a, uint64_t n) { return a && n; }
int plat_mem_read(uint64_t a, void *o, size_t n) {
    if (a == 0x7000000000 + (rt_game_version == 121 ? 0x46af328 : 0x3a64670)) { memcpy(o, &list_at, n); return 1; }
    if (a == 0x7000000000 + (rt_game_version == 121 ? 0x4725ba8 : 0x3ada838)) { memcpy(o, &slow_at, n); return 1; }
    memcpy(o, (void *)a, n);
    return 1;
}
static uint64_t last_check;
uint64_t rt_call(Cpu *c, uint64_t fn, int n, ...) {
    va_list v; va_start(v, n); uint64_t a = va_arg(v, uint64_t), b = n > 1 ? va_arg(v, uint64_t) : 0; va_end(v); (void)c;
    switch (fn - 0x7000000000) {
    case 0x6a1bb0: case 0x1b86918: return a == sensor && record[4] ? (uint64_t)record : 0;
    case 0x848f8c: case 0x4640c4: return a == (uint64_t)record ? 55 : 0;
    case 0x1727760: case 0x1d0a8e0: last_check = 8; return a == (uint64_t)actor && fits;
    case 0x17277f0: case 0x1d0a990: last_check = 10; return a == (uint64_t)actor && fits;
    case 0x11e0b3c: case 0xcdc9a8: return (uint64_t)slowed;
    case 0x1623b0c: case 0x1bd0f04: if (a == (uint64_t)player && b == 55) dodged++, ((uint8_t *)record)[0x2c] |= 2; return 1;
    case 0x1725080: case 0x1d05c50: dodged += a == 7 ? 0 : 100; return 0;
    }
    dodged += 1000;
    return 0;
}
'''

CHECKS = r'''
static int failed;
#define CHECK(x) do { if (!(x)) failed++, printf("line %d: %s\\n", __LINE__, #x); } while (0)
static int step = 16667;
static uint8_t *never;
static int shut_ms;   // how long no dodge counted during the last attack()
static uint8_t *slow(void) { return (uint8_t *)player + (rt_game_version == 121 ? 0x130c : 0x1318); }
static void frame(void) { now += step; dodge_window_guest(0); }
static void rest(void) {
    record[4] = 0, ((uint8_t *)record)[0x2c] = 0, body = 0x41, slowed = 0, dodged = 0; memset(player, 0, sizeof player);
    for (int i = 0; i < 2000000 / step; i++) frame();
}
// A hop that starts ms before the attack's window opens (after it, when negative) and lasts 650 ms; the window lasts 300 ms
static int attack(int ms, int verb) {
    rest(); shut_ms = 0;
    int64_t t0 = now + 1500000, open = t0, hop = t0 - ms * 1000ll;
    while (now < open + 300000) {
        body = now + step >= hop && now + step < hop + 650000 ? (uint32_t)verb : 0x41;
        int near = now + step >= open;
        record[4] = near ? 3 : 0; if (near && !*never) ((uint8_t *)record)[0x2c] |= 1; else ((uint8_t *)record)[0x2c] &= 2;
        frame();
        if (near && *never & 1) shut_ms += step / 1000;
    }
    int n = dodged; rest(); return n;
}
int main(void) {
    list_at = (uint64_t)manager, never = (uint8_t *)manager + 0x31a8 + 0x290;
    actor[0x228 / 8] = (uint64_t)parts, parts[0x268 / 8] = sensor, parts[0x3a8 / 8] = (uint64_t)player;
    static const int versions[] = {121, 143}, steps[] = {33333, 16667, 8333};
    for (int v = 0; v < 2; v++) for (int f = 0; f < 3; f++) {
        rt_game_version = versions[v], step = steps[f];
        window = 100; CHECK(!attack(100, 8)); CHECK(!*never);
        window = 200; CHECK(attack(250, 8) == 1); CHECK(last_check == 8); CHECK(!attack(360, 8)); CHECK(attack(250, 10) == 1); CHECK(last_check == 10);
        CHECK(!attack(-60, 8));                               // within the game's window: its own business
        window = 300; CHECK(attack(560, 8) == 1);
        window = 500; CHECK(attack(1100, 8) == 1); CHECK(!attack(1290, 8));
        window = 50; CHECK(!attack(100, 8)); CHECK(shut_ms >= 100 - step / 1000 && shut_ms <= 100 + 2 * step / 1000); CHECK(!*never);
        window = 0; frame(); CHECK(*never == 1); CHECK(!attack(100, 8)); CHECK(*never == 1); window = 100; frame(); CHECK(!*never);
    }
    step = 16667, window = 300;
    CHECK(slow() == (uint8_t *)player + 0x1318);
    fits = 0; CHECK(!attack(100, 8)); fits = 1;
    *never = 1; window = 300; frame(); window = 0; frame(); window = 100; frame(); CHECK(*never == 1); *never = 0, window = 300;   // the game's own no stays
    // what a dodge leaves in the player component
    rest(); body = 8; frame(); frame(); record[4] = 3, ((uint8_t *)record)[0x2c] = 1; frame();
    CHECK(dodged == 1 && *(uint32_t *)slow() == 3 && *(float *)(slow() + 4) == -1 && slow()[8] == 1 && slow()[9] == 1 && *(uint32_t *)((uint8_t *)player + 0xadc) == 0x4000);
    for (int i = 0; i < 5; i++) ((uint8_t *)record)[0x2c] = 1, frame();
    CHECK(dodged == 1);                                                         // once for a hop
    for (int i = 0; i < 3; i++) {                                               // not now: slowed already, busy, struck
        rest(); body = 8; frame(); if (i == 2) body = 0x97; slowed = i == 0; ((uint8_t *)player)[0xadb] = i == 1 ? 4 : 0;
        record[4] = 3, ((uint8_t *)record)[0x2c] = 1; frame(); CHECK(!dodged);
    }
    rest(); body = 8; frame(); record[4] = 3, ((uint8_t *)record)[0x2c] = 3; frame(); frame(); CHECK(!dodged);   // the game took it
    // without slow motion: the three kinds of a dodge run at nearly the normal speed, and get their own back
    for (int v = 0; v < 2; v++) {
        rt_game_version = versions[v], window = 100, slow_at = (uint64_t)slows, slows[1] = 17, slows[2] = (uint64_t)entries[0];
        for (int e = 0; e < 2; e++) for (int k = 0; k < 17; k++) for (int i = 0; i < 20; i++) entries[e][k][i] = i < 3 ? .5f : i == 3 ? .05f : i == 6 ? .35f : i == 9 || i == 19 ? 0 : 1;
        static float was[2][17][20]; memcpy(was, entries, sizeof was);
        frame(); CHECK(!memcmp(was, entries, sizeof was));
        slowdown = 0;
        for (int n = 0; n < 3; n++) {
            frame();
            for (int k = 0; k < 17; k++) for (int i = 0; i < 20; i++) {
                int ours = k >= 3 && k <= 5 && (i == 3 || i == 6); CHECK(entries[0][k][i] == (ours ? .999f : was[0][k][i]));
            }
        }
        slowdown = 1; frame(); CHECK(!memcmp(was, entries, sizeof was));
        slowdown = 0; frame(); slows[2] = (uint64_t)entries[1]; entries[1][3][3] = .2f; frame(); CHECK(entries[1][3][3] == .999f && entries[1][4][6] == .999f);   // another manager
        slowdown = 1; frame(); CHECK(entries[1][3][3] == .2f && entries[1][4][6] == .35f);
        slowdown = 0; frame(); memcpy(entries, was, sizeof was), slows[2] = (uint64_t)entries[0], entries[0][5][4] = .4f; slowdown = 1; frame(); CHECK(entries[0][3][3] == .05f && entries[0][5][4] == .4f);
        memcpy(entries, was, sizeof was); entries[0][4][5] = .3f; slowdown = 0; frame(); entries[1][4][5] = 1; slows[2] = (uint64_t)entries[1]; frame(); slowdown = 1; frame(); CHECK(entries[1][4][5] == 1);   // nothing of the last manager's
        memcpy(entries, was, sizeof was); slows[2] = (uint64_t)entries[0], slows[1] = 5; slowdown = 0; frame(); CHECK(!memcmp(was, entries, sizeof was));   // too few kinds
        slow_at = 0; frame(); slowdown = 1; frame();
    }
    // another world and none
    window = 0; frame(); CHECK(*never); actor[0x228 / 8] = 0; frame(); CHECK(!*never); actor[0x228 / 8] = (uint64_t)parts;
    window = 200; rest(); now = 0; body = 8; frame(); record[4] = 3, ((uint8_t *)record)[0x2c] = 1; frame(); CHECK(dodged == 1);
    rt_game_version = 120, window = 0; *never = 0; frame(); CHECK(!*never);
    return failed != 0;
}
'''
FAULTS = [
    ('the next world inherits the times', '*d = (DodgeWindow){0};', ';'),
    ('a hop starts at every frame', 'hop && hop != d->hop', 'hop'),
    ('the blinking bit starts a window again', '!d->open && now >= d->same', '!d->open'),
    ('no shut part', '(int64_t)((1 - share) * SHORTEST_US)', '0'),
    ('0 % leaves the switch', 'if (share <= 0) return DODGE_SHUT;', ''),
    ('every earlier hop counts', '(double)(d->opened - d->hopped) <= (share - 1) * WINDOW_US', '1'),
    ('the whole share is added', '(share - 1) * WINDOW_US', 'share * WINDOW_US'),
    ('a hop in the window counts twice', 'd->hopped < d->opened && ', ''),
    ('the same hop again', '            d.fresh = 0;\n            rt_log', '            rt_log'),
    ('though busy', '*(uint8_t *)(player + BUSY) & BUSY_BITS || ', ''),
    ('though slowed', ' || rt_call(c, MOD_MAIN_BASE + g->slowed, 1, player) & 1', ''),
    ('though it does not fit', 'if (!(rt_call(c, MOD_MAIN_BASE + (kind == SIDE_HOP', 'if (!(1 | rt_call(c, MOD_MAIN_BASE + (kind == SIDE_HOP'),
    ('sides swapped', 'kind == SIDE_HOP', 'kind != SIDE_HOP'),
    ('no request for slow motion', '*(uint8_t *)(slow + SLOW_ON) = 1;', ''),
    ('the request is not new', '    *(uint8_t *)(slow + SLOW_NEW) = 1;\n    rt_call', '    rt_call'),
    ('the state bit is missing', '|= DODGES', '|= 0'),
    ('while struck', '(hop || verb[0] == GUARDS || verb[0] == GUARDS_WALKING) && ', ''),
    ('the one the game took', 'if (bits & HAS_DODGED) d.fresh = 0;\n        else if', 'if'),
    ('the switch stays on', '    default:\n        if (shut) *(uint8_t *)shut = 0, shut = 0;', '    default:;'),
    ("the game's own switch is cleared", 'if (!*(uint8_t *)never) *(uint8_t *)never = 1, shut = never;', '*(uint8_t *)never = 1, shut = never;'),
    ('the switch stays on without a world', '        if (shut) *(uint8_t *)shut = 0, shut = 0;\n        return;', '        return;'),
    ('slow motion stays', 'kept[k][i] = rates[i], rates[i] = ALMOST', 'kept[k][i] = rates[i]'),
    ('slow motion never comes back', 'rates[i] = kept[k][i], kept[k][i] = 0', 'kept[k][i] = 0'),
    ('time is not slowed at all', 'ALMOST = .999f', 'ALMOST = 1'),
    ('a speed of nothing becomes one', 'rates[i] > 0 && rates[i] < ALMOST', 'rates[i] < ALMOST'),
    ("only the dodge's first kind", 'k < DODGE_KINDS; k++', 'k < 1; k++'),
    ('the next manager gets the old speeds', 'changed = 0, memset(kept, 0, sizeof kept)', 'changed = 0'),
    ('too few kinds', 'kinds < KIND_DODGE + DODGE_KINDS', '0'),
    ("1.4.3 with the manager of 1.2.1", '0x3ada838}', '0x4725ba8}'),
    ('1.4.3 with the offset of 1.2.1', '0x1318, 0x3ada838}', '0x130c, 0x3ada838}'),
]

def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--cc', default=os.environ.get('CC', 'clang'))
    cc = parser.parse_args().cc
    source = (RUNTIME / 'dodge_window.c').read_text(encoding='utf-8')
    with tempfile.TemporaryDirectory(prefix='totk-dodge_window-') as temp:
        (Path(temp) / 'layout.h').write_text('#define MOD_MAIN_BASE 0x7000000000ull\n', encoding='utf-8')
        (Path(temp) / 'patches.h').write_text('#define RT_PATCH_PAGE 0x7100000000ull\n', encoding='utf-8')

        def run(name, body):
            main_c, exe = Path(temp) / f'{name}.c', Path(temp) / f'{name}.exe'
            main_c.write_text(HOST + body + CHECKS, encoding='utf-8')
            done = subprocess.run([cc, '-std=gnu11', '-O1', '-Wall', '-Wno-unused', '-I', str(RUNTIME), '-I', temp, str(main_c), '-o', str(exe)],
                                  capture_output=True, text=True)
            if done.returncode:
                raise SystemExit(f'{name} does not compile:\n{done.stderr[:4000]}')
            return subprocess.run([str(exe)], capture_output=True, text=True, timeout=60)

        done = run('checks', source)
        if done.returncode:
            raise SystemExit(done.stdout or f'the checks end with {done.returncode}')

        def fault(item):
            n, (what, old, new) = item
            if source.count(old) != 1:
                return f'{what}: its text is there {source.count(old)} times'
            return None if run(f'fault{n}', source.replace(old, new)).returncode else f'{what}: not noticed'
        with ThreadPoolExecutor(6) as pool:
            missed = [m for m in pool.map(fault, enumerate(FAULTS)) if m]
    if missed:
        raise SystemExit('\n'.join(missed))
    print(f'perfect dodge window: checks passed, {len(FAULTS)} planted faults noticed')


if __name__ == '__main__':
    main()
