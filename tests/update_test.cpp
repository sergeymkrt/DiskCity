// Правила обновления: что считается новой версией и какому описанию верим.
#include "check.hpp"

#include <diskcity/update.hpp>

using namespace diskcity;

int main() {
    check(newer("0.0.45", "0.0.9") && newer("0.1.0", "0.0.99") && newer("1.0.0", "0.9.9"), "numbers, not letters");
    check(!newer("0.0.45", "0.0.45") && !newer("0.0.44", "0.0.45"), "same and older are not updates");
    for (const char* bad : {"", "1", "1.2", "1.2.3.4", "1.2.", "v1.2.3", "1.2.3 ", "1.2.-3", "1.2.3/../x", "1.2.99999999999"})
        check(!parse_version(bad) && !newer(bad, "0.0.1"), bad);

    const std::string hash(64, 'a');
    const auto u = parse_update("version=0.0.45\r\nsize=33000000\r\nsha256=" + hash + "\r\nfuture=1\r\n");
    check(u && u->version == "0.0.45" && u->size == 33000000 && u->sha256 == hash, "manifest");
    check(!parse_update("") && !parse_update("<html>Not Found</html>"), "not a manifest");
    check(!parse_update("version=0.0.45\nsize=1\nsha256=" + std::string(63, 'a')), "short hash");
    check(!parse_update("version=0.0.45\nsize=1\nsha256=" + std::string(64, 'Z')), "wrong hash letters");
    check(!parse_update("version=../../x\nsize=1\nsha256=" + hash), "version is not a path");
    check(!parse_update("version=0.0.45\nsha256=" + hash), "size is required");
    check(!parse_update("version=0.0.45\nsize=99999999999\nsha256=" + hash), "too big");

    check(parse_settings("").auto_update && parse_settings("auto_update=0\n").explorer_menu, "updates are on by default");
    const Settings s = parse_settings(format_settings({false, false, "0.0.45", {"D:\\Архив = старое", "/a\nskip=/b", "C:\\x"}, {}}));
    check(!s.auto_update && !s.explorer_menu && s.tried == "0.0.45", "settings survive a round trip");
    check(s.skip == std::vector<std::string>{"D:\\Архив = старое", "C:\\x"}, "skipped folders survive too");
    Settings look;
    look.colors = 2, look.highlight = false, look.labels = false;
    for (int i = 0; i < 12; ++i) remember_place(look, "C:\\" + std::to_string(i));
    remember_place(look, "C:\\8");
    const Settings again = parse_settings(format_settings(look));
    check(again.colors == 2 && !again.highlight && !again.labels, "the look is remembered");
    check(again.recent.size() == kRecentPlaces && again.recent[0] == "C:\\8" && again.recent[1] == "C:\\11" && again.recent[7] == "C:\\4",
          "recent places: the last one first, no repeats");
    check(parse_settings("colors=7\n").colors == 0 && parse_settings("").highlight, "odd values fall back");
    return failures ? 1 : 0;
}
