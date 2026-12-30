// Поиск по именам во всём дереве. Миллион имён просматривается за доли секунды,
// но всё равно из фонового потока.
#pragma once

#include <diskcity/tree.hpp>

#include <atomic>

namespace diskcity {

struct Found {
    std::vector<NodeId> best;    // самые большие, по убыванию
    std::uint64_t files = 0;     // сколько нашлось всего
    std::uint64_t folders = 0;
    std::uint64_t bytes = 0;     // сумма найденных файлов
};

// Имя должно содержать каждое слово запроса. Регистр и «ё» не важны.
// stop прерывает поиск, результат тогда неполный.
Found find_by_name(const Tree& tree, std::u16string_view query, std::size_t limit,
                   const std::atomic<bool>* stop = nullptr);

} // namespace diskcity
