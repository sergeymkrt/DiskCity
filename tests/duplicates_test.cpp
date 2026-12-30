// Поиск одинаковых файлов на выдуманном диске: ошибки чтения и подмену файла на
// настоящем не подстроить.
#include "check.hpp"

#include <diskcity/duplicates.hpp>

#include <cstring>
#include <functional>
#include <map>

using namespace diskcity;

namespace {

struct Item {
    std::string text;
    std::uint64_t id = 0, written = 1;
    bool closed = false;
    std::size_t bad_from = std::string::npos; // дальше не читается
};

class Disk final : public FileReader {
public:
    std::map<std::u16string, Item> items;
    std::function<void(const std::u16string&, std::uint64_t)> on_read = [](const auto&, auto) {};
    int opened = 0;
    std::uint64_t bytes = 0;

    struct File final : OpenFile {
        File(Disk& d, std::u16string p) : disk(d), path(std::move(p)) {}
        Disk& disk;
        std::u16string path;
        bool info(FileInfo& out) const override {
            const Item& i = disk.items.at(path);
            out = {i.text.size(), i.written, 1, {}};
            std::memcpy(out.id.data(), &i.id, sizeof i.id);
            return true;
        }
        bool read(std::uint64_t from, std::span<std::byte> out) override {
            disk.on_read(path, from);
            const Item& i = disk.items.at(path);
            if (from + out.size() > i.text.size() || from + out.size() > i.bad_from) return false;
            std::memcpy(out.data(), i.text.data() + from, out.size());
            disk.bytes += out.size();
            return true;
        }
    };
    std::unique_ptr<OpenFile> open(const std::u16string& path) override {
        ++opened;
        const auto it = items.find(path);
        return it == items.end() || it->second.closed ? nullptr : std::make_unique<File>(*this, path);
    }
    void add(const std::u16string& path, std::string text) { items[path] = {std::move(text), items.size() + 1}; }
};

std::vector<Candidate> all(const Disk& d) {
    std::vector<Candidate> out;
    for (const auto& [path, i] : d.items) out.push_back({NodeId(out.size()), path, 1000}); // дерево знает место, а не длину
    return out;
}

Duplicates look(Disk& d) {
    DuplicateProgress p;
    const auto c = all(d);
    Duplicates r = find_duplicates(c, d, p);
    check(p.done == p.total || !r.finished, "progress reaches the end");
    return r;
}

std::string big(char middle, std::size_t size = 9 << 20) {
    std::string s(size, 'a');
    s[size / 2] = middle;
    return s;
}

} // namespace

int main() {
    { // Два вида копий, одиночка и файл другой длины.
        Disk d;
        d.add(u"a", big('1')), d.add(u"b", big('2')), d.add(u"c", big('1')), d.add(u"d", big('2'));
        d.add(u"e", big('1')), d.add(u"f", big('3')), d.add(u"g", big('1') + "x");
        const Duplicates r = look(d);
        check(r.finished && r.groups.size() == 2 && r.unread == 0, "two sets of copies");
        check(r.groups[0].copies.size() == 3 && r.groups[0].copies[2].node == 4 && r.groups[1].copies.size() == 2,
              "the set that wastes more comes first");
        check(r.extra() == 3000 && r.group_of(3) == &r.groups[1] && !r.group_of(5), "extra space and lookup");
    }
    { // Второе имя того же файла копией не считается.
        Disk d;
        d.add(u"a", big('1')), d.add(u"b", big('1'));
        d.items[u"b"].id = d.items[u"a"].id;
        check(look(d).groups.empty(), "a hard link is not a copy");
        d.add(u"c", big('1'));
        check(look(d).groups.at(0).copies.size() == 2, "but a real copy of it is");
    }
    { // Закрытый и сбойный файлы не мешают остальным.
        Disk d;
        for (const char16_t* n : {u"a", u"b", u"c", u"d"}) d.add(n, big('1'));
        d.items[u"a"].bad_from = 5 << 20;
        d.items[u"b"].closed = true;
        const Duplicates r = look(d);
        check(r.unread >= 1 && r.groups.size() <= 1, "unreadable files are counted");
        for (const auto& g : r.groups)
            for (const auto& c : g.copies) check(c.node == 2 || c.node == 3, "and never called copies");
    }
    { // Первый файл сломан в середине, а остальные всё равно находят друг друга.
        Disk d;
        for (const char16_t* n : {u"a", u"b", u"c"}) d.add(n, big('1', 20 << 20));
        d.on_read = [&](const std::u16string& p, std::uint64_t at) {
            if (p == u"a" && at == 8 << 20) d.items[u"a"].bad_from = 0;
        };
        const Duplicates r = look(d);
        check(r.groups.size() == 1 && r.groups[0].copies.size() == 2 && r.groups[0].copies[0].node == 1, "a broken first file is dropped");
        check(r.unread == 1, "and counted once");
    }
    { // Файл меняется, пока мы его читаем.
        Disk d;
        d.add(u"a", big('1')), d.add(u"b", big('1'));
        d.on_read = [&](const std::u16string& p, std::uint64_t at) {
            if (p == u"b" && at == 8 << 20) d.items[u"b"].written = 2;
        };
        check(look(d).groups.empty(), "a file that changes while being read is not a copy");
    }
    { // Различие в первом куске: дальше не читаем.
        Disk d;
        std::string x(64 << 20, 'a'), y = x;
        x[200000] = 'x';
        d.add(u"a", x), d.add(u"b", y);
        check(look(d).groups.empty() && d.bytes < 10u << 20, "different files are told apart early");
    }
    { // Остановка.
        Disk d;
        d.add(u"a", big('1')), d.add(u"b", big('1'));
        DuplicateProgress p;
        d.on_read = [&](const std::u16string&, std::uint64_t at) { p.stop = p.stop || at == 4 << 20; };
        const Duplicates r = find_duplicates(all(d), d, p);
        check(!r.finished && r.groups.empty(), "stopping never leaves half-compared copies");
    }
    { // Пустые и крошечные.
        Disk d;
        d.add(u"a", ""), d.add(u"b", ""), d.add(u"c", "xy"), d.add(u"d", "xy");
        check(look(d).groups.size() == 1, "empty files are not copies, tiny ones are");
    }
    { // Кого вообще сравниваем.
        Tree t(u"C:\\");
        const Entry top[] = {{.name = u"Windows", .directory = true}, {.name = u"steamapps", .directory = true},
                             {.name = u"$Recycle.Bin", .directory = true}, {.name = u"дом", .directory = true},
                             {.name = u"x", .size = 50}, {.name = u"y", .size = 5}, {.name = u"z", .size = 5},
                             {.name = u"cloud", .size = 50, .cloud = true}};
        const NodeId a = t.add_children(0, top);
        const Entry in[] = {{.name = u"x", .size = 50}, {.name = u"w", .size = 60}};
        for (NodeId i = 0; i < 4; ++i) t.add_children(a + i, in);
        t.finish();
        const NodeId system[] = {a};
        const auto c = duplicate_candidates(t, 0, system, 10);
        check(c.size() == 2 && c[0].node == a + 4 && t.name(c[1].node) == u"x" && c[1].path == u"C:\\дом\\x",
              "system folders, games, the bin, the cloud and small files are skipped");
        check(duplicate_candidates(t, a, system, 1).empty(), "nothing is searched inside a system folder");
        Duplicates d;
        d.groups = {{50, {{a + 4, {}}, {c[1].node, {}}}}, {5, {{a + 5, {}}, {a + 6, {}}}}};
        t.remove_file(a + 4);
        d.drop_removed(t);
        check(d.groups.size() == 1 && d.groups[0].size == 5, "after a deletion the last copy is not a duplicate any more");
    }
    return failures;
}
