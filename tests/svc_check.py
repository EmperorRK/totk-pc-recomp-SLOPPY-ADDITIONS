"""The table of SVCs (runtime/svc.c) with stand-ins for the rest of the runtime (svc_check.c).

Usage: svc_check.py [--cc CLANG] [--runtime FOLDER]
Versions with a planted fault have to fail.
"""
import argparse
import os
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import platform_layer

ROOT = Path(__file__).resolve().parent.parent
FAULTS = {   # name: the line, the wrong one
    'no checkpoint': ('kern_checkpoint();   //', '//'),
    'the depth is not counted': ('__atomic_store_n(depth, *depth + 1, __ATOMIC_RELAXED);', ';'),
    'the depth stays': ('int left = *depth - 1;', 'int left = *depth;'),
    'the core goes within a host call': (' && !left) kern_host_left', ') kern_host_left'),
    'the core is kept': ('kern_preempt_pending(thread), 0)', '0, 0)'),
    'the page info stays': ('    c->x[1] = 0;\n', ''),
    'an answer after an error': ('if (!c->x[0] && to) memcpy', 'if (to) memcpy'),
    'an answer without a place': ('if (!c->x[0] && to) memcpy', 'if (!c->x[0]) memcpy'),
    'the heap address after an error': ('if (!c->x[0]) c->x[1] = at;', 'c->x[1] = at;'),
    'mapping and unmapping mixed up': ('process_memory(c, pc, 0)', 'process_memory(c, pc, 1)'),
    'ticks without the offset': (' + rt_svc_tick_offset;', ';'),
    'a notification ends the game': ('if (!(c->x[0] >> 31 & 1))', 'if (1)'),
    'an abort goes on': ('if (!(c->x[0] >> 31 & 1))', 'if (!c->x[0])'),
    'any address is read': (' && readable(c->x[1], sizeof result)', ''),
    'the saves are not awaited': ('    fs_save_flush();\n', ''),
    'a wrong program': ('0x0100f2c0115b6000', '0x0100f2c0115b6001'),
    'a page at every call': ('if (now) return now;', ';'),
    'the unknown info answered': ('    default: {\n', '    case 9: break;\n    default: {\n'),
    'frames downwards': ('frame > last', 'frame'),
    'frames without an end': ('i < MOST_FRAMES', '1'),
    'unaligned frames': (' && frame % 8 == 0', ''),
    'a refusal ignored': ('return 1;\n    char where', ';\n    char where'),
    'nobody complains': ('else if (!kern_svc(c, number) && !ipc_svc(c, number)) give_up', 'else if (!kern_svc(c, number) && !ipc_svc(c, number) && number != 0x51) give_up'),
    'the SVCs are not counted': ('__atomic_fetch_add(&served, 1, __ATOMIC_RELAXED);', ''),
}


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--cc', default=os.environ.get('CC', 'clang'))
    ap.add_argument('--runtime', type=Path, default=ROOT / 'runtime')
    a = ap.parse_args()
    parent = Path(tempfile.gettempdir()) / 'totk-tests'   # as in platform_test.py
    parent.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir=parent, ignore_cleanup_errors=True) as folder:
        work = Path(folder)
        flags = platform_layer.flags(work)

        def cc(source, out, *more):
            subprocess.run([a.cc, *more, *flags, '-c', str(source), '-o', str(out)], check=True)
            return str(out)

        def outcome(name, source, *more):
            exe = work / f'{name}.exe'
            subprocess.run([a.cc, *layer, cc(source, work / f'{name}.o', *more), '-o', str(exe), *platform_layer.LIBS], check=True)
            try:
                r = subprocess.run([str(exe)], capture_output=True, text=True, timeout=30)
                return r.returncode, r.stdout
            except subprocess.TimeoutExpired:
                return -1, 'no end'

        with ThreadPoolExecutor(4) as pool:
            test = pool.submit(cc, ROOT / 'tests/svc_check.c', work / 'test.o', '-Wall')
            layer = list(pool.map(lambda s: cc(s, work / f'{Path(s).stem}.o'), (*platform_layer.sources(), work / 'stub.c')))
            layer.append(test.result())
            (work / 'vk.h').write_text('void vk_pipeline_save(void);\n')   # the real one needs Vulkan's headers
            (work / 'ours.c').write_bytes((a.runtime / 'svc.c').read_bytes())
            wrong, text = outcome('ours', work / 'ours.c', '-Wall', '-iquote', str(a.runtime))
            print(text.strip())
            if a.runtime != ROOT / 'runtime':
                return int(bool(wrong))
            source = (ROOT / 'runtime/svc.c').read_text('utf-8')

            def fault(item):
                i, (name, (old, new)) = item
                if source.count(old) != 1:
                    return f'{name}: its line is there {source.count(old)} times'
                (work / f'fault{i}.c').write_text(source.replace(old, new), 'utf-8')
                return None if outcome(f'fault{i}', work / f'fault{i}.c', '-w')[0] else f'{name}: not noticed'

            missed = [m for m in pool.map(fault, enumerate(FAULTS.items())) if m]
        print(f'{len(FAULTS) - len(missed)} of {len(FAULTS)} planted faults noticed', *missed, sep='\n')
        return int(bool(wrong or missed))


if __name__ == '__main__':
    sys.exit(main())
