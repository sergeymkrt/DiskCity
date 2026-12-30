// Подписи для людей. Общие для окна и проверочной программы.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace diskcity {

std::string utf8(std::u16string_view s);     // непарный суррогат становится U+FFFD
std::string human(std::uint64_t bytes);      // «2,4 ГБ»
std::string grouped(std::uint64_t n);        // «1 304 310»
std::string date(std::int64_t unix_seconds); // «30.12.2026», пусто, если даты нет
// Путь в несколько строк не шире columns знаков: рвётся после «\\» или пробела,
// а слишком длинное имя где придётся. Очень длинный путь сокращается в середине.
std::string wrapped_path(std::u16string_view path, std::size_t columns);
// «1 файл», «3 файла», «11 файлов».
std::string files_count(std::uint64_t n);

} // namespace diskcity
