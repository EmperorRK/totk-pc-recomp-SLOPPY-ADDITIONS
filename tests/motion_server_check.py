"""Check the motion server's client (runtime/motion_server.c) with made-up packets and a made-up server on this computer.

python tests/motion_server_check.py --cc clang
    runs the checks, then plants faults in copies of the source and expects the checks to notice each one.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
FAULTS = [
    ('motion is read where the triggers are', 'AT_ACC = 76, AT_GYRO = 88', 'AT_ACC = 48, AT_GYRO = 60'),
    ('gravity pushes', 'acc[i] = -a[i]', 'acc[i] = a[i]'),
    ('yaw is mirrored', 'sign[3] = {1, -1, -1}', 'sign[3] = {1, 1, -1}'),
    ('roll is mirrored', 'sign[3] = {1, -1, -1}', 'sign[3] = {1, -1, 1}'),
    ('degrees are radians', ' * (float)(M_PI / 180)', ''),
    ('the checksum counts itself', 'i >= 8 && i < 12 ? 0 : p[i]', 'p[i]'),
    ('a spoilt packet is taken', 'checksum(packet, said) != get32(packet + 8) || ', ''),
    ('any version', 'version != VERSION_1001 || ', ''),
    ('the size it tells is believed', ' || said > size', ''),
    ('any controller', 'packet[AT_PAD] != pad || ', ''),
    ('a controller that is not there', ' || packet[AT_STATE] != CONNECTED', ''),
    ('no number is a number', '!(fabsf(g[i]) <= MOST_TURN)', 'fabsf(g[i]) > MOST_TURN'),
    ('any acceleration', '!(fabsf(a[i]) <= MOST_G)', '!isfinite(a[i])'),
    ('any turn', '!(fabsf(g[i]) <= MOST_TURN)', '!isfinite(g[i])'),
    ('only a push to one side is too much', '!(fabsf(a[i]) <= MOST_G)', '!(a[i] <= MOST_G)'),
    ('only a turn to one side is too much', '!(fabsf(g[i]) <= MOST_TURN)', '!(g[i] <= MOST_TURN)'),
    ('weightless', 'a[0] == 0 && a[1] == 0 && a[2] == 0', '0'),
    ('asks for the first controller', 'out[21] = (uint8_t)pad;', ''),
    ('asks for none', 'out[20] = BY_NUMBER;', ''),
    ('controllers count from 0', 'part ? value - 1 : value', 'value'),
    ('any port', 'value < 1 || value > 65535', '0'),
    ('something behind it', 'return !*rest;', 'return 1;'),
    ('asks once', 'next_ask = now + ASK_NS;', 'next_ask = ~0ull;'),
    ('silence is not noticed', 'now - last_heard > SILENT_NS', '0'),
    ('overtaken packets count', 'last != number && last - number < LATE', '0'),
    ('a server must count', 'last_heard && last != number && ', 'last_heard && '),
    ('each sample again and again', '    newest.fresh = 0;\n    memcpy(acc', '    memcpy(acc'),
    ('the old server\'s sample stays', '        if (another) forget_sample();   // the old server\'s\n', ''),
    ('every setting starts it anew', 'return !strcmp(cfg_value("TOTK_MOTION_SERVER"), text);', 'return 0;'),
    ('a new address is not noticed', 'return !strcmp(cfg_value("TOTK_MOTION_SERVER"), text);', 'return 1;'),
    ('everybody is heard', 'if (connect(s, found->ai_addr, (socklen_t)found->ai_addrlen)) coop_sock_close(s), s = COOP_SOCK_BAD;', ''),
    ('a thread each time', 'if (on && !begun) {\n        begun = 1;', 'if (on) {'),
    ('a thread when it is off', 'if (on && !begun) {', 'if (!begun) {'),
    ('off is not told', 'if (!*text) set_state(MOTION_SERVER_OFF);', 'if (!*text) ;'),
    ('a bad address is not told', 'if (*text) set_state(MOTION_SERVER_BAD);', ''),
    ('the address is in the log', 'rt_log("input: asking the motion server at port %d for controller %d", place.port, place.pad + 1)',
     'rt_log("input: asking the motion server at %s", place.host)'),
]


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--cc', default='clang')
    args = parser.parse_args()
    source = (ROOT / 'runtime/motion_server.c').read_text(encoding='utf-8')
    env = {**os.environ}
    if Path(args.cc).parent != Path('.'):   # where Clang's runtime libraries are
        env['PATH'] = str(Path(args.cc).resolve().parent) + os.pathsep + env['PATH']
    with tempfile.TemporaryDirectory(prefix='motion-server-check-') as temp:
        def run(name, text):
            module, exe = Path(temp) / f'{name}.c', Path(temp) / f'{name}.exe'
            module.write_text(text, encoding='utf-8')
            libs = ['-static', '-lws2_32', '-lbcrypt'] if os.name == 'nt' else ['-lm', '-lpthread']
            built = subprocess.run([args.cc, '-std=gnu11', '-O1', '-Wall', '-Wno-unused-function', '-D_GNU_SOURCE', '-D_USE_MATH_DEFINES',
                                    *(['-D_WIN32_WINNT=0x0A00'] if os.name == 'nt' else []), '-I', str(ROOT / 'runtime'),
                                    f'-DMODULE="{module.as_posix()}"', str(ROOT / 'tests/motion_server_test.c'), '-o', str(exe), *libs],
                                   capture_output=True, text=True, env=env)
            if built.returncode:
                raise SystemExit(f'{name} does not compile:\n{built.stderr[:3000]}')
            try:
                done = subprocess.run([str(exe)], capture_output=True, text=True, timeout=60, env=env)
            except subprocess.TimeoutExpired:
                return 'did not end'
            return (done.stdout or f'stopped with {done.returncode}') if done.returncode else ''

        said = run('checks', source)
        if said:
            raise SystemExit(said)

        def noticed(number):
            what, right, wrong = FAULTS[number]
            if source.count(right) != 1:
                return f'fault "{what}": its text is in the source {source.count(right)} times'
            return None if run(f'fault{number}', source.replace(right, wrong)) else f'fault not noticed: {what}'
        with ThreadPoolExecutor(6) as pool:
            missed = [m for m in pool.map(noticed, range(len(FAULTS))) if m]
    if missed:
        raise SystemExit('\n'.join(missed))
    print(f'motion server: checks passed, {len(FAULTS)} planted faults noticed')


if __name__ == '__main__':
    main()
