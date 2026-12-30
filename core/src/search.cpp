#include <diskcity/search.hpp>

#include <diskcity/text.hpp>

#include <algorithm>

namespace diskcity {

Found find_by_name(const Tree& tree, std::u16string_view query, std::size_t limit,
                   const std::atomic<bool>* stop) {
    std::vector<std::u16string> words(1);
    for (char16_t c : query) {
        if (c != u' ' && c != u'\t' && c != u'\u00a0') words.back() += fold_name(c);
        else if (!words.back().empty()) words.emplace_back();
    }
    if (words.back().empty()) words.pop_back();
    Found out;
    if (words.empty() || limit == 0) return out;

    const auto bigger = [&](NodeId a, NodeId b) {
        return tree[a].size != tree[b].size ? tree[a].size > tree[b].size : a < b;
    };
    std::u16string name;
    for (NodeId i = 1; i < tree.size(); ++i) { // корень хранит путь, а не имя
        if (stop && i % 4096 == 0 && stop->load(std::memory_order_relaxed)) break;
        const Node& n = tree[i];
        if (n.removed) continue;
        name.assign(tree.name(i));
        for (char16_t& c : name) c = fold_name(c);
        if (!std::all_of(words.begin(), words.end(),
                         [&](const auto& w) { return name.find(w) != name.npos; }))
            continue;
        if (n.directory) {
            ++out.folders;
        } else {
            ++out.files;
            out.bytes += n.size;
        }
        if (out.best.size() == limit) {
            if (!bigger(i, out.best.front())) continue;
            std::pop_heap(out.best.begin(), out.best.end(), bigger);
            out.best.pop_back();
        }
        out.best.push_back(i);
        std::push_heap(out.best.begin(), out.best.end(), bigger);
    }
    std::sort_heap(out.best.begin(), out.best.end(), bigger);
    return out;
}

} // namespace diskcity
