"""Check when the dynamic HUD fades and comes back (runtime/hud_fade.c), with made-up panes and no game.

python tests/hud_fade_check.py --cc clang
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
#include "actors.h"
#include "input.h"
static int on = 1, over, world = 1;
static uint64_t ms = 1000;
static unsigned version;
static ActorLink link_ = {.life = 40, .life_max = 40};
int cfg_bool(const char *k) { (void)k; return on; }
double cfg_double(const char *k) { (void)k; return 5; }
unsigned cfg_version(void) { return version; }
uint64_t plat_now_ns(void) { return ms * 1000000; }
int actors_supported(void) { return 1; }
void actors_want(int what) { (void)what; }
int actors_link(ActorLink *out) { *out = link_; return world; }
int menu_ui_over(void) { return over; }
int plat_mem_read(uint64_t at, void *out, size_t n) { memcpy(out, (const void *)(uintptr_t)at, n); return 1; }
static uint8_t screens[3][0x40], panes[13][0x60];   // by the screens' and the panes' order in hud_fade.c
static int gone;   // no such screens
uint64_t menu_ui_open_screen(const char *l) { return gone ? 0 : (uintptr_t)screens[*l == 'P' ? 0 : *l == 'E' ? 1 : 2]; }
static int looks;
uint64_t menu_ui_find(uint64_t scr, const char *part, const char *name);
'''

CHECKS = r'''
uint64_t menu_ui_find(uint64_t scr, const char *part, const char *name) {
    (void)scr, (void)part, looks++;
    for (int i = 0; i < PARTS; i++) if (!strcmp(parts[i].name, name)) return (uintptr_t)panes[i];
    return 0;
}
static int failed;
#define CHECK(x) do { if (!(x)) failed++, printf("line %d: %s\n", __LINE__, #x); } while (0)
#define ALPHA(i) panes[i][PANE_ALPHA]
#define FLAGS(i) panes[i][PANE_FLAGS]
static void run(int t, uint64_t b) { for (int n = 0; n < t; n += 16) ms += 16, hud_fade_poll(b); }
static int all(int a) { for (int i = 1; i < PARTS; i++) if (ALPHA(i) != a) return 0; return 1; }

int main(void) {
    for (int i = 0; i < 3; i++) memcpy(screens[i] + SCREEN_LAYOUT, &(uint64_t){i + 1}, 8);
    for (int i = 0; i < PARTS; i++) ALPHA(i) = 255, FLAGS(i) = 1;
    run(4800, 0); CHECK(all(255) && ALPHA(0) == 255 && FLAGS(3) == 1);
    run(600, 0); CHECK(ALPHA(1) > 20 && ALPHA(1) < 235); run(600, 0); CHECK(all(0) && !ALPHA(0));
    CHECK(FLAGS(3) == (1 | FOR_CHILDREN | CHANGED));
    run(200, BIT(B_ZL)); CHECK(all(255) && ALPHA(0) == 255 && !(FLAGS(3) & FOR_CHILDREN));
    run(4000, 0); run(50, BIT(B_UP)); run(4800, 0); CHECK(all(255)); run(1200, 0); CHECK(all(0));
    run(300, BIT(B_A) | BIT(B_X) | BIT(B_B)); CHECK(all(0));                       // walking about, talking
    link_.life = 39; run(200, 0); CHECK(all(255)); run(6000, 0); CHECK(all(0) && !ALPHA(0));
    link_.life_extra = 4; run(200, 0); CHECK(all(255)); link_.life_extra = 0; run(6200, 0); CHECK(all(0));
    link_.life = 10; run(6200, 0); CHECK(all(0) && ALPHA(0) == 255); link_.life = 11; run(6200, 0); CHECK(!ALPHA(0));   // a quarter left
    over = MENU_UI_OVER_MENU; run(16, 0); CHECK(all(255)); over = MENU_UI_OVER_DIALOGUE; run(6200, 0); CHECK(all(0)); over = 0;   // the full map at once
    world = 0; run(200, 0); CHECK(all(0)); world = 1; run(200, 0); CHECK(all(0));   // a loading screen is no change of his hearts
    ALPHA(4) = 100; run(32, 0); CHECK(!ALPHA(4)); run(200, BIT(B_L)); CHECK(ALPHA(4) == 100 && ALPHA(5) == 255);   // the game's own alpha
    run(6200, 0); looks = 0; run(960, 0); CHECK(looks <= 3 * PARTS && looks);       // the search is dear
    memcpy(screens[1] + SCREEN_LAYOUT, &(uint64_t){9}, 8); looks = 0; run(16, 0); CHECK(looks >= 6);
    gone = 1; run(200, BIT(B_L)); CHECK(!ALPHA(1)); gone = 0; run(16, 0); CHECK(ALPHA(1) == 255);   // left faded by a loading screen
    run(6200, 0); CHECK(!ALPHA(1)); on = 0, version++; run(16, 0); CHECK(ALPHA(1) == 255 && ALPHA(4) == 100 && !(FLAGS(1) & FOR_CHILDREN));
    looks = 0; ALPHA(1) = 7; run(7000, 0); CHECK(ALPHA(1) == 7 && !looks);                              // off: nothing is written
    ALPHA(1) = 255; on = 1, version++; run(6200, 0); CHECK(all(0) && !ALPHA(0));                        // turned off behind a menu
    gone = 1; run(200, 0); on = 0, version++; run(2000, 0); CHECK(all(0)); gone = 0; run(16, 0);
    CHECK(ALPHA(0) == 255 && ALPHA(1) == 255 && ALPHA(4) == 100 && ALPHA(12) == 255 && !(FLAGS(1) & FOR_CHILDREN));
    looks = 0; ALPHA(1) = 7; run(7000, 0); CHECK(ALPHA(1) == 7 && !looks);
    return failed != 0;
}
'''

FAULTS = [
    ('no delay', 'now - f->busy < delay', 'now - f->busy < 100'),
    ('it never fades', 'int on = now - f->busy < delay', 'int on = 1'),
    ('a hit is not seen', 'if (first || wanted || changed)', 'if (first || wanted)'),
    ('a button is not seen', 'if (first || wanted || changed)', 'if (first || changed)'),
    ('few hearts go too', 'on || low', 'on'),
    ('a loading screen counts as a hit', 'f->known && max > 0 && (', 'f->known && ('),
    ('the yellow hearts are left out', 'l.life + l.life_extra', 'l.life'),
    ('the full map fades in', 'if (menu) f.shown = f.hearts = 1;', ';'),
    ("the game's alpha is lost", '|| now[1] != p->set) p->own = now[1];', ') p->own = now[1];'),
    ('the children stay', 'by < 1 ? now[0] | FOR_CHILDREN', 'by < 1 ? now[0]'),
    ('the flag stays', '(p->flags & FOR_CHILDREN)', 'FOR_CHILDREN'),
    ('a loading screen leaves it clear', 'sizeof now)) return;', 'sizeof now)) { p->pane = 0; return; }'),
    ('a search each time', ' || ms - p->looked >= LOOK_MS)', ' || 1)'),
    ('a new layout is missed', 'layout != p->layout || ', ''),
    ('it stays faded when turned off', 'if (!want && !parts[i].faded) continue;', 'if (!want) continue;'),
    ('it goes on when turned off', 'if (!want && !parts[i].faded) continue;', ''),
    ('a closed screen stays faded when turned off', 'sizeof now)) return;', 'sizeof now)) { p->faded = 0; return; }'),
]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--cc', default=os.environ.get('CC', 'clang'))
    cc = parser.parse_args().cc
    source = (RUNTIME / 'hud_fade.c').read_text(encoding='utf-8')
    with tempfile.TemporaryDirectory(prefix='totk-hud-fade-') as temp:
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
    print(f'hud fade: checks passed, {len(FAULTS)} planted faults noticed')


if __name__ == '__main__':
    main()
