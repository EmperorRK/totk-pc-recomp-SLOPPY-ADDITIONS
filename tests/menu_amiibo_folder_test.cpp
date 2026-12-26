// The Amiibo page's folder (ui/amiibo_page.cpp) without its drawing, which menu_parts_test.py cuts out: what is listed and in
// which order, going in and out, a missing folder, and what is written to the settings. The files are empty.
#include "amiibo_functions.cpp"

#include <fstream>

#include "menu_parts_check.h"

static std::string g_saved;   // the values cfg_set got, each followed by '|'
extern "C" {
void cfg_set(const char *key, const char *value) { CHECK(!strcmp(key, "TOTK_AMIIBO_DIR")); g_saved += value + std::string("|"); }
bool amiibo_scan_and_tap(const char *path) { return strstr(path, "Zelda") != nullptr; }
void plat_mutex_lock(PlatMutex *) {}
void plat_mutex_unlock(PlatMutex *) {}
void folder_pick(const char *, FolderPickDone, void *) {}
}

static std::string listed(void) {
    std::string out;
    for (const Listed &e : g_entries) out += e.name + (e.is_dir ? "/ " : " ");
    return out;
}
static std::string collected(void) {
    std::vector<std::string> names;
    amiibo_collect_filenames([](void *to, const char *name) { ((std::vector<std::string> *)to)->push_back(name); }, &names);
    std::sort(names.begin(), names.end());
    std::string out;
    for (const std::string &n : names) out += n + " ";
    return out;
}

int main(int, char **argv) {
    const fs::path root = fs::absolute(argv[1]);
    fs::remove_all(root);
    fs::create_directories(root / "tags" / "Zelda.bin");   // a folder, whatever its name says
    fs::create_directories(root / "tags" / "more");
    for (const char *name : {"b.bin", "a.NFC", "Link.Bin", "note.txt", "bin", "c.bin.bak"}) std::ofstream(root / "tags" / name).put('x');
    std::ofstream(root / "tags" / "more" / "Zelda.nfc").put('x');
    const std::string tags = (root / "tags").string();

    g_current_dir = tags;
    CHECK(!amiibo_check_font_rebuild());
    refresh_dir();
    SAME(listed(), "../ Zelda.bin/ more/ Link.Bin a.NFC b.bin ");
    CHECK(amiibo_check_font_rebuild() && !amiibo_check_font_rebuild());
    SAME(collected(), "Link.Bin a.NFC b.bin ");
    SAME(g_saved, "");   // looking writes nothing

    g_chosen = 3;
    enter({"more", true});
    SAME(listed(), "../ Zelda.nfc ");
    SAME(g_current_dir, (root / "tags" / "more").string());
    SAME(g_saved, g_current_dir + "|");
    CHECK(g_chosen == -1);
    tap({"Zelda.nfc", false});
    CHECK(g_last.text == UI_MENU_AMIIBO_TAPPED && g_last.name == "Zelda.nfc");
    tap({"other.bin", false});
    CHECK(g_last.text == UI_MENU_AMIIBO_LOAD_FAILED && g_last.name == "other.bin");
    enter({"..", true});
    SAME(g_current_dir, tags);
    CHECK(g_last.text == UI_MENU_AMIIBO_LOAD_FAILED);   // still the last thing that happened

    go_to_folder((root / "gone").string());
    CHECK(g_entries.empty() && folder_missing() && g_last.name == g_current_dir);
    SAME(collected(), "");
    amiibo_check_font_rebuild();
    go_to_folder((root / "tags" / "b.bin").string());   // a file is no folder
    CHECK(g_entries.empty() && folder_missing() && !amiibo_check_font_rebuild());
    go_to_folder(tags);
    CHECK(g_entries.size() == 6 && g_last.text == UI_MENU_AMIIBO_READY);

    // At the top there is no way up, and a relative path has its own top.
    CHECK(above(root.root_path()).empty() && above("amiibo").empty());
    SAME(above("./amiibo").string(), ".");

    // The system's window: closed without a choice it changes nothing, and an answer counts once.
    g_dialog.open = true;
    CHECK(dialog_poll());
    dialog_answer(nullptr, nullptr);
    CHECK(!dialog_poll() && g_current_dir == tags);
    open_dialog();
    dialog_answer((root / "tags" / "more").string().c_str(), nullptr);
    g_saved.clear();
    CHECK(!dialog_poll() && g_entries.size() == 2 && !dialog_poll());
    SAME(g_saved, (root / "tags" / "more").string() + "|");

    // Before the page was opened the font asks for the folder every install has.
    fs::current_path(root);
    fs::create_directories("amiibo");
    std::ofstream("amiibo/first.bin").put('x');
    g_current_dir.clear();
    SAME(collected(), "first.bin ");
    fs::current_path(root.parent_path());
    return checked();
}
