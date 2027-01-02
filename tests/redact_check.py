"""Build runtime/redact.c and check what the Ctrl+F8 report takes out; the companion's report (report.py Redactor) must
leave no private value of the same lines either.

    python tests/redact_check.py [--cc clang]

No game files, no build of the game.
"""
import argparse
import os
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
from installer.companion.report import Redactor  # noqa: E402

INSTALL, HOME, USER, PC = r'C:\Users\jdoe\Games\TotK', r'C:\Users\jdoe', 'jdoe', 'DESKTOP-AB12'
KEY = '0123456789abcdef0123456789ABCDEF'
SHA = 'e5aa8d48e68cbb82ed4416c7b6b29a46fe4a998ee149d6dbf979164c628efcb6'
CASES = [
    ('  COOP_PASSWORD = x', '  COOP_PASSWORD = <private>'),
    ('TOTK_COOP_PASSWORD=p a=s/s! (environment)', 'TOTK_COOP_PASSWORD=<private>'),
    ('coop_host\t= castle.example\r\nCOOP_PORT=5029', 'coop_host\t= <private>\r\nCOOP_PORT=<private>'),
    ('TOTK_COOP=join:[::1]:5029', 'TOTK_COOP=<private>'),
    ('CoOp_NaMe=Zoe', 'CoOp_NaMe=<private>'),
    ('COOP_NAME_COLOR = 004CB8\nCOOP_MODE = join', 'COOP_NAME_COLOR = 004CB8\nCOOP_MODE = join'),
    ('[host] session: connected to castle.example:5029, mods none', '[host] session: connected to <private>'),
    ('session: no such address: private.lan', 'session: no such address: <private>'),
    ('motion_server = phone.lan:5000/2\n# Motion_Server=192.0.2.7\r\nTOTK_MOTION_SERVER=10.0.0.3 (environment)',
     'motion_server = <private>\n# Motion_Server=<private>\r\nTOTK_MOTION_SERVER=<private>'),
    ('motion = 1\nmotion_servers = 2\nmotion', 'motion = 1\nmotion_servers = 2\nmotion'),
    ('input: motion comes from the motion server', 'input: motion comes from the motion server'),
    ('coop_room_code = RIVER-1234\nTOTK_COOP_BROKER=rooms.example:5579',
     'coop_room_code = <private>\nTOTK_COOP_BROKER=<private>'),
    ('coop: player 2 connected from 192.0.2.1', 'coop: player 2 connected from <private>'),
    ('session: hosting on port 5029, up to 3 guests', 'session: hosting on port <private>, up to 3 guests'),
    (rf'cfg: read {INSTALL}\totk.ini', r'cfg: read <install>\totk.ini'),
    ('log c:/users/JDOE/games/totk/logs', 'log <install>/logs'),
    (rf'packs {HOME}\Packs', r'packs <home>\Packs'),
    ('user JDoe on desktop-ab12.', 'user <user> on <computer>.'),
    (r'setup: keys D:\My Switch\prod.keys: read', 'setup: keys <keys>: read'),
    ('open "/mnt/private/title.keys"', 'open "<keys>"'),
    (rf'{HOME}\Switch\prod.keys', '<home><keys>'),
    ('hot.keyset and .keysmith stay', 'hot.keyset and .keysmith stay'),
    (f'title key {KEY}, end', 'title key <hex32>, end'),
    (KEY, '<hex32>'),
    (f'SHA-256 {SHA}', f'SHA-256 {SHA}'),
    (f'33 digits {KEY}0', f'33 digits {KEY}0'),
    ('mail jdoe@example.com, a.b+c@mail.example.org', 'mail <email>, <email>'),
    ('main@0x1234 and @ alone and a@b', 'main@0x1234 and @ alone and a@b'),
    ('mods: ZGW: on, romfs exefs subsdk, ok', 'mods: ZGW: on, romfs exefs subsdk, ok'),
    ('crash: main+0x1234 in Actor::update', 'crash: main+0x1234 in Actor::update'),
    ('Zoë <jdoe>', 'Zoë <<user>>'),
    ('', ''),
]
PRIVATE = ('jdoe', 'desktop-ab12', KEY.lower() + ',', 'my switch', 'prod.keys', 'title.keys', 'example.', 'phone.lan', '192.0.2.', '10.0.0.3')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--cc', default=os.environ.get('CC', 'clang'))
    args = ap.parse_args()
    failures = 0

    def check(what, got, want):
        nonlocal failures
        if got != want:
            failures += 1
            print(f'FAIL {what}\n  got  {got!r}\n  want {want!r}')

    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / ('redact_check' + ('.exe' if os.name == 'nt' else ''))
        subprocess.run([args.cc, '-O1', '-std=gnu11', '-Wall', '-Wextra', '-I', str(ROOT / 'runtime'),
                        str(ROOT / 'tests' / 'redact_check.c'), str(ROOT / 'runtime' / 'redact.c'), '-o', str(exe)],
                       check=True)
        pairs = [INSTALL + '\\', '<install>', HOME, '<home>', USER, '<user>', PC, '<computer>', 'ab', '<short>']

        def run(text):
            return subprocess.run([str(exe), *pairs], input=text.encode('utf-8'), stdout=subprocess.PIPE,
                                  check=True).stdout.decode('utf-8')
        for text, want in CASES:
            check(text, run(text), want)
        whole = '\n'.join(t for t, _ in CASES)
        check('all lines at once', run(whole), '\n'.join(w for _, w in CASES))
    out = Redactor(install=INSTALL, home=HOME, user=USER, keys=r'D:\My Switch\prod.keys', computer=PC)(whole).lower()
    for secret in PRIVATE:
        if secret in out:
            failures += 1
            print(f'FAIL the companion report keeps {secret!r}')
    print('redact_check.py: ' + (f'{failures} failures' if failures else 'ok'))
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
