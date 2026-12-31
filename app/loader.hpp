// Сканирование и постройка города в фоне. Окно только спрашивает, что готово.
#pragma once

#include <diskcity/city_model.hpp>
#include <diskcity/duplicates.hpp>
#include <diskcity/history.hpp>
#include <diskcity/overview.hpp>
#include <diskcity/scanner.hpp>

#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <string>
#include <thread>
#include <vector>

namespace diskcity {

// Одно значение из фонового потока. Поток никто не ждёт: диск может зависнуть.
template <class T>
class Later {
public:
    template <class F>
    static Later run(F make) {
        Later l;
        l.box_ = std::make_shared<Box>();
        std::thread([box = l.box_, make = std::move(make)] {
            T value = make();
            const std::lock_guard lock(box->mutex);
            box->value = std::move(value);
        }).detach();
        return l;
    }
    [[nodiscard]] bool pending() const { return box_ != nullptr; }
    std::optional<T> take() {
        if (!box_) return std::nullopt;
        std::optional<T> out;
        {
            const std::lock_guard lock(box_->mutex);
            out.swap(box_->value);
        }
        if (out) box_.reset();
        return out;
    }

private:
    struct Box {
        std::mutex mutex;
        std::optional<T> value;
    };
    std::shared_ptr<Box> box_;
};

// Просканированный диск. Меняется только в потоке окна, под guard; фоновые
// потоки читают дерево тоже под guard.
struct Disk {
    Tree tree;
    ScanProgress scan;
    bool demo = false; // файлы выдуманные
    std::vector<NodeId> system; // системные папки: лишнего в них не ищем
    std::vector<std::int64_t> scans;      // когда это место сканировали раньше
    std::shared_ptr<const Snapshot> base; // с каким из них сравниваем, пусто в первый раз
    mutable std::shared_mutex guard;
};

// Город для одной папки: всего диска или района, в который вошли.
struct Town {
    NodeId root = 0;
    CityModel model;
    std::vector<NodeId> largest; // самые большие файлы внутри
    Overview overview;           // типы, старые файлы, кэш
    Growth growth;               // что изменилось с прошлого сканирования
};
Town build_town(const Disk& disk, NodeId root);

// Другой снимок для сравнения. Пусто, если он не прочитался.
struct Comparison {
    std::shared_ptr<const Snapshot> base;
    NodeId folder = 0;
    Growth growth;
};
Comparison compare_with(const Disk& disk, NodeId folder, std::int64_t time);

// Ищет одинаковые файлы внутри папки. Читает содержимое, поэтому может идти долго.
Duplicates search_duplicates(const Disk& disk, NodeId folder, DuplicateProgress& progress);

// Копия файла, который собираются удалить.
struct Twin {
    std::u16string path;
    FileInfo info;
};
// Путь первой копии, которая всё ещё на месте и не менялась. Пусто, если таких нет.
std::u16string living_twin(const std::vector<Twin>& twins);

struct LoadedCity {
    std::shared_ptr<Disk> disk;
    Town town;
    [[nodiscard]] const Tree& tree() const { return disk->tree; }
};

class Loader {
public:
    enum class State { Scanning, Building, Ready, Cancelled, Failed };

    // skip: папки, в которые не заходить.
    Loader(std::u16string typed_path, std::vector<std::u16string> skip);
    // Сканирует заново только folder, остальное берёт из disk. Потом показывает папку view.
    Loader(std::shared_ptr<const Disk> disk, NodeId folder, NodeId view, std::vector<std::u16string> skip);
    explicit Loader(std::size_t demo_files);
    ~Loader();
    Loader(const Loader&) = delete;
    Loader& operator=(const Loader&) = delete;

    void cancel();
    [[nodiscard]] State state() const;
    [[nodiscard]] ScanProgress progress() const;
    [[nodiscard]] std::uint64_t used_bytes() const; // занято на диске, 0 если неизвестно
    [[nodiscard]] std::string error() const;
    std::unique_ptr<LoadedCity> take(); // один раз, после Ready

private:
    struct Shared;
    std::shared_ptr<Shared> shared_;
};

} // namespace diskcity
