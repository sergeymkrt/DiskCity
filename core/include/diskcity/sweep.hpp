// Очистка кэша целой папкой, но всё равно через корзину. Сами папки остаются на
// месте, занятые файлы и всё непонятное пропускаются.
#pragma once

#include <diskcity/overview.hpp>
#include <diskcity/scanner.hpp>
#include <diskcity/trash.hpp>

#include <atomic>
#include <string>
#include <unordered_map>
#include <vector>

namespace diskcity {

// Можно ли предлагать очистку такого вида целиком. Установщики и недокачанное
// человек разбирает сам, а остатки Windows убирает сама Windows.
bool can_sweep(JunkKind kind);

struct Moved {
    TrashResult result;
    TrashCheck check; // подробности отказа
};
class Mover {
public:
    virtual ~Mover() = default;
    // Кладёт в корзину один файл или одну папку со всем содержимым.
    virtual Moved move(const std::u16string& path, bool folder, std::uint64_t size) = 0;
};

struct SweepProgress {
    std::atomic<std::uint64_t> bytes{0}; // уже в корзине
    std::atomic<bool> stop{false};
};

struct SweepResult {
    std::vector<std::u16string> moved; // файлы и папки, которые теперь в корзине
    std::uint64_t bytes = 0;
    std::uint64_t left = 0;            // сколько файлов осталось: заняты, свежие или закрыты
    bool stopped = false;              // остановил человек
    TrashCheck halt = [] { TrashCheck c; c.refusal = TrashRefusal::None; return c; }(); // почему пришлось прекратить, например корзина полна
    bool lost = false;                 // Windows стёрла что-то мимо корзины: сразу прекращаем
};

struct SweepRules {
    std::int64_t newest = INT64_MAX;   // более свежие файлы не трогаем
    std::size_t longest_path = 259;    // длиннее корзина не принимает
};

// places: полные пути папок (их содержимое уходит) и отдельных файлов.
struct SweepPlace {
    std::u16string path;
    bool folder = true;
    std::uint64_t size = 0;
};
SweepResult sweep(const std::vector<SweepPlace>& places, DirectoryReader& reader, Mover& mover,
                  const SweepRules& rules, SweepProgress& progress);

// Находит узлы дерева по полным путям Windows. Чего в дереве нет, пропускает.
std::vector<NodeId> nodes_at(const Tree& tree, const std::vector<std::u16string>& paths);

} // namespace diskcity
