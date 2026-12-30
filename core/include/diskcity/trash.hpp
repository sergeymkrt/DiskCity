// Правила удаления. Удалять можно только в корзину, по одному файлу и не из
// системных папок. Здесь сами правила и слова для человека, без вызовов системы:
// как они выполняются в Windows, написано в windows_trash.cpp.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace diskcity {

enum class TrashRefusal : std::uint8_t {
    None,           // можно
    NotFound,
    Changed,        // файл изменился, пока человек читал вопрос
    NotAFile,       // папка
    Link,
    CloudOnly,
    SystemFolder,   // Windows, Program Files, ProgramData
    SystemRoot,     // прямо в корне системного диска
    InRecycleBin,
    NetworkDrive,
    RemovableDrive,
    BinDisabled,    // корзина выключена в её свойствах или политикой
    TooBig,         // больше всей корзины
    BinFull,        // не влезает, пока там лежит другое
    BadName,        // Проводник прочитал бы это имя как другое
    PathTooLong,
    Denied,
    Busy,
    Unsupported,    // система без корзины
    Failed,
};

// Что известно о файле перед удалением. Ровно этот файл потом и удаляется.
struct TrashCheck {
    TrashRefusal refusal = TrashRefusal::Failed;
    std::u16string path;         // настоящий путь, без ссылок и коротких имён
    std::uint64_t size = 0;
    std::int64_t mtime = 0;      // секунды с 1970 года
    std::uint64_t written = 0;   // то же, но точно: для сравнения
    std::uint64_t volume = 0;    // вместе с id однозначно называют файл
    std::array<std::uint8_t, 16> id{};
    bool synced = false;         // лежит в OneDrive или другом облаке
    std::uint64_t bin_used = 0, bin_capacity = 0;
    [[nodiscard]] bool ok() const { return refusal == TrashRefusal::None; }
};

struct TrashResult {
    enum class State : std::uint8_t {
        Moved,  // файл в корзине
        Kept,   // файл остался на месте, причина в refusal
        Lost,   // файла нет ни на месте, ни в корзине
    };
    State state = State::Kept;
    TrashRefusal refusal = TrashRefusal::Failed;
};

// Все пути настоящие: полные, без ссылок, коротких имён и префикса \\?\.
struct ProtectedPlaces {
    std::vector<std::u16string> folders; // вместе со всем содержимым
    std::u16string system_drive;         // «C:\»: защищены файлы прямо в корне
};
TrashRefusal check_place(std::u16string_view file, const ProtectedPlaces& places);
// Путь лежит в folder или совпадает с ней. Регистр не важен.
bool is_inside(std::u16string_view path, std::u16string_view folder);

// Поместится ли файл. Windows, когда корзине тесно, молча стирает из неё старое,
// поэтому файл принимаем, только если места хватает и так.
TrashRefusal check_bin(std::uint64_t size, std::uint64_t used, std::uint64_t capacity);
// Размер корзины, который Windows назначает диску, пока его не меняли.
std::uint64_t default_bin_capacity(std::uint64_t volume_size);

// Почему нельзя и что с этим делать. Пусто для None.
std::string refusal_text(const TrashCheck& check);

} // namespace diskcity
