#include <diskcity/tree.hpp>

#include <algorithm>
#include <stdexcept>

namespace diskcity {

Tree::Tree(std::u16string_view root_path) {
    if (root_path.starts_with(u'/')) separator_ = u'/';
    Node root;
    root.name_offset = store_name(root_path);
    root.name_length = std::uint16_t(root_path.size());
    root.directory = true;
    nodes_.push_back(root);
}

std::uint32_t Tree::store_name(std::u16string_view name) {
    if (names_.size() + name.size() > 0xffffffffu || name.size() > 0xffff)
        throw std::length_error("слишком много имён");
    const auto offset = std::uint32_t(names_.size());
    names_.insert(names_.end(), name.begin(), name.end());
    return offset;
}

NodeId Tree::add_children(NodeId parent, std::span<const Entry> entries) {
    if (nodes_.size() + entries.size() >= kNoNode) throw std::length_error("слишком много файлов");
    const auto first = NodeId(nodes_.size());
    for (const Entry& e : entries) {
        Node n;
        n.name_offset = store_name(e.name);
        n.name_length = std::uint16_t(e.name.size());
        n.parent = parent;
        n.directory = e.directory;
        n.cloud = e.cloud;
        if (!e.directory) {
            n.size = e.size;
            n.mtime = e.mtime;
            n.file_count = 1;
            n.type = file_type_of(e.name);
        }
        nodes_.push_back(n);
    }
    nodes_[parent].first_child = first;
    nodes_[parent].child_count = std::uint32_t(entries.size());
    return first;
}

void Tree::finish() {
    // Сверху вниз: всё внутри папки с играми это игра. Признак держим в type папки.
    // Корень хранит полный путь, поэтому смотрим на каждую его часть.
    std::u16string_view root = name(0), above;
    while (!root.empty()) {
        const auto cut = root.find_first_of(u"\\/");
        const auto part = root.substr(0, cut);
        if (is_game_folder(above, part)) nodes_[0].type = FileType::Game;
        above = part;
        root = cut == root.npos ? std::u16string_view{} : root.substr(cut + 1);
    }
    for (NodeId i = 1; i < nodes_.size(); ++i) {
        Node& n = nodes_[i];
        const Node& p = nodes_[n.parent];
        if (p.type == FileType::Game ||
            (n.directory && is_game_folder(n.parent == 0 ? above : name(n.parent), name(i))))
            n.type = FileType::Game;
    }
    for (NodeId i = NodeId(nodes_.size()); i-- > 0;) {
        Node& n = nodes_[i];
        n.scanned_size = n.size;
        if (n.parent == kNoNode) continue;
        Node& p = nodes_[n.parent];
        p.size += n.size;
        p.file_count += n.file_count;
        p.mtime = std::max(p.mtime, n.mtime);
    }
}

bool Tree::remove_file(NodeId id) {
    if (id >= nodes_.size() || nodes_[id].directory || nodes_[id].removed) return false;
    const std::uint64_t size = nodes_[id].size;
    nodes_[id].removed = true;
    for (NodeId i = id; i != kNoNode; i = nodes_[i].parent) {
        nodes_[i].size -= size;
        nodes_[i].file_count -= 1;
    }
    return true;
}

std::size_t Tree::remove_all(NodeId id) {
    std::size_t count = 0;
    std::vector<NodeId> left{id};
    while (!left.empty()) {
        const NodeId at = left.back();
        left.pop_back();
        if (nodes_[at].directory)
            for (std::uint32_t k = 0; k < nodes_[at].child_count; ++k) left.push_back(nodes_[at].first_child + k);
        else count += remove_file(at);
    }
    return count;
}

std::u16string Tree::path(NodeId id) const {
    std::vector<NodeId> chain;
    std::size_t length = 0;
    for (NodeId i = id; i != kNoNode; i = nodes_[i].parent) {
        chain.push_back(i);
        length += nodes_[i].name_length + 1u;
    }
    std::u16string out;
    out.reserve(length);
    for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
        if (!out.empty() && out.back() != separator_) out += separator_;
        out += name(*it);
    }
    return out;
}

bool Tree::inside(NodeId id, NodeId folder) const {
    // Родитель всегда раньше ребёнка, поэтому ниже номера папки искать нечего.
    while (id != kNoNode && id > folder) id = nodes_[id].parent;
    return id == folder;
}

std::vector<NodeId> Tree::largest_files(std::size_t count, NodeId folder) const {
    std::vector<NodeId> out;
    const auto bigger = [&](NodeId a, NodeId b) {
        return nodes_[a].size != nodes_[b].size ? nodes_[a].size > nodes_[b].size : a < b;
    };
    if (count == 0 || folder >= nodes_.size()) return out;
    // Куча из count лучших, наверху самый маленький из них.
    std::vector<NodeId> folders{folder};
    while (!folders.empty()) {
        const Node& dir = nodes_[folders.back()];
        folders.pop_back();
        for (std::uint32_t k = 0; k < dir.child_count; ++k) {
            const NodeId i = dir.first_child + k;
            // Папка целиком меньше худшего из лучших: внутрь можно не смотреть.
            if (nodes_[i].removed || (out.size() == count && nodes_[i].size < nodes_[out.front()].size))
                continue;
            if (nodes_[i].directory) {
                folders.push_back(i);
                continue;
            }
            if (out.size() == count) {
                if (!bigger(i, out.front())) continue;
                std::pop_heap(out.begin(), out.end(), bigger);
                out.pop_back();
            }
            out.push_back(i);
            std::push_heap(out.begin(), out.end(), bigger);
        }
    }
    std::sort_heap(out.begin(), out.end(), bigger);
    return out;
}

} // namespace diskcity
