"""Narrow runtime fingerprints for incremental installer updates.

A runtime change that touches only the menu, controls, cheats, audio or gameplay tweaks does not change the outputs of
`totk.exe --prepare-shaders` or of the plugin service run (`totk.exe --plugin-init`, tools/exefs_plugins.py). Hashing
only the runtime sources that participate in each subsystem lets the installer keep prepared shaders and plugin lifts
across normal updates, while still re-running them whenever those subsystems change.

Release builders (tools/make_release.py, tools/make_custom_setup.py, tools/make_release_linux.py) write
`runtime/shader-abi.sha256` and `runtime/plugin-abi.sha256` beside `libtotkrt.a`. A release without those files (one
made before this) returns None, and the caller falls back to the full runtime_key(): over-keying is safe, under-keying
would keep stale shader caches or plugin records.

The lists are deliberately broad: a file that might affect the subsystem belongs in it. What stays out is the menu,
input, audio, cheats and the rest of the gameplay runtime, which is what ordinary updates change.

Standard library only.
"""
import hashlib
import re
from pathlib import Path

# Runtime sources that can change what `totk.exe --prepare-shaders` writes (translated game shaders, the driver cache,
# shader-prepared.bin) or how the stage-library warm build makes pipelines: gfx_ahead.c translates the seed programs
# through gfx_shader.c and its gfx_*.c files, and vk_pipeline.c (with the vk_*.c files of the list below) builds the
# stage libraries into the driver cache. Host post-processing passes (runtime/shaders/** and the other vk_*.c files
# such as vk_dof.c, vk_ssrt.c, vk_gtao.c, vk_color_grade.c, vk_matlayer.c, vk_exec_draw.c) are never built or warmed
# by --prepare-shaders, so edits to them keep the prepared shaders.
SHADER_ABI_PATTERNS = (
    'main.c', 'cmdline.c', 'cmdline.h', 'guest_calls.c',
    'cfg.c', 'cfg.h', 'cfg_device.c', 'cfg_ini.c', 'cfg_ini.h', 'cfg_own.h', 'cfg_table.c',
    'gfx.h', 'gfx_shader.c',
    'gfx_ahead.c', 'gfx_gradients.c', 'gfx_gradients.h', 'gfx_met.c', 'gfx_met.h', 'gfx_program.c', 'gfx_program.h', 'gfx_reflect.c', 'gfx_reflect.h',
    'gfx_store.c', 'gfx_store.h', 'gfx_translator.c', 'gfx_translator.h', 'sha256.c', 'sha256.h',
    'vk.h', 'vk_marks.h', 'vk_memory.h', 'vk_pipeline.h', 'vk_present.h', 'vk_submit.h', 'vk_textures.h',
    'vk_device.h', 'vk_caps.c', 'vk_cel.c', 'vk_device.c', 'vk_formats.c',
    'vk_hwrt.c', 'vk_hwrt.h', 'vk_matlayer.h', 'vk_pass.h', 'vk_pipeline.c',
    'vk_allow.c', 'vk_allow.h', 'vk_dynamic.c', 'vk_dynamic.h', 'vk_fixedfn.c', 'vk_fixedfn.h', 'vk_layout.c', 'vk_layout.h', 'vk_pipebuild.c',
    'vk_pipebuild.h', 'vk_pipes.c', 'vk_pipes.h', 'vk_spirv.c', 'vk_spirv.h', 'vk_varying.c', 'vk_varying.h', 'vk_warm.c',
    'vk_rt_shader.c', 'vk_rt_shader.h',
    'host.h', 'boot.h', 'modules.h', 'log.h', 'loadwin.h', 'memx.h', 'nvn_hmap.h', 'tex.h',
    'platform/**',
)

# Runtime sources that can change the plugin service run's record (runtime/plugin_record.c) and the patch sets
# tools/exefs_plugins.py writes from it: the plugin loader, the emulated kernel and dispatcher, memory aliasing, the
# svcs the init may call, the modules/plugin bookkeeping, and the host layer under them. Not the graphics, audio,
# input or UI runtime: a menu or control change does not alter an init. boot.c rt_boot_plugin_init skips
# mods_exefs_switch, and the calls to mods_exefs.c mods_plugin_off in plugin_init.c plugins_start run only at play time.
# The one mods.c path the service run reaches is mods_peek_romfs, through memory.c mem_init sizing the heap pool
# (mod_heaps.c mod_heaps_extra_bytes); it is left out on the same terms as resolution.c and mod_heaps.c, which size
# guest pools and were never in this list. installer/core/buildparts.py Translate.key fingerprints the actual mod inputs separately.
PLUGIN_ABI_PATTERNS = (
    'main.c', 'cmdline.c', 'cmdline.h', 'guest_calls.c', 'boot.c',
    'cfg.c', 'cfg.h', 'cfg_device.c', 'cfg_ini.c', 'cfg_ini.h', 'cfg_own.h', 'cfg_table.c',
    'plugin_env.c', 'plugin_env.h', 'plugin_init.c', 'plugin_record.c', 'plugin_writes.h',
    'loader*.c', 'loader.h', 'nso.c', 'nso.h', 'loadwin.c', 'loadwin.h', 'loadwin_panel.h', 'start_clock.c', 'start_clock.h',
    'memory.c', 'memory.h', 'mem_*.c', 'mem_*.h', 'memx.h',
    'svc.c',
    'dispatch.c', 'dispatch.h',
    'kernel.c', 'kernel.h', 'kern_*.c', 'kern_int.h', 'threads.h',
    'cpu*.h', 'simd*.h', 'simd_lib.c',
    'host.h', 'hostfn.c', 'hostfn.h',
    'patches.c', 'patch_sets.h', 'modules.h', 'boot.h', 'log.h', 'oom.h',
    'fs.h', 'fs_host.c', 'fs_fail.c', 'fs_mount.c', 'fs_mount.h', 'fs_table.c', 'fs_table.h', 'dirtree.c', 'dirtree.h',
    'sha256.c', 'sha256.h',
    'ui_text.c', 'ui_text.h', 'utf16.h',
    'platform/**',
)

ABI_SPECS = {
    'shader': ('shader-abi-1', 'shader-abi.sha256', SHADER_ABI_PATTERNS),
    'plugin': ('plugin-abi-1', 'plugin-abi.sha256', PLUGIN_ABI_PATTERNS),
}


# Keep the keyboard strings, language selection and expressions we don't recognize. A translated
# sentence can span several adjacent C string literals.
_STRING = rb'"(?:[^"\\\n]|\\.)*"'
_MENU_VALUE = re.compile(rb'(\[UI_MENU_[A-Z0-9_]+\]\s*=\s*)' + _STRING +
                         rb'(?:\s*' + _STRING + rb')*(?=\s*[,}])')


# Only whole, literal rows of the English menu table and plain menu enum entries. Keep the
# enum boundaries, explicit assignments and any lines mixed with non-menu entries.
_MENU_ROWS = re.compile(rb'(?m)^[ \t]*(?:\[UI_MENU_[A-Z0-9_]+\][ \t]*=[ \t]*"",[ \t]*)+(?://[^\n]*)?\n')
_MENU_IDS = re.compile(rb'(?m)^[ \t]*(?:UI_MENU_[A-Z0-9_]+,[ \t]*)+(?://[^\n]*)?\n')
# Colour grading runs at presentation. Limit this exception to literal display rows of
# cfg_table.c. Settings consulted by patches.c rt_patches_init and the parser itself stay in the key.
_COLOR = rb'"COLOR_[A-Z0-9_]+"'
_COLOR_ROWS = re.compile(rb'(?m)^[ \t]*\{' + _COLOR + rb', (?:"display"|' + _STRING + rb', ' + _STRING +
                         rb', (?:LIVE|LOOK), "display")\},[ \t]*\n')


def _without_rows(data, start, end, rows):
    before, begin, rest = data.partition(start)
    body, stop, after = rest.partition(end)
    return before + begin + rows.sub(b'', body) + stop + after if begin and stop else data


def abi_source(kind, rel, data):
    """Source bytes relevant to this subsystem, or None for a file it never uses."""
    data = data.replace(b'\r\n', b'\n')
    if kind == 'plugin' and rel == 'ui_text.c':
        # boot.c rt_boot_plugin_init exits before the menu opens. The full runtime still builds the new text.
        data = _MENU_VALUE.sub(rb'\1""', data)
        return _without_rows(data, b'static const char *const text_en[UI_TEXT_COUNT] = {\n', b'\n};', _MENU_ROWS)
    if kind == 'plugin' and rel == 'ui_text.h':
        return _without_rows(data, b'    UI_MENU_FIRST,\n', b'    UI_MENU_LAST_ID =', _MENU_IDS)
    if kind == 'plugin' and rel == 'cfg_table.c':
        for table in (b'const CfgMeta cfg_rows[]', b'const CfgName cfg_names[]'):
            data = _without_rows(data, table + b' = {\n', b'\n};', _COLOR_ROWS)
        return data
    return data


def _files(rt, patterns):
    """The runtime files the patterns name, by relative posix path, sorted. A pattern ending in /** walks its folder."""
    found = {}
    for pattern in patterns:
        if pattern.endswith('/**'):
            base = rt / pattern[:-3]
            if base.is_dir():
                for p in base.rglob('*'):
                    if p.is_file():
                        found[p.relative_to(rt).as_posix()] = p
        elif any(c in pattern for c in '*?['):
            for p in rt.glob(pattern):
                if p.is_file():
                    found[p.relative_to(rt).as_posix()] = p
        else:
            p = rt / pattern
            if p.is_file():
                found[pattern] = p
    return [found[rel] for rel in sorted(found)]


def compute_abi(runtime_dir, kind):
    """SHA-256 hex over the runtime sources of `kind` ('shader' or 'plugin'), with line endings as LF so a checkout or
    an archive tool that added CRLF gives the same digest."""
    tag, _, patterns = ABI_SPECS[kind]
    rt = Path(runtime_dir)
    h = hashlib.sha256()
    h.update(tag.encode() + b'\0')
    for path in _files(rt, patterns):
        rel = path.relative_to(rt).as_posix()
        data = abi_source(kind, rel, path.read_bytes())
        if data is None:
            continue
        h.update(rel.encode() + b'\0' + hashlib.sha256(data).digest())
        h.update(b'\1')
    return h.hexdigest()


def write_abi_files(src_runtime_dir, dst_runtime_dir):
    """Write shader-abi.sha256 and plugin-abi.sha256 into dst_runtime_dir from the source tree src_runtime_dir."""
    dst = Path(dst_runtime_dir)
    dst.mkdir(parents=True, exist_ok=True)
    written = {}
    for kind, (_, filename, _) in ABI_SPECS.items():
        digest = compute_abi(src_runtime_dir, kind)
        (dst / filename).write_text(digest + '\n', encoding='ascii')
        written[kind] = digest
    return written


def read_or_compute_abi(runtime_dir, kind):
    """The ABI digest for `kind`: the stamped file of a release, live computation in a source checkout, or None for a
    release folder that has neither (the caller then falls back to the full runtime_key)."""
    _, filename, _ = ABI_SPECS[kind]
    rt = Path(runtime_dir)
    stamped = rt / filename
    if stamped.is_file():
        text = stamped.read_text(encoding='ascii', errors='replace').strip()
        if len(text) == 64:
            return text
    # A source checkout: the release builders copy only the headers and INSTALL_SIDE sources of runtime/ into their
    # output, so a folder with the C sources here is the repository itself.
    if (rt / 'gfx_shader.c').is_file() and (rt / 'boot.c').is_file():
        return compute_abi(rt, kind)
    return None
