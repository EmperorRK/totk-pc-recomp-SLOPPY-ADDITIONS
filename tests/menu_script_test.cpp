// Reading TOTK_MENU_TEST and TOTK_MENU_TEST_SET (ui/menu_script.h).
#include "ui/menu_script.h"

#include "menu_parts_check.h"

static std::string all(const char *changes) {   // "<picture> <key>=<value>|..." of a script, each as soon as it is due
    MenuScript s;
    s.read(nullptr, changes);
    std::string out;
    for (uint64_t frame = 0; frame < 2000; frame++)
        while (s.due(frame)) {
            const TestSet &c = s.take();
            out += std::to_string(frame) + " " + c.key + "=" + c.value + "|";
        }
    return out;
}

int main(void) {
    MenuScript s;
    s.read(nullptr, nullptr);
    CHECK(s.at == 0 && s.per_page == 30 && s.page == -1 && !s.changes() && !s.due(~0ull));
    s.read("120", nullptr);
    CHECK(s.at == 120 && s.per_page == 30);
    s.read("7:5", nullptr);
    CHECK(s.at == 7 && s.per_page == 5);
    MenuScript odd;
    odd.read("9:0", nullptr);
    CHECK(odd.at == 9 && odd.per_page == 30);   // a page has to last
    odd.read("x:4", nullptr);
    CHECK(odd.at == 9 && odd.per_page == 4);

    s.opened = 100, s.page = 0;   // five pictures a page
    CHECK(!s.page_ends(104) && s.page_ends(105));
    s.page = 2;
    CHECK(!s.page_ends(114) && s.page_ends(115));
    s.page = -1;
    CHECK(!s.page_ends(1000));

    SAME(all("5:VSYNC=1"), "5 TOTK_VSYNC=1|");
    SAME(all("5:TOTK_VSYNC=1,SAVE=1;9:LANG=de"), "5 TOTK_VSYNC=1|5 TOTK_SAVE=1|9 TOTK_LANG=de|");
    SAME(all("5:A=x=y,B="), "5 TOTK_A=x=y|5 TOTK_B=|");
    SAME(all("5:A,B=2,,C=3;;6:D=4"), "5 TOTK_B=2|5 TOTK_C=3|6 TOTK_D=4|");
    SAME(all("9:A=1;5:B=2"), "9 TOTK_A=1|9 TOTK_B=2|");   // never before the group in front of it
    SAME(all("5:A=1;b:B=2;7:C=3"), "5 TOTK_A=1|");         // the script ends at a group that cannot be read
    SAME(all("5:A=1;B=2"), "5 TOTK_A=1|");
    const std::string lengthy(300, 'v');
    SAME(all(("5:A=" + lengthy).c_str()), "5 TOTK_A=" + lengthy + "|");
    std::string many;
    for (int i = 0; i < 100; i++) many += "3:K" + std::to_string(i) + "=1;";
    MenuScript m;
    m.read(nullptr, many.c_str());
    CHECK(m.changes() == 100);
    return checked();
}
