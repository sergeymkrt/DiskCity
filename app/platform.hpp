// Всё, что зависит от системы.
#pragma once

#include <diskcity/scanner.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace diskcity::platform {

void init_process();                     // журнал и выбор видеокарты
void show_error(const std::string& text);
std::vector<std::u16string> arguments(int argc, char** argv); // без имени программы
bool secondary_button_down();            // правая или средняя кнопка мыши зажата
double double_click_seconds();

struct Drive {
    std::u16string root;  // «C:\»
    std::u16string label;
    std::uint64_t used = 0, total = 0; // 0 у сетевых: их не опрашиваем
};
// Оба вызова могут долго ждать, поэтому только из фонового потока.
std::vector<Drive> drives();
std::u16string choose_folder();          // пусто, если человек передумал

std::u16string normalize_path(const std::u16string& typed);
std::uint64_t used_bytes(const std::u16string& root);
std::shared_ptr<DirectoryReader> disk_reader();

} // namespace diskcity::platform
