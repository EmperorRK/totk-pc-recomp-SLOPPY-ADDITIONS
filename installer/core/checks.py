"""What must be right about the PC before anything is written. problem(folder, data_there) gives {'reason', 'detail'} or None."""
import ctypes
import os
import shutil
import sys
from pathlib import Path

from .buildparts import cpu_level

NEEDED = 36 << 30        # the most a first install takes while it works; with the game data in place, much less
NEEDED_LATER = 6 << 30
VULKAN = (1, 3)


class _Application(ctypes.Structure):
    _fields_ = [('type', ctypes.c_int), ('next', ctypes.c_void_p), ('name', ctypes.c_char_p), ('version', ctypes.c_uint32),
                ('engine', ctypes.c_char_p), ('engine_version', ctypes.c_uint32), ('api', ctypes.c_uint32)]


class _Instance(ctypes.Structure):
    _fields_ = [('type', ctypes.c_int), ('next', ctypes.c_void_p), ('flags', ctypes.c_uint32),
                ('application', ctypes.POINTER(_Application)), ('layers', ctypes.c_uint32), ('layer_names', ctypes.c_void_p),
                ('extensions', ctypes.c_uint32), ('extension_names', ctypes.c_void_p)]


def graphics():
    """[(name, (major, minor), real)] of the graphics cards Vulkan offers; real is False for a processor that only
    pretends to be one. Raises OSError without Vulkan."""
    vulkan = ctypes.WinDLL('vulkan-1') if sys.platform == 'win32' else ctypes.CDLL('libvulkan.so.1')
    application = _Application(type=0, api=1 << 22 | 3 << 12)
    info, instance, count = _Instance(type=1, application=ctypes.pointer(application)), ctypes.c_void_p(), ctypes.c_uint32()
    if vulkan.vkCreateInstance(ctypes.byref(info), None, ctypes.byref(instance)):
        raise OSError('Vulkan does not start')
    try:
        vulkan.vkEnumeratePhysicalDevices(instance, ctypes.byref(count), None)
        devices, out = (ctypes.c_void_p * count.value)(), []
        vulkan.vkEnumeratePhysicalDevices(instance, ctypes.byref(count), devices)
        for device in devices[:count.value]:
            # VkPhysicalDeviceProperties: five numbers (version, driver, maker, device, kind), then the name; under 1 KiB
            raw = ctypes.create_string_buffer(4096)
            vulkan.vkGetPhysicalDeviceProperties(ctypes.c_void_p(device), raw)
            numbers = (ctypes.c_uint32 * 5).from_buffer_copy(raw)
            name = raw.raw[20:276].split(b'\0')[0].decode('utf-8', 'replace')
            out.append((name, (numbers[0] >> 22 & 0x7F, numbers[0] >> 12 & 0x3FF), numbers[4] != 4))
        return out
    finally:
        vulkan.vkDestroyInstance(instance, None)


def nearest(folder):
    """The folder itself or the nearest one above it that exists."""
    folder = Path(folder)
    while not folder.exists() and folder != folder.parent:
        folder = folder.parent
    return folder


def problem(folder, data_there=False):
    if not cpu_level():
        return {'reason': 'cpu', 'detail': ''}
    try:
        cards = graphics()
    except OSError as error:
        return {'reason': 'no_vulkan', 'detail': str(error)}
    if not any(version >= VULKAN and real for _, version, real in cards):
        return {'reason': 'old_vulkan', 'detail': ', '.join(f'{name} ({a}.{b})' for name, (a, b), _ in cards)}
    place = nearest(folder)
    if not place.exists():
        return {'reason': 'folder_refused', 'detail': str(folder)}
    if not os.access(place, os.W_OK):
        return {'reason': 'folder_refused', 'detail': str(place)}
    free, needed = shutil.disk_usage(place).free, NEEDED_LATER if data_there else NEEDED
    if free < needed:
        return {'reason': 'little_room', 'detail': f'{free / 1e9:.0f} / {needed / 1e9:.0f} GB'}
    return None
