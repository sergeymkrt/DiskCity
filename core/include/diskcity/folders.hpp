// Таблица папок рядом с городом: дерево, в котором можно раскрывать ветки.
#pragma once

#include <diskcity/tree.hpp>

#include <unordered_set>

namespace diskcity {

enum class FolderSort { Size, Files, Name };

struct FolderRow {
    enum class Kind {
        Folder,
        Files, // все файлы, лежащие прямо в папке node
        More,  // остальные папки внутри node, которые не поместились
    };
    Kind kind = Kind::Folder;
    NodeId node = kNoNode;
    int depth = 0;
    std::uint64_t size = 0;
    std::uint64_t files = 0;
    std::uint32_t folders = 0; // сколько папок внутри; у More сколько не поместилось
};

// Строки таблицы сверху вниз. open: раскрытые папки. per_folder: сколько строк
// показывать на одну папку. Пустые папки пропускаются.
std::vector<FolderRow> folder_rows(const Tree& tree, NodeId root, const std::unordered_set<NodeId>& open,
                                   FolderSort sort, std::size_t per_folder);

} // namespace diskcity
