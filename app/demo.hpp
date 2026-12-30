// Выдуманный диск: проверка скорости и вида без чтения настоящих файлов.
#pragma once
#include <diskcity/tree.hpp>

namespace diskcity {
Tree make_demo_tree(std::size_t files, std::int64_t now);
}
