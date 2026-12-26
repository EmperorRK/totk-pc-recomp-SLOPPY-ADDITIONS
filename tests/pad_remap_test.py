"""Exercise Controls gamepad swaps with shared bindings, persistence and both layouts.

A face button set on the Keybinds tab follows the button layout: the cases set it in the Nintendo layout, and the
Xbox and Western layouts have it where they put that face button (Xbox swaps south with east and west with north,
Western only south with east). Buttons named by a bind
line (pad:south) stay physical in both."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
DRIVER = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#endif
#include "input_map.h"
static char saved[ACTION_COUNT][INPUT_BINDING_TEXT_MAX];
void rt_log(const char *fmt, ...) { (void)fmt; }
const char *cfg_get(const char *key) {
    if (strncmp(key, "TOTK_BIND_", 10)) return NULL;
    for (int a = 0; a < ACTION_COUNT; a++)
        if (!strcmp(key + 10, input_action_name(a))) return saved[a][0] ? saved[a] : NULL;
    return NULL;
}
double cfg_double(const char *key) { (void)key; return 15; }
static uint64_t held(const InputMap *m, int pad, int layout) {
    input_map = *m;
    uint8_t down[PAD_COUNT] = {0};
    down[pad] = 1;
    return input_map_pad_buttons(down, layout);
}
// pad (Nintendo layout) where layout has that face button; other buttons are the same everywhere.
// Western swaps only south with east (A and B as on Xbox, X and Y in their Switch places).
static int at(int pad, int layout) {
    if (layout == PAD_LAYOUT_NINTENDO) return pad;
    if (pad == PAD_SOUTH) return PAD_EAST;
    if (pad == PAD_EAST) return PAD_SOUTH;
    if (layout == PAD_LAYOUT_WESTERN) return pad;
    return pad == PAD_WEST ? PAD_NORTH : pad == PAD_NORTH ? PAD_WEST : pad;
}
static void roundtrip(const InputMap *m) {
    for (int a = 0; a < ACTION_COUNT; a++) input_map_line(m, a, saved[a], sizeof saved[a]);
    input_map_configure();
    InputMap reloaded = input_map;
    for (int layout = 0; layout < PAD_LAYOUT_COUNT; layout++)
        for (int pad = PAD_SOUTH; pad < PAD_COUNT; pad++)
            assert(held(&reloaded, pad, layout) == held(m, pad, layout));
}
int main(int argc, char **argv) {
    assert(argc == 2);
#ifdef _WIN32
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
#endif
    input_map_reset();
    InputMap defaults = input_map;
    if (!strcmp(argv[1], "shared")) {
        // Explicit pad binds may share a physical button, including a default binding left in place.
        input_map_bind("L", "key:default,pad:south,pad:l");
        input_map_bind("R", "key:default,pad:south,pad:r");
        InputMap before = input_map, m = input_map;
        assert(held(&m, PAD_SOUTH, PAD_LAYOUT_NINTENDO) == ((1ull<<B_B)|(1ull<<B_L)|(1ull<<B_R)));
        input_map_set_pad(&m, B_Y, PAD_LAYOUT_NINTENDO, PAD_SOUTH);
        uint64_t south = held(&m, PAD_SOUTH, PAD_LAYOUT_NINTENDO);
        printf("nintendo: south=%#llx, expected Y=%#llx\n", (unsigned long long)south, (unsigned long long)(1ull<<B_Y));
        assert(south == (1ull<<B_Y));
        // B, L and R took Y's west; Y's west follows the layout, so L and R now follow it too
        for (int layout = 0; layout < PAD_LAYOUT_COUNT; layout++) {
            assert(held(&m, at(PAD_SOUTH, layout), layout) == (1ull<<B_Y));
            assert(held(&m, at(PAD_WEST, layout), layout) == ((1ull<<B_B)|(1ull<<B_L)|(1ull<<B_R)));
            assert(held(&m, PAD_L, layout) == (1ull<<B_L));
            assert(held(&m, PAD_R, layout) == (1ull<<B_R));
        }
        assert(held(&m, PAD_SOUTH, PAD_LAYOUT_XBOX) == (1ull<<B_A));
        for (int a = 0; a < ACTION_COUNT; a++)
            assert(m.of[a].nkeys == before.of[a].nkeys && !memcmp(m.of[a].keys, before.of[a].keys, m.of[a].nkeys));
        roundtrip(&m);
    } else if (!strcmp(argv[1], "empty")) {
        input_map_bind("L", "key:default,pad:south,pad:l");
        input_map_bind("R", "key:default,pad:south,pad:r");
        InputMap m = input_map;
        input_map_set_pad(&m, B_Y, PAD_LAYOUT_NINTENDO, PAD_NONE);
        input_map_set_pad(&m, B_Y, PAD_LAYOUT_NINTENDO, PAD_SOUTH);
        for (int layout = 0; layout < PAD_LAYOUT_COUNT; layout++) {
            assert(held(&m, at(PAD_SOUTH, layout), layout) == (1ull<<B_Y));
            assert(held(&m, PAD_L, layout) == (1ull<<B_L));
            assert(held(&m, PAD_R, layout) == (1ull<<B_R));
        }
        // L and R gave up their south and had nothing to take for it (Y had no button): Xbox's south is A alone
        assert(held(&m, PAD_SOUTH, PAD_LAYOUT_XBOX) == (1ull<<B_A));
        roundtrip(&m);
    } else if (!strcmp(argv[1], "existing-alternate")) {
        input_map_bind("L", "key:default,pad:south,pad:l,pad:west");
        InputMap m = input_map;
        input_map_set_pad(&m, B_Y, PAD_LAYOUT_NINTENDO, PAD_SOUTH);
        for (int layout = 0; layout < PAD_LAYOUT_COUNT; layout++) {
            uint8_t pads[INPUT_PAD_BINDING_MAX];
            assert(input_map_pads_of(&m, B_L, layout, pads, INPUT_PAD_BINDING_MAX) == 2);
            assert(held(&m, at(PAD_SOUTH, layout), layout) == (1ull<<B_Y));
        }
        // L's west is physical: Nintendo's west holds B and L, Xbox moves B to north and leaves L on west with X
        assert(held(&m, PAD_WEST, PAD_LAYOUT_NINTENDO) == ((1ull<<B_B)|(1ull<<B_L)));
        assert(held(&m, PAD_NORTH, PAD_LAYOUT_XBOX) == (1ull<<B_B));
        assert(held(&m, PAD_WEST, PAD_LAYOUT_XBOX) == ((1ull<<B_X)|(1ull<<B_L)));
        roundtrip(&m);
    } else if (!strcmp(argv[1], "reselect")) {
        input_map_bind("L", "key:default,pad:south,pad:l");
        input_map_bind("Y", "key:default,pad:south,pad:west");
        InputMap m = input_map;
        input_map_set_pad(&m, B_Y, PAD_LAYOUT_NINTENDO, PAD_SOUTH);
        for (int layout = 0; layout < PAD_LAYOUT_COUNT; layout++) {
            assert(held(&m, at(PAD_SOUTH, layout), layout) == (1ull<<B_Y));
            assert(held(&m, PAD_L, layout) == (1ull<<B_L));
            assert(!(held(&m, at(PAD_WEST, layout), layout) & (1ull<<B_Y)));
        }
        assert(!held(&m, PAD_WEST, PAD_LAYOUT_NINTENDO));
        roundtrip(&m);
    } else if (!strcmp(argv[1], "full")) {
        input_map_bind("A", "key:default");
        char line[INPUT_BINDING_TEXT_MAX] = "key:default";
        for (int p = PAD_SOUTH; p < PAD_COUNT; p++) {
            strcat(line, ",pad:"); strcat(line, input_pad_name(p));
        }
        input_map_bind("L", line);
        strcpy(line, "key:default");
        for (int p = PAD_SOUTH; p <= PAD_DPAD_DOWN; p++) {
            strcat(line, ",pad:"); strcat(line, input_pad_name(p));
        }
        input_map_bind("R", line);
        InputMap m = input_map;
        assert(m.of[B_L].npads == PAD_COUNT - 1 && m.of[B_R].npads == PAD_DPAD_DOWN);
        input_map_set_pad(&m, B_A, PAD_LAYOUT_NINTENDO, PAD_SOUTH);
        for (int layout = 0; layout < PAD_LAYOUT_COUNT; layout++) {
            assert(held(&m, at(PAD_SOUTH, layout), layout) & (1ull<<B_A));
            assert(m.of[B_L].npads == PAD_COUNT - 2 && m.of[B_R].npads == PAD_DPAD_DOWN - 1);
        }
        // Nintendo's south is A alone; Xbox puts A on east, where L and R keep their own physical east
        assert(held(&m, PAD_SOUTH, PAD_LAYOUT_NINTENDO) == (1ull<<B_A));
        assert(held(&m, PAD_EAST, PAD_LAYOUT_XBOX) == ((1ull<<B_A)|(1ull<<B_L)|(1ull<<B_R)));
        roundtrip(&m);
    } else if (!strcmp(argv[1], "ordinary")) {
        InputMap m = defaults;
        assert(input_map_set_pad(&m, B_X, PAD_LAYOUT_XBOX, PAD_SOUTH) == B_A);
        assert(held(&m, PAD_SOUTH, PAD_LAYOUT_XBOX) == (1ull<<B_X));
        assert(held(&m, PAD_WEST, PAD_LAYOUT_XBOX) == (1ull<<B_A));
        // the same swap where Nintendo has those face buttons: X on east, A on north
        assert(held(&m, PAD_EAST, PAD_LAYOUT_NINTENDO) == (1ull<<B_X));
        assert(held(&m, PAD_NORTH, PAD_LAYOUT_NINTENDO) == (1ull<<B_A));
        roundtrip(&m);
        input_map_set_pad(&m, B_X, PAD_LAYOUT_XBOX, PAD_WEST);
        for (int a = 0; a < ACTION_COUNT; a++)
            assert(m.of[a].npads == defaults.of[a].npads && !memcmp(m.of[a].pads, defaults.of[a].pads, m.of[a].npads));
    } else assert(0);
    return 0;
}
'''

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', type=Path, default=ROOT / 'runtime/input_map.c')
    parser.add_argument('--cc', default=os.environ.get('CC', 'clang'))
    args = parser.parse_args()
    cc = shutil.which(args.cc) or args.cc
    with tempfile.TemporaryDirectory(prefix='totk-pad-remap-') as tmp:
        folder = Path(tmp)
        driver, exe = folder / 'check.c', folder / 'check.exe'
        driver.write_text(DRIVER, encoding='utf-8')
        subprocess.run([cc, '-O2', '-Wall', '-Wextra', '-Werror', '-I', str(ROOT / 'runtime'),
                        str(driver), str(args.source), '-o', str(exe),
                        *([] if os.name == 'nt' else ['-lm'])], check=True)
        failed = []
        for case in ('shared', 'empty', 'existing-alternate', 'reselect', 'full', 'ordinary'):
            result = subprocess.run([str(exe), case], timeout=10)
            print(case, result.returncode, flush=True)
            if result.returncode: failed.append(case)
        if failed: raise SystemExit('Failed cases: ' + ', '.join(failed))

if __name__ == '__main__':
    main()
