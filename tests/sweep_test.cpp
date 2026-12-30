// Очистка кэша на диске в памяти.
#include "check.hpp"
#include "fake_disk.hpp"

#include <diskcity/sweep.hpp>

#include <functional>

using namespace diskcity;
using R = TrashRefusal;
using S = TrashResult::State;

namespace {

struct FakeMover final : Mover {
    std::function<R(const std::u16string&, bool, std::uint64_t)> answer = [](const auto&, bool, auto) { return R::None; };
    std::vector<std::u16string> asked;
    bool lose = false;
    Moved move(const std::u16string& path, bool folder, std::uint64_t size) override {
        asked.push_back(path);
        const R r = answer(path, folder, size);
        return {{lose ? S::Lost : r == R::None ? S::Moved : S::Kept, r}, {}};
    }
};

FakeItem dir(const char16_t* name) { return {name, 0, true}; }
using Paths = std::vector<std::u16string>;

void fill(FakeDisk& d) {
    d.folders[u"C:\\k"] = {dir(u"a"), dir(u"b"), {u"f", 5, false, false, false, 100}};
    d.folders[u"C:\\k\\a"] = {{u"1", 10, false, false, false, 100}, dir(u"in")};
    d.folders[u"C:\\k\\a\\in"] = {{u"2", 20, false, false, false, 100}};
    d.folders[u"C:\\k\\b"] = {{u"3", 30, false, false, false, 100}, {u"4", 40, false, false, false, 900}};
}
SweepResult run(FakeDisk& d, FakeMover& m, SweepRules rules = {}) {
    SweepProgress p;
    return sweep({{u"C:\\k"}}, d, m, rules, p);
}

} // namespace

int main() {
    {
        FakeDisk d;
        FakeMover m;
        fill(d);
        const auto r = run(d, m);
        check(r.moved == Paths{u"C:\\k\\a", u"C:\\k\\b", u"C:\\k\\f"} && r.bytes == 105 && r.left == 0,
              "contents go folder by folder, the cache folder itself stays");
    }
    {
        FakeDisk d;
        FakeMover m;
        fill(d);
        m.answer = [](const auto& p, bool folder, auto) { return p == u"C:\\k\\a\\in\\2" || (folder && p.starts_with(u"C:\\k\\a")) ? R::Busy : R::None; };
        const auto r = run(d, m);
        check(r.moved == Paths{u"C:\\k\\a\\1", u"C:\\k\\b", u"C:\\k\\f"} && r.left == 1, "a busy file stays, its neighbours go");
    }
    {
        FakeDisk d;
        FakeMover m;
        fill(d);
        const auto r = run(d, m, {.newest = 500});
        check(r.moved == Paths{u"C:\\k\\a", u"C:\\k\\b\\3", u"C:\\k\\f"} && r.left == 1, "a fresh file stays");
        d.folders[u"C:\\k"] = {dir(u"new")};
        d.folders[u"C:\\k\\new"] = {};
        m.asked.clear();
        check(run(d, m, {.newest = 500}).moved.empty() && m.asked.empty(), "an empty folder may belong to a running program");
    }
    { // Ссылки, облако, закрытая папка и длинные пути.
        FakeDisk d;
        FakeMover m;
        fill(d);
        d.folders[u"C:\\k\\a\\in"].push_back({u"link", 0, true, true});
        d.folders[u"C:\\k\\b"][0].cloud = true;
        d.folders[u"C:\\k"].push_back(dir(u"closed"));
        d.errors[u"C:\\k\\closed"] = ListStatus::Denied;
        d.folders[u"C:\\k"].push_back(dir(u"long"));
        d.folders[u"C:\\k\\long"] = {{std::u16string(250, u'x'), 1}, {u"short", 1}};
        const auto r = run(d, m);
        check(r.moved == Paths{u"C:\\k\\a\\1", u"C:\\k\\a\\in\\2", u"C:\\k\\b\\4", u"C:\\k\\f", u"C:\\k\\long\\short"} && r.left == 3,
              "a folder with a link, a cloud file or a long path never goes as a whole");
        for (const auto& p : m.asked) check(p.size() < 260 && p.find(u"link") == p.npos, "and those are never even tried");
    }
    { // Папка больше корзины идёт по частям, полная корзина останавливает всё.
        FakeDisk d;
        FakeMover m;
        fill(d);
        std::uint64_t used = 0;
        m.answer = [&](const auto&, bool, std::uint64_t size) {
            if (used + size > 25) return R::BinFull;
            used += size;
            return R::None;
        };
        const auto r = run(d, m);
        check(r.moved == Paths{u"C:\\k\\a\\1"} && r.halt.refusal == R::BinFull, "a full bin stops the cleaning and says why");
        check(m.asked.back() == u"C:\\k\\a\\in\\2", "nothing is tried after that");
    }
    {
        FakeDisk d;
        FakeMover m;
        fill(d);
        m.lose = true;
        const auto r = run(d, m);
        check(r.lost && m.asked.size() == 1, "if Windows bypasses the bin, cleaning stops at once");
    }
    {
        FakeDisk d;
        FakeMover m;
        fill(d);
        SweepProgress p;
        m.answer = [&](const auto&, bool, auto) { return p.stop = true, R::None; };
        const auto r = sweep({{u"C:\\k"}, {u"C:\\k\\f", false, 5}}, d, m, {}, p);
        check(r.stopped && r.moved.size() == 1 && p.bytes == 30, "stop works between items");
    }
    {
        FakeDisk d;
        FakeMover m;
        d.errors[u"C:\\k"] = ListStatus::Link;
        check(run(d, m).moved.empty() && m.asked.empty(), "a cache replaced by a link is not entered");
    }
    {
        Tree t(u"C:\\");
        const Entry top[] = {{.name = u"k", .directory = true}, {.name = u"x", .size = 1}};
        const NodeId a = t.add_children(0, top);
        const Entry in[] = {{.name = u"d", .directory = true}, {.name = u"f", .size = 4}};
        const NodeId b = t.add_children(a, in);
        const Entry deep[] = {{.name = u"1", .size = 2}, {.name = u"2", .size = 3}};
        t.add_children(b, deep);
        t.finish();
        check(nodes_at(t, {u"C:\\k\\d", u"C:\\k\\f", u"C:\\k\\new", u"D:\\x", u"C:\\"}) == std::vector<NodeId>{b, b + 1}, "moved paths are found in the tree");
        check(t.remove_all(b) == 2 && t[a].size == 4 && t[0].file_count == 2 && t.remove_all(b) == 0, "a folder leaves the tree with its files");
        check(t.remove_all(b + 1) == 1 && t[a].size == 0, "a single file too");
    }
    check(!can_sweep(JunkKind::Installers) && !can_sweep(JunkKind::Bin) && !can_sweep(JunkKind::Updates) && can_sweep(JunkKind::Temp), "what is offered");
    return failures;
}
