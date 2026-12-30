// Обновление в Windows: скачать установщик из релизов, проверить и запустить.
#pragma once

#include <diskcity/update.hpp>

#include <filesystem>
#include <optional>
#include <string>

namespace diskcity {

inline constexpr const char* kSetupName = "DiskCity-windows-x64-setup.exe";

// Все вызовы долгие, только из фонового потока. releases: адрес страницы
// релизов. При неудаче problem объясняет почему.
std::optional<UpdateInfo> latest_release(const std::string& releases, std::string& problem);
// Кладёт установщик в folder и возвращает путь. Файл с чужим размером или
// хешем не остаётся.
std::filesystem::path download_setup(const std::string& releases, const UpdateInfo& info,
                                     const std::filesystem::path& folder, std::string& problem);

// Проверяет хеш ещё раз и запускает. Пока идёт проверка, подменить файл нельзя.
bool run_setup(const std::filesystem::path& setup, const UpdateInfo& info, const std::wstring& arguments);

} // namespace diskcity
