"""Check when a tap on ZL or ZR counts as holding it (runtime/tap_hold.c), with a made-up Link and no game.

python tests/tap_hold_check.py --cc clang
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
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "tap_hold.h"
static int guard_on = 1, aim_on = 1, there = 1;
static unsigned version;
int cfg_bool(const char *k) { return strstr(k, "GUARD") ? guard_on : aim_on; }
unsigned cfg_version(void) { return version; }
const char *cfg_get(const char *k) { (void)k; return 0; }
void rt_log(const char *f, ...) { (void)f; }
static uint64_t now = 1;
uint64_t plat_now_ns(void) { return now; }
static uint32_t body = 0x28, arms;
int link_verbs(uint32_t v[2]) { v[0] = body, v[1] = arms; return there; }
'''

CHECKS = r'''
static int failed;
#define CHECK(x) do { if (!(x)) failed++, printf("line %d: %s\n", __LINE__, #x); } while (0)
#define ZL BIT(B_ZL)
#define ZR BIT(B_ZR)
static uint64_t held, game;
static int play = 1, shield = 1, bow = 1, fixed;   // fixed: Link does something else whatever is pressed
static void run(int ms) {   // the game acts on the buttons of the read before
    for (int n = 0; n < ms; n += 16) {
        now += 16 * MS;
        if (!fixed) body = game & ZL ? 0x41 : 0x28, arms = game & ZR && bow ? 0x3b : game & ZL && shield ? 0x39 : 0;
        game = tap_hold_input(held, play);
    }
}
static void press(uint64_t b, int ms) { held |= b; run(ms); held &= ~b; run(16); }
static void fresh(void) { held = 0, fixed = 0, there = 1, play = 0; run(16); play = 1, body = 0x28, arms = 0; run(100); }

static void taps(void) {
    static const uint64_t both[] = {ZL, ZR};
    for (int i = 0; i < 2; i++) {
        uint64_t b = both[i];
        fresh(); CHECK(!game); press(b, 100); CHECK(game == b); run(20000); CHECK(game == b);
        held = b; run(16); CHECK(!game); run(600); CHECK(!game); held = 0; run(16); CHECK(!game); run(500); CHECK(!game);   // let go at the press
        press(b, 100); CHECK(game == b);                                            // and a third starts it again
        fresh(); press(b, 16); CHECK(game == b); run(1000); CHECK(game == b);       // shorter than the game needs
        fresh(); held = b; run(600); CHECK(game == b); held = 0; run(16); CHECK(!game);   // held as ever
        fresh(); held = b; run(50); now += 900 * MS; run(50); held = 0; run(16); CHECK(game == b);   // the game stood still meanwhile
        fixed = 1, body = 0x28, arms = 0; now += 5000 * MS; run(900); CHECK(game == b); run(300); CHECK(!game);
        fresh(); press(b, 100); press(BIT(B_A) | BIT(B_X) | BIT(B_UP), 100); CHECK(game == b);
        fresh(); press(b, 100); press(BIT(B_PLUS), 32); CHECK(!game); fresh(); press(b, 100); press(BIT(B_MINUS), 32); CHECK(!game);
        fresh(); press(b, 100); there = 0; run(16); CHECK(!game);
        fresh(); press(b, 100); play = 0; run(16); CHECK(!game); play = 1; run(100); CHECK(!game);   // the port's menu
        fresh(); held = b, play = 0; run(50); play = 1; run(50); held = 0; run(50); CHECK(!game);    // pressed in that menu
        fresh(); fixed = 1; press(b, 100); CHECK(game == b); run(200); CHECK(game == b); run(100); CHECK(!game);   // it did something else
        fresh(); press(b, 100); press(b, 50); fixed = 1, body = 0x28, arms = 0; press(b, 100); run(300); CHECK(!game);   // also right after one that worked
        fresh(); press(b, 100); fixed = 1, body = 0x77, arms = 0; run(1000); CHECK(game == b); run(300); CHECK(!game);
    }
}

static void guard(void) {
    shield = 0; fresh(); press(ZL, 100); CHECK(game == ZL); run(3000); CHECK(game == ZL); shield = 1;
    fresh(); press(ZL, 100); press(BIT(B_B), 50); CHECK(game == ZL);
    static const uint32_t elsewhere[] = {0x45, 0x46, 0x47, 0x5e, 0x61};
    for (int i = 0; i < 5; i++) { fresh(); press(ZL, 100); fixed = 1, body = elsewhere[i]; run(32); CHECK(!game); }
    fresh(); press(ZL, 100); fixed = 1, body = 0x42, arms = 0; run(3000); CHECK(game == ZL); body = 0x78; run(3000); CHECK(game == ZL);
    fresh(); press(ZL, 100); fixed = 1, body = 1, arms = 0x3b; run(3000); CHECK(game == ZL);
    fresh(); press(ZL, 100); press(ZR, 100); CHECK(game == (ZL | ZR)); press(ZR, 50); CHECK(game == ZL); run(2000); CHECK(game == ZL);
}

static void aim(void) {
    fresh(); press(ZR, 100); press(BIT(B_B), 32); CHECK(!game);
    bow = 0; fresh(); press(ZR, 100); run(300); CHECK(!game); bow = 1;
    fresh(); press(ZR, 100); fixed = 1, body = 0x5e; run(3000); CHECK(game == ZR);   // off the glider
}

static void off(void) {
    guard_on = 0, version++; fresh(); press(ZL, 100); CHECK(!game); press(ZR, 100); CHECK(game == ZR);
    guard_on = 1, aim_on = 0, version++; run(16); CHECK(!game); press(ZR, 100); CHECK(!game); press(ZL, 100); CHECK(game == ZL);
    aim_on = 1, version++;
}

int main(void) { taps(); guard(); aim(); off(); return failed != 0; }
'''

FAULTS = [
    ('the press that ends it reaches the game', 'go(t, HOLD_LET, now);\n        return buttons & ~button;', 'go(t, HOLD_LET, now);\n        return buttons;'),
    ('the rest of that press reaches it', 'if (t->step == HOLD_LET) return buttons & ~button;', 'if (t->step == HOLD_LET) return buttons;'),
    ('a second press does nothing', 't->step != HOLD_DOWN && pressed & button', '0'),
    ('a long press is a tap', 'if (now - t->since > TAP_MS * MS)', 'if (0)'),
    ('a pause makes a tap long', 't->since += lost;', ';'),
    ('a pause ends it', 'if (t->seen) t->seen += lost;', ';'),
    ('no trial', 't->seen ? HOLD_ON : HOLD_TRY', 't->seen ? HOLD_ON : HOLD_NONE'),
    ('a trial without end', 'else if (now - t->since > TRY_MS * MS)', 'else if (0)'),
    ('it holds on in a talk', 'else if (now - t->seen > LOST_MS * MS)', 'else if (0)'),
    ('a short move ends it', 'LOST_MS = 1200', 'LOST_MS = 800'),
    ('a menu does not end it', 'pressed & k->ends ? HOLD_NEVER : ', ''),
    ('it holds on in the air', 'if (does == HOLD_NEVER)', 'if (0)'),
    ('what was seen once stays seen', 't->seen = 0;', ';'),
    ('the setting is not asked', '!cfg_live_bool(&wanted[i]) || !play', '!play'),
    ('it runs behind a menu', '!cfg_live_bool(&wanted[i]) || !play', '!cfg_live_bool(&wanted[i])'),
    ('a press of the menu counts', '.before = buttons}', '.before = 0}'),
    ('without a shield it ends', 'case BODY_GUARDS: case', 'case'),
    ('walking with it ends it', 'case BODY_GUARDS_WALKING: case', 'case'),
    ('a parry ends it', ' case BODY_PARRIES: return', ' return'),
    ('the bow ends the guard', 'verb[1] == ARMS_SHIELD || verb[1] == ARMS_BOW', 'verb[1] == ARMS_SHIELD'),
    ('climbing is not seen', 'case BODY_CLIMBS: ', ''),
    ('B does not put the arrow away', ' | BIT(B_B), aims', ', aims'),
]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--cc', default=os.environ.get('CC', 'clang'))
    cc = parser.parse_args().cc
    source = (RUNTIME / 'tap_hold.c').read_text(encoding='utf-8')
    with tempfile.TemporaryDirectory(prefix='totk-tap-hold-') as temp:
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
    print(f'tap hold: checks passed, {len(FAULTS)} planted faults noticed')


if __name__ == '__main__':
    main()
