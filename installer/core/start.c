/* TotK-Setup.exe: the program a player starts. It only finds things beside itself:

     TotK-Setup.exe                  Setup's window (python\pythonw.exe -m installer.core.window)
     TotK-Setup.exe --play [...]     the game in game\, for RecompLauncher: waits for it and passes on its exit code

   Other arguments that start with -- go to Setup's window. A file dropped on the program is not one of them.
   Built with the release's own compiler: clang -Os -municode -mwindows start.c start.res -o TotK-Setup.exe */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wchar.h>

enum { ROOM = 32768 };      /* the longest command line Windows takes */
static wchar_t home[ROOM], program[ROOM], line[ROOM];

static int complain(void) {
    MessageBoxW(NULL, L"Some of Setup's files are missing. Unpack the whole download into a folder of its own, "
                      L"then start TotK-Setup.exe there.", L"TotK Recomp Setup", MB_ICONERROR);
    return 1;
}

/* Starts home\<name> in home\<folder> with the arguments. Returns its exit code, 0 without waiting, or -1. */
static int start(const wchar_t *name, const wchar_t *folder, const wchar_t *arguments, int wait) {
    static wchar_t place[ROOM];
    STARTUPINFOW how = {.cb = sizeof how};
    PROCESS_INFORMATION child;
    DWORD code = 0;
    if (_snwprintf(program, ROOM - 1, L"%ls%ls", home, name) < 0 || _snwprintf(place, ROOM - 1, L"%ls%ls", home, folder) < 0 ||
        _snwprintf(line, ROOM - 1, L"\"%ls\" %ls", program, arguments) < 0 ||
        !CreateProcessW(program, line, NULL, NULL, FALSE, 0, NULL, place, &how, &child))
        return -1;
    if (wait) {
        WaitForSingleObject(child.hProcess, INFINITE);
        GetExitCodeProcess(child.hProcess, &code);
    }
    CloseHandle(child.hThread);
    CloseHandle(child.hProcess);
    return (int)code;
}

/* What follows the program's own name on the command line, as it was typed. */
static wchar_t *rest(wchar_t *at) {
    int quoted = 0;
    for (; *at && (quoted || (*at != L' ' && *at != L'\t')); at++)
        if (*at == L'"') quoted = !quoted;
    return at + wcsspn(at, L" \t");
}

int WINAPI wWinMain(HINSTANCE self, HINSTANCE none, PWSTR unused, int show) {
    static wchar_t arguments[ROOM];
    wchar_t *typed = rest(GetCommandLineW());
    DWORD length = GetModuleFileNameW(NULL, home, ROOM);
    (void)self, (void)none, (void)unused, (void)show;
    if (!length || length >= ROOM) return complain();
    wcsrchr(home, L'\\')[1] = 0;
    if (!wcsncmp(typed, L"--play", 6) && (!typed[6] || typed[6] == L' ')) {
        _snwprintf(program, ROOM - 1, L"%lsgame\\totk.exe", home);
        if (GetFileAttributesW(program) == INVALID_FILE_ATTRIBUTES) return 2;       /* the launcher sets it up first */
        int code = start(L"game\\totk.exe", L"game", rest(typed), 1);
        return code == -1 ? 1 : code;
    }
    if (_snwprintf(arguments, ROOM - 1, L"-m installer.core.window %ls", wcsncmp(typed, L"--", 2) ? L"" : typed) < 0)
        return complain();
    return start(L"python\\pythonw.exe", L"", arguments, 0) == -1 ? complain() : 0;
}
