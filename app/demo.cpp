#include "demo.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <random>
#include <unordered_map>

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
            names.push_back(f == 15 ? u"node_modules" : name(u"Папка ", f, u"")); // будет что чистить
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

Snapshot make_demo_snapshot(const Tree& tree, std::int64_t time) {
    Snapshot s = take_snapshot(tree, time);
    std::mt19937_64 rng{std::uint64_t(time / 86400) % 7};
    const auto change = [&](std::uint32_t i, std::uint64_t size) {
        const std::uint64_t was = s.folders[i].size;
        for (std::uint32_t k = i;; k = s.folders[k].parent) {
            s.folders[k].size += size - was; // беззнаковое вычитание здесь безопасно: сумма не меньше части
            if (k == 0) break;
        }
    };
    std::vector<std::uint32_t> large; // изменения должны быть заметны
    for (std::uint32_t i = 1; i < s.folders.size(); ++i)
        if (s.folders[i].child_count == 0) large.push_back(i);
    std::sort(large.begin(), large.end(), [&](std::uint32_t a, std::uint32_t b) { return s.folders[a].size > s.folders[b].size; });
    std::shuffle(large.begin(), large.begin() + std::ptrdiff_t(std::min<std::size_t>(large.size(), 60)), rng);
    for (std::size_t i = 0; i < std::min<std::size_t>(large.size(), 12); ++i) {
        const std::uint32_t f = large[i];
        if (i == 3) s.folders[f].name = u"Старая игра"; // той папки больше нет, а эта новая
        else change(f, s.folders[f].size * (2 + rng() % 14) / 10 + kSavedFrom);
    }
    return s;
}

namespace {

class DemoFile final : public OpenFile {
public:
    DemoFile(std::uint64_t length, std::uint64_t id) {
        info_.length = length;
        std::memcpy(info_.id.data(), &id, sizeof id);
    }
    bool info(FileInfo& out) const override { return out = info_, true; }
    bool read(std::uint64_t from, std::span<std::byte> out) override {
        std::fill(out.begin(), out.end(), std::byte{0});
        return from + out.size() <= info_.length;
    }

private:
    FileInfo info_;
};

class DemoReader final : public FileReader {
public:
    explicit DemoReader(std::span<const Candidate> files) {
        for (const Candidate& f : files) files_[f.path] = {f.size, f.node};
    }
    std::unique_ptr<OpenFile> open(const std::u16string& path) override {
        const auto it = files_.find(path);
        return it == files_.end() ? nullptr : std::make_unique<DemoFile>(it->second.first, it->second.second);
    }

private:
    std::unordered_map<std::u16string, std::pair<std::uint64_t, NodeId>> files_;
};

} // namespace

std::shared_ptr<FileReader> make_demo_reader(std::span<const Candidate> files) {
    return std::make_shared<DemoReader>(files);
}

} // namespace diskcity
