"""The system's own window for choosing a folder or files: Windows' picker, or on Linux the desktop's (zenity, kdialog).

folder(title, start) and files(title, start) return a list of paths, empty when the player closed the window, and raise
NoPicker when the system has none: the page then lets the player type the path.
address(title, text, url) shows a page's address for the player to open by hand.
"""
import ctypes
import os
import shutil
import subprocess
import sys
import uuid


class NoPicker(Exception):
    pass


def folder(title, start=None):
    return _pick(title, start, True)


def files(title, start=None, multiple=True):
    return _pick(title, start, False, multiple=multiple)


def _pick(title, start, folders, multiple=True):
    start = str(start) if start and os.path.isdir(start) else None
    return (_windows if sys.platform == 'win32' else _linux)(title, start, folders, multiple=multiple)


def address(title, text, url):
    """Returns when the player closed the message, False when nothing could show it."""
    if sys.platform == 'win32':
        user = ctypes.WinDLL('user32')
        user.MessageBoxW.argtypes = (ctypes.c_void_p, ctypes.c_wchar_p, ctypes.c_wchar_p, ctypes.c_uint)
        return user.MessageBoxW(None, f'{text}\n\n{url}', title, 0x10040) != 0        # information, in front
    # A field to copy from. zenity would read < and & in the text as markup; ours has none
    try:
        return _desktop(['zenity', '--entry', '--title', title, '--text', text, '--entry-text', url],
                        ['kdialog', '--title', title, '--inputbox', text, url]) is not None
    except NoPicker:
        return False


# ---- Linux

def _linux(title, start, folders, multiple=True):
    start = start or os.path.expanduser('~')
    zenity = ['zenity', '--file-selection', '--title', title, '--filename', start.rstrip('/') + '/', '--separator', '\n']
    zenity += ['--directory'] if folders else (['--multiple'] if multiple else [])
    kdialog = ['kdialog', '--title', title] + (
        ['--getexistingdirectory', start] if folders else
        (['--getopenfilename', start, '--multiple', '--separate-output'] if multiple else ['--getopenfilename', start]))
    return _desktop(zenity, kdialog)


def _desktop(zenity, kdialog):
    """The lines one of the two programs answers, none when it was closed; the desktop's own program first."""
    if not (os.environ.get('DISPLAY') or os.environ.get('WAYLAND_DISPLAY')):
        raise NoPicker('no display')
    kde = 'KDE' in os.environ.get('XDG_CURRENT_DESKTOP', '').upper()
    for command in (kdialog, zenity) if kde else (zenity, kdialog):
        if not shutil.which(command[0]):
            continue
        # The system's programs need the system's libraries, not the ones an AppImage puts in front
        clean = {k: v for k, v in os.environ.items() if k not in ('LD_LIBRARY_PATH', 'PYTHONHOME', 'PYTHONPATH')}
        done = subprocess.run(command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                              env=clean, encoding='utf-8', errors='surrogateescape')
        if done.returncode == 0:
            return [line for line in done.stdout.splitlines() if line]
        if done.returncode == 1:        # both say 1 for "closed without a choice"; kdialog also when it cannot start
            if done.stderr and 'display' in done.stderr.lower():
                continue
            return []
    raise NoPicker('neither zenity nor kdialog works here')


# ---- Windows: IFileOpenDialog through its table of functions, in the order of shobjidl_core.h

_RELEASE, _SHOW, _SET_OPTIONS, _GET_OPTIONS, _SET_FOLDER, _SET_TITLE, _GET_RESULTS = 2, 3, 9, 10, 12, 17, 27
_COUNT, _ITEM_AT, _NAME = 7, 8, 5        # IShellItemArray, IShellItemArray, IShellItem
_PICK_FOLDERS, _FILE_SYSTEM, _MULTIPLE = 0x20, 0x40, 0x200
_PATH = 0x80058000 - (1 << 32)           # SIGDN_FILESYSPATH


def com_guid(text):
    return ctypes.create_string_buffer(uuid.UUID(text).bytes_le, 16)


def com_call(this, slot, *args, types=(), result=getattr(ctypes, 'HRESULT', ctypes.c_long)):
    """Call function number slot of a Windows component; a failure raises OSError."""
    table = ctypes.cast(this, ctypes.POINTER(ctypes.POINTER(ctypes.c_void_p))).contents
    return ctypes.WINFUNCTYPE(result, ctypes.c_void_p, *types)(table[slot])(this, *args)


def _windows(title, start, folders, multiple=True):
    from ctypes import byref, c_int, c_ulong, c_void_p, c_wchar_p
    ole, shell, user = ctypes.OleDLL('ole32'), ctypes.OleDLL('shell32'), ctypes.WinDLL('user32')
    guid, call = com_guid, com_call
    ole.CoTaskMemFree.argtypes, ole.CoTaskMemFree.restype = (c_void_p,), None
    release = lambda this: call(this, _RELEASE, result=c_ulong)
    dialog, items = c_void_p(), c_void_p()
    ole.CoInitializeEx(None, 2)
    try:
        ole.CoCreateInstance(guid('DC1C5A9C-E88A-4dde-A5A1-60F82A20AEF7'), None, 1,
                             guid('d57c7288-d4ad-4768-be02-9d969532d960'), byref(dialog))
        options = c_ulong()
        call(dialog, _GET_OPTIONS, byref(options), types=(c_void_p,))
        flags = _FILE_SYSTEM | (_PICK_FOLDERS if folders else (_MULTIPLE if multiple else 0))
        call(dialog, _SET_OPTIONS, options.value | flags, types=(c_ulong,))
        call(dialog, _SET_TITLE, title, types=(c_wchar_p,))
        if start:
            item = c_void_p()
            shell.SHCreateItemFromParsingName.argtypes = (c_wchar_p, c_void_p, c_void_p, c_void_p)
            shell.SHCreateItemFromParsingName(start, None, guid('43826d1e-e718-42ee-bc55-a1e261c37bfe'), byref(item))
            call(dialog, _SET_FOLDER, item, types=(c_void_p,))
            release(item)
        user.GetForegroundWindow.restype = c_void_p
        try:
            call(dialog, _SHOW, user.GetForegroundWindow(), types=(c_void_p,))   # over the page it was asked from
        except OSError as error:
            if error.winerror & 0xFFFF == 1223:      # closed without a choice
                return []
            raise
        call(dialog, _GET_RESULTS, byref(items), types=(c_void_p,))
        count, out = c_ulong(), []
        call(items, _COUNT, byref(count), types=(c_void_p,))
        for i in range(count.value):
            item, name = c_void_p(), c_void_p()
            call(items, _ITEM_AT, i, byref(item), types=(c_ulong, c_void_p))
            try:
                call(item, _NAME, _PATH, byref(name), types=(c_int, c_void_p))
                out.append(ctypes.wstring_at(name.value))
                ole.CoTaskMemFree(name)
            finally:
                release(item)
        return out
    except OSError as error:
        raise NoPicker(str(error)) from error
    finally:
        if items:
            release(items)
        if dialog:
            release(dialog)
        ole.CoUninitialize()
