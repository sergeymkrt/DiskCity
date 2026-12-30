// Что выросло с прошлого сканирования и как хранятся снимки.
#include "../app/demo.hpp"
#include "check.hpp"

#include <diskcity/history.hpp>

#include <chrono>
#include <fstream>
#include <random>

using namespace diskcity;
namespace fs = std::filesystem;

constexpr std::uint64_t kMB = 1 << 20;
struct Sizes {
    std::uint64_t games = 0, game = 0, photos = 0, small = 0, fresh = 0, files = 0;
    bool old_there = false, unread = false;
};

// Диск с папками: Игры\Гонки, Фото, сто мелких, иногда ещё «Новая» и «Старая».
Tree disk(const Sizes& s, NodeId* games = nullptr) {
    Tree t(u"C:\\");
    std::vector<std::u16string> names{u"Игры", u"Фото", u"Мелочь", u"Закрытая"};
    if (s.fresh) names.push_back(u"Новая");
    if (s.old_there) names.push_back(u"Старая");
    std::vector<Entry> top;
    for (const auto& n : names) top.push_back({.name = n, .directory = true});
    top.push_back({.name = u"pagefile.sys", .size = s.files});
    const NodeId a = t.add_children(0, top);
    if (games) *games = a;
    const Entry in[] = {{.name = u"Гонки", .directory = true}, {.name = u"save.dat", .size = s.games}};
    const NodeId g = t.add_children(a, in);
    const Entry game[] = {{.name = u"data", .size = s.game}};
    t.add_children(g, game);
    const Entry photo[] = {{.name = u"p", .size = s.photos}};
    t.add_children(a + 1, photo);
    std::vector<std::u16string> small;
    for (int i = 0; i < 100; ++i) small.push_back(u"м" + std::u16string(1, char16_t(u'а' + i)));
    std::vector<Entry> many;
    for (const auto& n : small) many.push_back({.name = n, .directory = true});
    const NodeId m = t.add_children(a + 2, many);
    const Entry bit[] = {{.name = u"f", .size = s.small}};
    for (int i = 0; i < 100; ++i) t.add_children(m + NodeId(i), bit);
    if (s.unread) t.mark_unread(a + 3);
    else t.add_children(a + 3, photo);
    NodeId next = a + 4;
    const Entry fresh[] = {{.name = u"n", .size = s.fresh}}, was[] = {{.name = u"o", .size = 700 * kMB}};
    if (s.fresh) t.add_children(next++, fresh);
    if (s.old_there) t.add_children(next, was);
    t.finish();
    return t;
}

int main() {
    const Tree before = disk({.games = 10 * kMB, .game = 500 * kMB, .photos = 300 * kMB, .small = 2 * kMB, .files = 100 * kMB, .old_there = true});
    NodeId games = 0;
    const Tree after = disk({.games = 11 * kMB, .game = 900 * kMB, .photos = 100 * kMB, .small = 5 * kMB, .fresh = 250 * kMB,
                             .files = 160 * kMB, .unread = true}, &games);
    const Snapshot old = take_snapshot(before, 1000);
    const Growth g = compare(after, 0, old, 10 * kMB, 50);
    check(g.since == 1000 && g.known && g.before == before[0].size && g.now == after[0].size, "totals");
    check(g.grew.size() == 4 && g.shrank.size() == 2, "every change is told once");
    check(after.name(g.grew[0].node) == u"Гонки" && g.grew[0].delta == std::int64_t(400 * kMB), "the deepest folder that grew");
    check(after.name(g.grew[1].node) == u"Мелочь" && g.grew[1].delta == std::int64_t(300 * kMB), "small changes add up in the parent");
    check(after.name(g.grew[2].node) == u"Новая" && g.grew[2].fresh, "new folder");
    check(g.grew[3].node == 0 && g.grew[3].delta == std::int64_t(61 * kMB), "own files, and crumbs from below; unread folder left out");
    check(g.shrank[0].gone == u"Старая" && g.shrank[0].node == 0 && g.shrank[0].delta == -std::int64_t(700 * kMB), "vanished folder");
    check(after.name(g.shrank[1].node) == u"Фото", "folder that shrank");

    const Growth inside = compare(after, games, old, 10 * kMB, 50);
    check(inside.known && inside.grew.size() == 1 && inside.before == 510 * kMB, "one folder of the disk");
    check(!compare(after, games + 4, old, 10 * kMB, 50).known && !compare(after, 0, {}, 1, 5).since, "nothing to compare with");
    check(compare(before, 0, old, 1, 50).grew.empty() && compare(before, 0, old, 1, 50).shrank.empty(), "same disk, no changes");

    const std::string bytes = pack(old);
    const auto again = unpack(bytes);
    check(again && pack(*again) == bytes && compare(after, 0, *again, 10 * kMB, 50).grew.size() == 4, "file survives a round trip");
    for (std::size_t n = 0; n < bytes.size(); ++n)
        if (unpack(std::string_view(bytes).substr(0, n))) check(false, "cut file is refused");
    std::mt19937 rng(7);
    for (int i = 0; i < 20000; ++i) { // испорченный файл не должен уронить программу
        std::string bad = bytes;
        for (int k = 0; k < 3; ++k) bad[rng() % bad.size()] = char(rng());
        if (const auto s = unpack(bad)) compare(after, 0, *s, kMB, 50);
    }

    using T = std::vector<std::int64_t>;
    constexpr std::int64_t kHour = 3600, kDay = 24 * kHour;
    check(best_time({}, 5) == 0 && best_time({kDay, 2 * kDay}, 2 * kDay + kHour) == kDay && best_time({kDay}, kDay + 5) == kDay, "what to compare with");
    check(worth_keeping({kDay, 2 * kDay, 2 * kDay + 1, 2 * kDay + 2}) == T{kDay, 2 * kDay, 2 * kDay + 2}, "scans in a row do not push out older ones");
    T kept;
    std::int64_t nearest = 60, farthest = 0; // сколько дней третьему по свежести
    for (int day = 1; day <= 200; ++day) {
        kept.push_back(day * kDay), kept = worth_keeping(kept);
        if (day > 30) nearest = std::min(nearest, day - kept[1] / kDay), farthest = std::max(farthest, day - kept[1] / kDay);
    }
    std::printf("третий снимок: от %lld до %lld дней\n", (long long)nearest, (long long)farthest);
    check(kept.size() == 4 && kept.front() == kDay && kept[2] == 199 * kDay && kept.back() == 200 * kDay && nearest >= 2 && farthest < 180, "old ones thin out");

    // Файлы: только в своей временной папке.
    const fs::path folder = fs::temp_directory_path() / ("diskcity-история-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const History h(folder);
    check(h.times(u"C:\\").empty() && !h.load(u"C:\\", 1000), "no snapshots yet");
    for (int day = 1; day <= 6; ++day) check(h.save(take_snapshot(before, day * kDay)), "saved");
    std::ofstream(folder / "чужой.txt") << "x";
    check(h.times(u"C:\\").size() == 4 && h.times(u"D:\\").empty(), "four per place");
    check(h.load(u"C:\\", 6 * kDay).has_value() && !h.load(u"D:\\", 6 * kDay), "load");
    std::ofstream(folder / fs::path(u"мусор.scan")) << "x";
    check(fs::exists(folder / "чужой.txt") && std::distance(fs::directory_iterator(folder), {}) == 6, "nothing else is touched");
    fs::remove_all(folder);

    const auto from = std::chrono::steady_clock::now();
    const Tree big = make_demo_tree(1000000, 1800000000);
    const auto ms = [](auto a) { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - a).count(); };
    std::printf("диск: %.0f мс\n", ms(from));
    auto start = std::chrono::steady_clock::now();
    const Snapshot s = take_snapshot(big, 5);
    std::printf("снимок: %.0f мс, папок %zu, файл %zu КБ\n", ms(start), s.folders.size(), pack(s).size() / 1024);
    start = std::chrono::steady_clock::now();
    compare(big, 0, s, 10 * kMB, 50);
    std::printf("сравнение: %.0f мс\n", ms(start));
    return failures ? 1 : 0;
}
