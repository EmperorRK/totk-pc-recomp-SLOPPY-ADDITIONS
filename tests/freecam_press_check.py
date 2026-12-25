"""The free camera button's tap and hold (runtime/freecam_press.h) without the game: python tests/freecam_press_check.py [--cc clang]"""
import argparse
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CODE = r'''
#include <stdio.h>
#include "freecam_press.h"
enum { OFF, MOVE, LOCK };
static int state, fails;
static uint64_t now = 1000;
static void check(int ok, const char *what) { printf("%s %s\n", ok ? "ok  " : "FAIL", what); fails += !ok; }
static void poll(FcPress *p, int down, int limits, int ms) {
    now += ms * 1000000ull;
    int r = fcb_step(p, down, state != OFF, limits, now);
    if (r == FCB_SWITCH) state = state == MOVE ? LOCK : MOVE;
    if (r == FCB_LEAVE) state = OFF;
}
static void hold(FcPress *p, int ms) { for (int t = 0; t < ms; t += 16) poll(p, 1, 0, 16); poll(p, 0, 0, 16); }
int main(void) {
    FcPress p = {0};
    poll(&p, 1, 0, 16); check(state == MOVE, "the press starts the camera at once");
    for (int i = 0; i < 100; i++) poll(&p, 1, 0, 16);
    check(state == MOVE, "still held from the start: it does not leave");
    poll(&p, 0, 0, 16); check(state == MOVE, "its release changes nothing");
    hold(&p, 100); check(state == LOCK, "tap: locked");
    hold(&p, 100); check(state == MOVE, "tap: flying again");
    hold(&p, 450); check(state == LOCK, "a slow tap is a tap");
    hold(&p, 700); check(state == OFF, "hold while locked: off, and its release does not start it again");
    hold(&p, 50); hold(&p, 700); check(state == OFF, "hold while flying: off");
    hold(&p, 50); poll(&p, 1, 0, 16); poll(&p, 0, 0, 900); check(state == LOCK, "released during a hitch: a tap");
    poll(&p, 1, 0, 16); poll(&p, 1, 1, 16); poll(&p, 0, 1, 16); poll(&p, 0, 0, 16);
    check(state == LOCK, "a menu opened during the press: nothing");
    poll(&p, 1, 1, 16); for (int i = 0; i < 60; i++) poll(&p, 1, 0, 16);
    check(state == LOCK, "pressed in a menu and held past its end: nothing");
    poll(&p, 0, 0, 16); check(state == LOCK, "and its release: nothing");
    return fails;
}
'''


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--cc', default='clang')
    cc = ap.parse_args().cc
    with tempfile.TemporaryDirectory() as tmp:
        src, exe = Path(tmp) / 'press.c', Path(tmp) / 'press.exe'
        src.write_text(CODE)
        subprocess.run([cc, '-Wall', '-O1', '-I', str(ROOT / 'runtime'), '-o', str(exe), str(src)], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == '__main__':
    main()
