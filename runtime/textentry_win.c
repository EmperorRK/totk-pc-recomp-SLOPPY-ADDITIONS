// The window of textentry.h on Windows: a dialog over the game window, on the game's thread that asked. Windows itself
// gives it Tab, Enter and Escape, the input method and the size of the monitor's text. A controller answers too: A or
// Plus is OK, B is cancel.
//   TOTK_SWKBD_TEST=ok, or cancel: presses that button as soon as the window is open
#include <windows.h>

#include <string.h>

#include "cfg.h"
#include "host.h"
#include "input.h"
#include "input_map.h"
#include "input_win.h"
#include "textentry.h"
#include "ui_text.h"

enum { EDIT = 100, LABEL = -1, POLL = 1, POLL_MS = 16 };
typedef struct {
    TextEntry *entry;
    WNDPROC edit_proc;                           // the edit field's own
    uint64_t up;                                 // the controller's buttons that were up a moment ago
} Dialog;

// A key the game does not want does not get into the field. What is pasted is looked at when the dialog is done.
static LRESULT CALLBACK edit_keys(HWND edit, UINT message, WPARAM w, LPARAM l) {
    const Dialog *d = (const Dialog *)GetWindowLongPtrW(GetParent(edit), DWLP_USER);
    // Halves of a pair come one by one; the pair is let through.
    const int types = message == WM_CHAR && w >= ' ' && w >> 11 != 0xd800 >> 11;
    if (types && !text_takes(d->entry, (uint32_t)w)) {
        MessageBeep(MB_OK);
        return 0;
    }
    return CallWindowProcW(d->edit_proc, edit, message, w, l);
}

static const wchar_t *ours(UiTextId id, wchar_t room[256]) {
    if (!MultiByteToWideChar(CP_UTF8, 0, ui_text(id), -1, room, 256)) room[0] = 0;
    return room;
}

// Places are in dialog units: a quarter of a letter's width, an eighth of its height.
static HWND add(HWND dialog, const wchar_t *kind, const wchar_t *text, DWORD style, RECT at, int id) {
    MapDialogRect(dialog, &at);
    HWND h = CreateWindowExW(0, kind, text, WS_CHILD | WS_VISIBLE | style, at.left, at.top, at.right - at.left, at.bottom - at.top, dialog, (HMENU)(intptr_t)id,
                             GetModuleHandleW(NULL), NULL);
    if (!h) rt_fatal("swkbd: the text entry window is not complete (error %lu)", GetLastError());
    SendMessageW(h, WM_SETFONT, (WPARAM)SendMessageW(dialog, WM_GETFONT, 0, 0), FALSE);
    return h;
}

enum { WIDTH = 256, HEIGHT = 84 };
static void fill(HWND dialog, Dialog *d) {
    const TextEntry *e = d->entry;
    wchar_t room[256];
    SetWindowTextW(dialog, ours(UI_SWKBD_TITLE, room));
    add(dialog, L"STATIC", e->prompt[0] ? (const wchar_t *)e->prompt : ours(UI_SWKBD_PROMPT, room), SS_NOPREFIX, (RECT){8, 8, WIDTH - 8, 28}, LABEL);
    HWND edit = add(dialog, L"EDIT", (const wchar_t *)e->text,
                    WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL | (e->secret ? ES_PASSWORD : 0) | (e->digits ? ES_NUMBER : 0), (RECT){8, 30, WIDTH - 8, 44}, EDIT);
    add(dialog, L"STATIC", ours(UI_SWKBD_PAD_HINT, room), SS_NOPREFIX, (RECT){8, 48, WIDTH - 8, 60}, LABEL);
    add(dialog, L"BUTTON", ours(UI_SWKBD_OK, room), WS_TABSTOP | BS_DEFPUSHBUTTON, (RECT){WIDTH - 124, 62, WIDTH - 68, 76}, IDOK);
    add(dialog, L"BUTTON", ours(UI_SWKBD_CANCEL, room), WS_TABSTOP, (RECT){WIDTH - 64, 62, WIDTH - 8, 76}, IDCANCEL);
    SendMessageW(dialog, DM_SETDEFID, IDOK, 0);
    SendMessageW(edit, EM_LIMITTEXT, (WPARAM)e->most, 0);
    SendMessageW(edit, EM_SETSEL, 0, -1);
    d->edit_proc = (WNDPROC)SetWindowLongPtrW(edit, GWLP_WNDPROC, (LONG_PTR)edit_keys);
    RECT game, own;
    HWND owner = GetWindow(dialog, GW_OWNER);
    if (owner && GetWindowRect(owner, &game) && GetWindowRect(dialog, &own))
        SetWindowPos(dialog, NULL, (game.left + game.right - own.right + own.left) / 2, (game.top + game.bottom - own.bottom + own.top) / 2, 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER);
    SetForegroundWindow(dialog);
    SetFocus(edit);
}

static void look_at_controller(HWND dialog, Dialog *d) {
    const char *test = cfg_get("TOTK_SWKBD_TEST");
    uint64_t down;
    int32_t stick[4];
    input_poll_ui(&down, &stick[0], &stick[1], &stick[2], &stick[3]);
    const uint64_t pressed = down & d->up;       // a button that was down when the window came does not count
    d->up = ~down;
    const int ok = test && *test ? strcmp(test, "cancel") != 0 : (pressed & (1ull << B_A | 1ull << B_PLUS)) != 0;
    if (ok || (test && *test) || pressed & 1ull << B_B) SendMessageW(dialog, WM_COMMAND, ok ? IDOK : IDCANCEL, 0);
}

static INT_PTR CALLBACK dialog_proc(HWND dialog, UINT message, WPARAM w, LPARAM l) {
    Dialog *d = (Dialog *)GetWindowLongPtrW(dialog, DWLP_USER);
    if (message == WM_INITDIALOG) {
        SetWindowLongPtrW(dialog, DWLP_USER, l);
        fill(dialog, (Dialog *)l);
        SetTimer(dialog, POLL, POLL_MS, NULL);
        return FALSE;                            // the focus is where it belongs
    }
    if (message == WM_TIMER) {
        look_at_controller(dialog, d);
        return TRUE;
    }
    if (message != WM_COMMAND || (LOWORD(w) != IDOK && LOWORD(w) != IDCANCEL)) return FALSE;
    if (LOWORD(w) == IDOK) {
        wchar_t text[2 * TEXT_MOST];
        text_put(d->entry, (const uint16_t *)text, (int)GetDlgItemTextW(dialog, EDIT, text, 2 * TEXT_MOST));
    }
    KillTimer(dialog, POLL);
    EndDialog(dialog, LOWORD(w));
    return TRUE;
}

int text_ask(TextEntry *e) {
    // A dialog without fields; behind the header no menu, the usual window class, no title, and the font of messages.
    struct { DLGTEMPLATE head; WORD menu, class, title, points; WCHAR font[LF_FACESIZE]; } form = {
        .head = {.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE | DS_MODALFRAME | DS_SETFONT | DS_NOIDLEMSG, .cx = WIDTH, .cy = HEIGHT}};
    _Static_assert(offsetof(__typeof__(form), menu) == 18, "the words follow the header directly");
    NONCLIENTMETRICSW look = {.cbSize = sizeof look};
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof look, &look, 0, 72);   // at 72 dots an inch, so in points
    form.points = (WORD)abs((int)look.lfMessageFont.lfHeight);
    memcpy(form.font, look.lfMessageFont.lfFaceName, sizeof form.font);
    Dialog d = {.entry = e};
    HWND game = gfx_window_handle();
    const INT_PTR button = DialogBoxIndirectParamW(GetModuleHandleW(NULL), &form.head, game, dialog_proc, (LPARAM)&d);
    if (button < 0) rt_fatal("swkbd: no text entry window (error %lu)", GetLastError());
    if (game) SetForegroundWindow(game);
    return button == IDOK;
}
