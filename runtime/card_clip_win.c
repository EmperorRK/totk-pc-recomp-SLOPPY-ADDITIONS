// card_clip.h with Win32: CF_HDROP both ways, and CF_DIB for a copied picture.
#include "card_clip.h"

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <stdlib.h>
#include <string.h>

enum { SIDE_MAX = 8192 };

int card_clip_put(const char *path) {
    wchar_t rel[1024], full[1024];
    if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, rel, 1024)) return 0;
    DWORD n = GetFullPathNameW(rel, 1024, full, NULL);
    if (!n || n >= 1024 || GetFileAttributesW(full) == INVALID_FILE_ATTRIBUTES) return 0;
    // the file names follow the header, each with its NUL, and one more ends the list
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(DROPFILES) + (n + 2) * sizeof(wchar_t));
    if (!mem) return 0;
    DROPFILES *d = GlobalLock(mem);
    d->pFiles = sizeof *d, d->fWide = TRUE;
    memcpy((uint8_t *)d + sizeof *d, full, n * sizeof(wchar_t));
    GlobalUnlock(mem);
    // As plat_clipboard_set: a message-only window owns the clipboard for the call
    HWND owner = CreateWindowExW(0, L"STATIC", NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, NULL, NULL);
    int ok = 0;
    if (OpenClipboard(owner)) {
        ok = EmptyClipboard() && SetClipboardData(CF_HDROP, mem) != NULL;
        CloseClipboard();
    }
    if (owner) DestroyWindow(owner);
    if (!ok) GlobalFree(mem);
    return ok;
}

int card_clip_file(char *path, size_t cap) {
    int ok = 0;
    if (!IsClipboardFormatAvailable(CF_HDROP) || !OpenClipboard(NULL)) return 0;
    HDROP drop = GetClipboardData(CF_HDROP);
    wchar_t w[1024];
    if (drop && DragQueryFileW(drop, 0, w, 1024)) ok = WideCharToMultiByte(CP_UTF8, 0, w, -1, path, (int)cap, NULL, NULL) > 0;
    CloseClipboard();
    return ok;
}

// A channel's bits under mask as 0..255
static uint8_t channel(uint32_t v, uint32_t mask) {
    if (!mask) return 0;
    int low = __builtin_ctz(mask);
    return (uint8_t)((uint64_t)((v & mask) >> low) * 255 / (mask >> low));
}

static uint8_t *from_dib(const uint8_t *dib, size_t size, int *w, int *h) {
    BITMAPINFOHEADER b;
    if (size < sizeof b) return NULL;
    memcpy(&b, dib, sizeof b);
    const int rows = b.biHeight < 0 ? -b.biHeight : b.biHeight, bytes = b.biBitCount / 8;
    if (b.biSize < sizeof b || b.biSize > size || b.biWidth < 1 || b.biWidth > SIDE_MAX || b.biHeight < -SIDE_MAX ||
        b.biHeight > SIDE_MAX || rows < 1 || (b.biBitCount != 24 && b.biBitCount != 32) ||
        (b.biCompression != BI_RGB && b.biCompression != BI_BITFIELDS)) return NULL;
    uint32_t mask[3] = {0xff0000, 0xff00, 0xff};
    size_t at = b.biSize;
    if (b.biCompression == BI_BITFIELDS) {   // behind the plain header, inside the longer ones
        if (sizeof b + sizeof mask > size) return NULL;
        memcpy(mask, dib + sizeof b, sizeof mask);
        if (b.biSize == sizeof b) at += sizeof mask;
    }
    at += (size_t)(b.biClrUsed <= 256 ? b.biClrUsed : 0) * 4;
    const size_t pitch = ((size_t)b.biWidth * b.biBitCount + 31) / 32 * 4;
    if (at > size || pitch * (size_t)rows > size - at) return NULL;
    uint8_t *out = malloc((size_t)b.biWidth * (size_t)rows * 4);
    if (!out) return NULL;
    for (int y = 0; y < rows; y++) {
        const uint8_t *in = dib + at + pitch * (size_t)(b.biHeight < 0 ? y : rows - 1 - y);
        uint8_t *to = out + (size_t)y * (size_t)b.biWidth * 4;
        for (int x = 0; x < b.biWidth; x++, in += bytes, to += 4) {
            uint32_t v = in[0] | (uint32_t)in[1] << 8 | (uint32_t)in[2] << 16 | (bytes == 4 ? (uint32_t)in[3] << 24 : 0);
            for (int k = 0; k < 3; k++) to[k] = channel(v, mask[k]);
            to[3] = 255;
        }
    }
    *w = b.biWidth, *h = rows;
    return out;
}

uint8_t *card_clip_picture(int *w, int *h) {
    uint8_t *out = NULL;
    if (!IsClipboardFormatAvailable(CF_DIB) || !OpenClipboard(NULL)) return NULL;
    HGLOBAL mem = GetClipboardData(CF_DIB);
    const uint8_t *dib = mem ? GlobalLock(mem) : NULL;
    if (dib) {
        out = from_dib(dib, GlobalSize(mem), w, h);
        GlobalUnlock(mem);
    }
    CloseClipboard();
    return out;
}
