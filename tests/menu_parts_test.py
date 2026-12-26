"""The parts of the settings menu that can be tested alone: its input, test script, lists, texts and folders.

python tests/menu_parts_test.py [--cxx clang++] [--cc clang] [--only NAME ...] --out build/<folder>

Builds and runs tests/menu_*_test.cpp named in TESTS, side by side. No window, no Dear ImGui drawing, no game and no Vulkan
SDK. --source tests the runtime of another checkout.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
# name: the runtime's sources it is built with
TESTS = {
    'input': [],
    'script': [],
    'choices': [],
    'perf': [],
    'mod_text': ['ui/mod_text.cpp', 'CATALOG'],
    'language': ['CATALOG'],
    'amiibo_folder': [],
    **({'win': []} if os.name == 'nt' else {}),
}
SETTINGS_OF_ITS_OWN = 'language'   # brings the functions ui_text.c asks; the others take STUBS
STUBS = '''#include <stddef.h>
#include "ui_text_user.h"
const char *cfg_value(const char *key) { (void)key; return ""; }
unsigned cfg_version(void) { return 1; }
const char *ov_language(void) { return "en-US"; }
const char *plat_ui_language(void) { return "en-US"; }
const UiUserLang *ui_text_user_find(const char *code) { (void)code; return NULL; }
const char *ui_text_user_get(const char *lang, UiTextId id) { (void)lang, (void)id; return NULL; }
void ui_text_user_visit(const char *lang, void (*visit)(void *, const char *), void *ctx) { (void)lang, (void)visit, (void)ctx; }
unsigned ui_text_user_generation(void) { return 0; }
'''
# ui/menu.h names some Vulkan types in functions these tests never call
VULKAN = ('typedef void *VkInstance, *VkPhysicalDevice, *VkDevice, *VkQueue, *VkCommandBuffer;\ntypedef int VkFormat;\n')


def amiibo_functions(rt):
    """amiibo_page.cpp without the page itself; what draws a part of it is then unused and left out by the compiler."""
    source = (rt / 'ui/amiibo_page.cpp').read_text(encoding='utf-8')
    start, end = source.index('void tab_amiibo(float scale) {'), source.index('// Collect amiibo filenames for font glyph building')
    return source[:start] + source[end:]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--cxx', default='clang++')
    ap.add_argument('--cc', default='clang')
    ap.add_argument('--source', type=Path, default=ROOT)
    ap.add_argument('--only', nargs='+', choices=TESTS, default=list(TESTS))
    ap.add_argument('--out', type=Path, required=True)
    a = ap.parse_args()
    out, rt = a.out.resolve(), a.source.resolve() / 'runtime'
    (out / 'vulkan').mkdir(parents=True, exist_ok=True)
    (out / 'vulkan/vulkan.h').write_text(VULKAN)
    (out / 'stubs.c').write_text(STUBS)
    (out / 'amiibo_functions.cpp').write_text(amiibo_functions(rt), encoding='utf-8')
    include = ['-I', str(out), '-I', str(ROOT / 'tests'), '-I', str(rt), '-I', str(ROOT / 'runtime/third_party/imgui')]
    env = {**os.environ, 'PATH': str(Path(a.cxx).parent) + os.pathsep + os.environ['PATH']}

    def run(*command):
        r = subprocess.run([str(c) for c in command], capture_output=True, text=True, encoding='utf-8', errors='replace', env=env,
                           timeout=110)
        return r.returncode, r.stdout + r.stderr

    def compile_c(source):
        obj = out / (source.stem + '.o')
        return obj, *run(a.cc, '-std=gnu23', '-O0', '-w', *include, '-c', source, '-o', obj)

    def test(name):
        sources = [rt / s for s in TESTS[name] if s != 'CATALOG']
        if 'CATALOG' in TESTS[name]:
            sources += [o for o, _, _ in catalog if o.stem != 'stubs' or name != SETTINGS_OF_ITS_OWN]
        exe = out / f'menu_{name}_test.exe'
        code, text = run(a.cxx, '-std=gnu++17', '-O2', '-Wall', '-Wextra', '-Wno-missing-field-initializers', '-Wno-format-security',
                         *(['-Wno-unused-function'] if name == 'amiibo_folder' else []), *include,
                         ROOT / f'tests/menu_{name}_test.cpp', *sources, '-static', '-o', exe)
        if code == 0:
            code, more = run(exe, out / f'{name}-files')
            text += more
        return name, code, text

    with ThreadPoolExecutor(4) as pool:
        catalog = []
        if any('CATALOG' in TESTS[n] for n in a.only):
            catalog = list(pool.map(compile_c, [out / 'stubs.c', rt / 'ui_text.c', *sorted(rt.glob('ui_text_langs*.c'))]))
            for obj, code, text in catalog:
                if code:
                    sys.exit(f'{obj.stem} does not compile:\n{text}')
        failed = 0
        for name, code, text in pool.map(test, a.only):
            failed += code != 0
            print(f'{"FAIL" if code else "ok"} {name}: {text.strip()}')
    print(f'menu_parts_test: {len(a.only)} tests, {failed} failed')
    sys.exit(failed != 0)


if __name__ == '__main__':
    main()
