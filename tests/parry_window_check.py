"""Check the perfect guard window (runtime/parry_window.c) with a made-up animation and no game.

python tests/parry_window_check.py --cc clang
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

static double window;
double cfg_double(const char *k) { (void)k; return window; }
static void (*state)(Cpu *), (*question)(Cpu *);
void rt_register_host(uint64_t at, void (*fn)(Cpu *)) { if (at == 0x7100000880) state = fn; if (at == 0x7100000890) question = fn; }
'''

CHECKS = r'''
static int failed;
#define CHECK(x) do { if (!(x)) failed++, printf("line %d: %s\\n", __LINE__, #x); } while (0)
static uint32_t layer[2][20];
static uint64_t me[0x900], friend_[0x900], him[4];   // me[0x8c0]: the flags of the frame
static Cpu c;
static int step = 16667;
static int asks_state(int who) { me[0x8c0] = friend_[0x8c0] = 0x400; c.x[19] = who ? (uint64_t)friend_ : (uint64_t)me, c.x[20] = (uint64_t)layer[who]; state(&c); CHECK((c.x[8] & ~1ull) == 0xa4);
    CHECK(me[0x8c0] == (!who && c.x[8] & 1 && !(layer[0][17] >> 24 & 1) ? 0x8400 : 0x400) && friend_[0x8c0] == 0x400); return c.x[8] & 1; }
static int asks_tree(int who) { c.x[0] = (uint64_t)layer[who]; question(&c); CHECK((c.x[22] & ~(1ull << 24)) == 0xa4345678); return c.x[22] >> 24 & 1; }
static void event(int who, int on) { layer[who][17] = 0xa4345678u | (uint32_t)on << 24; }
// A parry of 150 ms, after which Link guards; how many ms it counts
static int parry(int guards_ms) {
    body = 0x41; event(0, 0); for (int i = 0; i < 300; i++) { now += step; CHECK(!asks_state(0) && !asks_tree(0)); }
    int64_t t0 = now; int end = 0;
    for (; now < t0 + 6000000; now += step) {
        event(0, now - t0 < 150000); body = now - t0 > guards_ms * 1000ll ? 1 : now - t0 < 400000 ? 0x78 : 0x42;
        int a = asks_state(0), b = asks_tree(0); CHECK(a == b); CHECK(!end || !a); if (!a && !end) end = (int)((now - t0) / 1000);
        CHECK(!asks_state(1) && !asks_tree(1));
    }
    return end;
}
int main(void) {
    me[3] = (uint64_t)actor, friend_[3] = (uint64_t)him; event(1, 0); now = 1;
    static const int steps[] = {33333, 16667, 8333};
    CHECK(state && question); if (!state || !question) return 1;
    for (int i = 0; i < 3; i++) {
        step = steps[i]; int slack = step / 1000 + 1;
        window = 100; CHECK(abs(parry(9000) - 150) <= slack);
        window = 300; CHECK(abs(parry(9000) - 450) <= slack);
        window = 3000; CHECK(abs(parry(9000) - 4500) <= slack); CHECK(abs(parry(1000) - 1000) <= 2 * slack);
    }
    window = 1000; body = 0x41; event(1, 1); CHECK(asks_state(1) && asks_tree(1)); event(1, 0); CHECK(!asks_state(1) && !asks_tree(1));   // a friend's stays as it is
    body = 0x41; now += step; event(0, 1); CHECK(asks_state(0)); now += step; event(0, 0); CHECK(asks_state(0)); body = 1; CHECK(!asks_state(0)); body = 0x41; CHECK(!asks_state(0) && !asks_tree(0));   // he let go
    event(0, 1); now += step; CHECK(asks_state(0)); event(0, 0); now = 5; CHECK(!asks_state(0));   // another world
    return failed != 0;
}
'''
FAULTS = [
    ('the next world inherits the time', '*w = (ParryWindow){0};   // another world', ';'),
    ('it starts at every frame', 'if (!w->on) w->start', 'w->start'),
    ('it lasts on without a guard', '!guards || ', ''),
    ('it never ends', '(double)(now - w->start) >= EVENT_US * times', '0'),
    ('always the same length', 'EVENT_US * times', 'EVENT_US * 3'),
    ('it comes back once he guards again', ' w->runs = 0;\n', ' return 0;\n'),
    ('a friend parries longer too', '*(uint64_t *)(c->x[19] + ACTOR) == frame_player_actor()', '1'),
    ('an attack goes through', '(c->x[19] + FLAGS), COVERED', '(c->x[19] + FLAGS), 0'),
    ('the direction counts without a parry', '        b |= 1;\n        __atomic', '        b |= 1;\n    }\n    {\n        __atomic'),
    ('the tree is not told', 'events |= 1u << JUST_GUARD', 'events |= 0'),
    ('other events are lost', 'b |= 1;', 'b = 1;'),
    ('not while he walks', ' || verb[0] == GUARDS_WALKING', ''),
    ('not while he swings the shield', 'verb[0] == PARRIES || ', ''),
]

def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--cc', default=os.environ.get('CC', 'clang'))
    cc = parser.parse_args().cc
    source = (RUNTIME / 'parry_window.c').read_text(encoding='utf-8')
    with tempfile.TemporaryDirectory(prefix='totk-parry_window-') as temp:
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
    print(f'perfect guard window: checks passed, {len(FAULTS)} planted faults noticed')


if __name__ == '__main__':
    main()
