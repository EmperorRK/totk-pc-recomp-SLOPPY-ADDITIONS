"""Tests the settings (runtime/cfg*.c) outside the game: totk.ini read, changed and saved byte for byte, which source of a
value wins, old names, handhelds and screens, and threads. tests/settings_test.c has the cases.

    python tests/settings_test.py --cc clang [--mutants]

--mutants: plants faults in the sources, one at a time, and expects the cases to notice each one.
"""
import argparse
import os
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import platform_layer

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'runtime'
OURS = ['cfg.c', 'cfg_ini.c', 'cfg_device.c', 'cfg_table.c']
# The machine is made up: these calls of the settings go to the test.
RENAMES = {
    'cfg.c': '#include "platform/platform.h"\nint test_exe(char *out, size_t cap);\n#define plat_exe_path test_exe\n',
    'cfg_device.c': '#include <stdio.h>\n#include "platform/platform.h"\nint test_screen(int *w, int *h);\n'
                    '#define plat_screen_size test_screen\n'
                    + ('#include <windows.h>\nFARPROC test_proc(HMODULE m, const char *name);\n#define GetProcAddress test_proc\n'
                       if os.name == 'nt' else 'FILE *test_open(const char *path, const char *mode);\n#define fopen test_open\n'),
}
MUTANTS = [
    # reading a line
    ('cfg_ini.c', "p[0] == '\\r' && p + 1 < r->stop && p[1] == '\\n' ? 2 : 1", '1'),
    ('cfg_ini.c', "*p != '\\n' && *p != '\\r') p++", "*p != '\\n') p++"),
    ('cfg_ini.c', 'size_t mark = start == r->file ? mark_size(start, (size_t)(end - start)) : 0', 'size_t mark = 0'),
    ('cfg_ini.c', '(zero ? zero : end)', 'end'),
    ('cfg_ini.c', "c == ' ' || c == '\\t' || c == '\\r'", "c == ' ' || c == '\\r'"),
    ('cfg_ini.c', 'value->n >= 2 && value', 'value->n >= 1 && value'),
    ('cfg_ini.c', 'key->at += CFG_PREFIX_LEN, key->n -= CFG_PREFIX_LEN;', ';'),
    ('cfg_ini.c', 'if (!close) return INI_NOTHING;', 'if (!close) return INI_BROKEN;'),
    ('cfg_ini.c', "*text.at == '#' || *text.at == ';'", "*text.at == '#'"),
    ('cfg_ini.c', 'text.at + 1, text.n - 1}), key', 'text.at, text.n}), key'),
    # editing
    ('cfg_ini.c', "if (t->n && t->at[t->n - 1] != '\\n' && t->at[t->n - 1] != '\\r') put_text(t, eol);", '(void)t, (void)eol;'),
    ('cfg_ini.c', 'blank(v[0]) || blank(v[n - 1])', 'blank(v[0])'),
    ('cfg_ini.c', "|| (n >= 2 && v[0] == '\"' && v[n - 1] == '\"')", ''),
    ('cfg_ini.c', "v[i] == '\\n' || v[i] == '\\r' ? \" \" : v + i", 'v + i'),
    ('cfg_ini.c', 'put(t, (char[]){cfg_lower(*k)}, 1)', 'put(t, k, 1)'),
    ('cfg_ini.c', 'if (l.text.n) at[in].tail = i;', 'at[in].tail = i;'),
    ('cfg_ini.c', ' && at[hit].home == in)', ')'),
    ('cfg_ini.c', 'put_span(t, l->end);', 'put_text(t, "\\n");'),
    ('cfg_ini.c', '|| (!*c[hit].value && value.n)', ''),
    ('cfg_ini.c', 'if (l->number == 1) put(t, l->whole.at, mark_size(l->whole.at, l->whole.n));', ';'),
    ('cfg_ini.c', 'l.end.n == 2 ? "\\r\\n" : ', ''),
    ('cfg_ini.c', 'if (!lines && l.end.n)', 'if (l.end.n)'),
    ('cfg_ini.c', 'for (int i = n - 1; i >= 0; i--) {', 'for (int i = 0; i < n; i++) {'),
    ('cfg_ini.c', 'if (t.n) put_text(&t, eol);', 'put_text(&t, eol);'),
    ('cfg_ini.c', 'at[k].home == at[i].home', 'k == i'),
    ('cfg_ini.c', 'at[i].example >= 0 ? at[i].example : ', ''),
    # the store
    ('cfg.c', '{"ENDHAND", "REC_COPY"},', ''),
    ('cfg.c', 'if (s && s->group) name = s->group->var, s = s->group;', ''),
    ('cfg.c', 'return e || !s ? e : READ(&s->value);', 'return s && READ(&s->value) ? READ(&s->value) : e;'),
    ('cfg.c', 'return v ? v : cfg_device_default(key);', 'return v;'),
    ('cfg.c', 'if (v && *v) return v;\n    if (!s', 'if (v) return v;\n    if (!s'),
    ('cfg.c', 'if (on && !strcmp(on, "0")) return "0";', '(void)on;'),
    ('cfg.c', 'if (!RT_ONLINE) return NULL;', ''),
    ('cfg.c', 'return s && s->bypassed ? s->bypassed : cfg_own_value(name);', 'return s && s->bypassed && !over(s) ? s->bypassed : cfg_own_value(name);'),
    ('cfg.c', 'return o ? strcmp(o, cfg_meta(name)->def) != 0 : cfg_stored_is_set(name);', 'return o || cfg_stored_is_set(name);'),
    ('cfg.c', '&& isfinite(d)) return d;', ') return d;'),
    ('cfg.c', 'n >= INT_MIN && n <= INT_MAX', '1'),
    ('cfg.c', "if (*end == '.' && cfg_overlaid(name))", "if (*end == '.')"),
    ('cfg.c', 'if (!s->value || strcmp(s->value, value)) change', 'change'),
    ('cfg.c', 'if (player) __atomic', '__atomic'),
    ('cfg.c', 'if (getenv(s->var)) continue;', ''),
    ('cfg.c', 's->next_save = TAKE_OUT;   // also', 's->next_save = done ? TAKE_OUT : SAVED;   // also'),
    ('cfg.c', 'if (value && getenv(s->var)) value = NULL;', ''),
    ('cfg.c', 's->fade[s->fade_at++ % FADE_STEPS]', 's->fade[s->fade_at++ % 2]'),
    ('cfg.c', '&& strlen(value) < FADE_ROOM', ''),
    ('cfg.c', 'if (!strcmp(k->text, v)) return k->text;', '(void)v;'),
    ('cfg.c', 'if (!(m->live & CFG_LOOK)) return 0;', ''),
    ('cfg.c', 's->value = NULL, s->next_save = SAVED,', 's->next_save = SAVED,'),
    ('cfg.c', 'if (!prompts) change(', 'change('),
    ('cfg.c', 'if (step > 0 && !loaded(speeds[i].speed))', 'if (step > 0)'),
    ('cfg.c', 'old->value = NULL, old->next_save = TAKE_OUT;', 'old->value = NULL;'),
    ('cfg.c', 'ok && s; s = s->next) s->next_save = SAVED;', 's; s = s->next) s->next_save = SAVED;'),
    ('cfg.c', '!strncmp(s->key, "CHEAT_", 6) ? "cheats" : NULL', 'NULL'),
    ('cfg.c', 'PUBLISH(&save_failed, !ok);\n    plat', 'plat'),
    ('cfg.c', 'if (!s->touched) {', 'if (!s->touched && s->row) {'),
    ('cfg.c', '''    plat_mutex_lock(&write_lock);
    Setting *s = touch(name, strlen(name));
    if (!s->value || strcmp(s->value, value)) change(s, value, strlen(value));
    tell_readers(1);
    plat_mutex_unlock(&write_lock);''', '''    Setting *s = touch(name, strlen(name));
    if (!s->value || strcmp(s->value, value)) change(s, value, strlen(value));
    tell_readers(1);'''),
    # machines, screens, recommendations
    ('cfg_device.c', 'cfg_same(set, strlen(set), handhelds[i].setting)) h', '!h && cfg_same(set, strlen(set), handhelds[i].setting)) h'),
    ('cfg_device.c', '{"claw", "MSI Claw 8", {"claw 8"}', '{"claw", "MSI Claw 8", {"claw 9"}'),
    ('cfg_device.c', 'holds(vendor, "valve") && (', '(holds(vendor, "valve") || '),
    ('cfg_device.c', 'if (best ? d < least : d <= least)', 'if (d <= least)'),
    ('cfg_device.c', '|| ours > 32.0 / 9.0 * (1 + SAME_SHAPE)', ''),
    ('cfg_device.c', 'tall ? s->w < best.w : s->w > best.w', 's->w > best.w'),
    ('cfg_device.c', 'if (!screen.w || cfg_raw("TOTK_OUTPUT_RES")) return 0;', 'if (!screen.w) return 0;'),
    ('cfg_device.c', '"OUTPUT_RES") && prompts_fit_screen()', '"OUTPUT_RES")'),
    ('cfg_device.c', 'one_of(card, fast_cards) ? FAST : one_of(card, middle_cards) ? MIDDLE : ENTRY', 'one_of(card, middle_cards) ? MIDDLE : one_of(card, fast_cards) ? FAST : ENTRY'),
    ('cfg_device.c', 'int wide = mon_w > mon_h ? mon_w : mon_h', 'int wide = mon_w'),
    ('cfg_device.c', 'if (high > 0 && high < lines) lines = high;', '(void)high;'),
    ('cfg_device.c', 'if (!strcmp(now, p[i].value)) continue;', ''),
    ('cfg_device.c', 'i < n && used < cap', 'i < n'),
    # the table
    ('cfg_table.c', '{"VOLUME", "100"', '{"VOLUME", "90"'),
]


def flags(folder):
    return [*platform_layer.flags(folder), '-DRT_CPU_LEVEL=3', '-Wall', '-Wextra', '-Werror', '-Wno-unused-command-line-argument', '-O1', '-ffunction-sections']


def compile_one(cc, args, source, out):
    run = subprocess.run([cc, *args, '-c', str(source), '-o', str(out)], capture_output=True, text=True, encoding='utf-8')
    if run.returncode:
        raise SystemExit(f'{source}:\n{run.stderr}')
    return out


def own_object(cc, args, folder, name, change=None):
    """The object of a source of the settings, with the renames and perhaps a planted fault."""
    text = (RUNTIME / name).read_text(encoding='utf-8')
    if change:
        good, fault = change
        if text.count(good) != 1:
            raise SystemExit(f'{name} has {text.count(good)} times: {good}')
        text = '#pragma clang diagnostic ignored "-Weverything"\n' + text.replace(good, fault)
    copy = folder / name
    copy.write_text(RENAMES.get(name, '') + text, encoding='utf-8')
    return compile_one(cc, args, copy, copy.with_suffix('.o'))


def link(cc, objects, exe):
    subprocess.run([cc, *map(str, objects), '-Wl,--gc-sections', '-o', str(exe), *platform_layer.LIBS], check=True)
    return exe


def run(exe, scene):
    """One run in an empty folder of its own; (failed, output)."""
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith('TOTK_') and k != 'SteamDeck'}
    with tempfile.TemporaryDirectory(dir=exe.parent) as here:
        try:
            r = subprocess.run([str(exe), *scene], cwd=here, env=env, capture_output=True, text=True, errors='replace', timeout=60)
        except subprocess.TimeoutExpired:
            return True, 'no end after 60 s\n'
    return r.returncode != 0, r.stdout + r.stderr + (f'exit code {r.returncode}\n' if r.returncode else '')


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--cc', default='clang')
    parser.add_argument('--mutants', action='store_true')
    args = parser.parse_args()
    bad = 0
    with tempfile.TemporaryDirectory(prefix='totk-settings-', ignore_cleanup_errors=True) as temp, ThreadPoolExecutor(6) as pool:
        folder = Path(temp)
        options = flags(folder)
        others = [ROOT / 'tests/settings_test.c', RUNTIME / 'input_map.c', folder / 'stub.c']
        # The layer's stand-in for cfg_bool makes room for the real one
        (folder / 'stub.c').write_text((folder / 'stub.c').read_text(encoding='utf-8').replace('int cfg_bool(', 'int no_cfg_bool('), encoding='utf-8')
        layer = platform_layer.sources()
        # The layer has its own test and its own warnings
        jobs = [pool.submit(compile_one, args.cc, options, p, folder / (p.stem + '.o')) for p in others]
        jobs += [pool.submit(compile_one, args.cc, [*options, '-w'], p, folder / (p.stem + '.o')) for p in layer]
        own = {n: pool.submit(own_object, args.cc, options, folder, n) for n in OURS}
        others, own = [j.result() for j in jobs], {n: j.result() for n, j in own.items()}
        exe = link(args.cc, [*others, *own.values()], folder / 'settings_test.exe')
        scenes = [[]] + [[s] for s in run(exe, ['scenes'])[1].split()]
        for failed, out in pool.map(lambda s: run(exe, s), scenes):
            bad += failed
            print(out, end='')

        def notices(i):
            name, good, fault = MUTANTS[i]
            sub = folder / f'fault{i}'
            sub.mkdir()
            broken = own_object(args.cc, options, sub, name, (good, fault))
            it = link(args.cc, [*others, *(broken if n == name else o for n, o in own.items())], sub / 'settings_test.exe')
            return any(run(it, s)[0] for s in scenes)
        if args.mutants and not bad:
            found = list(pool.map(notices, range(len(MUTANTS))))
            for f, (name, good, _) in zip(found, MUTANTS):
                if not f:
                    print(f'NOT NOTICED: {name}: {good}')
            print(f'{sum(found)} of {len(found)} planted faults noticed')
            bad += found.count(False)
    print('FAILED' if bad else 'all passed')
    return bad != 0


if __name__ == '__main__':
    sys.exit(main())
