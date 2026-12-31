// Дерево просканированной папки. Узлы лежат в одном массиве: дети идут подряд
// и всегда после родителя, поэтому суммы считаются одним проходом с конца.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace diskcity {

using NodeId = std::uint32_t;
inline constexpr NodeId kNoNode = 0xffffffffu;

enum class FileType : std::uint8_t { Other, Video, Game, Archive, Code, Image };
inline constexpr int kFileTypeCount = 6;

// По расширению. Папки игр (Steam, Epic и другие) распознаёт Tree::finish.
FileType file_type_of(std::u16string_view name);
// Папка, всё содержимое которой считается игрой.
bool is_game_folder(std::u16string_view parent_name, std::u16string_view name);

// Запись каталога в том виде, в каком её отдаёт файловая система.
struct Entry {
    std::u16string_view name; // UTF-16 без проверки: в Windows бывают и непарные суррогаты
    std::uint64_t size = 0;   // сколько файл занимает; у файла только в облаке 0
    std::int64_t mtime = 0;   // секунды с 1970 года
    bool directory = false;
    bool link = false;        // symlink, junction или точка монтирования: внутрь не заходим
    bool cloud = false;       // содержимое только в облаке
};

struct Node {
    std::uint64_t size = 0;         // сейчас; у папки сумма по содержимому
    std::uint64_t scanned_size = 0; // при сканировании: по нему строится раскладка
    std::int64_t mtime = 0;         // у папки самая свежая дата файлов внутри
    std::uint32_t name_offset = 0;
    NodeId parent = kNoNode;
    NodeId first_child = kNoNode;
    std::uint32_t child_count = 0;
    std::uint32_t file_count = 0;   // сколько файлов осталось; у файла 1 или 0
    std::uint16_t name_length = 0;
    FileType type = FileType::Other;
    bool directory : 1 = false;
    bool cloud : 1 = false;
    bool unread : 1 = false;        // папку не удалось прочитать
    bool removed : 1 = false;
    bool skipped : 1 = false;       // человек просил сюда не заходить
};

class Tree {
public:
    // Корень хранит полный путь, остальные узлы только имя.
    explicit Tree(std::u16string_view root_path = {});

    // Добавляет всё содержимое папки за один вызов и возвращает первый узел.
    NodeId add_children(NodeId parent, std::span<const Entry> entries);
    void mark_unread(NodeId id) { nodes_[id].unread = true; }
    void mark_skipped(NodeId id) { nodes_[id].skipped = true; }
    // Вызывается один раз, когда добавлено всё: суммы, даты, типы.
    void finish();

    // Файл удалён с диска. Узел остаётся на месте, чтобы город не перемешался.
    // Возвращает false, если это папка или файл уже удалён.
    bool remove_file(NodeId id);
    // То же для папки со всем содержимым или одного файла. Возвращает число файлов.
    std::size_t remove_all(NodeId id);

    NodeId root() const { return 0; }
    std::size_t size() const { return nodes_.size(); }
    const Node& operator[](NodeId id) const { return nodes_[id]; }
    std::u16string_view name(NodeId id) const {
        return {names_.data() + nodes_[id].name_offset, nodes_[id].name_length};
    }
    std::u16string path(NodeId id) const;
    // Лежит ли узел в этой папке на любой глубине. Сама папка тоже считается.
    bool inside(NodeId id, NodeId folder) const;
    // Самые большие файлы внутри папки, по убыванию.
    std::vector<NodeId> largest_files(std::size_t count, NodeId folder = 0) const;

private:
    std::uint32_t store_name(std::u16string_view name);

    std::vector<Node> nodes_;
    std::vector<char16_t> names_;
    char16_t separator_ = u'\\'; // «/», если корень это путь Linux
};

// Копия дерева, где содержимое папки взято из part: её просканировали отдельно.
// Удалённые файлы в копию не попадают, номера узлов в ней другие.
Tree with_folder(const Tree& tree, NodeId folder, const Tree& part);
// Папка по полному пути, в Windows без учёта регистра. kNoNode, если её нет.
NodeId folder_at(const Tree& tree, std::u16string_view path);
// Один и тот же путь? В Windows регистр не важен.
bool same_path(std::u16string_view a, std::u16string_view b);

// Что внутри папки не вошло в размер.
struct LeftOut {
    std::uint64_t unread = 0, skipped = 0, cloud_files = 0;
};
LeftOut left_out(const Tree& tree, NodeId folder);

} // namespace diskcity
