// Выгрузка списка файлов и папок в таблицу.
#pragma once

#include <diskcity/tree.hpp>

#include <ostream>

namespace diskcity {

// Все непустые папки внутри folder на любой глубине, сначала самые большие.
std::vector<NodeId> all_folders(const Tree& tree, NodeId folder);

// CSV для русского Excel: UTF-8 с меткой в начале, столбцы через точку с запятой.
void write_csv(std::ostream& out, const Tree& tree, const std::vector<NodeId>& items);

} // namespace diskcity
