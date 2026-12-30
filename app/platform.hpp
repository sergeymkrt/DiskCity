// Всё, что зависит от системы.
#pragma once

#include <diskcity/scanner.hpp>
#include <diskcity/trash.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace diskcity::platform {

void init_process();                     // журнал и выбор видеокарты
std::string log_place();                 // где лежит журнал, для сообщений человеку
void show_error(const std::string& text);
std::vector<std::u16string> arguments(int argc, char** argv); // без имени программы
bool secondary_button_down();            // правая или средняя кнопка мыши зажата
double double_click_seconds();

// Клавиши движения, зажатые сейчас: WASD или стрелки, Q и E, Shift.
struct Moves {
    float right = 0, forward = 0, turn = 0;
    bool fast = false;
    explicit operator bool() const { return right != 0 || forward != 0 || turn != 0; }
};
Moves held_moves();                      // пусто, если активно другое окно

struct Drive {
    std::u16string root;  // «C:\» или «/»
    std::u16string label;
    std::uint64_t used = 0, total = 0; // 0 у сетевых: их не опрашиваем
};
// Оба вызова могут долго ждать, поэтому только из фонового потока.
std::vector<Drive> drives();
std::u16string choose_folder();          // пусто, если человек передумал
// Почему окно выбора папки открыть нечем. Пусто, если всё в порядке.
std::string no_folder_dialog();

std::u16string normalize_path(const std::u16string& typed);
std::uint64_t used_bytes(const std::u16string& root);
std::shared_ptr<DirectoryReader> disk_reader();

// Тоже только из фонового потока.
bool can_trash();                        // умеет ли программа удалять в корзину на этой системе
TrashCheck check_trash(const std::u16string& path);
TrashResult move_to_trash(const TrashCheck& check);
bool show_in_folder(const std::u16string& path); // открыть папку и выделить в ней файл
const char* show_in_folder_label();     // подпись кнопки
bool open_trash();

} // namespace diskcity::platform
