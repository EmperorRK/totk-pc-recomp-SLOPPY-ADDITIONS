"""installer/core/engine.py with pretend parts: order, resume, stop, failures, changed inputs. No game data.

    python tests/setup_core_engine_test.py
"""
import os
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
from installer.core.engine import RECORD, Engine, Failed, Part, Stopped, read_json  # noqa: E402

made = []


class Pretend(Part):
    def __init__(self, name, needs=(), key=1, work=None, **more):
        self.name, self.needs, self.outputs, self.value, self.work = name, needs, (name + '.out',), key, work
        self.__dict__.update(more)

    def key(self):
        return self.value

    def make(self, job):
        made.append(self.name)
        if self.work:
            self.work(job)
        (job.folder / self.outputs[0]).write_text(str(self.value))


def fail(job):
    raise Failed('damaged', 'x')


CHILD = '''import sys; sys.path[:0] = [{root!r}, {tests!r}]
import os
from setup_core_engine_test import Engine, Pretend
die = lambda job: os._exit(9)
Engine(sys.argv[1], [Pretend('a'), Pretend('b', ('a',), work=die if sys.argv[2] == 'b' else None),
                     Pretend('c', ('b',), work=die if sys.argv[2] == 'c' else None)]).run()'''


class EngineTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.folder, self.events = Path(tmp.name), []
        made.clear()

    def run_(self, *parts):
        made.clear()
        return Engine(self.folder, parts, self.events.append).run()

    def test_order_and_nothing_twice(self):
        parts = lambda key=1: (Pretend('c', ('b',)), Pretend('b', ('a',), key), Pretend('a'), Pretend('x'))
        self.run_(*parts())
        self.assertEqual([n for n in made if n != 'x'], ['a', 'b', 'c'])
        (self.folder / 'logs').mkdir(exist_ok=True)
        (self.folder / 'logs/setup.log').write_text('old')
        self.run_(*parts())
        self.assertEqual(made, [])
        self.assertTrue((self.folder / 'logs/setup.log').exists())
        self.run_(*parts(2))                    # b changed: b and what needs it
        self.assertEqual(made, ['b', 'c'])
        (self.folder / 'x.out').unlink()
        self.run_(*parts(2))
        self.assertEqual(made, ['x'])

    def test_a_part_that_follows_is_looked_at_again(self):
        """b only comes after a, but its key reads what a made (the mods' merge and the translation)."""
        def parts(value):
            b = Pretend('b', after=('a',))
            b.key = lambda: (self.folder / 'a.out').read_text() if (self.folder / 'a.out').exists() else None
            return Pretend('a', key=value), b, Pretend('c', ('b',))
        self.run_(*parts(1))
        self.run_(*parts(1))
        self.assertEqual(made, [])
        self.run_(*parts(2))
        self.assertEqual(made, ['a', 'b', 'c'])
        same = parts(2)
        same[0].ready = lambda folder: False    # a is made again and comes out the same: the others stay
        self.run_(*same)
        self.assertEqual(made, ['a'])
        self.assertEqual([e['state'] for e in self.events if e['name'] == 'c'][-1], 'done')

    def test_ready_and_warn(self):
        good = Pretend('a')
        self.run_(good)
        good.ready = lambda folder: False
        self.assertEqual((self.run_(good), made), ({}, ['a']))
        warnings = self.run_(Pretend('w', work=lambda job: job.warn('mods', 'x')))
        self.assertEqual((made, warnings['w'].reason), (['w'], 'mods'))

    def test_failures(self):
        with self.assertRaises(Failed) as caught:
            self.run_(Pretend('a'), Pretend('b', ('a',), work=fail), Pretend('c', ('b',)))
        self.assertEqual((caught.exception.reason, made), ('damaged', ['a', 'b']))
        self.run_(Pretend('a'), Pretend('b', ('a',)), Pretend('c', ('b',)))
        self.assertEqual(made, ['b', 'c'])      # a was kept
        warnings = self.run_(Pretend('o', work=fail, optional=True), Pretend('p', ('o',)))
        self.assertEqual((list(warnings), made), (['o'], ['o', 'p']))
        self.run_(Pretend('o', optional=True), Pretend('p', ('o',)))
        self.assertIn('o', made)                # tried again
        def odd(job):
            raise OSError(28, 'No space left on device')
        with self.assertRaises(Failed) as caught:
            self.run_(Pretend('q', work=odd))
        self.assertEqual(caught.exception.reason, 'disk_full')
        with self.assertRaises(ValueError):
            self.run_(Pretend('r', ('s',)), Pretend('s', ('r',)))

    def test_stop_ends_programs_and_their_programs(self):
        # The program starts one of its own, which writes a file after 3 s: it must be gone by then
        late = self.folder / 'late'
        inner = f'import time; time.sleep(3); open({str(late)!r}, "w")'
        outer = f'import subprocess, sys, time; subprocess.Popen([sys.executable, "-c", {inner!r}]); print("up", flush=True); time.sleep(60)'
        up = threading.Event()
        engine = Engine(self.folder, [Pretend('a', work=lambda job: job.run([sys.executable, '-c', outer], lambda t: up.set()))],
                        self.events.append)
        threading.Thread(target=lambda: (up.wait(20), engine.stop()), daemon=True).start()
        started = time.monotonic()
        with self.assertRaises(Stopped):
            engine.run()
        self.assertLess(time.monotonic() - started, 25)
        self.assertEqual(self.events[-1]['state'], 'stopped')
        self.assertNotIn('a', read_json(self.folder / RECORD))
        time.sleep(3.5)
        self.assertFalse(late.exists())

    def test_killed_run_goes_on(self):
        code = CHILD.format(root=str(ROOT), tests=str(ROOT / 'tests'))
        for at in 'bc':
            self.assertEqual(subprocess.run([sys.executable, '-c', code, str(self.folder), at]).returncode, 9)
        self.assertEqual(sorted(read_json(self.folder / RECORD)), ['a', 'b'])
        self.run_(Pretend('a'), Pretend('b', ('a',)), Pretend('c', ('b',)))
        self.assertEqual(made, ['c'])

    def test_heavy_parts_take_turns(self):
        busy = []
        def work(job):
            busy.append(1)
            self.assertEqual(len(busy), 1)
            time.sleep(0.1)
            busy.pop()
        self.run_(*(Pretend(n, work=work, heavy=True) for n in 'abc'))
        self.assertEqual(sorted(made), ['a', 'b', 'c'])


if __name__ == '__main__':
    unittest.main()
