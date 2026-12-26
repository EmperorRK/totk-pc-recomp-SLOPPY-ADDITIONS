"""The frame limit, the game's step and clocks, Link's place, and pictures of frames (runtime/frame_rate.c, frame_step.c,
player_actor.c, png.c, shots.c) with stand-ins for the rest of the runtime (frame_rate_check.c).

Usage: frame_rate_check.py [--cc CLANG]
Versions with a planted fault have to fail.
"""
import argparse
import os
import struct
import subprocess
import sys
import tempfile
import zlib
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import platform_layer

ROOT = Path(__file__).resolve().parent.parent
FILES = ('frame_rate.c', 'frame_step.c', 'player_actor.c', 'png.c', 'shots.c')
FAULTS = {   # name: file, its line, the wrong one
    'a high limit passes': ('frame_rate.c', 'if (n <= FRAME_LIMIT_HIGH) return (int)n;', 'return (int)n;'),
    'text after the number': ('frame_rate.c', 'if (*end || n < FRAME_LIMIT_LOW) {', 'if (n < FRAME_LIMIT_LOW) {'),
    'fps60 stays on': ('frame_rate.c', 'now != FRAME_LIMIT_LOW)', '1)'),
    'read at every frame': ('frame_rate.c', 'if (settings.looked && settings.version == version) return;', ''),
    'a cap at the refresh rate': ('frame_rate.c', 'if (cap >= refresh)', 'if (cap > refresh)'),
    'a cap for numbers too': ('frame_rate.c', 'else if (is == DISPLAY) hz', 'else hz'),
    'another whole number': ('frame_rate.c', 'lround(part) != hz || fabs(part - hz) >= hz * 0.005', 'fabs(part - hz) >= hz * 0.02'),
    'half of 60 is not 30': ('frame_rate.c', 'if (hz < FRAME_LIMIT_LOW * 0.995) hz = USUAL;', 'if (hz < FRAME_LIMIT_LOW) hz = USUAL;'),
    'loading raises it': ('frame_rate.c', ' && cap < hz ?', ' ?'),
    'slow motion everywhere': ('frame_rate.c', 'is.always || freecam_state() != FREECAM_OFF', '1'),
    'slow motion without a limit': ('frame_rate.c', 'if (speed < 1) hz =', 'if (0) hz ='),
    'generated frames below 30': ('frame_rate.c', 'hz / 2 < FRAME_LIMIT_LOW * 0.995 ? FRAME_LIMIT_LOW : hz / 2', 'hz / 2'),
    '60 steps with the clock': ('frame_rate.c', 'frame_step_realtime() ? hz : fmin(hz, USUAL)', 'hz'),
    'in front too': ('frame_rate.c', 'hz && !gfx_window_focused()', 'hz'),
    'four on average': ('frame_step.c', 'enum { AVERAGED = 5 }', 'enum { AVERAGED = 4 }'),
    'a pause counts': ('frame_step.c', 'took > pause || took < twice_at_once', 'took < twice_at_once'),
    'two at once count': ('frame_step.c', 'took > pause || took < twice_at_once', 'took > pause'),
    'long ones count in full': ('frame_step.c', 'fmin(took, LONGEST);', 'took;'),
    'too short a step': ('frame_step.c', 'fmax(sum / (double)n * frame_speed(), SHORTEST)', 'sum / (double)n * frame_speed()'),
    'no slow motion': ('frame_step.c', ' * frame_speed()', ''),
    'the next step counts': ('frame_step.c', 'advance_clocks(stepped, took);', 'advance_clocks(real_time ? step : stepped, took);'),
    'cloth without a step': ('frame_step.c', 'if (!real_time && values) publish(stepped);', 'if (0) ;'),
    'the title is a world': ('frame_step.c', 'fabsf(at[0]) + fabsf(at[2]) < 1', '0'),
    'the climb fix stays': ('frame_step.c', 'rt_patch_disable(climb);', ''),
    'the wrong third value': ('frame_step.c', 's * 30, s, s * 60', 's * 30, s, s * 30'),
    'intervals mixed up': ('frame_step.c', 'interval == 2 ? 1 : 2', 'interval == 2 ? 2 : 1'),
    'any name will do': ('player_actor.c', '!memcmp(name, player, sizeof name)', '!memcmp(name, player, 6)'),
    'too few components': ('player_actor.c', 'RESIDENTS + 1, 256', '1, 256'),
    'only one link': ('player_actor.c', 'link += LINK_SIZE', 'link += 8'),
    'no place at all': ('player_actor.c', ' && isfinite(xyz[0]) && isfinite(xyz[2])', ''),
    'the last block is not marked': ('png.c', '{!p->left, ', '{0, '),
    'a sum too large': ('png.c', 'SAFE = 5552', 'SAFE = 65535'),
    'the length is summed up': ('png.c', '    p->crc = 0;   // the length is not part of the sum\n', ''),
    'the step lost': ('shots.c', '((now - s->first) / s->step + 1) * s->step', 's->step'),
    'every present': ('shots.c', '(now - s->first) % s->step == 0', '1'),
    'an edge left out': ('shots.c', '(x + 1) * w / to_w', '(x + 1) * (w / to_w)'),
    'half a unit': ('shots.c', '!(step * 1e6 >= 1 && step < most)', '!(step > 0 && step < most)'),
}


def png(path):
    """The rows of an RGBA picture; everything about the file is checked."""
    data, at, parts = path.read_bytes(), 8, []
    assert data[:8] == b'\x89PNG\r\n\x1a\n', 'the signature'
    while at < len(data):
        n, = struct.unpack_from('>I', data, at)
        body = data[at + 4:at + 8 + n]
        assert struct.unpack_from('>I', data, at + 8 + n)[0] == zlib.crc32(body), f'the sum of {body[:4]}'
        parts.append((body[:4], body[4:]))
        at += 12 + n
    assert [t for t, _ in parts] == [b'IHDR', b'IDAT', b'IEND'], 'the parts'
    w, h, *kind = struct.unpack('>IIBBBBB', parts[0][1])
    assert kind == [8, 6, 0, 0, 0], 'the kind of picture'
    raw = zlib.decompress(parts[1][1])
    rows = [raw[y * (4 * w + 1):(y + 1) * (4 * w + 1)] for y in range(h)]
    assert len(raw) == (4 * w + 1) * h and all(r[0] == 0 for r in rows), 'the rows'
    return w, h, b''.join(r[1:] for r in rows)


def pictures(folder):
    found = sorted(folder.glob('*.png'))
    assert len(found) == 7, f'{len(found)} pictures'
    for f in found:
        w, h, pixels = png(f)
        assert f.stem == f'{w}x{h}', f.name
        want = b'\xff' * len(pixels) if w == 640 else bytes((k * 7 + k // 251) & 255 for k in range(len(pixels)))
        assert pixels == want, f'the pixels of {f.name}'


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('--cc', default=os.environ.get('CC', 'clang'))
    ap.add_argument('--old', type=Path, help='a runtime from before these files, for comparison')
    a = ap.parse_args()
    parent = Path(tempfile.gettempdir()) / 'totk-tests'   # as in platform_test.py
    parent.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir=parent, ignore_cleanup_errors=True) as folder:
        work = Path(folder)
        headers = a.old or ROOT / 'runtime'
        flags = [*platform_layer.flags(work), '-I', str(headers), '-I', str(ROOT / 'runtime')]

        def cc(source, out, *more):
            subprocess.run([a.cc, *more, *flags, '-c', str(source), '-o', str(out)], check=True)
            return str(out)

        (work / 'layout.h').write_text('#define MOD_MAIN_BASE 0x7000000000ull\n', 'utf-8')
        if a.old:   # the writer of pictures was in boot.c
            boot = (a.old / 'boot.c').read_text('utf-8')
            (work / 'png.c').write_text('#include <stdio.h>\n#include <stdlib.h>\n#include "host.h"\n' +
                                        boot[boot.index('static uint32_t crc32_update'):boot.index('static void save_shot')], 'utf-8')
            sources = [a.old / 'frame_rate.c', work / 'png.c']
        else:
            sources = [ROOT / 'runtime' / f for f in FILES]
        (work / 'version.c').write_text('const int rt_game_version = VERSION;\n', 'utf-8')
        (work / 'rest.c').write_text('''#include "gfx.h"
#include "nvn_api.h"
#include "platform/platform.h"
const GfxBackend *gfx_backend(void) { return 0; }
int gfx_replay_async(void) { return 0; }
void plat_file_mkdir_p(const char *p) {}
''', 'utf-8')
        with ThreadPoolExecutor(6) as pool:
            parts = [pool.submit(cc, s, work / f'{s.stem}.o', '-Wall') for s in sources]
            fixed = [pool.submit(cc, ROOT / 'tests/frame_rate_check.c', work / 'test.o', *(['-DOLD'] if a.old else [])),
                     pool.submit(cc, ROOT / 'runtime/deflate_fixed.c', work / 'deflate_fixed.o')]
            if not a.old:
                fixed.append(pool.submit(cc, work / 'rest.c', work / 'rest.o'))
            versions = {v: pool.submit(cc, work / 'version.c', work / f'v{v}.o', f'-DVERSION={v}') for v in (110, 121, 143)}
            parts, fixed = {s.name: p.result() for s, p in zip(sources, parts)}, [f.result() for f in fixed]
            versions = {v: f.result() for v, f in versions.items()}

        def run(name, objects):   # what is wrong, or ''
            wrong = ''
            for v, version in versions.items():
                exe, out = work / f'{name}-{v}.exe', work / f'{name}-{v}'
                out.mkdir()
                subprocess.run([a.cc, *fixed, *objects, version, '-o', str(exe), *([] if os.name == 'nt' else ['-lm'])], check=True)
                for step in '102':
                    r = subprocess.run([str(exe), step, str(out)], capture_output=True, text=True)
                    wrong += r.stdout if r.returncode else ''
                try:
                    pictures(out)
                except (AssertionError, zlib.error) as e:
                    wrong += f'version {v}: a picture is wrong: {e}\n'
                if wrong and name != 'ours':
                    break
            return wrong

        wrong = run('ours', parts.values())
        print('frame rate: all passed' if not wrong else wrong)
        if a.old or wrong:
            return int(bool(wrong))

        def fault(item):
            i, (name, (file, old, new)) = item
            source = (ROOT / 'runtime' / file).read_text('utf-8')
            if source.count(old) != 1:
                return f'{name}: its line is in {file} {source.count(old)} times'
            bad = work / f'fault{i}.c'
            bad.write_text(source.replace(old, new), 'utf-8')
            objects = parts | {file: cc(bad, work / f'fault{i}.o', '-w')}
            return None if run(f'fault{i}', objects.values()) else f'{name}: not noticed'

        with ThreadPoolExecutor(6) as pool:
            missed = [m for m in pool.map(fault, enumerate(FAULTS.items())) if m]
        print(f'{len(FAULTS) - len(missed)} of {len(FAULTS)} planted faults noticed', *missed, sep='\n')
        return int(bool(missed))


if __name__ == '__main__':
    sys.exit(main())
