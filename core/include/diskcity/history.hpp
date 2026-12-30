// Что выросло с прошлого сканирования. После каждого сканирования размеры папок
// от 1 МБ сохраняются в файл на этом же компьютере. Никуда не отправляются.
#pragma once

#include <diskcity/tree.hpp>

#include <filesystem>
#include <optional>

namespace diskcity {

inline constexpr std::uint64_t kSavedFrom = 1 << 20; // папки меньше не запоминаем

struct SavedFolder {
    std::u16string name;   // у первой полный путь
    std::uint32_t parent = 0;
    std::uint32_t first_child = 0, child_count = 0; // дети идут подряд и после родителя
    std::uint64_t size = 0;
    bool unread = false;   // тогда папку не удалось прочитать
};
struct Snapshot {
    std::int64_t time = 0;
    std::vector<SavedFolder> folders; // пусто: снимка нет
};

Snapshot take_snapshot(const Tree& tree, std::int64_t time);
std::string pack(const Snapshot& s);
std::optional<Snapshot> unpack(std::string_view bytes); // пусто, если файл испорчен

struct Change {
    NodeId node = kNoNode;     // папка; если её больше нет, то ближайшая уцелевшая
    std::u16string gone;       // имя исчезнувшей папки
    std::int64_t delta = 0;    // на сколько байт изменилась
    bool fresh = false;        // раньше её не было или в ней было меньше 1 МБ
};
struct Growth {
    std::int64_t since = 0;    // время прошлого снимка, 0: сравнивать не с чем
    bool known = false;        // была ли тогда эта папка
    std::uint64_t before = 0, now = 0;
    std::vector<Change> grew, shrank; // сначала самые большие
};
// Каждый байт относится к одной папке, самой глубокой, где набралось smallest.
// Мелочь поднимается выше, пока не наберётся. Непрочитанные папки не сравниваются.
Growth compare(const Tree& tree, NodeId folder, const Snapshot& old, std::uint64_t smallest, std::size_t limit);

// Папка со снимками. Для каждого просканированного места хранится до четырёх.
class History {
public:
    explicit History(std::filesystem::path folder) : folder_(std::move(folder)) {}
    // Когда сняты, от старых к новым.
    [[nodiscard]] std::vector<std::int64_t> times(std::u16string_view root) const;
    [[nodiscard]] std::optional<Snapshot> load(std::u16string_view root, std::int64_t time) const;
    // Сохраняет снимок и убирает лишние старые.
    bool save(const Snapshot& s) const;

private:
    [[nodiscard]] std::string prefix(std::u16string_view root) const;
    [[nodiscard]] std::filesystem::path file(std::u16string_view root, std::int64_t time) const;
    std::filesystem::path folder_;
};

// С каким снимком сравнивать, пока человек не выбрал сам: последний, которому хотя
// бы полдня, иначе самый старый. 0, если снимков нет.
std::int64_t best_time(const std::vector<std::int64_t>& times, std::int64_t now);
// Какие снимки оставить. times по возрастанию, последний только что сделан.
std::vector<std::int64_t> worth_keeping(std::vector<std::int64_t> times);

} // namespace diskcity
