"""Check how a held direction moves faster through the game's menus (runtime/menu_repeat.c), with a made-up menu and no game.

python tests/menu_repeat_check.py --cc clang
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
#include "nvn_api.h"
GfxStats gfx_counters;
static double speed;
static uint64_t now = 100000;
static const char *screen;   // 0: no menu has its box
double cfg_double(const char *k) { (void)k; return speed; }
const char *cfg_get(const char *k) { (void)k; return 0; }
void rt_log(const char *f, ...) { (void)f; }
uint64_t plat_now_ns(void) { return now * 1000000; }
int menu_ui_focus(char *to, size_t n, uint64_t *node) { if (!screen) return 0; snprintf(to, n, "%s", screen); *node = 1; return 1; }
'''

CHECKS = r'''
static int failed;
#define CHECK(x) do { if (!(x)) failed++, printf("line %d: %s\\n", __LINE__, #x); } while (0)
static uint64_t held, got;
static int32_t stick[2], left[2];
static int moves, frame = 16;
// A menu as the game's: one move for a press, the next after WAIT_MS, then one each EVERY_MS
static uint64_t game_next;
static int game_dir;
static void tick(void) {
    now += (uint64_t)frame, gfx_counters.frames++;
    got = held, left[0] = stick[0], left[1] = stick[1];
    menu_repeat_poll(&got, left);
    int d = direction_of(got, left);
    if (d && d != game_dir) moves++, game_next = now + WAIT_MS;
    else if (d && now >= game_next) moves++, game_next = now + EVERY_MS;
    game_dir = d;
}
static int run(int ms) { moves = 0; for (int t = 0; t < ms; t += frame) tick(); return moves; }
static void rest(void) { held = 0, stick[0] = stick[1] = 0; run(200); }
static int hold(double s, uint64_t b, int ms) { rest(); speed = s, held = b; int n = run(ms); rest(); return n; }

int main(void) {
    screen = "PauseMenu_00";
    for (frame = 17; frame <= 34; frame += 17) {
        int usual = hold(1, BIT(B_DOWN), 3000);
        int some = hold(1.5, BIT(B_DOWN), 3000), twice = hold(2, BIT(B_DOWN), 3000);
        CHECK(twice > usual); CHECK(twice < usual * 9 / 4); CHECK(some >= usual);
        if (frame == 17) { CHECK(some > usual * 4 / 3); CHECK(twice > some * 5 / 4); CHECK(twice > usual * 7 / 4); }   // 30 fps has no room between
        CHECK(hold(2, BIT(B_DOWN), 150) == 1);
        CHECK(hold(2, BIT(B_A), 1000) == 0);
    }
    frame = 17; rest(); speed = 1.25, held = BIT(B_DOWN); run(1000); now += 2000; CHECK(run(320) <= 7);   // no burst after a long frame
    rest(); speed = 2, held = BIT(B_DOWN); run(150); for (int t = 0, off = 0; t < 1000; t += 16) {                  // let go for one frame each time, read twice in it
        tick(); uint64_t first = got; got = held, left[0] = left[1] = 0; menu_repeat_poll(&got, left); CHECK(got == first); off = got ? 0 : off + 1; CHECK(off < 2);
    }
    for (int i = 0; i < 4; i++) {                                 // every way in: D-pad, stick and the stick's own buttons
        static const uint64_t pad[4] = {BIT(B_LEFT), BIT(B_UP), BIT(B_RIGHT), BIT(B_DOWN)};
        CHECK(hold(2, pad[i], 2000) > hold(1, pad[i], 2000));
        rest(); speed = 2, stick[i & 1] = i < 2 ? -32767 : 32767, held = BIT(B_SL_LEFT + i) | BIT(B_ZL); int lets = 0;
        for (int t = 0; t < 2000; t += frame) { tick(); CHECK(got & BIT(B_ZL)); if (!left[0] && !left[1]) { lets++; CHECK(!(got & BIT(B_SL_LEFT + i))); } }
        CHECK(lets > 5); rest();
    }
    rest(); speed = 2, stick[0] = stick[1] = 30000; moves = 0; for (int t = 0; t < 1000; t += frame) { tick(); CHECK(left[0] == 30000); }   // slanted: the game's own
    rest(); stick[0] = 8000; for (int t = 0; t < 1000; t += frame) { tick(); CHECK(left[0] == 8000); }                                       // a small push
    rest(); speed = 2, held = BIT(B_DOWN); run(1000); held = BIT(B_RIGHT); tick(); CHECK(got == BIT(B_RIGHT)); CHECK(run(60) <= 1);          // another way: waits again
    static const char *none[] = {0, "ShortCutMaterial_00"};
    for (int i = 0; i < 2; i++) { screen = none[i]; rest(); held = BIT(B_DOWN); for (int t = 0; t < 1500; t += frame) { tick(); CHECK(got == BIT(B_DOWN)); } }
    screen = "PauseMenu_00"; rest(); speed = 1, held = BIT(B_DOWN); for (int t = 0; t < 1500; t += frame) { tick(); CHECK(got == BIT(B_DOWN)); }
    return failed != 0;
}
'''
FAULTS = [
    ('a new direction goes on at once', 'direction != r->held || !direction', '!direction'),
    ('no first wait', 'WAIT_MS / speed}', '0}'),
    ('the first wait stays', 'WAIT_MS / speed', 'WAIT_MS'),
    ('the steps stay as they are', 'EVERY_MS / speed', 'EVERY_MS'),
    ('held for no frame between', 'frame < r->gap + 2', 'frame < r->gap + 1'),
    ('let go in half a frame', 'if (r->gap && frame == r->gap) return 1;', ''),
    ('a burst after a long frame', 'fmax(r->next + EVERY_MS / speed, (double)now)', 'r->next + EVERY_MS / speed'),
    ('it never lets go', '    return 1;\n}', '    return 0;\n}'),
    ('a slanted stick counts', 'x && y ? 0 : ', ''),
    ('a small push counts', 'PUSHED = 16384', 'PUSHED = 4000'),
    ('in the world too', '!menu_ui_focus(screen, sizeof screen, &node) || ', 'menu_ui_focus(screen, sizeof screen, &node), '),
    ('in the quick strips', ' || !strncmp(screen, "ShortCut", 8)', ''),
    ('the D-pad stays held', 'BIT(B_LEFT) | BIT(B_UP) | BIT(B_RIGHT) | BIT(B_DOWN) | BIT(B_SL_LEFT)', 'BIT(B_SL_LEFT)'),
    ("the stick's buttons stay held", ' | BIT(B_SL_LEFT) | BIT(B_SL_LEFT + 1) | BIT(B_SL_LEFT + 2) | BIT(B_SL_LEFT + 3)', ''),
    ('the stick stays pushed', 'left[0] = left[1] = 0;', ''),
]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--cc', default=os.environ.get('CC', 'clang'))
    cc = parser.parse_args().cc
    source = (RUNTIME / 'menu_repeat.c').read_text(encoding='utf-8')
    with tempfile.TemporaryDirectory(prefix='totk-menu-repeat-') as temp:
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
    print(f'menu cursor speed: checks passed, {len(FAULTS)} planted faults noticed')


if __name__ == '__main__':
    main()
