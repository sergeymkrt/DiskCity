// Чтение настоящего диска Linux. Сканер файлы не открывает, читает только списки.
// Содержимое читает лишь поиск одинаковых файлов.
#pragma once

#include <diskcity/duplicates.hpp>
#include <diskcity/scanner.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace diskcity {

// Имя файла в Linux это просто байты. Те, что не складываются в UTF-8, храним
// непарными суррогатами: на экране это «�», а обратно выходит то же имя.
std::u16string from_native(std::string_view bytes);
std::string to_native(std::u16string_view name);

// Полный путь без лишних «.», «..» и «/». Сама выбранная папка может быть
// ссылкой: идём туда, куда она ведёт. Пустая строка, если путь пуст.
std::u16string normalize_linux_root(std::u16string_view input);
std::shared_ptr<DirectoryReader> make_linux_reader();
std::shared_ptr<FileReader> make_linux_file_reader();
// Занято на диске, если путь это точка монтирования, иначе 0.
std::uint64_t used_bytes_of_mount(const std::u16string& root);

struct Mount {
    std::string point, source, type;
    bool network = false;
};
// Диски, которые есть смысл показать человеку, из текста /proc/self/mountinfo.
std::vector<Mount> visible_mounts(std::string_view mountinfo);

} // namespace diskcity
