// Чтение настоящего диска Windows. Сканер файлы не открывает. Поиск одинаковых
// файлов читает содержимое, но только тех, что целиком лежат на диске: OneDrive не
// получает повода что-то скачать.
#pragma once

#include <diskcity/duplicates.hpp>
#include <diskcity/scanner.hpp>

namespace diskcity {

// Приводит ввод человека к полному пути: «c:», «C:/Games/», «"D:\Мои видео"».
// Пустая строка, если это не путь к диску или сетевой папке.
std::u16string normalize_root(std::u16string_view input);
// С префиксом \\?\ Windows не ограничивает путь 260 символами и не «исправляет»
// имена с точкой или пробелом на конце.
std::u16string extended_path(const std::u16string& path);
std::shared_ptr<DirectoryReader> make_windows_reader();
std::shared_ptr<FileReader> make_windows_file_reader();
// Занято на диске, если путь это корень диска, иначе 0. Нужно для процентов.
std::uint64_t used_bytes_of_drive(const std::u16string& root);

} // namespace diskcity
