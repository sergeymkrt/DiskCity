// Всё, что зависит от системы.
#pragma once

#include <diskcity/duplicates.hpp>
#include <diskcity/scanner.hpp>
#include <diskcity/sweep.hpp>
#include <diskcity/trash.hpp>
#include <diskcity/update.hpp>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace diskcity::platform {

void init_process();                     // журнал и выбор видеокарты
std::string log_place();                 // где лежит журнал, для сообщений человеку
std::string app_folder();                // где лежит программа, UTF-8, с чертой на конце
void style_window();                     // тёмный заголовок в цвет окна; вызывать, когда окно уже есть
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
// Куда сохранить файл. Пусто, если человек передумал. О замене спрашивает само окно.
std::filesystem::path choose_save_file(const std::u16string& suggested);
// Почему окно выбора папки открыть нечем. Пусто, если всё в порядке.
std::string no_folder_dialog();

std::u16string normalize_path(const std::u16string& typed);
std::uint64_t used_bytes(const std::u16string& root);
// Сколько места на диске, где лежит папка, и сколько занимает его корзина. 0: неизвестно.
struct Room {
    std::uint64_t total = 0, free = 0, bin = 0;
};
Room room_of(const std::u16string& path); // из фонового потока
std::shared_ptr<DirectoryReader> disk_reader();
std::shared_ptr<FileReader> file_reader();    // содержимое, для поиска одинаковых файлов
std::vector<std::u16string> system_folders(); // здесь лишнего не ищем; из фонового потока

// Тоже только из фонового потока.
bool can_trash();                        // умеет ли программа удалять в корзину на этой системе
TrashCheck check_trash(const std::u16string& path);
TrashResult move_to_trash(const TrashCheck& check);
std::shared_ptr<Mover> bin_mover();      // пусто, если удалять система не умеет
bool show_in_folder(const std::u16string& path); // открыть папку и выделить в ней файл
const char* show_in_folder_label();     // подпись кнопки
bool open_trash();

std::filesystem::path scans_folder();    // размеры папок с прошлых сканирований
// Пункт «Сканировать в DiskCity» в меню Проводника. Только у установленной программы:
// копию без установки могут перенести или удалить. Из фонового потока.
bool set_explorer_menu(bool on);

// ---- Обновление ----
// Обновляет себя только копия, которую поставил установщик Windows. Портативная
// и Linux в сеть не ходят.
bool installed();
// Установщик как раз меняет файлы: надо сразу выйти, он откроет программу сам.
bool being_updated();
Settings load_settings();
void save_settings(const Settings& s);
// Открыта ещё одна установленная копия: при ней файлы не заменить.
bool other_copy_open();

struct ReadyUpdate {
    UpdateInfo info;
    std::string setup; // путь в UTF-8, пусто при неудаче
    std::string problem;
};
struct FoundUpdate {
    UpdateInfo info;     // version пуста, если новее ничего нет
    std::string problem;
};
FoundUpdate find_update();                       // из фонового потока
ReadyUpdate download_update(const UpdateInfo& info); // из фонового потока
// Последнее действие перед выходом. reopen: потом снова открыть программу.
bool start_update(const ReadyUpdate& update, bool reopen);
bool open_releases();                            // страница релизов в браузере, из фонового потока

} // namespace diskcity::platform
