"""tools/scene_check.py without a game: log reading, picture limits and the verdict, on made-up logs and pictures."""
import contextlib
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import numpy as np
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / 'tools'))
import scene_check as sc

SCENE = {'time': [4, 12], 'loads': 1}


def perf(frame, world, ms=10.0):
    return (f'[host] perf: frame {frame}: interval avg {ms:.2f} ms max 12.00 ms (100.0 fps); x; replay avg 5.00 ms; '
            f'ab 0/60; world {world:.1f} s; main avg 6.00 ms; workers avg 20.00 ms; per frame: draws 1\n'
            f'[host] perf: frame {frame}: gpu avg 3.00 ms; bound: cpu\n')


def log(ms=10.0, end='validation errors 0, shader failures 0, draws skipped 0'):
    return ('[host] frame step: world clock starts at present 9\n[host] load 1: 8.00 s, 465 frames\n'
            + perf(60, 4.2, 99) + perf(120, 5.0, ms) + perf(180, 11.9, ms) + perf(240, 12.4, 99)
            + f'boot: frames 240 presented ({end})\n')


def result(text):
    return dict(sc.parse_log(text, SCENE, {}), quiet=True, cpu_before=0.0, cpu_others=0.0)


class SceneCheckTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.scene = np.random.default_rng(1).integers(0, 256, (27, 48, 3)).repeat(10, 0).repeat(10, 1)

    def shots(self, name, seed, hole=False):
        d = Path(self.tmp.name) / name
        d.mkdir()
        for i in range(2):
            a = self.scene + np.random.default_rng(seed + i).normal(0, 8, self.scene.shape)
            if hole:
                a[100:150, 200:260] = 0
            Image.fromarray(a.clip(0, 255).astype(np.uint8)).save(d / f'f{95 + i * 10}.png')   # f95 before f105
        return d

    def verdict(self, folder, r):
        runs = [self.shots(f'r{i}', 10 * i) for i in range(3)]
        base = sc.make_baseline([result(log(ms)) for ms in (10.0, 10.1, 10.2)], runs, True)
        refs = [[sc.blocks(p) for p in sc.picture_paths(f)] for f in runs]
        return sc.judge(r, folder, base, refs)

    def test_only_whole_windows_inside_the_range_count(self):
        r = result(log())
        self.assertEqual((r['interval'], r['frames'], r['gpu'], r['bad']), (10.0, 120, 3.0, []))

    def test_same_scene_passes(self):
        self.assertEqual(self.verdict(self.shots('new', 77), result(log(10.1))), ([], []))

    def test_a_block_lit_in_one_run_and_shaded_in_another_is_normal(self):
        lit = np.full((27, 48, 4), 200, np.float32)
        shaded, half = lit / 2, lit.copy()
        half[:, :20] /= 2
        self.assertEqual(sc.odd_blocks(half, [lit, shaded]).sum(), 0)
        self.assertEqual(sc.odd_blocks(half, [lit]).sum(), 27 * 20)

    def test_missing_object_fails_on_pictures(self):
        fails, _ = self.verdict(self.shots('new', 77, hole=True), result(log(10.1)))
        self.assertEqual(len(fails), 1)
        self.assertIn('pictures differ', fails[0])

    def test_a_moving_change_is_not_lasting(self):
        ref = [[sc.blocks(p) for p in sc.picture_paths(self.shots('ref', 5))]]
        d = Path(self.tmp.name) / 'mist'
        d.mkdir()
        for i in range(5):
            a = self.scene.copy()
            a[100:150, 80 * i:80 * i + 80] = 255   # moves on by its own width
            a[200:220, 100:130] = 0                # 6 blocks, always there
            Image.fromarray(a.astype(np.uint8)).save(d / f'f{i}.png')
        counts, lasting = sc.odd_counts(d, ref, True)
        self.assertGreater(min(counts), 40)
        self.assertEqual(lasting, 6)

    def test_nothing_to_compare_is_no_pass(self):
        empty = Path(self.tmp.name) / 'empty'
        empty.mkdir()
        fails, _ = self.verdict(empty, result(log(10.1)))
        self.assertIn('only 0 of 2', fails[0])
        with self.assertRaises(SystemExit):
            sc.make_baseline([result(log())] * 3, [empty] * 3, True)

    def test_slower_run_fails_only_on_a_quiet_machine(self):
        fails, _ = self.verdict(self.shots('new', 77), result(log(11.5)))
        self.assertIn('interval 11.50 ms', fails[0])
        busy = dict(result(log(11.5)), quiet=False)
        refs = [[sc.blocks(p) for p in sc.picture_paths(Path(self.tmp.name) / 'new')]]
        fails, notes = sc.judge(busy, Path(self.tmp.name) / 'new',
                                {'pictures': 2, 'still': True, 'lasting_limit': 9, 'one_limit': 9, 'time': {'interval': {}}}, refs)
        self.assertEqual(fails, [])
        self.assertIn('not judged', notes[-1])

    def test_log_faults(self):
        self.assertIn('draws skipped: 3', result(log(end='validation errors 0, shader failures 0, draws skipped 3'))['bad'])
        self.assertIn('the world was not reached', result('')['bad'])
        self.assertTrue(any('device lost' in b for b in result(log() + '[host] vk: device lost\n')['bad']))

    def command(self, *args):
        """main() with these arguments: (exit code, what it printed)"""
        text = io.StringIO()
        with mock.patch.object(sys, 'argv', ['scene_check.py', *map(str, args)]), contextlib.redirect_stdout(text):
            code = sc.main()
        return code, text.getvalue()

    def test_record_and_check_from_start_to_finish(self):
        """The whole way with a stand-in for run_game.py, which writes a log and pictures, and one for the turn command."""
        t = Path(self.tmp.name)
        for d in ('good', 'bad'):
            (t / d).mkdir()
            (t / d / 'totk.exe').write_bytes(b'exe ' + d.encode())
        (t / 'game.txt').write_text(log(), encoding='utf-8')
        Image.fromarray(self.scene.astype(np.uint8)).save(t / 'good.png')
        hole = self.scene.copy()
        hole[100:150, 200:260] = 0
        Image.fromarray(hole.astype(np.uint8)).save(t / 'bad.png')
        (t / 'run.py').write_text(
            'import shutil, sys\nfrom pathlib import Path\na = sys.argv\nt = Path(__file__).parent\n'
            'env = dict(a[i + 1].split("=", 1) for i in range(len(a)) if a[i] == "--env")\n'
            'shutil.copy(t / "game.txt", a[a.index("--log") + 1])\n'
            'for i in range(2): shutil.copy(t / (Path(a[1]).name + ".png"), Path(env["TOTK_SHOTS_DIR"]) / f"f{i}.png")\n',
            encoding='utf-8')
        (t / 'turn.py').write_text('import os, sys\nfrom pathlib import Path\nwith open(Path(__file__).parent / "turns.txt", "a") '
                                   'as f: print(*sys.argv[1:], os.environ.get("GAME_TURN"), file=f)\n', encoding='utf-8')
        scene = dict(SCENE, save={'v1': 'x'}, seconds=25, shots=[13, 14, 1], still=True)
        (t / 'scenes.json').write_text(json.dumps({
            'run_game': str(t / 'run.py'), 'turn': [sys.executable, str(t / 'turn.py')], 'shared': True, 'mods': {'none': {}},
            'scenes': {'field': scene}}), encoding='utf-8')
        args = t / 'scenes.json', '--store', t / 'store', '--out', t / 'runs'
        code, text = self.command('record', *args, '--build', f'v1={t / "good"}', '--repeat', 3)
        self.assertEqual(code, 0, text)
        base = json.loads((t / 'store/v1/none/field/baseline.json').read_text(encoding='utf-8'))
        self.assertEqual((base['runs'], base['quiet_runs'], base['rough']['interval']), (3, 0, [10.0, 10.0, 10.0]))
        self.assertEqual(self.command('check', *args, '--build', f'v1={t / "good"}')[0], 2)   # pictures pass, no quiet time
        code, text = self.command('check', *args, '--build', f'v1={t / "bad"}')
        self.assertEqual(code, 1)
        self.assertIn('pictures differ', text)
        with mock.patch.object(sc, 'MAX_ONE', 10):   # runs too different to judge one picture give no baseline
            self.assertIn('NO BASELINE', self.command('record', *args, '--build', f'v1={t / "good"}', '--repeat', 3)[1])
        slow = '\n'.join(x for x in log().splitlines() if not sc.PERF.search(x))
        (t / 'game.txt').write_text(slow, encoding='utf-8')   # beside other games no full window may fit: no failure
        self.assertEqual(self.command('check', *args, '--build', f'v1={t / "good"}')[0], 2)
        self.assertEqual((t / 'turns.txt').read_text().split('\n')[:2], ['take scene-check 5m 1h share', 'give scene-check None'])


if __name__ == '__main__':
    unittest.main()
