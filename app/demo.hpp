// Выдуманный диск: проверка скорости и вида без чтения настоящих файлов.
#pragma once
#include <diskcity/duplicates.hpp>
#include <diskcity/history.hpp>
#include <diskcity/tree.hpp>

#include <memory>
#include <span>

namespace diskcity {
Tree make_demo_tree(std::size_t files, std::int64_t now);
// Каким этот диск будто бы был раньше.
Snapshot make_demo_snapshot(const Tree& tree, std::int64_t time);
// Содержимое выдуманных файлов: при одной длине оно одинаковое.
std::shared_ptr<FileReader> make_demo_reader(std::span<const Candidate> files);
}
