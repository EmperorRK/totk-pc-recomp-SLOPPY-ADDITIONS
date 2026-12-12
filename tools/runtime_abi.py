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
# shader-prepared.bin) or how the stage-library warm build makes pipelines: the shader translator's inputs and the
# Vulkan pipeline, device and capability code. main.c parses the mode, cfg.c the settings it reads, platform/ makes the
# window and surface the preparation renders through, and shaders/ holds the SPIR-V sources of the runtime's own passes.
SHADER_ABI_PATTERNS = (
    'main.c',
    'cfg.c', 'cfg.h',
    'gfx*.c', 'gfx*.h',
    'vk*.c', 'vk*.h', 'vk*.cpp',
    'host.h', 'loadwin.h', 'memx.h', 'nvn_hmap.h', 'tex.h',
    'shaders/**',
    'platform/**',
)

# Runtime sources that can change the plugin service run's record (runtime/plugin_init.c) and the patch sets
# tools/exefs_plugins.py writes from it: the plugin loader, the emulated kernel and dispatcher, memory aliasing, the
# svcs the init may call, the modules/plugin bookkeeping, and the host layer under them. Not the graphics, audio,
# input or UI runtime: a menu or control change does not alter an init.
PLUGIN_ABI_PATTERNS = (
    'main.c', 'boot.c',
    'cfg.c', 'cfg.h',
    'plugin_init.c', 'plugin_writes.h',
    'loader.c', 'loadwin.c', 'loadwin.h',
    'memory.c', 'memx.h',
    'svc.c',
    'dispatch.c', 'dispatch.h',
    'kernel.c', 'kernel.h',
    'cpu.h', 'simd.h', 'simd_fp.h',
    'host.h', 'hostfn.c',
    'mods.c', 'mods.h',
    'patches.c',
    'fs.h', 'fs_host.c', 'romfs_path.h',
    'sha256.c', 'sha256.h',
    'ui_text.c', 'ui_text.h', 'utf16.h',
    'platform/**',
)

ABI_SPECS = {
    'shader': ('shader-abi-1', 'shader-abi.sha256', SHADER_ABI_PATTERNS),
    'plugin': ('plugin-abi-1', 'plugin-abi.sha256', PLUGIN_ABI_PATTERNS),
}


# Only literal menu values can be ignored. Keep the IDs, keyboard strings, language selection and any
# expression we don't recognize. A translated sentence can span several adjacent C string literals.
_STRING = rb'"(?:[^"\\\n]|\\.)*"'
_MENU_VALUE = re.compile(rb'(\[UI_MENU_[A-Z0-9_]+\]\s*=\s*)' + _STRING +
                         rb'(?:\s*' + _STRING + rb')*(?=\s*[,}])')


def abi_source(kind, rel, data):
    """Source bytes relevant to this subsystem, or None for a file it never uses."""
    data = data.replace(b'\r\n', b'\n')
    if kind == 'plugin' and rel == 'ui_text.c':
        # boot.c rt_boot_plugin_init exits before the menu opens. The full runtime still builds the new text.
        return _MENU_VALUE.sub(rb'\1""', data)
    if kind == 'shader' and rel == 'shaders/photo_dof.comp':
        # vk_dof.c vk_dof_exec creates this embedded pass on a live scene. vk_pipeline.c
        # vk_pipeline_prepare_shaders only translates and warms the game's seed programs.
        return None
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
