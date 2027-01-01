// Поиск по именам во всём дереве. Миллион имён просматривается за доли секунды,
// но всё равно из фонового потока.
#pragma once

#include <diskcity/tree.hpp>

#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace diskcity {

struct Found {
    std::vector<NodeId> best;    // самые большие, по убыванию
    std::uint64_t files = 0;     // сколько нашлось всего
    std::uint64_t folders = 0;
    std::uint64_t bytes = 0;     // сумма найденных файлов
};

// Из чего состоит запрос. Слова и условия пишут вперемешку, все они должны выполняться:
//   фильм 2024          имя содержит каждое слово
//   *.mp4 или *.mp4;*.mkv   имя целиком подходит под маску
//   > 1 ГБ, <500мб      размер; без единицы это мегабайты
//   старше 2 лет, новее недели   дата изменения
//   тип:видео           вид файла
enum class Filter { Name, Size, Age, Type };
struct Query {
    struct Part {
        Filter filter = Filter::Name;
        std::u16string text; // как написал человек, пробелы внутри одиночные
    };
    std::vector<Part> parts;
    std::vector<std::u16string> words;              // в нижнем регистре, как и маски
    std::vector<std::vector<std::u16string>> masks; // из каждой группы подходит хотя бы одна
    std::uint64_t min_size = 0, max_size = UINT64_MAX;
    std::int64_t changed_after = INT64_MIN, changed_before = INT64_MAX;
    std::optional<FileType> type;

    [[nodiscard]] bool empty() const;
    // Текст условия этого вида, пусто, если его нет.
    [[nodiscard]] std::u16string text_of(Filter f) const;
};
Query parse_query(std::u16string_view text, std::int64_t now);
// Тот же запрос, где условия этого вида заменены на text. Пустой text убирает их.
std::u16string with_filter(std::u16string_view query, Filter f, std::u16string_view text);

// Подходит ли имя под маску: * это сколько угодно знаков, ? ровно один.
bool matches_mask(std::u16string_view name, std::u16string_view mask);

// Папки находятся только по имени и размеру: дата и вид есть лишь у файлов.
// marks: сюда по номеру узла попадает всё найденное, а не только limit самых больших.
Found find(const Tree& tree, const Query& query, std::size_t limit, const std::atomic<bool>* stop = nullptr,
           std::vector<bool>* marks = nullptr);

// Отметка папки переходит на всё, что внутри.
void spread_marks(const Tree& tree, std::vector<bool>& marks);

// Имя должно содержать каждое слово запроса. Регистр и «ё» не важны.
// stop прерывает поиск, результат тогда неполный.
Found find_by_name(const Tree& tree, std::u16string_view query, std::size_t limit,
                   const std::atomic<bool>* stop = nullptr);

} // namespace diskcity
