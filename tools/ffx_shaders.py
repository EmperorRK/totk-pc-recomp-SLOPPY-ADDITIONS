"""Compile the shaders of AMD's FidelityFX SDK into the headers that runtime/ffx_host.cpp builds in, for frame
generation (runtime/vk_fg.cpp) and the FSR 3 upscaler (runtime/vk_fsr3.cpp).

    python tools/ffx_shaders.py [--effects fi,of | fu] [header] [glslangValidator]

The SDK hands its Vulkan backend each compute shader as a "blob": the SPIR-V plus, for every kind of resource, the
names, bindings, counts and sets the shader uses. AMD's own tool for that runs on Windows only and compiles hundreds of
variants. This compiles the few we use and reads the resources back out of the SPIR-V.

The effects are fi (frame interpolation) and of (optical flow), together in spirv/ffx_shaders_vk.h, and fu (the FSR 3
upscaler) in spirv/ffx_fsr3upscaler_vk.h. The headers are committed; run this after changing AMD's GLSL or an option
below. glslangValidator comes from MSYS2 UCRT64 or the PATH.
"""
import argparse
import struct
import subprocess
import sys
import tempfile
from collections import defaultdict
from pathlib import Path
from typing import NamedTuple

ROOT = Path(__file__).resolve().parent.parent
FIDELITYFX = ROOT / 'runtime' / 'third_party' / 'FidelityFX'
GPU_HEADERS = FIDELITYFX / 'sdk' / 'include' / 'FidelityFX' / 'gpu'
GLSL = FIDELITYFX / 'sdk' / 'src' / 'backends' / 'vk' / 'shaders'


class Effect(NamedTuple):
    folder: str      # of its shaders, and of its own headers
    prefix: str      # of its options' names
    options: dict    # the same for all of its shaders
    passes: list     # in the order of AMD's enum of passes: a shader, (shader, extra options), or None for an empty blob


FRAME_INTERPOLATION = Effect(
    'frameinterpolation', 'FFX_FRAMEINTERPOLATION_OPTION_',
    {'UPSAMPLE_SAMPLERS_USE_DATA_HALF': 0, 'ACCUMULATE_SAMPLERS_USE_DATA_HALF': 0,
     'REPROJECT_SAMPLERS_USE_DATA_HALF': 1, 'POSTPROCESSLOCKSTATUS_SAMPLERS_USE_DATA_HALF': 0,
     'UPSAMPLE_USE_LANCZOS_TYPE': 2,
     'LOW_RES_MOTION_VECTORS': 1,       # they come at the render size, not the output size
     'JITTER_MOTION_VECTORS': 0},
    ['reconstruct_and_dilate_pass', 'setup_pass', 'reconstruct_previous_depth_pass', 'game_motion_vector_field_pass',
     'optical_flow_vector_field_pass', 'disocclusion_mask_pass', 'pass', 'compute_inpainting_pyramid_pass',
     'inpainting_pass', 'compute_game_vector_field_inpainting_pyramid_pass', 'debug_view_pass'])

OPTICAL_FLOW = Effect(
    'opticalflow', 'FFX_OPTICALFLOW_OPTION_',
    {'HDR_COLOR_INPUT': 0},
    ['prepare_luma_pass', 'compute_luminance_pyramid_pass', 'generate_scd_histogram_pass',
     'compute_scd_divergence_pass', 'compute_optical_flow_advanced_pass_v5', 'filter_optical_flow_pass_v5',
     'scale_optical_flow_advanced_pass_v5'])

UPSCALER = Effect(
    'fsr3upscaler', 'FFX_FSR3UPSCALER_OPTION_',
    {'UPSAMPLE_SAMPLERS_USE_DATA_HALF': 0, 'ACCUMULATE_SAMPLERS_USE_DATA_HALF': 0,
     'REPROJECT_SAMPLERS_USE_DATA_HALF': 1, 'POSTPROCESSLOCKSTATUS_SAMPLERS_USE_DATA_HALF': 0,
     'UPSAMPLE_USE_LANCZOS_TYPE': 2,    # both computed, not read from a table
     'REPROJECT_USE_LANCZOS_TYPE': 2,
     'REPROJECT_CATMULL_ROM_5': 1,      # an option this copy of the SDK adds (README.md there)
     'HDR_COLOR_INPUT': 1,              # the scene's linear light, before the bloom
     'LOW_RESOLUTION_MOTION_VECTORS': 1, 'JITTERED_MOTION_VECTORS': 0,
     'INVERTED_DEPTH': 0},
    ['prepare_inputs_pass', 'luma_pyramid_pass', 'shading_change_pyramid_pass', 'shading_change_pass',
     'prepare_reactivity_pass', 'luma_instability_pass', 'accumulate_pass',
     ('accumulate_pass', {'APPLY_SHARPENING': 1}), 'rcas_pass', 'debug_view_pass', 'autogen_reactive_pass',
     None])                             # the last is a pass AMD dropped but still counts


# ---------------------------------------------------------------- what a module uses

class Resource(NamedTuple):
    name: str
    bind: int
    count: int
    space: int


# FfxShaderBlob's order of kinds: constant buffers, sampled and storage images, read-only and writable buffers, samplers
KINDS = ('cb', 'srv_tex', 'uav_tex', 'srv_buf', 'uav_buf', 'sampler')

# The parts of the SPIR-V specification the reader below needs
NAME, ENTRY_POINT, TYPE_IMAGE, TYPE_SAMPLER, TYPE_ARRAY, TYPE_STRUCT = 5, 15, 25, 26, 28, 30
TYPE_POINTER, CONSTANT, VARIABLE, DECORATE, MEMBER_DECORATE = 32, 43, 59, 71, 72
BLOCK, NON_WRITABLE, BINDING, DESCRIPTOR_SET = 2, 24, 33, 34
UNIFORM = 2           # the storage class of constant buffers
STORAGE_IMAGE = 2     # an image type's "Sampled" operand


def text_and_rest(operands):
    """The string an instruction's operands start with, and the operands after it."""
    raw = struct.pack(f'<{len(operands)}I', *operands)
    end = raw.index(0)
    return raw[:end].decode(), operands[end // 4 + 1:]


class Module:
    """The declarations of one SPIR-V module."""

    def __init__(self, data):
        self.words = struct.unpack(f'<{len(data) // 4}I', data)
        self.names, self.types, self.constants, self.pointees = {}, {}, {}, {}
        self.marks = defaultdict(dict)          # id -> {decoration: its value}
        self.member_marks = defaultdict(set)    # struct id -> {(member, decoration)}
        self.variables, self.used = [], set()
        at = 5
        while at < len(self.words):
            length, code = divmod(self.words[at], 1 << 16)
            self.declare(code, self.words[at + 1:at + length])
            at += length

    def declare(self, code, args):
        if code == NAME:
            self.names[args[0]] = text_and_rest(args[1:])[0]
        elif code == ENTRY_POINT:
            self.used.update(text_and_rest(args[2:])[1])
        elif code == DECORATE:
            self.marks[args[0]][args[1]] = args[2] if len(args) > 2 else None
        elif code == MEMBER_DECORATE:
            self.member_marks[args[0]].add((args[1], args[2]))
        elif code == CONSTANT:
            self.constants[args[1]] = args[2]
        elif code in (TYPE_IMAGE, TYPE_SAMPLER, TYPE_ARRAY, TYPE_STRUCT):
            self.types[args[0]] = (code, args[1:])
        elif code == TYPE_POINTER:
            self.pointees[args[0]] = args[2]
        elif code == VARIABLE:
            self.variables.append((args[1], self.pointees[args[0]], args[2]))

    def kind(self, type_id, storage):
        code, args = self.types.get(type_id, (None, ()))
        if code == TYPE_SAMPLER:
            return 'sampler'
        if code == TYPE_IMAGE:
            return 'uav_tex' if args[5] == STORAGE_IMAGE else 'srv_tex'
        if code != TYPE_STRUCT:
            sys.exit(f'ffx_shaders: a resource of an unknown type (%{type_id})')
        if storage == UNIFORM and BLOCK in self.marks[type_id]:
            return 'cb'
        read_only = all((member, NON_WRITABLE) in self.member_marks[type_id] for member in range(len(args)))
        return 'srv_buf' if read_only else 'uav_buf'

    def resources(self):
        """{kind: [Resource]} of the bound variables the entry point names, by binding."""
        found = {kind: [] for kind in KINDS}
        for variable, type_id, storage in self.variables:
            marks = self.marks[variable]
            if variable not in self.used or BINDING not in marks:
                continue
            count = 1
            while self.types.get(type_id, (None,))[0] == TYPE_ARRAY:
                type_id, length = self.types[type_id][1]
                count *= self.constants[length]
            name = self.names.get(variable) or self.names.get(type_id)
            found[self.kind(type_id, storage)].append(
                Resource(name, marks[BINDING], count, marks.get(DESCRIPTOR_SET, 0)))
        return {kind: sorted(each, key=lambda r: r.bind) for kind, each in found.items()}


# ---------------------------------------------------------------- compiling

class Blob(NamedTuple):
    name: str
    module: Module
    resources: dict

    @classmethod
    def compile(cls, glslang, name, effect, shader, options, half=0):
        defines = {'FFX_GLSL': 1, 'FFX_GPU': 1, 'FFX_HALF': half}
        defines |= {effect.prefix + option: value for option, value in {**effect.options, **options}.items()}
        source = GLSL / effect.folder / f'ffx_{effect.folder}_{shader}.glsl'
        with tempfile.TemporaryDirectory() as folder:
            out = Path(folder) / 'shader.spv'
            command = [glslang, '-V', '--target-env', 'vulkan1.2', '-S', 'comp', '-Os',
                       *(f'-D{define}={value}' for define, value in defines.items()),
                       f'-I{GPU_HEADERS}', f'-I{GPU_HEADERS / effect.folder}', '-o', str(out), str(source)]
            done = subprocess.run(command, capture_output=True, text=True)
            if done.returncode:
                sys.exit(f'{" ".join(command)}\n{done.stdout}{done.stderr}')
            module = Module(out.read_bytes())
        return cls(name, module, module.resources())

    def arrays(self):
        """The C arrays the blob points at."""
        words = self.module.words
        yield f'static const uint32_t {self.name}_spv[{len(words)}] = {{'
        for i in range(0, len(words), 12):
            yield '    ' + ','.join(f'{word:#x}' for word in words[i:i + 12]) + ','
        yield '};'
        for kind, each in self.resources.items():
            if each:
                names = ', '.join(f'"{r.name}"' for r in each)
                yield f'static const char *{self.name}_{kind}_names[] = {{{names}}};'
                for field in ('bind', 'count', 'space'):
                    values = ', '.join(str(getattr(r, field)) for r in each)
                    yield f'static const uint32_t {self.name}_{kind}_{field}[] = {{{values}}};'
        yield ''

    def initializer(self):
        """The fields of an FfxShaderBlob. It has one kind more than we use, for ray tracing, last in both lists."""
        fields = [f'(const uint8_t *){self.name}_spv', f'sizeof {self.name}_spv']
        fields += [str(len(self.resources[kind])) for kind in KINDS] + ['0']
        for kind in KINDS:
            fields += [f'{self.name}_{kind}_{field}' if self.resources[kind] else '0'
                       for field in ('names', 'bind', 'count', 'space')]
        return f'    {{{", ".join(fields + ["0"] * 4)}}},'


def table(comment, declaration, groups, indent):
    """A table of blobs. More than one group makes it two-dimensional, with the groups' braces indented by indent."""
    yield f'// {comment}'
    yield f'static const FfxShaderBlob {declaration} = {{'
    for group in groups:
        rows = ['    {},' if blob is None else blob.initializer() for blob in group]
        yield from rows if len(groups) == 1 else [f'{indent}{{', *rows, f'{indent}}},']
    yield '};'


def interpolation(glslang):
    passes = FRAME_INTERPOLATION.passes
    groups = [[Blob.compile(glslang, f'fi_{shader}_{inverted}', FRAME_INTERPOLATION, shader,
                            {'INVERTED_DEPTH': inverted}) for shader in passes] for inverted in (0, 1)]
    return groups, table('[inverted depth][FfxFrameInterpolationPass]', f'ffx_fi_blobs[2][{len(passes)}]', groups, '  ')


def optical_flow(glslang):
    passes = OPTICAL_FLOW.passes
    groups = [[Blob.compile(glslang, f'of_{shader}', OPTICAL_FLOW, shader, {}) for shader in passes]]
    return groups, table('[FfxOpticalflowPass]', f'ffx_of_blobs[{len(passes)}]', groups, '')


def upscaler(glslang):
    def blob(half, entry):
        if entry is None:
            return None
        shader, extra = entry if isinstance(entry, tuple) else (entry, {})
        options = {'APPLY_SHARPENING': 0, **extra}
        return Blob.compile(glslang, f'fu{half}_{shader}_{options["APPLY_SHARPENING"]}', UPSCALER, shader, options, half)

    passes = UPSCALER.passes
    groups = [[blob(half, entry) for entry in passes] for half in (0, 1)]   # 32-bit floats, and 16-bit where AMD asks
    return groups, table('[16-bit floats][FfxFsr3UpscalerPass] (an empty blob: no shader)',
                         f'ffx_fu_blobs[2][{len(passes)}]', groups, ' ')


EFFECTS = {'fi': interpolation, 'of': optical_flow, 'fu': upscaler}


def main():
    ap = argparse.ArgumentParser(description="Compile AMD's FidelityFX shaders into headers.")
    ap.add_argument('--effects', default='fi,of', help='fi, of and fu, with commas between (default fi,of)')
    ap.add_argument('header', nargs='?', type=Path, help='write here instead of over the committed header')
    ap.add_argument('glslang', nargs='?', help='the glslangValidator to use')
    args = ap.parse_args()
    wanted = set(args.effects.split(','))
    if not wanted or wanted - EFFECTS.keys():
        ap.error(f'--effects takes {", ".join(EFFECTS)}')
    name = 'ffx_fsr3upscaler_vk.h' if wanted == {'fu'} else 'ffx_shaders_vk.h'
    header = args.header or FIDELITYFX / 'spirv' / name
    msys = Path(r'C:\msys64\ucrt64\bin\glslangValidator.exe')
    glslang = args.glslang or (str(msys) if msys.is_file() else 'glslangValidator')

    built = [make(glslang) for effect, make in EFFECTS.items() if effect in wanted]
    blobs = [blob for groups, _ in built for group in groups for blob in group if blob]
    lines = ['// Generated by tools/ffx_shaders.py from the AMD FidelityFX SDK '
             '(MIT, see runtime/third_party/FidelityFX/LICENSE.txt).',
             '// Do not edit.', '#pragma once', '#include <stdint.h>', '']
    for blob in blobs:
        lines += blob.arrays()
    for _, rows in built:
        lines += rows
    header.write_text('\n'.join(lines) + '\n', encoding='utf-8', newline='\n')
    size = sum(len(blob.module.words) for blob in blobs) * 4
    print(f'{header}: {len(blobs)} shaders, {size // 1024} KB of SPIR-V')


if __name__ == '__main__':
    main()
