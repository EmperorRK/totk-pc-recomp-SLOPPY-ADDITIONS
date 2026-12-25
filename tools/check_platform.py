"""Fails when shared runtime code talks to Windows itself instead of through runtime/platform/platform.h.

    python tools/check_platform.py [--root DIR]      (DIR holds runtime/; default: this repository)

Looked at: the .c, .h and .cpp files of runtime/ and the .cpp and .h files of runtime/ui/. Files named *_win.* are the
Windows side of a pair whose other half (*_sdl.*) serves Linux, so they are left out, and so is runtime/platform/.
Standard library only.
"""
import argparse
import re
import sys
from pathlib import Path

HEADERS = 'windows winsock2 ws2tcpip synchapi memoryapi processthreadsapi fileapi handleapi libloaderapi winbase winnt'
# Names of the Windows API and of Microsoft's C library. `*` stands for any ending: the A, W and Ex forms and families.
NAMES = '''
    HANDLE HWND DWORD LPVOID WINAPI LARGE_INTEGER FILETIME MAX_PATH SRWLOCK CONDITION_VARIABLE CRITICAL_SECTION INIT_ONCE
    CreateFile CreateFileA CreateFileW ReadFile WriteFile CloseHandle DeleteFile* MoveFileEx* CreateDirectory*
    FindFirstFile* GetFileAttributes* GetFileSizeEx SetFilePointerEx SetEndOfFile MapViewOfFile* CreateFileMapping*
    CreatePipe CreateProcess* TerminateProcess ExitProcess GetModuleFileName* GetModuleHandle* LoadLibrary* FreeLibrary
    GetProcAddress GetEnvironmentVariable* SetEnvironmentVariable* GetLastError
    VirtualAlloc* VirtualFree VirtualProtect VirtualQuery GetWriteWatch ResetWriteWatch
    AddVectoredExceptionHandler RemoveVectoredExceptionHandler
    CreateThread _beginthread* GetCurrentThread GetCurrentThreadId SetThread* GetThreadContext OpenThread SuspendThread
    ResumeThread CreateFiber* ConvertThreadToFiber* ConvertFiberToThread SwitchToFiber DeleteFiber SwitchToThread
    WaitForSingleObject* WaitForMultipleObjects CreateEvent* CreateSemaphore* CreateMutex* CreateWaitableTimer*
    SetWaitableTimer* InitializeCriticalSection* EnterCriticalSection LeaveCriticalSection AcquireSRWLock*
    ReleaseSRWLock* WakeConditionVariable WakeAllConditionVariable SleepConditionVariableSRW InitOnceExecuteOnce
    Interlocked* TlsAlloc FlsAlloc Sleep SleepEx timeBeginPeriod
    QueryPerformanceCounter QueryPerformanceFrequency GetTickCount* GetSystemTimePreciseAsFileTime GetSystemInfo
    GetLogicalProcessorInformation* GetActiveProcessorCount BCrypt* MultiByteToWideChar WideCharToMultiByte
    _aligned_malloc _aligned_free _stricmp _strnicmp _strdup _wfopen _fseeki64 _ftelli64 _putenv _putenv_s localtime_s
    strtok_s
'''
SHARED = ('*.c', '*.h', '*.cpp', 'ui/*.cpp', 'ui/*.h')

INCLUDE = re.compile(rf'^\s*#\s*include\s*[<"](?:{"|".join(HEADERS.split())})\.h[>"]')
NAME = re.compile(r'\b(?:' + '|'.join(re.escape(n).replace(r'\*', r'\w*') for n in NAMES.split()) + r')\b')
# What is not code: comments and text in quotes.
NOT_CODE = re.compile(r'/\*.*?\*/|//[^\n]*|"(?:\\.|[^"\\\n])*"', re.DOTALL)


def windows_uses(source):
    """(line, name) of each use of Windows in a source file."""
    for number, line in enumerate(source.splitlines(), 1):
        if INCLUDE.match(line):
            yield number, line.strip()
    code = NOT_CODE.sub(lambda text: '\n' * text[0].count('\n') or ' ', source)
    for number, line in enumerate(code.splitlines(), 1):
        for name in NAME.findall(line):
            yield number, name


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--root', type=Path, default=Path(__file__).resolve().parent.parent)
    runtime = ap.parse_args().root / 'runtime'
    files = sorted(f for pattern in SHARED for f in runtime.glob(pattern) if not f.stem.endswith('_win'))
    if not files:
        sys.exit(f'{runtime}: no source files')
    failed = 0
    for path in files:
        uses = list(windows_uses(path.read_text(encoding='utf-8', errors='replace')))
        for line, name in uses:
            print(f'runtime/{path.relative_to(runtime).as_posix()}:{line}: {name}')
        failed += bool(uses)
    if failed:
        print(f'FAIL: {failed} shared files use Windows directly; go through runtime/platform/platform.h')
        return 1
    print(f'{len(files)} shared files, none uses Windows directly')
    return 0


if __name__ == '__main__':
    sys.exit(main())
