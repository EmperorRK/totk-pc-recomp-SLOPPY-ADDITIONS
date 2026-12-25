"""How much memory new worker processes may take on this machine. Windows only so far; standard library only."""
import ctypes
import struct
import sys

# Offsets into the 64-bit MEMORYSTATUSEX and JOBOBJECT_EXTENDED_LIMIT_INFORMATION: only one or two fields of each
# matter here.
STATUS_SIZE, STATUS_FREE_RAM = 64, 16
JOB_INFO_CLASS, JOB_SIZE = 9, 144
JOB_FLAGS, JOB_PROCESS_LIMIT, JOB_TOTAL_LIMIT, JOB_TOTAL_PEAK = 16, 112, 120, 136
LIMITS_PROCESS, LIMITS_TOTAL = 0x100, 0x200


def _u64(buffer, offset):
    return struct.unpack_from('<Q', buffer, offset)[0]


def _free_ram(kernel32):
    status = ctypes.create_string_buffer(STATUS_SIZE)
    struct.pack_into('<I', status, 0, STATUS_SIZE)
    return _u64(status, STATUS_FREE_RAM) if kernel32.GlobalMemoryStatusEx(status) else None


def _job_allowance(kernel32):
    """What the job object around this process (a CI runner, a sandbox) still allows; None without a memory limit."""
    info = ctypes.create_string_buffer(JOB_SIZE)
    # No job handle: the job of the calling process.
    if not kernel32.QueryInformationJobObject(None, JOB_INFO_CLASS, info, JOB_SIZE, None):
        return None
    flags = struct.unpack_from('<I', info, JOB_FLAGS)[0]
    if flags & LIMITS_TOTAL:
        return max(0, _u64(info, JOB_TOTAL_LIMIT) - _u64(info, JOB_TOTAL_PEAK))
    return _u64(info, JOB_PROCESS_LIMIT) if flags & LIMITS_PROCESS else None


def available_ram():
    """Bytes of physical memory that are free now, or the smaller allowance of a job object. None when unknown."""
    if sys.platform != 'win32':
        return None
    kernel32 = ctypes.WinDLL('kernel32')
    free = _free_ram(kernel32)
    allowed = _job_allowance(kernel32)
    return free if free is None or allowed is None else min(free, allowed)
