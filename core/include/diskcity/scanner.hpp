// Сканирование в фоне. Окно запускает Scan и раз в кадр спрашивает progress();
// ни один вызов не ждёт диска.
#pragma once

#include <diskcity/tree.hpp>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace diskcity {

enum class ListStatus : std::uint8_t {
    Ok,
    Denied,   // нет доступа
    NotFound,
    Link,     // это ссылка, а не папка
    CloudOnly, // содержимое папки ещё не получено из облака
    Error,
};

// Чтение одной папки. Реализация обязана выдерживать вызовы из разных потоков.
class DirectoryReader {
public:
    virtual ~DirectoryReader() = default;
    // sink возвращает false, если чтение пора прекратить.
    virtual ListStatus list(const std::u16string& path,
                            const std::function<bool(const Entry&)>& sink) = 0;
};

struct ScanProgress {
    std::uint64_t files = 0, folders = 0, bytes = 0;
    std::uint64_t denied = 0;       // папки без доступа
    std::uint64_t failed = 0;       // папки, которые не прочитались по другой причине
    std::uint64_t links = 0;        // пропущенные ссылки
    std::uint64_t cloud_files = 0;  // файлы только в облаке: учтены с нулевым размером
    std::uint64_t cloud_folders = 0; // папки, которые пришлось бы запрашивать из облака
    std::uint64_t skipped = 0;      // папки, в которые человек просил не заходить
    std::u16string current;         // папка, которая читается сейчас
};

enum class ScanState : std::uint8_t { Running, Done, Cancelled, Failed };

class Scan {
public:
    // threads = 0: подобрать по процессору. skip: полные пути папок, в которые не
    // заходить; на саму root это не действует.
    Scan(std::u16string root, std::shared_ptr<DirectoryReader> reader, unsigned threads = 0,
         std::vector<std::u16string> skip = {});
    // Не ждёт рабочие потоки: они могут стоять на зависшем сетевом диске.
    ~Scan();
    Scan(const Scan&) = delete;
    Scan& operator=(const Scan&) = delete;

    void cancel();
    ScanState state() const;
    ScanProgress progress() const;
    ListStatus root_status() const; // причина, если state() == Failed
    // Готовое дерево, один раз и только после Done.
    std::optional<Tree> take_tree();

private:
    struct Shared;
    std::shared_ptr<Shared> shared_;
};

} // namespace diskcity
