// Поиск одинаковых файлов. Одинаковыми считаются только те, что совпали байт в
// байт. Файлы открываются лишь на чтение и только по просьбе человека.
#pragma once

#include <diskcity/tree.hpp>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace diskcity {

struct FileInfo {
    std::uint64_t length = 0;
    std::uint64_t written = 0;  // время изменения, только для сравнения
    std::uint64_t volume = 0;   // вместе с id однозначно называют файл
    std::array<std::uint8_t, 16> id{};
    bool operator==(const FileInfo&) const = default;
    bool same_file(const FileInfo& o) const { return volume == o.volume && id == o.id; }
};

class OpenFile {
public:
    virtual ~OpenFile() = default;
    virtual bool info(FileInfo& out) const = 0;
    // Заполняет всё out или возвращает false.
    virtual bool read(std::uint64_t from, std::span<std::byte> out) = 0;
};

class FileReader {
public:
    virtual ~FileReader() = default;
    // Пусто, если это не обычный файл, он только в облаке или не открывается.
    virtual std::unique_ptr<OpenFile> open(const std::u16string& path) = 0;
};

struct Candidate {
    NodeId node = kNoNode;
    std::u16string path;
    std::uint64_t size = 0;
};
// Файлы, у которых есть ровесник по размеру: сначала самые большие. Игры, системные
// папки и корзину не трогаем: там одинаковые файлы нужны.
std::vector<Candidate> duplicate_candidates(const Tree& tree, NodeId folder, std::span<const NodeId> system,
                                            std::uint64_t smallest);

struct DuplicateGroup {
    struct Copy {
        NodeId node = kNoNode;
        FileInfo info;
    };
    std::uint64_t size = 0;      // одного файла
    std::vector<Copy> copies;    // не меньше двух
    std::uint64_t extra() const { return size * (copies.size() - 1); } // сколько занимают лишние
};

struct Duplicates {
    NodeId folder = 0;                  // где искали
    std::vector<DuplicateGroup> groups; // сначала те, где лишнего больше
    std::uint64_t unread = 0;           // не открылись или менялись во время чтения
    bool finished = false;              // false: поиск остановлен

    std::uint64_t extra() const;
    const DuplicateGroup* group_of(NodeId node) const;
    void drop_removed(const Tree& tree); // после удаления файла
};

struct DuplicateProgress {
    std::atomic<std::uint64_t> done{0}, total{0}; // байты
    std::atomic<bool> stop{false};
};

Duplicates find_duplicates(std::span<const Candidate> candidates, FileReader& reader, DuplicateProgress& progress);

} // namespace diskcity
