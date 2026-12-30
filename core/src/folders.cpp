#include <diskcity/folders.hpp>

#include <diskcity/text.hpp>

#include <algorithm>

namespace diskcity {
namespace {

// Как в Проводнике: числа внутри имени сравниваются как числа.
int compare_names(std::u16string_view a, std::u16string_view b) {
    const auto digit = [](char16_t c) { return c >= u'0' && c <= u'9'; };
    std::size_t i = 0, k = 0;
    while (i < a.size() && k < b.size()) {
        if (digit(a[i]) && digit(b[k])) {
            while (i < a.size() && a[i] == u'0') ++i;
            while (k < b.size() && b[k] == u'0') ++k;
            std::size_t ie = i, ke = k;
            while (ie < a.size() && digit(a[ie])) ++ie;
            while (ke < b.size() && digit(b[ke])) ++ke;
            if (ie - i != ke - k) return ie - i < ke - k ? -1 : 1;
            if (const int c = a.substr(i, ie - i).compare(b.substr(k, ke - k))) return c;
            i = ie, k = ke;
        } else {
            const char16_t x = fold_name(a[i++]), y = fold_name(b[k++]);
            if (x != y) return x < y ? -1 : 1;
        }
    }
    return int(i < a.size()) - int(k < b.size());
}

} // namespace

std::vector<FolderRow> folder_rows(const Tree& tree, NodeId root, const std::unordered_set<NodeId>& open,
                                   FolderSort sort, std::size_t per_folder) {
    std::vector<FolderRow> out;
    const auto list = [&](const auto& self, NodeId folder, int depth) -> void {
        std::vector<FolderRow> rows;
        FolderRow own{FolderRow::Kind::Files, folder, depth};
        const Node& f = tree[folder];
        for (NodeId i = f.first_child; i != kNoNode && i < f.first_child + f.child_count; ++i) {
            const Node& n = tree[i];
            if (n.removed || n.file_count == 0) continue;
            if (!n.directory) {
                own.size += n.size;
                ++own.files;
                continue;
            }
            FolderRow r{FolderRow::Kind::Folder, i, depth, n.size, n.file_count};
            for (NodeId k = n.first_child; k != kNoNode && k < n.first_child + n.child_count; ++k)
                r.folders += tree[k].directory && !tree[k].removed && tree[k].file_count > 0;
            rows.push_back(r);
        }
        if (own.files) rows.push_back(own);
        const auto before = [&](const FolderRow& a, const FolderRow& b) {
            if (sort == FolderSort::Files && a.files != b.files) return a.files > b.files;
            if (sort != FolderSort::Name && a.size != b.size) return a.size > b.size;
            if (a.kind != b.kind) return a.kind < b.kind;
            const int c = compare_names(tree.name(a.node), tree.name(b.node));
            return c != 0 ? c < 0 : a.node < b.node;
        };
        FolderRow more{FolderRow::Kind::More, folder, depth};
        const std::size_t shown = std::min(rows.size(), per_folder);
        std::partial_sort(rows.begin(), rows.begin() + std::ptrdiff_t(shown), rows.end(), before);
        for (std::size_t i = shown; i < rows.size(); ++i) {
            more.size += rows[i].size;
            more.files += rows[i].files;
            more.folders += rows[i].kind == FolderRow::Kind::Folder;
        }
        for (std::size_t i = 0; i < shown; ++i) {
            out.push_back(rows[i]);
            if (rows[i].kind == FolderRow::Kind::Folder && open.contains(rows[i].node)) self(self, rows[i].node, depth + 1);
        }
        if (more.files) out.push_back(more);
    };
    list(list, root, 0);
    return out;
}

} // namespace diskcity
