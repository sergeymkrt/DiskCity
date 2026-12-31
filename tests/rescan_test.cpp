// Обновление одной папки, пропущенные папки и выгрузка в таблицу.
#include "check.hpp"
#include "fake_disk.hpp"

#include <diskcity/csv.hpp>
#include <diskcity/history.hpp>

#include <sstream>

using namespace diskcity;

int main() {
    auto disk = std::make_shared<FakeDisk>();
    disk->folders[u"C:\\"] = {{.name = u"Игры", .directory = true}, {.name = u"Фото", .directory = true}, {.name = u"a.txt", .size = 7}};
    disk->folders[u"C:\\Игры"] = {{.name = u"гонки", .directory = true}, {.name = u"save", .size = 10}};
    disk->folders[u"C:\\Игры\\гонки"] = {{.name = u"data", .size = 100}, {.name = u"облако", .size = 0, .cloud = true}};
    disk->folders[u"C:\\Фото"] = {{.name = u"лето.jpg", .size = 50, .mtime = 1700000000}, {.name = u"зима.jpg", .size = 60}};
    const auto scan = [&](const char16_t* root, std::vector<std::u16string> skip = {}) {
        Scan s(root, disk, 4, std::move(skip));
        wait_for(s);
        const auto p = s.progress();
        auto t = s.take_tree();
        return std::pair(t ? std::move(*t) : Tree(), p);
    };
    auto [t, p] = scan(u"C:\\");
    check(t[0].size == 227 && t[0].file_count == 6, "whole disk");

    check(folder_at(t, u"c:\\игры\\ГОНКИ") != kNoNode && t.name(folder_at(t, u"C:\\Игры\\гонки")) == u"гонки", "folder by path");
    check(folder_at(t, u"C:\\") == 0 && folder_at(t, u"C:\\Игры\\") == folder_at(t, u"C:\\Игры"), "root and a slash at the end");
    check(folder_at(t, u"C:\\нет") == kNoNode && folder_at(t, u"D:\\Игры") == kNoNode && folder_at(t, u"C:\\a.txt") == kNoNode, "not a folder of this disk");
    Tree unix_tree(u"/home");
    const Entry two[] = {{.name = u"A", .directory = true}, {.name = u"a", .directory = true}};
    const NodeId u = unix_tree.add_children(0, two);
    unix_tree.finish();
    check(folder_at(unix_tree, u"/home/a") == u + 1 && folder_at(unix_tree, u"/homes") == kNoNode, "Linux tells letters apart");

    // Папка изменилась на диске, остальное тоже, но его не трогаем.
    disk->folders[u"C:\\Игры"] = {{.name = u"стратегия", .directory = true}, {.name = u"save", .size = 11}};
    disk->folders[u"C:\\Игры\\стратегия"] = {{.name = u"map", .size = 1000}};
    disk->folders[u"C:\\Фото"].clear();
    NodeId photo = folder_at(t, u"C:\\Фото");
    t.remove_file(t[photo].first_child);
    const Tree part = scan(u"C:\\Игры").first;
    const Tree next = with_folder(t, folder_at(t, u"C:\\Игры"), part);
    check(next[0].size == 1011 + 60 + 7 && next[0].file_count == 4, "new sizes add up");
    check(folder_at(next, u"C:\\Игры\\гонки") == kNoNode && next[folder_at(next, u"C:\\Игры\\стратегия")].size == 1000, "folder is taken from the new scan");
    photo = folder_at(next, u"C:\\Фото");
    check(next[photo].child_count == 1 && next[photo].size == 60, "removed file is not copied");
    check(with_folder(t, 0, scan(u"C:\\").first)[0].size == 1018, "the root can be refreshed too");
    bool order = true;
    for (NodeId i = 1; i < next.size(); ++i) order &= next[i].parent < i;
    check(order, "parents go before children");

    // Папки, в которые не заходить.
    const int reads = disk->reads;
    auto [s, sp] = scan(u"C:\\", {u"c:\\ИГРЫ", u"D:\\другое"});
    check(sp.skipped == 1 && s[0].size == 7 && disk->reads == reads + 2, "skipped folder is not even opened");
    check(s[folder_at(s, u"C:\\Игры")].skipped && left_out(s, 0).skipped == 1 && left_out(t, 0).cloud_files == 1, "and is counted");
    check(scan(u"C:\\Игры", {u"C:\\Игры"}).first[0].size == 1011, "asked for by name, it is scanned");
    check(with_folder(s, folder_at(s, u"C:\\Фото"), Tree(u"C:\\Фото"))[folder_at(s, u"C:\\Игры")].skipped, "mark survives a refresh");
    auto [all, ap] = scan(u"C:\\", {u"C:\\Игры", u"C:\\Фото"});
    check(ap.skipped == 2 && all[0].file_count == 1, "scan ends even if everything is skipped");
    constexpr std::uint64_t kMB = 1 << 20;
    disk->folders[u"C:\\Игры"] = {{.name = u"save", .size = 500 * kMB}};
    const Growth g = compare(scan(u"C:\\", {u"C:\\Игры"}).first, 0, take_snapshot(scan(u"C:\\").first, 5), 10 * kMB, 9);
    check(g.shrank.empty() && g.grew.empty(), "a skipped folder has not shrunk");

    Tree odd(u"C:\\");
    const Entry names[] = {{.name = u"=1+1;\"x\".txt", .size = 1536, .mtime = 1700000000}, {.name = u"папка", .directory = true}, {.name = u"пустая", .directory = true}};
    const NodeId o = odd.add_children(0, names);
    const Entry one[] = {{.name = u"f", .size = 3}};
    odd.add_children(o + 1, one);
    odd.finish();
    check(all_folders(odd, 0) == std::vector<NodeId>{o + 1}, "folders with something inside");
    std::ostringstream out;
    write_csv(out, odd, {o, o + 1});
    const std::string csv = out.str();
    check(csv.starts_with("\xEF\xBB\xBFПуть;") && csv.find("\r\n\"C:\\=1+1;\"\"x\"\".txt\";файл;1536;1,5 КБ;1;") != csv.npos &&
              csv.find("\"C:\\папка\";папка;3;3 Б;1;") != csv.npos, "quotes and separators are safe");
    return failures ? 1 : 0;
}
