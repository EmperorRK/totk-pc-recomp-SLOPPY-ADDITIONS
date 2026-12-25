"""Exercise the runtime write sort and loading counters without a GPU or game data."""
import argparse
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
HARNESS = r"""
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdatomic.h>
#include <time.h>
typedef struct { uint64_t lo, hi, fence; } Wrote;
static int compare(const void *a, const void *b) {
    const Wrote *x = a, *y = b;
    return x->lo < y->lo ? -1 : x->lo > y->lo ? 1 : 0;
}
static uint64_t now;
static int fade, hud;
PRODUCTION_COUNTERS
static Counters result;
static uint64_t ended;
static uint64_t plat_now_ms(void) { return now; }
static int menu_ui_open(const char *s) { return *s == 'L' ? fade : hud; }
static void romfs_read_totals(uint64_t *a, uint64_t *b) { *a = *b = now; }
static void ov_zstd_totals(uint64_t *a, uint64_t *b, uint64_t *c) { *a = *b = *c = now; }
static void finish(uint64_t end, Counters c) { ended = end; result = c; }
static const char *value;
static const char *cfg_get(const char *key) { (void)key; return value; }
#define FRAME_LIMIT_LOW 30
"""
TEST = r"""
static void tick(uint64_t ms, int f, int h) {
    now = ms; fade = f; hud = h;
    loadtime_frame();
    assert(loadtime_active() == f);
}
int main(void) {
    value = "60";
    tick(100, 1, 0);
    assert(loading_limit(240) == 60 && loading_limit(50) == 50);
    value = "bad";
    assert(loading_limit(240) == 240);
    value = NULL;
    assert(loading_limit(240) == 240);
    value = "60";
    tick(200, 0, 1);
    assert(loading_limit(240) == 240);
    tick(300, 1, 0);
    tick(400, 0, 1);
    tick(500, 0, 0);
    tick(600, 0, 1);
    tick(1100, 0, 1);
    assert(ended == 600 && result.files == 600 && result.frames == 5);
    tick(1200, 1, 0);
    tick(1300, 0, 0);
    tick(11300, 0, 0);
    assert(ended == 1300 && result.zns == 1300 && result.frames == 1);

    Wrote w[1024], tmp[1024] = {0}, ref[1024];
    for (int n = 0; n <= 1024; n++) {
        for (int i = 0; i < n; i++) {
            uint64_t addr = n % 3 == 0 ? n-i : n % 3 == 1 ? i : rand() % 30;
            w[i] = ref[i] = (Wrote){addr, addr + 8, i};
        }
        sort_writes(w, n, tmp);
        qsort(ref, n, sizeof *ref, compare);
        for (int i = 0; i < n; i++) {
            assert(w[i].lo == ref[i].lo && w[i].hi == w[i].lo + 8);
            assert(w[i].fence < (uint64_t)n && tmp[w[i].fence].hi != UINT64_MAX);
            tmp[w[i].fence].hi = UINT64_MAX;
        }
        memset(tmp, 0, sizeof tmp);
    }
    puts("Load counters, pacing and write sort passed");
}
"""


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--cc", default="clang")
    args = parser.parse_args()
    load = (ROOT / "runtime/loadtime.c").read_text()
    snap = (ROOT / "runtime/vk_usnap.c").read_text()
    rate = (ROOT / "runtime/frame_rate.c").read_text()
    code = (HARNESS.replace("PRODUCTION_COUNTERS", load[load.index("#define POLL_MS"):load.index("static Counters sample")]) +
            load[load.index("static Counters sample"):load.index("static void finish")] +
            load[load.index("void loadtime_frame"):] +
            rate[rate.index("static double loading_limit"):rate.index("double frame_speed(void)")] +
            snap[snap.index("static void sort_writes"):snap.index("// wr_prune with less work")] + TEST)
    (ROOT / "build").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir=ROOT / "build") as d:
        src = Path(d) / "check.c"
        exe = Path(d) / "check.exe"
        src.write_text(code)
        subprocess.run([args.cc, "-O2", "-Wall", "-Werror", str(src), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
