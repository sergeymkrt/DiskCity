#include <diskcity/sweep.hpp>

#include <algorithm>

namespace diskcity {
namespace {

struct Item {
    std::u16string path;
    bool folder = false, link = false, cloud = false;
    std::uint64_t size = 0;
    std::int64_t mtime = 0;
};

class Sweep {
public:
    Sweep(DirectoryReader& reader, Mover& mover, const SweepRules& rules, SweepProgress& progress)
        : reader_(reader), mover_(mover), rules_(rules), progress_(progress) {}

    void empty(const std::u16string& folder) {
        std::vector<Item> items;
        if (!list(folder, items)) {
            ++out.left;
            return;
        }
        for (const Item& i : items) {
            if (over()) return;
            if (i.link) continue; // ни сама ссылка, ни то, куда она ведёт, не кэш
            if (!i.folder) file(i);
            else this->folder(i.path);
        }
    }

    void file(const Item& i) {
        if (i.cloud || i.mtime > rules_.newest || i.path.size() > rules_.longest_path || !move(i.path, false, i.size)) ++out.left;
    }

    SweepResult out;
    bool over() {
        out.stopped = progress_.stop;
        return out.stopped || out.lost || !out.halt.ok();
    }

private:
    // Папку целиком можно убрать, только если внутри нет ничего особенного.
    struct Survey {
        bool plain = true;
        std::uint64_t size = 0, files = 0;
    };
    void survey(const std::u16string& folder, Survey& s) {
        std::vector<Item> items;
        if (!list(folder, items)) s.plain = false;
        for (const Item& i : items) {
            if (progress_.stop) s.plain = false;
            if (i.link || i.cloud || i.path.size() > rules_.longest_path || (!i.folder && i.mtime > rules_.newest)) s.plain = false;
            if (!s.plain) return;
            if (i.folder) survey(i.path, s);
            else s.size += i.size, ++s.files;
        }
    }

    void folder(const std::u16string& path) {
        Survey s;
        survey(path, s);
        // Пустую папку могла только что создать работающая программа.
        if (s.plain && s.files == 0 && rules_.newest != INT64_MAX) return;
        if (s.plain && move(path, true, s.size)) return;
        if (!over()) empty(path); // что-то внутри занято: убираем остальное по частям
    }

    bool move(const std::u16string& path, bool folder, std::uint64_t size) {
        if (over()) return false;
        const Moved m = mover_.move(path, folder, size);
        switch (m.result.state) {
        case TrashResult::State::Moved:
            out.moved.push_back(path);
            out.bytes += size;
            progress_.bytes = out.bytes;
            return true;
        case TrashResult::State::Lost:
            out.lost = true;
            out.moved.push_back(path);
            return false;
        case TrashResult::State::Kept: break;
        }
        switch (m.result.refusal) {
        // Дальше будет то же самое.
        case TrashRefusal::BinFull:
        case TrashRefusal::BinDisabled:
        case TrashRefusal::NetworkDrive:
        case TrashRefusal::RemovableDrive:
        case TrashRefusal::SystemFolder:
        case TrashRefusal::InRecycleBin:
        case TrashRefusal::Unsupported:
            // Большая папка могла не влезть целиком, а по частям ещё влезет.
            if (folder && m.result.refusal == TrashRefusal::BinFull) return false;
            out.halt = m.check;
            out.halt.refusal = m.result.refusal;
            return false;
        default: return false;
        }
    }

    bool list(const std::u16string& folder, std::vector<Item>& items) {
        const std::u16string base = folder.ends_with(u'\\') ? folder : folder + u'\\';
        return reader_.list(folder, [&](const Entry& e) {
                   items.push_back({base + std::u16string(e.name), e.directory, e.link, e.cloud, e.size, e.mtime});
                   return true;
               }) == ListStatus::Ok;
    }

    DirectoryReader& reader_;
    Mover& mover_;
    const SweepRules& rules_;
    SweepProgress& progress_;
};

} // namespace

bool can_sweep(JunkKind kind) {
    switch (kind) {
    case JunkKind::Temp:
    case JunkKind::Browser:
    case JunkKind::Apps:
    case JunkKind::Graphics:
    case JunkKind::Packages:
    case JunkKind::Launchers:
    case JunkKind::Dumps: return true;
    case JunkKind::Bin:
    case JunkKind::Updates:
    case JunkKind::Installers:
    case JunkKind::Leftovers: break;
    }
    return false;
}

SweepResult sweep(const std::vector<SweepPlace>& places, DirectoryReader& reader, Mover& mover,
                  const SweepRules& rules, SweepProgress& progress) {
    Sweep s(reader, mover, rules, progress);
    for (const SweepPlace& p : places) {
        if (s.over()) break;
        if (p.folder) s.empty(p.path);
        else s.file({.path = p.path, .size = p.size});
    }
    return std::move(s.out);
}

std::vector<NodeId> nodes_at(const Tree& tree, const std::vector<std::u16string>& paths) {
    std::vector<NodeId> out;
    // В кэше бывают десятки тысяч файлов в одной папке, поэтому имена запоминаем.
    std::unordered_map<NodeId, std::unordered_map<std::u16string_view, NodeId>> known;
    std::u16string root(tree.name(tree.root()));
    if (!root.ends_with(u'\\')) root += u'\\';
    for (const std::u16string& path : paths) {
        if (!path.starts_with(root)) continue;
        std::u16string_view rest = std::u16string_view(path).substr(root.size());
        NodeId at = tree.root();
        while (at != kNoNode && !rest.empty()) {
            const auto cut = std::min(rest.find(u'\\'), rest.size());
            const auto [it, fresh] = known.try_emplace(at);
            if (fresh)
                for (std::uint32_t k = 0; k < tree[at].child_count; ++k)
                    it->second.emplace(tree.name(tree[at].first_child + k), tree[at].first_child + k);
            const auto child = it->second.find(rest.substr(0, cut));
            at = child == it->second.end() ? kNoNode : child->second;
            rest.remove_prefix(std::min(cut + 1, rest.size()));
        }
        if (at != kNoNode && at != tree.root()) out.push_back(at);
    }
    return out;
}

} // namespace diskcity
