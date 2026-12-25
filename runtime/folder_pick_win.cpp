// folder_pick.h with the dialogs of the Windows shell. Each runs on a thread of its own, so the game goes on drawing the
// menu behind it; it belongs to the game's window, which takes no clicks meanwhile.
#include <windows.h>
#include <shobjidl.h>

#include <memory>
#include <string>

extern "C" {
#include "folder_pick.h"
#include "host.h"
#include "input_win.h"
#include "platform/platform.h"
}

namespace {

struct Request {
    std::string start, name, patterns;   // no patterns: a folder is wanted
    FolderPickDone done;
    void *ctx;
};

// A COM interface, released at the end of its block
template <class T> struct Com {
    T *p = nullptr;
    ~Com() { if (p) p->Release(); }
    T *operator->() const { return p; }
};

std::wstring wide(const std::string &s) {
    std::wstring w(s.size(), 0);   // UTF-16 never has more units than UTF-8 has bytes
    w.resize((size_t)MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], (int)w.size()));
    return w;
}

std::string narrow(const wchar_t *w) {
    std::string s(3 * wcslen(w), 0);   // nor UTF-8 more than three bytes for a unit
    s.resize((size_t)WideCharToMultiByte(CP_UTF8, 0, w, (int)wcslen(w), &s[0], (int)s.size(), nullptr, nullptr));
    return s;
}

// "zip;7z" as the dialog wants it: "*.zip;*.7z"
std::wstring filter(const std::string &patterns) {
    std::string out;
    for (size_t from = 0, to; from < patterns.size(); from = to + 1) {
        to = patterns.find(';', from);
        if (to == std::string::npos) to = patterns.size();
        if (to > from) out += (out.empty() ? "*." : ";*.") + patterns.substr(from, to - from);
    }
    return wide(out);
}

// Opens the dialog at a folder that exists; at any other the shell keeps to the last one used
void open_at(IFileOpenDialog *dialog, const std::string &start) {
    char full[PLAT_PATH_MAX];
    Com<IShellItem> folder;
    if (start.empty() || !plat_full_path(start.c_str(), full, sizeof full)) return;
    std::wstring path = wide(full);
    for (wchar_t &c : path)
        if (c == L'/') c = L'\\';   // the shell takes no other
    if (SUCCEEDED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&folder.p)))) dialog->SetFolder(folder.p);
}

HRESULT ask(const Request &r, std::string &chosen) {
    Com<IFileOpenDialog> dialog;
    HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog.p));
    if (FAILED(hr)) return hr;
    FILEOPENDIALOGOPTIONS options = 0;
    dialog->GetOptions(&options);
    options |= FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST;
    dialog->SetOptions(options | (r.patterns.empty() ? FOS_PICKFOLDERS : FOS_FILEMUSTEXIST));
    if (!r.patterns.empty()) {
        std::wstring name = wide(r.name), spec = filter(r.patterns);
        COMDLG_FILTERSPEC type = {name.c_str(), spec.c_str()};
        dialog->SetFileTypes(1, &type);
    }
    open_at(dialog.p, r.start);
    Com<IShellItem> item;
    wchar_t *path = nullptr;
    if (FAILED(hr = dialog->Show(gfx_window_handle())) || FAILED(hr = dialog->GetResult(&item.p)) ||
        FAILED(hr = item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
        return hr;
    chosen = narrow(path);
    CoTaskMemFree(path);
    return S_OK;
}

void dialog_thread(void *arg) {
    std::unique_ptr<Request> r((Request *)arg);
    std::string chosen;
    HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    HRESULT hr = ask(*r, chosen);
    if (FAILED(hr) && hr != HRESULT_FROM_WIN32(ERROR_CANCELLED))
        rt_log("folder_pick: the folder dialog failed (0x%08lx)", (unsigned long)hr);
    r->done(chosen.empty() ? nullptr : chosen.c_str(), r->ctx);
    if (SUCCEEDED(com)) CoUninitialize();
}

void begin(Request *r, const char *thread) {
    if (plat_thread_spawn(dialog_thread, r, thread, 0)) return;
    rt_log("folder_pick: cannot start the dialog thread");
    r->done(nullptr, r->ctx);
    delete r;
}

std::string text(const char *s) { return s ? s : ""; }

}   // namespace

extern "C" void folder_pick(const char *start, FolderPickDone done, void *ctx) {
    begin(new Request{text(start), "", "", done, ctx}, "folder dialog");
}

extern "C" void file_pick(const char *start, const char *name, const char *patterns, FolderPickDone done, void *ctx) {
    begin(new Request{text(start), text(name), patterns && *patterns ? patterns : "*", done, ctx}, "file dialog");
}
