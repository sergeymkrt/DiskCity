#include "check.hpp"

#include <diskcity/layout.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <random>
#include <string>

using namespace diskcity;

static std::u16string num(std::size_t n) {
    std::u16string s;
    for (char c : std::to_string(n)) s += char16_t(c);
    return s;
}

// Случайный диск: размеры от байтов до гигабайтов, вложенные папки.
// shuffle меняет порядок записей, как это делают потоки сканера.
static Tree random_tree(std::size_t files, std::size_t folders, unsigned shuffle = 0) {
    struct Item { std::u16string name; std::uint64_t size; int folder; };
    std::mt19937_64 rng(42);
    std::vector<std::vector<Item>> dirs(folders);
    for (std::size_t i = 1; i < folders; ++i)
        dirs[i < 20 ? 0 : rng() % i].push_back({u"d" + num(i), 0, int(i)});
    std::lognormal_distribution<double> size(9, 3);
    for (std::size_t i = 0; i < files; ++i)
        dirs[rng() % folders].push_back({u"f" + num(i), i % 50 ? std::uint64_t(size(rng)) : 0, -1});

    Tree t(u"C:\\");
    std::vector<std::pair<NodeId, int>> queue{{0, 0}};
    std::mt19937 order(shuffle);
    while (!queue.empty()) {
        const std::size_t pick = shuffle ? order() % queue.size() : queue.size() - 1;
        const auto [id, dir] = queue[pick];
        queue.erase(queue.begin() + std::ptrdiff_t(pick));
        auto& list = dirs[std::size_t(dir)];
        if (shuffle) std::shuffle(list.begin(), list.end(), order);
        std::vector<Entry> entries;
        for (const Item& i : list) entries.push_back({i.name, i.size, 0, i.folder >= 0});
        const NodeId first = t.add_children(id, entries);
        for (std::size_t i = 0; i < list.size(); ++i)
            if (list[i].folder >= 0) queue.push_back({NodeId(first + i), list[i].folder});
    }
    t.finish();
    return t;
}

static bool inside(float x0, float z0, float x1, float z1, const District& d) {
    const float e = 1e-3f;
    return x0 >= d.x0 - e && z0 >= d.z0 - e && x1 <= d.x1 + e && z1 <= d.z1 + e;
}

struct Box { float x0, z0, x1, z1; };
static Box box(const Building& b) {
    return {b.x - b.width / 2, b.z - b.depth / 2, b.x + b.width / 2, b.z + b.depth / 2};
}

static std::size_t overlaps(const std::vector<Box>& v, float e) {
    std::size_t n = 0;
    for (std::size_t i = 0; i < v.size(); ++i)
        for (std::size_t j = i + 1; j < v.size(); ++j)
            n += v[i].x0 < v[j].x1 - e && v[j].x0 < v[i].x1 - e &&
                 v[i].z0 < v[j].z1 - e && v[j].z0 < v[i].z1 - e;
    return n;
}

using Place = std::tuple<float, float, float, float>;
static std::map<std::u16string, Place> places(const Tree& t, const City& c) {
    std::map<std::u16string, Place> m;
    for (const Building& b : c.buildings)
        m[t.path(b.node) + (b.group ? u"|" : u"")] = {b.x, b.z, b.width, b.depth};
    return m;
}

static void geometry(const Tree& t, const City& c, const char* name) {
    std::printf("-- %s: %zu buildings, %zu districts, group below %llu\n", name, c.buildings.size(),
                c.districts.size(), (unsigned long long)c.group_below);
    bool volume = true, home = true, positive = true;
    std::uint64_t size = 0, files = 0;
    double worst = 1;
    std::vector<std::vector<Box>> content(c.districts.size());
    std::vector<Box> all;
    for (const Building& b : c.buildings) {
        const double v = double(b.width) * b.depth * b.height;
        volume = volume && std::fabs(v / (double(b.size) * c.volume_per_byte) - 1) < 1e-3;
        positive = positive && b.width > 0 && b.depth > 0 && b.height > 0;
        const Box r = box(b);
        home = home && inside(r.x0, r.z0, r.x1, r.z1, c.districts[b.district]);
        content[b.district].push_back(r);
        all.push_back(r);
        size += b.size;
        files += b.file_count;
        worst = std::max(worst, double(std::max(b.width / b.depth, b.depth / b.width)));
    }
    bool nested = true;
    for (std::size_t i = 1; i < c.districts.size(); ++i) {
        const District& d = c.districts[i];
        nested = nested && d.parent < i && d.level == c.districts[d.parent].level + 1 &&
                 inside(d.x0, d.z0, d.x1, d.z1, c.districts[d.parent]);
        content[d.parent].push_back({d.x0, d.z0, d.x1, d.z1});
    }
    std::size_t crossed = 0;
    for (const auto& v : content) crossed += overlaps(v, 1e-3f);
    const Node& root = t[c.districts[0].node];
    check(positive, "every building has a size");
    check(volume, "volume is proportional to file size");
    check(home && nested, "buildings and blocks stay inside their district");
    check(crossed == 0, "nothing overlaps inside a district");
    check(size == root.size, "all bytes are on the map");
    // Насколько дома отличаются от куба: смотрим на худший процент.
    std::vector<double> tall;
    for (const Building& b : c.buildings)
        tall.push_back(b.height / std::cbrt(double(b.width) * b.depth * b.height));
    std::sort(tall.begin(), tall.end());
    const double p99 = tall[tall.size() * 99 / 100];
    std::printf("   files on the map %llu of %u, height to cube side: half %.1f, 99%% %.1f, max %.1f\n",
                (unsigned long long)files, root.file_count, tall[tall.size() / 2], p99, tall.back());
    check(p99 < 6 && worst < 60, "buildings look like buildings, not needles or walls");
    if (all.size() < 5000) check(overlaps(all, 1e-3f) == 0, "buildings never overlap");
}

int main() {
    Tree t = random_tree(3000, 200);
    const City city = build_city(t, 0);
    geometry(t, city, "small disk");

    LayoutOptions tight;
    tight.max_buildings = 500;
    const City merged = build_city(t, 0, tight);
    geometry(t, merged, "limited to 500");
    check(merged.buildings.size() <= 500 && merged.buildings.size() > 400, "limit is used, not exceeded");
    bool named = true;
    for (const Building& b : merged.buildings) named = named && b.group == t[b.node].directory;
    check(named, "groups point to folders, single files to files");

    const Tree same = random_tree(3000, 200, 7);
    check(places(t, city) == places(same, build_city(same, 0)), "scan order does not change the city");

    // Вход в район и удаление.
    NodeId inner = 0;
    for (const District& d : city.districts)
        if (d.level == 1 && (inner == 0 || t[d.node].size > t[inner].size)) inner = d.node;
    geometry(t, build_city(t, inner), "inside a district");
    const auto before = places(t, merged), before_inner = places(t, build_city(t, inner));
    std::mt19937 rng(1);
    int removed = 0;
    for (NodeId id : t.largest_files(20)) removed += t.remove_file(id);
    for (int i = 0; i < 200; ++i) removed += t.remove_file(NodeId(rng() % t.size()));
    const City later = build_city(t, 0, tight);
    const auto kept = [](const auto& old, const auto& now) {
        return std::all_of(now.begin(), now.end(), [&](const auto& p) {
            const auto it = old.find(p.first);
            return it != old.end() && it->second == p.second;
        });
    };
    check(removed > 100 && later.buildings.size() < merged.buildings.size(), "removed files leave the city");
    check(kept(before, places(t, later)), "after removal the rest stays exactly in place");
    check(kept(before_inner, places(t, build_city(t, inner))), "the same inside a district");
    geometry(t, later, "after removal");

    { // Крайние случаи.
        Tree empty(u"C:\\");
        empty.finish();
        check(build_city(empty, 0).buildings.empty(), "empty folder gives an empty city");
        Tree zero(u"C:\\");
        const Entry z[] = {{u"a", 0}, {u"b", 0}};
        zero.add_children(0, z);
        zero.finish();
        check(build_city(zero, 0).buildings.empty(), "empty files take no space");
        Tree one(u"C:\\");
        const Entry o[] = {{u"huge.iso", 1ull << 42}, {u"tiny", 1}, {u"none", 0}};
        one.add_children(0, o);
        one.finish();
        const City c = build_city(one, 0);
        check(c.buildings.size() == 2 && !c.buildings[0].group && c.buildings[1].group &&
              c.buildings[1].file_count == 2, "small files join into one building");
        Tree deep(u"C:\\");
        NodeId at = 0;
        const Entry step{u"d", 0, 0, true}, last{u"f", 10};
        for (int i = 0; i < 16000; ++i) at = deep.add_children(at, {&step, 1});
        deep.add_children(at, {&last, 1});
        deep.finish();
        const City d = build_city(deep, 0);
        check(d.buildings.size() == 1 && std::isfinite(d.buildings[0].height), "very deep folders are fine");
    }
    { // Цель проекта: миллион файлов.
        using clock = std::chrono::steady_clock;
        const Tree big = random_tree(1000000, 100000);
        const auto start = clock::now();
        const City c = build_city(big, 0);
        const double ms = std::chrono::duration<double, std::milli>(clock::now() - start).count();
        std::printf("1M files: %.0f ms, %zu nodes\n", ms, big.size());
        geometry(big, c, "1M files");
        check(c.buildings.size() <= 100000 && c.buildings.size() > 90000, "1M files fit the building limit");
    }
    return failures;
}
