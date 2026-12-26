"""The settings file through the settings menu: what a change, a reset, a save and closing the window do to totk.ini.

The settings (runtime/cfg*.c) and runtime/input_map.c run as they are, with the few functions of the menu and the window that change
settings, save them and end the game. The test writes made-up files, as players have them (every kind of line ending,
comments, sections of their own, keys in any spelling, keys twice), and changes settings at random. Its own model, a
list of lines and what became of them, says what every value is and which bytes the file has afterwards.

Also: "Reset all" puts everything back but what the environment holds, and the keys too; a change is written 0.4 s after
the last one, and at the latest when the window closes, before a restart; numbers are read as Python reads them. tests/settings_test.py looks at the settings without the menu.

Usage: settings_menu_test.py [--cc clang] [--files N] [--seed S]
"""
import argparse
import math
import os
import random
import re
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent / 'diff'))
from common import ROOT, scratch
from runtime_parts import build, cut

PROGRAM = r'''
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cfg.h"
#include "host.h"
#include "input_map.h"
#include "platform/platform.h"

const int rt_game_version = 143;
static uint64_t now = 1;
static int refuse, writes;
static void say(const char *what) { printf("%s\n", what); }

// ---- the system, for one thread
void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }
uint64_t plat_now_ns(void) { return now; }
int plat_exe_path(char *out, size_t cap) { return snprintf(out, cap, "./game.exe") < (int)cap; }
int plat_screen_size(int *w, int *h) { (void)w; (void)h; return 0; }
int plat_file_exists(const char *path) { FILE *f = fopen(path, "rb"); if (f) fclose(f); return f != NULL; }
int64_t plat_file_size(const char *path) { uint64_t n = 0; void *d = plat_file_read(path, &n); free(d); return d ? (int64_t)n : -1; }
uint8_t *plat_file_read(const char *path, uint64_t *size) {
    FILE *f = refuse & 2 ? NULL : fopen(path, "rb");
    if (!f) return NULL;
    uint8_t *data = calloc(1 << 20, 1);
    *size = fread(data, 1, (1 << 20) - 1, f);
    fclose(f);
    return data;
}
int plat_file_write_atomic(const char *path, const void *data, size_t n) {
    writes++;
    if (refuse & 1) return 0;
    FILE *f = fopen(path, "wb");
    int ok = f && fwrite(data, 1, n, f) == n;
    return f && !fclose(f) && ok;
}
int romfs_shaped_prompts_ready(const char *folder, unsigned w, unsigned h) { (void)folder; (void)w; (void)h; return 0; }
void rt_log(const char *format, ...) { (void)format; }
_Noreturn void rt_fatal(const char *format, ...) {
    va_list a;
    va_start(a, format);
    vprintf(format, a);
    exit(9);
}
static void put_env(const char *name, const char *value) {
#ifdef _WIN32
    _putenv_s(name, value);
#else
    if (*value) setenv(name, value, 1); else unsetenv(name);
#endif
}

// ---- the menu
static struct { uint64_t save_deadline_ns; bool save_warned; } g_ui;
#define nullptr NULL
MENU

// ---- the end of the game
static volatile int32_t again;
static int update_waits;
void fs_failed_summary(void) {}
void fs_save_flush(void) { say("saves"); }
void vk_pipeline_save(void) { say("pipelines"); }
void playtime_save(void) { say("playtime"); }
void input_record_save(void) { say("record"); }
void prof_write(void) { say("profile"); }
int update_on_exit(void) { say("update"); return update_waits; }
int plat_setenv(const char *name, const char *value) { printf("%s %s\n", value ? "set" : "clear", name); return 1; }
int plat_restart(void) {      // the new game may read the file from here on
    printf("restart after %d\n", writes);
    return 1;
}
_Noreturn void plat_exit(int code) {
    printf("exit %d after %d\n", code, writes);
    fflush(stdout);
    _Exit(0);
}
CLOSE

static void show(const char *v) { printf("%s\n", v ? v : "<none>"); }
int main(void) {
    static char line[4096];
    while (fgets(line, sizeof line, stdin)) {
        line[strcspn(line, "\n")] = 0;
        char *a = strchr(line, '\t'), *b = NULL;
        if (a) *a++ = 0, b = strchr(a, '\t');
        if (b) *b++ = 0;
#define IS(name) !strcmp(line, name)
        if (IS("load")) printf("%d\n", cfg_load("totk.ini"));
        else if (IS("env")) put_env(a, b);
        else if (IS("set")) cfg_set(a, b);
        else if (IS("menu")) write_cfg_value(a, b);
        else if (IS("reset all")) reset_all();
        else if (IS("wait")) now += strtoull(a, NULL, 10);
        else if (IS("tick")) printf("%d\n", opt_save_tick(atoi(a)));
        else if (IS("save")) printf("%d\n", cfg_save());
        else if (IS("saved")) printf("%d %d\n", cfg_last_save_ok(), writes);
        else if (IS("refuse")) refuse = atoi(a);
        else if (IS("get")) show(cfg_get(a));
        else if (IS("value")) show(cfg_value(a));
        else if (IS("stored")) show(cfg_stored(a));
        else if (IS("numbers")) printf("%d %a %d\n", cfg_int(a), cfg_double(a), cfg_bool(a));
        else if (IS("own numbers")) printf("%d %a %d %d %a %d\n", cfg_own_int(a), cfg_own_double(a), cfg_own_bool(a), cfg_stored_int(a), cfg_stored_double(a), cfg_stored_bool(a));
        else if (IS("preset")) cfg_overlay_set(cfg_meta(a), *b ? b : NULL, 1);
        else if (IS("look")) printf("%d\n", cfg_meta(a)->live & CFG_LOOK);
        else if (IS("keys")) {
            input_map_reset();
            input_map_configure();
            for (int i = 0; i < ACTION_COUNT; i++) {
                char text[512];
                input_map_line(&input_map, i, text, sizeof text);
                printf("%s=%s|", input_action_name(i), text);
            }
            puts("");
        } else if (IS("close")) {
            again = atoi(a), update_waits = atoi(b);
            gfx_window_closed();
        } else return 8;
    }
    return 0;
}
'''
MENU = [('ui/option_rows.cpp', ['void opt_save_soon(', 'int opt_save_tick(', 'static void write_cfg_value(']),
        ('ui/binds_page.h', ['#define BINDS_KEY_LEN']), ('ui/binds_page.cpp', ['void binds_setting_keys(']), ('ui/menu.cpp', ['static void reset_all('])]


# ---------------------------------------------------------------- the model

TABLES = (ROOT / 'runtime/cfg_table.c').read_text(encoding='utf-8')
DEFAULTS = dict(re.findall(r'^\s*\{"(\w+)", "([^"]*)", ', TABLES, re.M))
SECTIONS = dict(re.findall(r'^\s*\{"(\w+)", .*"([a-z ]+)"\},', TABLES, re.M))
# Read together with another setting, or rewritten when the file is read
SPECIAL = re.compile(r'PAD_LAYOUT|PROMPTS|SPEED_|COOP|DEVICE_PROFILE|OUTPUT_RES|INV|DURABILITY_NUMBERS|FAST_QUICK|ARMOR|FULL_SET|MUTE_POUCH|ONLINE|BIND|'
                     'DRAW_MEMO|USNAP|PIPE_KEEP|PROG_TRIM|REC_COPY')
PLAIN = sorted(k for k in DEFAULTS if not SPECIAL.search(k))
LINE = re.compile(rb'([^\r\n]*)(\r\n|\r|\n|\Z)')
BOM = b'\xef\xbb\xbf'


class Settings:
    """totk.ini and the settings of a running game, as they should be."""

    def __init__(self, data, env):
        self.file, self.env = data, dict(env)
        self.load()

    def lines(self):
        return [[m[1], m[2]] for m in LINE.finditer(self.file) if m[0]]

    @staticmethod
    def split(text, comment=False):
        """(key, value) of a line, or None"""
        text = text.removeprefix(BOM).decode().strip(' \t')
        if comment:
            if text[:1] not in ('#', ';') or not text:
                return None
            text = text[1:].lstrip(' \t')
        if not text or text[0] in '#;[' or '=' not in text:
            return None
        key, value = (part.strip(' \t') for part in text.split('=', 1))
        if len(value) > 1 and value[0] == value[-1] == '"':
            value = value[1:-1]
        return key.upper().removeprefix('TOTK_'), value

    def load(self):
        self.values = {k: v for k, v in filter(None, (self.split(t) for t, _ in self.lines())) if v}
        # the first line of a key gives its place, the last one its value
        self.values = {k: self.values[k] for k in self.values}
        self.changed, self.gone = [], set()             # in the order of the first change since the file was read

    def stored(self, key):
        return self.env.get(key) or self.values.get(key)

    def value(self, key):
        return self.stored(key) or DEFAULTS[key]

    def set(self, key, value):
        self.gone.discard(key)
        if self.values.get(key) != value:
            self.values[key] = value
            if key not in self.changed:
                self.changed.append(key)

    def reset(self, keys):
        for key in keys:
            if key not in self.env:
                self.values.pop(key, None)
                self.gone.add(key)
                if key in self.changed:
                    self.changed.remove(key)

    def save(self, order):
        """order: the place of a new key among several that go into one spot is that of the runtime's table"""
        if not self.changed and not self.gone:
            return False
        lines = self.lines()
        eol = lines[0][1] or b'\n' if lines else b'\n'
        bom = BOM if self.file.startswith(BOM) else b''
        if bom:
            lines[0][0] = lines[0][0][3:]
        keys = [(self.split(t) or (None,))[0] for t, _ in lines]
        after, new = {}, {}
        for key in sorted(self.changed, key=order):
            value = self.values[key].encode()
            if key in keys:
                at = len(keys) - 1 - keys[::-1].index(key)
                name = lines[at][0].split(b'=')[0].rstrip(b' \t')
                lines[at][0] = name + b' = ' + value
                continue
            line, section = key.lower().encode() + b' = ' + value, SECTIONS.get(key) or ('cheats' if key.startswith('CHEAT_') else None)
            here, place, example = None, None, None
            for i, (text, _) in enumerate(lines):
                clean = text.decode().strip(' \t')
                if head := re.match(r'\[([^\]]*)\]', clean):
                    here = head[1].strip(' \t').lower()
                if here is not None and here == section:
                    if clean:
                        place = i
                    if (self.split(text, True) or (None,))[0] == key:
                        example = i
            if (example if example is not None else place) is not None:
                after.setdefault(example if example is not None else place, []).append(line)
            else:
                new.setdefault(section or key, [section, []])[1].append(line)
        out = bytearray(bom)

        def add(line):
            if out and out[-1:] not in (b'\n', b'\r') and bytes(out) != bom:
                out.extend(eol)
            out.extend(line + eol)
        for i, ((text, end), key) in enumerate(zip(lines, keys)):
            if key not in self.gone or key is None:
                out += text + end
            for line in after.get(i, ()):
                add(line)
        for section, added in new.values():
            if section:
                if out:
                    if out[-1:] not in (b'\n', b'\r'):
                        out += eol
                    out += eol
                out += b'[' + section.encode() + b']' + eol
            for line in added:
                add(line)
        self.file = bytes(out)
        self.changed, self.gone = [], set()
        return True


# ---------------------------------------------------------------- made-up files and what players do

def made_value(rnd):
    return rnd.choice([str(rnd.randrange(-5, 300)), f'{rnd.uniform(-2, 9):.2f}', 'a b', 'off', 'key:f,pad:west', '=', 'x = y', '[z]', '#no comment', 'C:/a folder', '"'])


def made_key(rnd, key):
    return rnd.choice([key.lower(), key, key.title(), 'TOTK_' + key, 'totk_' + key.lower()])


def made_file(rnd, keys):
    names = sorted(set(SECTIONS.values()))
    eols = [rnd.choice([b'\n', b'\r\n', b'\r'])] if rnd.random() < 0.7 else [b'\n', b'\r\n', b'\r']
    out = b''
    for _ in range(rnd.choice([0, 1, 5, 25])):
        key = rnd.choice(keys)
        section = rnd.choice([SECTIONS.get(key, 'x'), rnd.choice(names)])
        text = rnd.choice([
            '', '  ', '# a note', '; = ', '#', 'no equals sign', '=nothing', 'custom_note = untouched', f'[{section}]', f' [ {section.upper()} ] # of mine', '[open',
            *[f'{rnd.choice(["", " ", chr(9)])}{made_key(rnd, key)}{rnd.choice([" = ", "=", "  =", chr(9) + "= "])}{rnd.choice([made_value(rnd), chr(34) + made_value(rnd) + chr(34), ""])}'
              f'{rnd.choice(["", " "])}' for _ in range(8)],
            *[f'{rnd.choice(["# ", ";", "#"])}{made_key(rnd, key)} = 1' for _ in range(4)]])
        out += text.encode() + rnd.choice(eols)
    if out and rnd.random() < 0.3:
        out = out.rstrip(b'\r\n')
    return (BOM if rnd.random() < 0.2 else b'') + out


class Wrong(Exception):
    pass


def play(exe, folder, seed):
    """One file, one game that changes it, and the check of every answer."""
    rnd = random.Random(f'settings {seed}')
    folder.mkdir()
    ini = folder / 'totk.ini'
    keys = rnd.sample(PLAIN, 12) + [k for k in ('DREAM_HOME', 'VOLUME') if rnd.random() < 0.5] + ['CHEAT_MADE_UP']
    binds = ['BIND_A', 'BIND_B', 'BIND_ZL', 'BIND_RSTICK_UP', 'BIND_SHAKE']
    data = made_file(rnd, keys)
    if rnd.random() < 0.9:
        ini.write_bytes(data)
    else:
        data = b''
    env = {k: '7' for k in keys if rnd.random() < 0.08}
    if rnd.random() < 0.3:
        env['BIND_ZL'] = 'key:j,pad:east'
    game = Settings(data, env)
    commands, expect = [], []

    def ask(command, answer=None):
        commands.append('\t'.join(command))
        if answer is not None:
            expect.append((commands[-1], answer))
    # The runtime's table: the keys of the file in their order, then new ones as they come
    known = {}

    def know(*names):
        for name in names:
            known.setdefault(name, len(known))
    know(*dict.fromkeys(k for k, v in filter(None, (Settings.split(t) for t, _ in game.lines())) if v))
    for key, value in env.items():
        ask(('env', 'TOTK_' + key, value))
    ask(('load',), str(int(ini.exists())))
    writes, ok, clock, due, plain_keys = 0, 1, 0, None, None

    def save():
        nonlocal writes, ok
        if not game.changed and not game.gone:
            ok = 1
            return 1
        if refused & 2 and game.file:
            ok = 0
            return 0
        if refused:
            writes += 1
            ok = 0
            return 0
        game.save(known.get)
        writes += 1
        ok = 1
        return 1
    refused = 0
    for _ in range(rnd.randrange(1, 40)):
        what, key = rnd.random(), rnd.choice(keys)
        if what < 0.3:
            value = rnd.choice([made_value(rnd), game.values.get(key, '1')])
            menu = rnd.random() < 0.6
            if menu and rnd.random() < 0.25:
                ask(('menu', 'TOTK_' + key, ''))
                game.reset([key])
                if key not in env:
                    know(key)
            else:
                ask(('menu' if menu else 'set', 'TOTK_' + key, value))
                game.set(key, value)
                know(key)
            if menu:
                due = clock + 400_000_000
        elif what < 0.36:
            key = rnd.choice(binds)
            value = rnd.choice(['key:f,pad:west', 'key:g,pad:north', 'key:default,pad:default'])
            ask(('set', 'TOTK_' + key, value))
            game.set(key, value)
            know(key)
        elif what < 0.40:
            ask(('reset all',))
            reset = [k for k in [*DEFAULTS, *BINDS] if k != 'DREAM_HOME']
            game.reset(reset)
            know(*(k for k in reset if k not in env))
            due = clock + 400_000_000
            ask(('keys',), KEYS['BIND_ZL' in env])
        elif what < 0.55:
            step = rnd.choice([1, 100_000_000, 399_999_999, 400_000_000])
            clock += step
            ask(('wait', str(step)))
            force = int(rnd.random() < 0.1)
            waits = due is not None and clock < due and not force
            if due is not None and not waits:
                save()
                due = None
            ask(('tick', str(force)), str(int(waits)))
        elif what < 0.62:
            ask(('save',), str(save()))
        elif what < 0.66:
            refused = rnd.choice([0, 0, 1, 2]) if ini.exists() else rnd.choice([0, 1])
            if refused & 2 and not game.file:
                refused = 0
            ask(('refuse', str(refused)))
        else:
            ask(('get', 'TOTK_' + key), game.stored(key) or '<none>')
            if key in DEFAULTS:
                ask(('value', 'TOTK_' + key), game.value(key))
        ask(('saved',), f'{ok} {writes}')
    restart, update = int(rnd.random() < 0.5), int(rnd.random() < 0.3)
    ask(('close', str(restart), str(update)))
    save()
    done = subprocess.run([str(exe)], input='\n'.join(commands) + '\n', capture_output=True, text=True, cwd=folder, env=CLEAN)
    got = done.stdout.splitlines()
    for (command, answer), given in zip(expect, got):
        if answer != given:
            raise Wrong(f'file {seed}: {command!r} answers {given[:300]!r} and not {answer[:300]!r}\n   after {commands[:commands.index(command) + 1][-6:]}')
    end, last = got[len(expect):], ['restart after ' + str(writes)] if restart and not update else []
    if sorted(end[:-1 - 2 * len(last)]) != sorted(['saves', 'pipelines', 'playtime', 'record', 'profile', 'update']) or \
            end[len(end) - 1 - 2 * len(last):] != (['clear TOTK_REEXEC'] if last else []) + last + [f'exit 0 after {writes}']:
        raise Wrong(f'file {seed}: closing the window does {end}, with {writes} writes before')
    after = ini.read_bytes() if ini.exists() else b''
    if after != game.file:
        raise Wrong(f'file {seed}: after {commands[-12:]} the file is\n{after!r}\nand not\n{game.file!r}\nfrom\n{data!r}')
    # The next start reads back what this one had
    again = Settings(after, env)
    for key in keys:
        if ok and again.stored(key) != game.stored(key):
            raise Wrong(f'file {seed}: {key} is {again.stored(key)!r} at the next start, it was {game.stored(key)!r}')


# ---------------------------------------------------------------- numbers

SPACE = ' \t\n\v\f\r'


def as_float(text):
    """What strtod makes of the whole text, or None"""
    text = text.lstrip(SPACE)
    try:
        if re.fullmatch(r'[+-]?0[xX]([0-9a-fA-F]+\.?[0-9a-fA-F]*|\.[0-9a-fA-F]+)([pP][+-]?\d+)?', text):
            value = float.fromhex(text)
        elif re.fullmatch(r'[+-]?(\d+\.?\d*|\.\d+)([eE][+-]?\d+)?', text):
            value = float(text)
        else:
            return None
    except OverflowError:
        return None
    return value if math.isfinite(value) else None


def as_int(text):
    return int(text) if re.fullmatch(rf'[{SPACE}]*[+-]?\d+', text, re.A) and -2**31 <= int(text) < 2**31 else None


def half_away(value):
    return int(math.copysign(math.floor(abs(value) + 0.5), value))


def check_numbers(exe, folder):
    rnd = random.Random('numbers')
    edge = 2**31
    texts = [str(n) for n in (0, 17, edge - 1, edge, -edge, -edge - 1, 2 * edge, 2**63, 2**64, 10**40, -10**40)] + [
        '+17', ' 17', '\t-3', '17 ', '17x', '1.5', '+', '-', '1e3', '0x10', '0x1.8p1', 'inf', '-INF', 'infinity', 'nan', 'NaN(1)', '1e999', '-1e999', '1e-9999', '.5', '5.', '.',
        '1e', '1.5x', '--1', '1,5', 'on', '00', '-0', ''] + [''.join(rnd.choice('0123456789+-.ex ') for _ in range(rnd.randrange(1, 7))) for _ in range(400)]
    numeric = [k for k in PLAIN if as_float(DEFAULTS[k]) is not None]
    commands = []
    for i, text in enumerate(texts):
        commands += [f'set\tTOTK_{numeric[i % 150]}\t{text}', f'numbers\tTOTK_{numeric[i % 150]}', f'own numbers\tTOTK_{numeric[i % 150]}']
    looks = [k for k in numeric if as_int(DEFAULTS[k]) is not None]
    commands += [f'look\tTOTK_{k}' for k in looks]
    fades = [(k, f'{rnd.uniform(-40, 40):.2f}') for k in looks] + [(k, rnd.choice(['1.5', '-1.5', '2.4999', '7'])) for k in looks]
    for key, value in fades:          # a preset on its way from one whole number to another
        commands += [f'set\tTOTK_{key}\t5', f'preset\t{key}\t{value}', f'numbers\tTOTK_{key}', f'own numbers\tTOTK_{key}', f'stored\tTOTK_{key}', f'preset\t{key}\t', f'value\tTOTK_{key}']
    done = subprocess.run([str(exe)], input='\n'.join(c.replace('\v', '').replace('\f', '') for c in commands) + '\n', capture_output=True, text=True, cwd=folder, env=CLEAN)
    got = iter(done.stdout.splitlines())

    def same(text, default, answer, fading=False):
        whole, real = as_int(text), as_float(text)
        if whole is None:
            whole = half_away(real) if fading and real is not None else int(as_float(default))
        number, exact, on = answer
        return int(number) == whole and float.fromhex(exact) == (real if real is not None else as_float(default)) and int(on) == (text != '0')
    for i, text in enumerate(texts):
        default = DEFAULTS[numeric[i % 150]]
        value = text or default
        for answer in (a := next(got).split()), (a := next(got).split())[:3], a[3:]:
            if not same(value, default, answer):
                raise Wrong(f'{text!r}, with {default!r} for what is no number, reads as {answer}')
    look = {k: next(got) != '0' for k in looks}
    for key, value in fades:
        shown = value if look[key] else '5'
        numbers, own = next(got).split(), next(got).split()
        if not (same(shown, DEFAULTS[key], numbers, look[key]) and same(shown, DEFAULTS[key], own[:3], look[key]) and same('5', DEFAULTS[key], own[3:])) or \
                (next(got), next(got)) != ('5', '5'):
            raise Wrong(f'{key} on its way through {value} reads as {numbers}, {own}')
    if not any(look.values()):
        raise Wrong('no setting belongs to a look preset')
    return len(texts)


CLEAN = {k: v for k, v in os.environ.items() if not k.upper().startswith('TOTK_')} | {'TOTK_DEVICE_PROFILE': 'desktop'}
KEYS, BINDS = [], []            # the keys without a remap, and with one in the environment


def main():
    global KEYS, BINDS
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--cc')
    ap.add_argument('--files', type=int, default=300, help='made-up files (default 300)')
    ap.add_argument('--seed', type=int, default=1)
    a = ap.parse_args()
    if a.cc:
        os.environ['CC'] = a.cc
    with scratch('settings') as folder:
        folder = Path(folder)
        program = PROGRAM.replace('MENU', ''.join(cut(*part) if len(part) == 1 else cut(part[0], *part[1]) for part in MENU), 1)
        exe = build(folder, 'settings', ['cfg.c', 'cfg_ini.c', 'cfg_device.c', 'cfg_table.c', 'input_map.c'], program.replace('\nCLOSE\n', '\n' + cut('window_state.c', 'void gfx_window_closed(') + '\n'))
        fresh = subprocess.run([str(exe)], input='keys\nenv\tTOTK_BIND_ZL\tkey:j,pad:east\nkeys\n', capture_output=True, text=True, cwd=folder, env=CLEAN)
        KEYS = fresh.stdout.splitlines()
        BINDS = ['BIND_' + part.split('=')[0] for part in KEYS[0].split('|') if part]
        failed = []

        def one(seed):
            try:
                play(exe, folder / f'game{seed}', seed)
            except Wrong as e:
                failed.append(str(e))
        with ThreadPoolExecutor(8) as pool:
            list(pool.map(one, range(a.seed * 100000, a.seed * 100000 + a.files)))
        try:
            numbers = check_numbers(exe, folder)
        except Wrong as e:
            failed.append(str(e))
            numbers = 0
    for text in failed[:4]:
        print(text)
    print(f'settings: {a.files} files, {len(BINDS)} actions, {numbers} numbers, {len(failed)} wrong')
    sys.exit(bool(failed))


if __name__ == '__main__':
    main()
