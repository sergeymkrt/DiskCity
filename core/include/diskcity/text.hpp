// Подписи для людей. Общие для окна и проверочной программы.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace diskcity {

std::string utf8(std::u16string_view s);     // непарный суррогат становится U+FFFD
std::u16string utf16(std::string_view s);     // испорченный UTF-8 становится U+FFFD
std::string human(std::uint64_t bytes);      // «2,4 ГБ»
std::string grouped(std::uint64_t n);        // «1 304 310»
std::string date(std::int64_t unix_seconds); // «30.12.2026», пусто, если даты нет
std::string moment(std::int64_t unix_seconds); // «30.12 18:40»
// Путь в несколько строк не шире columns знаков: рвётся после «\\» или пробела,
// а слишком длинное имя где придётся. Очень длинный путь сокращается в середине.
// max_lines = 0: показать целиком.
std::string wrapped_path(std::u16string_view path, std::size_t columns, std::size_t max_lines = 8);
// «1 файл», «3 файла», «11 файлов».
std::string files_count(std::uint64_t n);
std::string folders_count(std::uint64_t n);

// Строчная буква: латиница, кириллица, греческий. Одинаково на любом языке системы.
char16_t fold_case(char16_t c);
char16_t fold_name(char16_t c); // то же для поиска: ещё и «ё» как «е»

} // namespace diskcity
