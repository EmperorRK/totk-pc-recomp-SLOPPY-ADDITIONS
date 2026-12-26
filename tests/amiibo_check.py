"""Check the amiibo reader (runtime/amiibo.c) and the list of files on its menu page (runtime/ui/amiibo_page.cpp).

python tests/amiibo_check.py --cc clang [--against <folder with another amiibo.c and amiibo.h>]
Uses made-up files; no real figure is needed. With --against both readers go through the same random use.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'runtime'

HOST = r'''
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "amiibo.h"
#include "platform/platform.h"
static int locked, found, gone;
static uint64_t now = 5000000000ull;
static const char *test_file, *test_times;
static uint8_t file[600];
static uint64_t file_bytes = 540;
void plat_mutex_lock(PlatMutex *m) { (void)m; if (locked++) abort(); }
void plat_mutex_unlock(PlatMutex *m) { (void)m; locked--; }
uint64_t plat_now_ns(void) { return now; }
const char *cfg_get(const char *name) { return !strcmp(name, "TOTK_TEST_AMIIBO") ? test_file : !strcmp(name, "TOTK_TEST_AMIIBO_TAPS") ? test_times : NULL; }
void rt_log(const char *fmt, ...) { (void)fmt; }
uint8_t *plat_file_read(const char *path, uint64_t *size) {
    if (!strcmp(path, "missing")) return NULL;
    uint8_t *copy = malloc(sizeof file);
    memcpy(copy, file, sizeof file);
    *size = file_bytes;
    return copy;
}
static void on_found(void) { if (locked) abort(); found++; }
static void on_gone(void) { if (locked) abort(); gone++; }
static void figure(int n) {   // a file of figure n
    for (int i = 0; i < 540; i++) file[i] = (uint8_t)(i * 7 + n);
    file[0] = 4;
    file[3] = 0x88 ^ file[0] ^ file[1] ^ file[2];
    file[8] = file[4] ^ file[5] ^ file[6] ^ file[7];
    memcpy(file + 12, "\xf1\x10\xff\xee", 4);
}
'''

CHECKS = HOST + r'''
static int failed;
#define CHECK(ok) do { if (!(ok)) { printf("line %d: %s\n", __LINE__, #ok); failed = 1; } } while (0)
#define STATE(s) CHECK(amiibo_get_device_state() == AMIIBO_DEV_STATE_##s)
int main(void) {
    uint8_t out[0x60];
    amiibo_set_event_callbacks(on_found, on_gone);
    // Files that are no amiibo.
    figure(1);
    CHECK(!amiibo_load_file(NULL) && !amiibo_load_file("") && !amiibo_load_file("missing"));
    file_bytes = 532; CHECK(!amiibo_load_file("a")); file_bytes = 572; CHECK(!amiibo_load_file("a")); file_bytes = 540;
    file[12] = 0xe1; CHECK(!amiibo_load_file("a")); figure(1);
    file[3] ^= 1; CHECK(!amiibo_load_file("a")); figure(1);
    file[8] ^= 1; CHECK(!amiibo_load_file("a")); figure(1);
    memset(file, 0, 9), file[3] = 0x88; CHECK(!amiibo_load_file("a"));
    memset(file, 255, 9), file[3] = 0x77, file[8] = 0; CHECK(!amiibo_load_file("a"));
    amiibo_tap_tag();   // nothing is loaded
    CHECK(!amiibo_has_tag() && !amiibo_mount() && !found && amiibo_is_device_present());
    STATE(INITIALIZED);

    // A figure on the reader before the search, found when it begins.
    figure(1);
    CHECK(amiibo_scan_and_tap("C:\\x/figures\\Link.bin") && !strcmp(amiibo_get_current_info()->filename, "Link.bin"));
    CHECK(amiibo_has_tag() && !found);
    STATE(TAG_FOUND);
    amiibo_start_detection(); CHECK(found == 1);
    memset(out, '#', sizeof out), amiibo_get_tag_info(out);
    CHECK(!memcmp(out, file, 3) && !memcmp(out + 3, file + 4, 4) && !out[7] && out[10] == 7 && out[0x20] == 1 && out[0x24] == 2 && !out[0x57] && out[0x58] == '#');
    memset(out, '#', sizeof out), amiibo_get_model_info(out);
    const uint8_t *id = file + 0x54;
    CHECK(!memcmp(out, id, 3) && out[3] == id[6] && out[4] == id[5] && out[5] == id[4] && out[6] == id[3] && !out[7] && !out[0x3f] && out[0x40] == '#');
    const AmiiboInfo *i = amiibo_get_current_info();
    CHECK(i->numbering_id == (id[4] << 8 | id[5]) && i->series_id == id[6] && i->nfp_type == id[3] && !memcmp(i->character_id, id, 3) && !memcmp(i->uuid + 3, file + 4, 4));
    CHECK(amiibo_mount() && amiibo_is_mounted()); STATE(TAG_MOUNTED);
    amiibo_unmount(); STATE(TAG_FOUND); CHECK(!gone);
    // It goes by itself 2.5 s after it was put down, opened or not, and the game hears of it once.
    amiibo_mount();
    now += 2499999999ull, amiibo_tick(); CHECK(amiibo_has_tag());
    now += 1, amiibo_tick(); CHECK(!amiibo_has_tag() && !amiibo_is_mounted() && gone == 1); STATE(SEARCHING);
    amiibo_tick(), amiibo_remove_tag(); CHECK(gone == 1);
    // Put down during the search: found at once. Taken away by hand.
    amiibo_tap_tag(); CHECK(found == 2);
    amiibo_remove_tag(); CHECK(gone == 2 && !amiibo_has_tag());
    // Switched off it stays, also when the switch comes back on; its own time can be set within limits.
    amiibo_set_auto_remove(false); CHECK(!amiibo_get_auto_remove());
    amiibo_tap_tag(), amiibo_set_auto_remove(true), now += 60000000000ull, amiibo_tick(); CHECK(amiibo_has_tag() && amiibo_get_auto_remove());
    amiibo_tap_tag(), amiibo_set_auto_remove(false), amiibo_set_auto_remove(true), now += 60000000000ull, amiibo_tick(); CHECK(amiibo_has_tag());
    amiibo_set_auto_remove_delay_s(6), amiibo_set_auto_remove_delay_s(0.4f), amiibo_set_auto_remove_delay_s(11); CHECK(amiibo_get_auto_remove_delay_s() == 6);
    amiibo_tap_tag(), now += 5900000000ull, amiibo_tick(); CHECK(amiibo_has_tag());
    now += 100000000ull, amiibo_tick(); CHECK(!amiibo_has_tag());
    // The page shows a search across the game's short stops.
    amiibo_stop_detection(); STATE(INITIALIZED);
    now += 999999999; CHECK(amiibo_get_reader_state() == AMIIBO_DEV_STATE_SEARCHING);
    now += 1; CHECK(amiibo_get_reader_state() == AMIIBO_DEV_STATE_INITIALIZED);
    amiibo_stop_detection(); CHECK(amiibo_get_reader_state() == AMIIBO_DEV_STATE_INITIALIZED);
    // The test variable: only while the game searches, and as often as asked.
    test_file = "t.bin", test_times = "2";
    amiibo_tick(); CHECK(!amiibo_has_tag());
    amiibo_start_detection();
    for (int n = 0; n < 5; n++) amiibo_tick(), found -= amiibo_has_tag() * 100, amiibo_remove_tag();
    CHECK(found < -190 && found > -210);
    test_times = "9", test_file = "missing", amiibo_tick(), test_file = "t.bin", amiibo_tick(); CHECK(!amiibo_has_tag());
    amiibo_set_event_callbacks(NULL, NULL), amiibo_tap_tag(), amiibo_remove_tag();
    return failed;
}
'''

TRACE = HOST + r'''
int main(void) {
    unsigned seed = 7;
    amiibo_set_event_callbacks(on_found, on_gone);
    for (int i = 0; i < 200000; i++) {
        seed = seed * 1664525u + 1013904223u;
        unsigned r = seed >> 8, arg = r >> 6;
        uint8_t tag[0x58], model[0x40];
        switch (r % 14) {
        case 0: figure((int)(arg % 200)); if (arg % 9 == 0) file[arg % 16] ^= 5; printf("load %d\n", amiibo_load_file("d/x.bin")); break;
        case 1: case 2: amiibo_tap_tag(); break;
        case 3: amiibo_remove_tag(); break;
        case 4: case 5: amiibo_start_detection(); break;
        case 6: amiibo_stop_detection(); break;
        case 7: case 8: printf("mount %d\n", amiibo_mount()); break;
        case 9: amiibo_unmount(); break;
        case 10: amiibo_set_auto_remove(arg % 3 != 0); break;
        case 11: amiibo_set_auto_remove_delay_s((float)(arg % 120) / 10.f); break;
        default: now += arg % 1500 * 1000000ull;
        }
        amiibo_tick();
        const AmiiboInfo *a = amiibo_get_current_info();
        amiibo_get_tag_info(tag), amiibo_get_model_info(model);
        printf("%d %d %d %d %d %d %d %.1f %s %d %d", amiibo_get_device_state(), amiibo_get_reader_state(), amiibo_has_tag(), amiibo_is_mounted(),
               found, gone, amiibo_get_auto_remove(), (double)amiibo_get_auto_remove_delay_s(), a->filename, a->numbering_id, a->series_id);
        for (int k = 0; k < 0x58; k++) printf("%x", tag[k]);
        for (int k = 0; k < 0x40; k++) printf("%x", model[k]);
        puts("");
    }
    return 0;
}
'''

# The page's two functions that list a folder, on a file system that fails after the first file (a network folder that
# goes away). They must end the list there: the plain ++ of the C++ library would throw through the frame instead.
PAGE = r'''
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>
static bool broken;
namespace fake {
using std::filesystem::path;
using std::filesystem::directory_options;
static const char *const names[] = {"first.bin", "Second.NFC", "folder", "notes.txt", "third.bin"};
struct Entry {
    fake::path p;
    const fake::path &path() const { return p; }
    bool is_directory(std::error_code &) const { return p.filename() == "folder"; }
};
static bool exists(const path &, std::error_code &) { return true; }
static bool is_directory(const path &, std::error_code &) { return true; }
struct directory_iterator {
    int at = 5;
    Entry e;
    directory_iterator() = default;
    directory_iterator(const path &, directory_options, std::error_code &) : at(0) { e.p = names[0]; }
    const Entry &operator*() const { return e; }
    bool operator!=(const directory_iterator &o) const { return at != o.at; }
    directory_iterator &operator++() { std::error_code ec; increment(ec); if (ec) throw std::filesystem::filesystem_error("fake", ec); return *this; }
    void increment(std::error_code &ec) {
        if (broken) { ec = std::make_error_code(std::errc::io_error); return; }
        if (++at < 5) e.p = names[at];
    }
    friend directory_iterator begin(directory_iterator i) { return i; }
    friend directory_iterator end(const directory_iterator &) { return {}; }
};
}
namespace fs = fake;
enum UiTextId { UI_MENU_AMIIBO_READY, UI_MENU_AMIIBO_NO_DIR };
struct FileEntry { std::string name; bool is_dir; };
static std::string g_current_dir = "made-up/folder";
static std::vector<FileEntry> g_entries;
static int g_selected_entry, rebuilds;
static UiTextId g_status_id;
static void set_status(UiTextId, const std::string & = std::string()) {}
void amiibo_request_font_rebuild(void) { rebuilds++; }
FUNCTIONS
static void collect(void *to, const char *name) { *static_cast<std::string *>(to) += std::string(name) + " "; }
int main() {
    for (int round = 0; round < 3; round++) {
        broken = round == 1;
        std::string listed, collected;
        try {
            refresh_dir();
            amiibo_collect_filenames(collect, &collected);
        } catch (const std::exception &e) { printf("page: %s went through\n", e.what()); return 1; }
        for (const auto &entry : g_entries) listed += entry.name + " ";
        if (listed != (broken ? ".. first.bin " : ".. folder Second.NFC first.bin third.bin ") ||
            collected != (broken ? "first.bin " : "first.bin Second.NFC third.bin ")) {
            printf("page: listed %s, collected %s\n", listed.c_str(), collected.c_str());
            return 1;
        }
    }
    return rebuilds != 3;
}
'''

FAULTS = [
    ('any size is read', 'if (bytes != CHIP_BYTES) return', 'if (0) return'),
    ('any chip is read', 'if (memcmp(chip + AT_CONTAINER', 'if (0 && memcmp(chip + AT_CONTAINER'),
    ('the second check byte is not read', '|| chip[8] != (chip[4]', '|| 0 != 0 * (chip[4]'),
    ('an empty serial number passes', 'any == 0 ||', ''),
    ('a full serial number passes', '|| all == 0xff', ''),
    ('the serial number has the check byte in it', 'memcpy(tag.serial + 3, reader.chip + 4, 4);', 'memcpy(tag.serial + 3, reader.chip + 3, 4);'),
    ('the number is not turned round', 'id[6], id[5], id[4], id[3]', 'id[6], id[4], id[5], id[3]'),
    ('a found figure is not told at the search', 'reader.figure != NOTHING ? reader.found', '0 ? reader.found'),
    ('it is told without a search', 'placed && reader.searching ?', 'placed ?'),
    ('it never leaves', 'if (reader.leaves && now', 'if (0 && now'),
    ('it leaves though the setting was off', 'reader.leaves |= reader.leave_wanted', 'reader.leaves = true'),
    ('switching off does not hold it', 'reader.leaves &= on;', ''),
    ('leaving is not told', 'was_there ? reader.gone : NULL', 'NULL'),
    ('leaving is told twice', 'was_there ? reader.gone : NULL', 'reader.gone'),
    ('the page flickers', 'reader.stopped_ns < SECOND', 'reader.stopped_ns < 1'),
    ('a stop without a search counts', 'if (reader.searching) reader.stopped_ns', 'reader.stopped_ns'),
    ('the test figure is laid down for ever', 'done >= (times', '0 * done >= (times'),
    ('a second figure closes the first', 'if (reader.figure == NOTHING) reader.figure = PLACED;', 'reader.figure = NOTHING;'),
]


def build(cc, folder, name, driver, sources=(), include=RUNTIME):
    cpp = '#include <algorithm>' in driver
    main, exe = folder / (name + ('.cpp' if cpp else '.c')), folder / f'{name}.exe'
    main.write_text(driver, encoding='utf-8')
    done = subprocess.run([cc, *(['--driver-mode=g++', '-std=c++17'] if cpp else ['-std=gnu11']), '-O1', '-march=x86-64-v3', '-Wall',
                           '-D_CRT_SECURE_NO_WARNINGS', '-I', str(include), '-I', str(RUNTIME), str(main), *map(str, sources), '-o', str(exe)],
                          capture_output=True, text=True)
    if done.returncode:
        raise SystemExit(f'{name} does not compile:\n{done.stderr[:3000]}')
    return exe


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--cc', default=os.environ.get('CC', 'clang'))
    parser.add_argument('--against', type=Path)
    args = parser.parse_args()
    source = RUNTIME / 'amiibo.c'
    text = source.read_text(encoding='utf-8')
    page = (RUNTIME / 'ui/amiibo_page.cpp').read_text(encoding='utf-8')
    env = dict(os.environ, PATH=str(Path(args.cc).parent) + os.pathsep + os.environ['PATH'])   # the C++ library's DLL

    def function(signature):
        at = page.index(signature)
        return page[at:page.index('\n}', at) + 2] + '\n'

    functions = ''.join(map(function, ('static bool iequals(', 'static void refresh_dir(', 'void amiibo_collect_filenames(')))
    with tempfile.TemporaryDirectory(prefix='totk-amiibo-') as temp:
        folder = Path(temp)
        if subprocess.run([str(build(args.cc, folder, 'checks', CHECKS, [source]))], timeout=60).returncode:
            raise SystemExit('the reader failed its checks')
        if subprocess.run([str(build(args.cc, folder, 'page', PAGE.replace('FUNCTIONS', functions)))], timeout=60, env=env).returncode:
            raise SystemExit('the page failed its checks')
        for i in range(functions.count('it.increment(ec)')):   # and either loop with the plain ++ must not pass
            parts = functions.split('it.increment(ec)')
            worse = 'it.increment(ec)'.join(parts[:i + 1]) + '++it' + 'it.increment(ec)'.join(parts[i + 1:])
            if not subprocess.run([str(build(args.cc, folder, f'page{i}', PAGE.replace('FUNCTIONS', worse)))], timeout=60, env=env,
                                  capture_output=True).returncode:
                raise SystemExit('the page check does not notice a throwing loop')

        def noticed(number):
            what, good, bad = FAULTS[number]
            if text.count(good) != 1:
                return f'fault "{what}": its text is in the source {text.count(good)} times'
            broken = folder / f'broken{number}.c'
            broken.write_text(text.replace(good, bad), encoding='utf-8')
            exe = build(args.cc, folder, f'fault{number}', CHECKS, [broken])
            return None if subprocess.run([str(exe)], capture_output=True, timeout=60).returncode else f'fault not noticed: {what}'

        with ThreadPoolExecutor(6) as pool:
            missed = [m for m in pool.map(noticed, range(len(FAULTS))) if m]
        if missed:
            raise SystemExit('\n'.join(missed))
        print(f'amiibo: checks passed, {len(FAULTS)} planted faults noticed')
        if args.against:
            old, new = (subprocess.run([str(build(args.cc, folder, f'trace{i}', TRACE, [d / 'amiibo.c'], d))], check=True,
                                       capture_output=True, timeout=120).stdout.splitlines() for i, d in enumerate((args.against, RUNTIME)))
            differ = [(a, b) for a, b in zip(old, new) if a != b]
            print(f'{len(old)} and {len(new)} lines, {len(differ)} differ')
            for a, b in differ[:4]:
                print('  ', a.decode()[:200], '\n  ', b.decode()[:200])


if __name__ == '__main__':
    main()
