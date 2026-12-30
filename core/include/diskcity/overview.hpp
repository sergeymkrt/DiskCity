// Что в папке занимает место и что из этого можно убрать: типы файлов, большие
// старые файлы, кэш и временные файлы. Всё считается по списку файлов, без диска.
#pragma once

#include <diskcity/search.hpp>
#include <diskcity/tree.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace diskcity {

// Системные папки, которые есть в дереве. Если сам корень лежит внутри одной из
// них, это корень. Регистр не важен.
std::vector<NodeId> find_folders(const Tree& tree, std::span<const std::u16string> paths);

enum class JunkKind : std::uint8_t {
    Bin,        // корзина
    Temp,       // временные папки
    Updates,    // остатки обновлений Windows
    Browser,    // кэш браузеров
    Apps,       // кэш остальных программ
    Graphics,   // кэш шейдеров
    Packages,   // скачанные пакеты разработчика
    Launchers,  // загрузки драйверов, лаунчеров и модов
    Installers, // установщики в «Загрузках»
    Leftovers,  // .tmp и недокачанное
    Dumps,      // отчёты о сбоях
};

struct Junk {
    JunkKind kind = JunkKind::Temp;
    std::vector<NodeId> best;    // самые большие папки и файлы, по убыванию
    std::uint64_t places = 0;    // сколько их всего
    std::uint64_t bytes = 0;
};

inline constexpr std::array<int, 3> kOldYears{1, 2, 5};

struct Overview {
    std::array<Found, kFileTypeCount> types;       // по номеру FileType
    std::array<Found, kOldYears.size()> old;       // не менялись столько лет
    std::vector<Junk> junk;                        // по убыванию размера
};

// system: папки, где удалять нельзя. Старые файлы и пакеты в них не ищем.
Overview make_overview(const Tree& tree, NodeId folder, std::span<const NodeId> system,
                       std::int64_t now, std::size_t limit);

const char* junk_title(JunkKind kind);
// Что это и как убрать. linux: дерево снято в Linux.
std::string junk_advice(JunkKind kind, bool linux_paths);

} // namespace diskcity
