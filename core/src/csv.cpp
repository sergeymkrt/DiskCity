#include <diskcity/csv.hpp>

#include <diskcity/text.hpp>

#include <algorithm>

namespace diskcity {

std::vector<NodeId> all_folders(const Tree& tree, NodeId folder) {
    std::vector<NodeId> out, left{folder};
    while (!left.empty()) {
        const NodeId at = left.back();
        left.pop_back();
        for (std::uint32_t k = 0; k < tree[at].child_count; ++k) {
            const NodeId i = tree[at].first_child + k;
            if (!tree[i].directory || tree[i].removed || tree[i].file_count == 0) continue;
            out.push_back(i);
            left.push_back(i);
        }
    }
    std::sort(out.begin(), out.end(), [&](NodeId a, NodeId b) { return tree[a].size != tree[b].size ? tree[a].size > tree[b].size : a < b; });
    return out;
}

void write_csv(std::ostream& out, const Tree& tree, const std::vector<NodeId>& items) {
    out << "\xEF\xBB\xBFПуть;Вид;Размер, байт;Размер;Файлов;Изменён\r\n";
    for (const NodeId id : items) {
        const Node& n = tree[id];
        if (n.removed) continue;
        // Путь начинается с буквы диска или черты, поэтому таблица не примет его за формулу.
        std::string path = utf8(tree.path(id));
        for (std::size_t i = 0; (i = path.find('"', i)) != path.npos; i += 2) path.insert(i, 1, '"');
        out << '"' << path << "\";" << (n.directory ? "папка" : "файл") << ';' << n.size << ';' << human(n.size) << ';'
            << n.file_count << ';' << date(n.mtime) << "\r\n";
    }
}

} // namespace diskcity
