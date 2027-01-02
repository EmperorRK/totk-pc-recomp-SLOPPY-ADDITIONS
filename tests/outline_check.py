"""The outlines around enemies and items (runtime/vk_outline.c): the marks and the colours are written down in more than one
file, and the G-buffer shaders are patched by hand-made SPIR-V (runtime/vk_itemtype.c gloss_spirv). Checks that the
places agree and that the patched shaders are valid. Without glslc and spirv-val the last part is left out, and said so.

    python tests/outline_check.py [--cc <clang>]
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
from build_shaders import tool  # noqa: E402

# what the game's shaders differ in here: with and without an output for the classes, early returns, types of their own
FRAGS = {
    'all outputs': 'layout(location=0) out vec4 a; layout(location=3) out vec4 d; layout(binding=0) uniform sampler2D t;'
                   'void main() { a = texture(t, vec2(0.25)); d = a.wzyx; }',
    'no classes': 'layout(location=3) out vec4 d; void main() { d = vec4(0.5); }',
    'two returns': 'layout(location=0) out vec4 a; layout(location=3) out vec4 d; layout(location=0) in vec4 v;'
                   'void main() { a = v; d = v; if (v.x > 0.5) return; d = v * 2.0; }',
}


def text(path):
    return (ROOT / path).read_text(encoding='utf-8')


def places():
    bad = []
    header, shader, outline, menu = text('runtime/vk_itemtype.h'), text('runtime/shaders/outline.comp'), text('runtime/vk_outline.c'), text('runtime/ui/menu.cpp')
    marks = [int(re.search(rf'VK_ITEM_LINE_{n} = (\d+)', header)[1]) for n in ('ENEMY', 'ITEM')]
    if marks != [int(re.search(rf'\b{n} = (\d+)', shader)[1]) for n in ('ENEMY', 'ITEM')]:
        bad.append('the marks of vk_itemtype.h are not those of outline.comp')
    if marks[0] == marks[1] or min(marks) < 2 or max(marks) > 255:
        bad.append('the marks are not their own: the game writes 0 and 1')
    names = re.findall(r'\{"(\w+)", \{', re.search(r'COLOURS\[\] = \{(.*?)\n\};', outline, re.S)[1])
    for key in ('OUTLINE_ENEMIES', 'OUTLINE_ITEMS'):
        values = re.search(rf'\{{"{key}", "0", "([^"]+)"', text('runtime/cfg_table.c'))[1].split('|')
        if values != ['0', *names]:
            bad.append(f'{key}: {values} in cfg_table.c, {names} in vk_outline.c')
    labels = re.findall(r'UI_MENU_\w+', re.search(r'kOutlineColors\[\] = \{(.*?)\};', menu, re.S)[1])
    said = [re.search(rf'\[{i}\] = "([^"]+)"', text('runtime/ui_text.c'))[1].lower().replace(' ', '') for i in labels]
    if said != ['off', *names]:
        bad.append(f'the menu says {said}')
    return bad


def shaders(cc):
    have = all(shutil.which(tool(n)) for n in ('glslc', 'spirv-val'))
    if not have:
        print('no glslc and spirv-val: the patched shaders are not checked')
        return []
    bad, code = [], text('runtime/vk_itemtype.c')
    if 'malloc((n + 200 + 500ull * returns) * 4)' not in code:
        bad.append('gloss_spirv has another amount of room than this test checks')
    part = code[code.index('enum {\n    OP_EXT_INST_IMPORT'):code.index('enum { SLOT =')]
    with tempfile.TemporaryDirectory(dir=os.environ.get('TEMP')) as tmp:
        src, exe = Path(tmp) / 'p.c', Path(tmp) / 'p.exe'
        src.write_text('#include <stdint.h>\n#include <stdio.h>\n#include <stdlib.h>\n#include <string.h>\n' + part + '''
int main(int c, char **v) {
    static uint32_t w[1 << 20];
    FILE *f = fopen(v[1], "rb");
    uint64_t n = fread(w, 4, 1 << 20, f), out = 0;
    fclose(f);
    uint32_t *o = gloss_spirv(w, n, 9, &out), returns = 0;
    if (!o) return 2;
    for (uint64_t i = 5; i < n; i += w[i] >> 16) returns += (w[i] & 0xffff) == OP_RETURN;
    printf("%d\\n", out <= n + 200 + 500ull * returns);
    f = fopen(v[2], "wb");
    fwrite(o, 4, out, f);
    fclose(f);
    return c != 3;
}
''', encoding='utf-8')
        subprocess.run([cc, '-w', str(src), '-o', str(exe)], check=True)
        for name, body in FRAGS.items():
            glsl, spv, new = (Path(tmp) / n for n in ('s.frag', 's.spv', 'n.spv'))
            glsl.write_text('#version 450\n' + body, encoding='utf-8')
            subprocess.run([tool('glslc'), '-o', str(spv), str(glsl)], check=True)
            r = subprocess.run([str(exe), str(spv), str(new)], capture_output=True, text=True)
            if r.returncode:
                bad.append(f'{name}: not patched')
                continue
            if r.stdout.strip() != '1':
                bad.append(f'{name}: more words than gloss_spirv has room for')
            r = subprocess.run([tool('spirv-val'), str(new)], capture_output=True, text=True)
            if r.returncode:
                bad.append(f'{name}: {r.stdout}{r.stderr}')
    return bad


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--cc', default='clang')
    bad = places() + shaders(ap.parse_args().cc)
    print('\n'.join(bad) or 'the outlines: all right')
    return bool(bad)


if __name__ == '__main__':
    sys.exit(main())
