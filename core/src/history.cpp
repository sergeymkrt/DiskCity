#include <diskcity/history.hpp>

#include <diskcity/text.hpp>

#include <algorithm>
#include <charconv>
#include <fstream>
#include <iterator>
#include <unordered_map>

namespace diskcity {
namespace {

namespace fs = std::filesystem;
constexpr std::string_view kMagic = "DiskCityScan1\n";
constexpr std::string_view kExtension = ".scan";
constexpr std::int64_t kHalfDay = 12 * 3600;
constexpr std::size_t kKept = 4;

template <class T>
void put(std::string& out, T value) {
    for (std::size_t i = 0; i < sizeof(T); ++i) out += char(std::uint64_t(value) >> (8 * i) & 0xff);
}
template <class T>
bool take(std::string_view& in, T& value) {
    if (in.size() < sizeof(T)) return false;
    std::uint64_t v = 0;
    for (std::size_t i = 0; i < sizeof(T); ++i) v |= std::uint64_t(static_cast<unsigned char>(in[i])) << (8 * i);
    value = T(v);
    in.remove_prefix(sizeof(T));
    return true;
}

// Размер такой папки ни о чём не говорит: внутрь не заходили.
bool incomplete(const Node& n) { return n.unread || n.skipped; }

template <class F>
void each_child(const Tree& tree, NodeId folder, F use) {
    const Node& n = tree[folder];
    for (std::uint32_t i = 0; i < n.child_count; ++i) use(NodeId(n.first_child + i));
}

} // namespace

Snapshot take_snapshot(const Tree& tree, std::int64_t time) {
    Snapshot s;
    s.time = time;
    std::vector<NodeId> nodes{tree.root()};
    s.folders.push_back({std::u16string(tree.name(tree.root())), 0, 0, 0, tree[tree.root()].size, incomplete(tree[tree.root()])});
    for (std::uint32_t i = 0; i < nodes.size(); ++i) {
        const auto first = std::uint32_t(nodes.size());
        each_child(tree, nodes[i], [&](NodeId c) {
            const Node& n = tree[c];
            if (!n.directory || n.removed || (n.size < kSavedFrom && !incomplete(n))) return;
            nodes.push_back(c);
            s.folders.push_back({std::u16string(tree.name(c)), i, 0, 0, n.size, incomplete(n)});
        });
        s.folders[i].first_child = first;
        s.folders[i].child_count = std::uint32_t(nodes.size()) - first;
    }
    return s;
}

std::string pack(const Snapshot& s) {
    std::string out(kMagic);
    put(out, s.time);
    put(out, std::uint32_t(s.folders.size()));
    for (const SavedFolder& f : s.folders) {
        put(out, f.parent);
        put(out, f.size);
        put(out, std::uint8_t(f.unread));
        put(out, std::uint16_t(f.name.size()));
        for (const char16_t c : f.name) put(out, std::uint16_t(c));
    }
    return out;
}

std::optional<Snapshot> unpack(std::string_view in) {
    if (!in.starts_with(kMagic)) return std::nullopt;
    in.remove_prefix(kMagic.size());
    Snapshot s;
    std::uint32_t count = 0;
    if (!take(in, s.time) || !take(in, count) || count == 0 || count > in.size() / 15) return std::nullopt;
    s.folders.resize(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        SavedFolder& f = s.folders[i];
        std::uint8_t unread = 0;
        std::uint16_t length = 0;
        if (!take(in, f.parent) || !take(in, f.size) || !take(in, unread) || !take(in, length) || in.size() < length * 2u)
            return std::nullopt;
        f.unread = unread != 0;
        f.name.resize(length);
        for (char16_t& c : f.name) {
            std::uint16_t v = 0;
            take(in, v);
            c = char16_t(v);
        }
        if (i == 0) continue;
        // Родитель раньше детей, дети подряд: иначе файл испорчен.
        if (f.parent >= i || (i > 1 && f.parent < s.folders[i - 1].parent)) return std::nullopt;
        SavedFolder& p = s.folders[f.parent];
        if (p.child_count++ == 0) p.first_child = i;
    }
    if (!in.empty()) return std::nullopt;
    return s;
}

Growth compare(const Tree& tree, NodeId folder, const Snapshot& old, std::uint64_t smallest, std::size_t limit) {
    Growth g;
    if (old.folders.empty()) return g;
    g.since = old.time;
    g.now = tree[folder].size;

    std::unordered_map<std::u16string_view, std::uint32_t> names;
    const auto read_names = [&](std::uint32_t saved) {
        names.clear();
        const SavedFolder& f = old.folders[saved];
        for (std::uint32_t i = 0; i < f.child_count; ++i) names.emplace(old.folders[f.first_child + i].name, f.first_child + i);
    };
    // Та же папка в снимке.
    std::vector<NodeId> way;
    for (NodeId i = folder; i != tree.root(); i = tree[i].parent) way.push_back(i);
    std::uint32_t start = 0;
    for (; !way.empty(); way.pop_back()) {
        read_names(start);
        const auto it = names.find(tree.name(way.back()));
        if (it == names.end()) return g;
        start = it->second;
    }
    if (old.folders[start].unread || incomplete(tree[folder])) return g;
    g.known = true;
    g.before = old.folders[start].size;

    const auto report = [&](Change c) { (c.delta > 0 ? g.grew : g.shrank).push_back(std::move(c)); };
    const auto large = [&](std::int64_t d) { return std::uint64_t(d < 0 ? -d : d) >= smallest; };
    struct Pair {
        NodeId node;
        std::uint32_t saved, parent;
        std::int64_t rest; // изменение, которое ещё ни к какой папке не отнесли
    };
    std::vector<Pair> pairs{{folder, start, 0, 0}};
    for (std::uint32_t p = 0; p < pairs.size(); ++p) {
        const auto [node, saved, parent, unused] = pairs[p];
        std::int64_t rest = std::int64_t(tree[node].size) - std::int64_t(old.folders[saved].size);
        read_names(saved);
        each_child(tree, node, [&](NodeId c) {
            const Node& n = tree[c];
            if (!n.directory || n.removed) return;
            const auto it = names.find(tree.name(c));
            if (it != names.end()) {
                const SavedFolder& was = old.folders[it->second];
                rest -= std::int64_t(n.size) - std::int64_t(was.size);
                if (!was.unread && !incomplete(n)) pairs.push_back({c, it->second, p, 0});
                names.erase(it);
            } else if (large(std::int64_t(n.size))) {
                rest -= std::int64_t(n.size);
                report({c, {}, std::int64_t(n.size), true});
            }
        });
        for (const auto& [name, i] : names) { // этих папок больше нет
            const SavedFolder& was = old.folders[i];
            if (!was.unread && !large(std::int64_t(was.size))) continue;
            rest += std::int64_t(was.size);
            if (!was.unread) report({node, was.name, -std::int64_t(was.size), false});
        }
        pairs[p].rest = rest;
    }
    for (std::size_t p = pairs.size(); p-- > 0;) {
        const Pair& x = pairs[p];
        if (large(x.rest)) report({x.node, {}, x.rest, false});
        else if (p > 0) pairs[x.parent].rest += x.rest;
    }
    const auto order = [&](std::vector<Change>& list) {
        std::sort(list.begin(), list.end(), [](const Change& a, const Change& b) {
            const auto x = a.delta < 0 ? -a.delta : a.delta, y = b.delta < 0 ? -b.delta : b.delta;
            return x != y ? x > y : a.node != b.node ? a.node < b.node : a.gone < b.gone;
        });
        if (list.size() > limit) list.resize(limit);
    };
    order(g.grew);
    order(g.shrank);
    return g;
}

std::string History::prefix(std::u16string_view root) const {
    std::uint64_t hash = 14695981039346656037u; // FNV-1a
    for (const char16_t c : root)
        for (const unsigned part : {unsigned(c) & 0xff, unsigned(c) >> 8}) hash = (hash ^ part) * 1099511628211u;
    std::string out;
    for (int i = 60; i >= 0; i -= 4) out += "0123456789abcdef"[hash >> i & 15];
    return out + "-";
}

fs::path History::file(std::u16string_view root, std::int64_t time) const {
    return folder_ / (prefix(root) + std::to_string(time) + std::string(kExtension));
}

std::vector<std::int64_t> History::times(std::u16string_view root) const {
    std::vector<std::int64_t> out;
    const std::string start = prefix(root);
    std::error_code ec;
    for (fs::directory_iterator it(folder_, ec), end; !ec && it != end; it.increment(ec)) {
        const auto raw = it->path().filename().u8string();
        const std::string name(raw.begin(), raw.end());
        if (!name.starts_with(start) || !name.ends_with(kExtension)) continue;
        const char* const last = name.data() + name.size() - kExtension.size();
        std::int64_t time = 0;
        const auto r = std::from_chars(name.data() + start.size(), last, time);
        if (r.ec == std::errc{} && r.ptr == last && time > 0) out.push_back(time);
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::optional<Snapshot> History::load(std::u16string_view root, std::int64_t time) const {
    std::ifstream in(file(root, time), std::ios::binary);
    if (!in) return std::nullopt;
    auto s = unpack(std::string{std::istreambuf_iterator<char>(in), {}});
    if (s && (s->folders[0].name != root || s->time != time)) return std::nullopt;
    return s;
}

bool History::save(const Snapshot& s) const {
    if (s.folders.empty() || s.time <= 0) return false;
    const std::u16string& root = s.folders[0].name;
    std::error_code ec;
    fs::create_directories(folder_, ec);
    // Сначала во временный файл: оборванная запись не портит снимок.
    const fs::path ready = file(root, s.time);
    fs::path part = ready;
    part += ".part";
    bool ok = false;
    {
        std::ofstream out(part, std::ios::binary | std::ios::trunc);
        const std::string bytes = pack(s);
        out.write(bytes.data(), std::streamsize(bytes.size()));
        out.close();
        ok = !out.fail();
    }
    if (ok) fs::rename(part, ready, ec), ok = !ec;
    if (!ok) {
        fs::remove(part, ec);
        return false;
    }
    const auto all = times(root);
    const auto keep = worth_keeping(all);
    for (const std::int64_t t : all)
        if (!std::binary_search(keep.begin(), keep.end(), t)) fs::remove(file(root, t), ec);
    return true;
}

std::int64_t best_time(const std::vector<std::int64_t>& times, std::int64_t now) {
    for (auto it = times.rbegin(); it != times.rend(); ++it)
        if (now - *it >= kHalfDay) return *it;
    return times.empty() ? 0 : times.front();
}

std::vector<std::int64_t> worth_keeping(std::vector<std::int64_t> times) {
    // Частые сканирования подряд не вытесняют вчерашнее: предпоследнее, сделанное
    // меньше чем через полдня после своего соседа, больше не нужно.
    if (times.size() >= 3 && times[times.size() - 2] - times[times.size() - 3] < kHalfDay) times.erase(times.end() - 2);
    // Дальше убираем то, вокруг чего теснее всего. Старые снимки могут стоять реже
    // новых: вчера, неделю назад, месяц назад. Самый старый и два новых остаются.
    const auto room = [&](std::size_t i) {
        return double(times[i + 1] - times[i - 1]) / double(times.back() - times[i - 1]);
    };
    while (times.size() > kKept) {
        std::size_t worst = 1;
        for (std::size_t i = 1; i + 2 < times.size(); ++i)
            if (room(i) < room(worst)) worst = i;
        times.erase(times.begin() + std::ptrdiff_t(worst));
    }
    return times;
}

} // namespace diskcity
