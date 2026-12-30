#include "demo.hpp"

#include <cmath>
#include <random>

namespace diskcity {

Tree make_demo_tree(std::size_t files, std::int64_t now) {
    std::mt19937_64 rng(42);
    const std::size_t folders = files / 12 + 1;
    std::vector<std::vector<std::uint32_t>> inner(folders);
    for (std::uint32_t i = 1; i < folders; ++i)
        inner[i < 16 ? 0 : i < 400 ? 1 + rng() % 15 : 1 + rng() % (i - 1)].push_back(i);
    // Как на настоящем диске: в одних папках тысячи файлов, в других единицы.
    std::vector<std::uint32_t> count(folders);
    std::lognormal_distribution<double> crowd(0, 1.6);
    double sum = 0;
    std::vector<double> share(folders);
    for (double& s : share) sum += s = crowd(rng);
    for (std::size_t i = 0; i < folders; ++i)
        count[i] = std::uint32_t(std::ceil(share[i] / sum * double(files)));

    const char16_t* kExtensions[] = {u".dll", u".mp4", u".vpk", u".zip", u".cpp", u".png", u".bin", u".dat"};
    std::lognormal_distribution<double> size(9, 2.6), age(5, 1.6);
    const auto name = [](const char16_t* prefix, std::size_t n, const char16_t* tail) {
        std::u16string s = prefix;
        for (char c : std::to_string(n)) s += char16_t(c);
        return s + tail;
    };

    Tree tree(u"X:\\Демо");
    std::vector<std::pair<NodeId, std::uint32_t>> queue{{0, 0}};
    std::size_t left = files;
    std::vector<std::u16string> names;
    std::vector<Entry> entries;
    while (!queue.empty()) {
        const auto [node, folder] = queue.back();
        queue.pop_back();
        names.clear();
        entries.clear();
        const std::size_t own = std::min<std::size_t>(count[folder], left);
        left -= own;
        names.reserve(own + inner[folder].size());
        const std::size_t kind = rng() % 8; // в папке обычно лежит похожее
        for (std::uint32_t f : inner[folder]) {
            names.push_back(name(u"Папка ", f, u""));
            entries.push_back({.name = names.back(), .directory = true});
        }
        for (std::size_t i = 0; i < own; ++i) {
            const std::size_t type = rng() % 4 ? kind : rng() % 8;
            names.push_back(name(u"файл ", i, kExtensions[type]));
            const double bytes = size(rng) * (type == 1 || type == 3 ? 40 : 1);
            entries.push_back({.name = names.back(),
                               .size = std::uint64_t(bytes),
                               .mtime = now - std::int64_t(age(rng) * 86400)});
        }
        const NodeId first = tree.add_children(node, entries);
        for (std::size_t i = 0; i < inner[folder].size(); ++i)
            queue.push_back({NodeId(first + i), inner[folder][i]});
    }
    tree.finish();
    return tree;
}

} // namespace diskcity
