#include <diskcity/duplicates.hpp>

#include <diskcity/text.hpp>

#include <algorithm>
#include <cstring>
#include <utility>

namespace diskcity {
namespace {

constexpr std::size_t kSample = 64 << 10, kChunk = 4 << 20;

// Быстрый отсев. Решает всё равно полное сравнение.
std::uint64_t mix(std::uint64_t h, std::span<const std::byte> bytes) {
    for (const std::byte b : bytes) h = (h ^ std::uint64_t(b)) * 0x100000001b3ull;
    return h;
}

struct Sampled {
    const Candidate* file;
    FileInfo info;
    std::uint64_t hash;
};

enum class Same { Yes, No, FirstBad, SecondBad };

struct Comparer {
    FileReader& reader;
    DuplicateProgress& progress;
    std::uint64_t base = 0, end = 0; // доля этой пачки файлов в общем ходе
    std::vector<std::byte> one = std::vector<std::byte>(kChunk), two = std::vector<std::byte>(kChunk);

    // Файл за время чтения не должен был измениться, поэтому сверяем и до, и после.
    static bool unchanged(const OpenFile& f, const FileInfo& was) {
        FileInfo now;
        return f.info(now) && now == was;
    }

    Same compare(const Sampled& a, const Sampled& b) {
        const auto fa = reader.open(a.file->path);
        if (!fa || !unchanged(*fa, a.info)) return Same::FirstBad;
        const auto fb = reader.open(b.file->path);
        if (!fb || !unchanged(*fb, b.info)) return Same::SecondBad;
        for (std::uint64_t at = 0; at < a.info.length;) {
            if (progress.stop) return Same::No;
            const auto n = std::size_t(std::min<std::uint64_t>(kChunk, a.info.length - at));
            if (!fa->read(at, std::span(one).first(n))) return Same::FirstBad;
            if (!fb->read(at, std::span(two).first(n))) return Same::SecondBad;
            if (std::memcmp(one.data(), two.data(), n) != 0) return Same::No;
            at += n;
            progress.done = std::min(end, progress.done + n);
        }
        if (!unchanged(*fa, a.info)) return Same::FirstBad;
        if (!unchanged(*fb, b.info)) return Same::SecondBad;
        return Same::Yes;
    }
};

} // namespace

std::vector<Candidate> duplicate_candidates(const Tree& tree, NodeId folder, std::span<const NodeId> system,
                                            std::uint64_t smallest) {
    const auto is_system = [&](NodeId id) { return std::find(system.begin(), system.end(), id) != system.end(); };
    for (NodeId i = folder; i != kNoNode; i = tree[i].parent)
        if (is_system(i)) return {};
    std::vector<NodeId> files, folders{folder};
    while (!folders.empty()) {
        const Node& dir = tree[folders.back()];
        folders.pop_back();
        for (std::uint32_t k = 0; k < dir.child_count; ++k) {
            const NodeId id = dir.first_child + k;
            const Node& n = tree[id];
            if (n.removed || n.cloud || n.type == FileType::Game || n.size < smallest) continue;
            if (!n.directory) {
                files.push_back(id);
                continue;
            }
            std::u16string name(tree.name(id));
            for (char16_t& c : name) c = fold_case(c);
            if (!is_system(id) && name != u"$recycle.bin" && name != u"system volume information") folders.push_back(id);
        }
    }
    std::sort(files.begin(), files.end(), [&](NodeId a, NodeId b) {
        return tree[a].size != tree[b].size ? tree[a].size > tree[b].size : a < b;
    });
    std::vector<Candidate> out;
    for (std::size_t i = 0, j = 0; i < files.size(); i = j) {
        while (j < files.size() && tree[files[j]].size == tree[files[i]].size) ++j;
        if (j - i < 2) continue;
        for (std::size_t k = i; k < j; ++k) out.push_back({files[k], tree.path(files[k]), tree[files[k]].size});
    }
    return out;
}

Duplicates find_duplicates(std::span<const Candidate> candidates, FileReader& reader, DuplicateProgress& progress) {
    Duplicates out;
    std::uint64_t total = 0;
    for (const Candidate& c : candidates) total += c.size;
    progress.total = total;
    Comparer comparer{reader, progress};
    std::vector<std::byte> sample(kSample);

    for (std::size_t from = 0, to = 0; from < candidates.size(); from = to) {
        while (to < candidates.size() && candidates[to].size == candidates[from].size) ++to;
        comparer.base = comparer.end;
        comparer.end += candidates[from].size * (to - from);
        progress.done = comparer.base;

        std::vector<Sampled> files;
        for (const Candidate& c : candidates.subspan(from, to - from)) {
            if (progress.stop) break;
            Sampled s{&c, {}, 0xcbf29ce484222325ull};
            const auto f = reader.open(c.path);
            bool ok = f && f->info(s.info);
            // Жёсткая ссылка: второе имя того же файла места не занимает.
            if (ok && std::any_of(files.begin(), files.end(), [&](const Sampled& o) { return o.info.same_file(s.info); })) continue;
            const auto n = std::size_t(std::min<std::uint64_t>(kSample, s.info.length));
            const auto part = std::span(sample).first(n);
            for (const std::uint64_t at : {std::uint64_t(0), s.info.length - n}) {
                ok = ok && f->read(at, part);
                if (ok) s.hash = mix(s.hash, part);
            }
            if (ok && n > 0) files.push_back(s);
            else ++out.unread;
        }
        // Первый файл сравниваем с остальными; с кем не совпал, те сравниваются дальше.
        while (files.size() > 1 && !progress.stop) {
            const Sampled first = files.front();
            std::vector<Sampled> rest;
            DuplicateGroup group{first.file->size, {{first.file->node, first.info}}};
            for (std::size_t i = 1; i < files.size() && !progress.stop; ++i) {
                const Sampled& other = files[i];
                if (other.info.length != first.info.length || other.hash != first.hash) {
                    rest.push_back(other);
                    continue;
                }
                const Same same = comparer.compare(first, other);
                if (same == Same::Yes) group.copies.push_back({other.file->node, other.info});
                else if (same == Same::No) rest.push_back(other);
                else ++out.unread;
                if (same == Same::FirstBad) { // образец испортился: остальных сравним между собой
                    rest.insert(rest.end(), files.begin() + std::ptrdiff_t(i), files.end());
                    group.copies.clear();
                    break;
                }
            }
            if (group.copies.size() > 1) out.groups.push_back(std::move(group));
            files = std::move(rest);
        }
        if (progress.stop) break;
        progress.done = comparer.end;
    }
    out.finished = !progress.stop;
    std::stable_sort(out.groups.begin(), out.groups.end(),
                     [](const DuplicateGroup& a, const DuplicateGroup& b) { return a.extra() > b.extra(); });
    return out;
}

std::uint64_t Duplicates::extra() const {
    std::uint64_t sum = 0;
    for (const DuplicateGroup& g : groups) sum += g.extra();
    return sum;
}

const DuplicateGroup* Duplicates::group_of(NodeId node) const {
    for (const DuplicateGroup& g : groups)
        for (const auto& c : g.copies)
            if (c.node == node) return &g;
    return nullptr;
}

void Duplicates::drop_removed(const Tree& tree) {
    for (DuplicateGroup& g : groups) std::erase_if(g.copies, [&](const auto& c) { return tree[c.node].removed; });
    std::erase_if(groups, [](const DuplicateGroup& g) { return g.copies.size() < 2; });
    std::stable_sort(groups.begin(), groups.end(),
                     [](const DuplicateGroup& a, const DuplicateGroup& b) { return a.extra() > b.extra(); });
}

} // namespace diskcity
