// Правила обновления: сравнение версий, описание выпуска, настройки. Без сети.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace diskcity {

using Version = std::array<std::uint32_t, 3>;
// Только «1.2.3»: версия попадает в адрес и в имя файла, лишних знаков быть не должно.
std::optional<Version> parse_version(std::string_view text);
bool newer(std::string_view candidate, std::string_view current); // непонятная версия не новее

// Файл update.txt, который CI кладёт в каждый релиз рядом с установщиком.
struct UpdateInfo {
    std::string version;
    std::uint64_t size = 0;
    std::string sha256; // 64 строчные шестнадцатеричные цифры
};
std::optional<UpdateInfo> parse_update(std::string_view text);

struct Settings {
    bool auto_update = true;
    bool explorer_menu = true; // «Сканировать в DiskCity» в меню Проводника
    std::string tried; // версия, которую уже пробовали поставить: не повторяем без спроса
    std::vector<std::string> skip; // папки, которые не сканировать, UTF-8
};
Settings parse_settings(std::string_view text);
std::string format_settings(const Settings& s);

} // namespace diskcity
