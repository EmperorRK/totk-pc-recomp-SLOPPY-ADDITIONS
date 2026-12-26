"""How much memory this machine has and new worker processes may take, and how much a command took. Standard library only."""
import ctypes
import os
import struct
import subprocess
import sys
import time

# Offsets into the 64-bit MEMORYSTATUSEX and JOBOBJECT_EXTENDED_LIMIT_INFORMATION: only one or two fields of each
# matter here.
STATUS_SIZE, STATUS_ALL_RAM, STATUS_FREE_RAM = 64, 8, 16
JOB_INFO_CLASS, JOB_SIZE = 9, 144
JOB_FLAGS, JOB_PROCESS_LIMIT, JOB_TOTAL_LIMIT, JOB_PROCESS_PEAK, JOB_TOTAL_PEAK = 16, 112, 120, 128, 136
LIMITS_PROCESS, LIMITS_TOTAL, END_WITH_JOB = 0x100, 0x200, 0x2000
START_ASLEEP = 4            # CREATE_SUSPENDED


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


def total_ram():
    """Bytes of physical memory of this machine."""
    if sys.platform != 'win32':
        return os.sysconf('SC_PAGE_SIZE') * os.sysconf('SC_PHYS_PAGES')
    status = ctypes.create_string_buffer(STATUS_SIZE)
    struct.pack_into('<I', status, 0, STATUS_SIZE)
    ctypes.WinDLL('kernel32').GlobalMemoryStatusEx(status)
    return _u64(status, STATUS_ALL_RAM)


# ---- a command with all it starts
def run_measured(command, cwd, env):
    """Runs a command. Returns (exit code, seconds, most bytes one of its processes had, most bytes all had at once). Windows only
    counts all at once: 0 elsewhere. The processes it started end with this one."""
    began = time.monotonic()
    if sys.platform != 'win32':
        import resource
        code = subprocess.call(command, cwd=cwd, env=env)
        return code, time.monotonic() - began, resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss << 10, 0
    kernel32, ntdll = ctypes.WinDLL('kernel32', use_last_error=True), ctypes.WinDLL('ntdll')
    handle = ctypes.c_void_p
    kernel32.CreateJobObjectW.restype = handle
    job = handle(kernel32.CreateJobObjectW(None, None))
    info = ctypes.create_string_buffer(JOB_SIZE)
    struct.pack_into('<I', info, JOB_FLAGS, END_WITH_JOB)
    kernel32.SetInformationJobObject(job, JOB_INFO_CLASS, info, JOB_SIZE)
    try:
        # It starts when it is in the job, so that everything it starts is, too
        process = subprocess.Popen(command, cwd=cwd, env=env, creationflags=START_ASLEEP)
        it = handle(int(process._handle))
        if not kernel32.AssignProcessToJobObject(job, it):
            print(f'cannot count the memory (error {ctypes.get_last_error()})', file=sys.stderr)
        ntdll.NtResumeProcess(it)
        code = process.wait()
        kernel32.QueryInformationJobObject(job, JOB_INFO_CLASS, info, JOB_SIZE, None)
        return code, time.monotonic() - began, _u64(info, JOB_PROCESS_PEAK), _u64(info, JOB_TOTAL_PEAK)
    finally:
        kernel32.CloseHandle(job)
