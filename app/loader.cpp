#include "loader.hpp"

#include "demo.hpp"
#include "platform.hpp"

#include <chrono>
#include <ctime>

namespace diskcity {

Town build_town(const Disk& disk, NodeId root) {
    constexpr std::size_t kLargest = 20;
    const std::shared_lock lock(disk.guard);
    return {root, make_city_model(build_city(disk.tree, root), std::time(nullptr)),
            disk.tree.largest_files(kLargest, root)};
}

struct Loader::Shared {
    std::atomic<bool> cancel{false};
    std::atomic<std::uint64_t> used{0};
    mutable std::mutex mutex;
    State state = State::Scanning;
    ScanProgress progress;
    std::string error;
    std::unique_ptr<LoadedCity> city;

    void finish(State s, std::string why = {}) {
        const std::lock_guard lock(mutex);
        state = s;
        error = std::move(why);
    }

    void build(Tree tree, const ScanProgress& p, bool demo = false) {
        {
            const std::lock_guard lock(mutex);
            state = State::Building;
            progress = p;
        }
        auto ready = std::make_unique<LoadedCity>();
        ready->disk = std::make_shared<Disk>();
        ready->disk->tree = std::move(tree);
        ready->disk->scan = p;
        ready->disk->demo = demo;
        ready->town = build_town(*ready->disk, ready->tree().root());
        if (ready->town.model.city.buildings.empty())
            return finish(State::Failed, "Здесь нет файлов, которые занимают место.");
        const std::lock_guard lock(mutex);
        city = std::move(ready);
        state = cancel ? State::Cancelled : State::Ready;
    }
};

namespace {

std::string reason(ListStatus s) {
    switch (s) {
    case ListStatus::Denied: return "Нет доступа к этой папке.";
    case ListStatus::NotFound: return "Такой папки нет.";
    case ListStatus::Link: return "Это ссылка на другую папку. Выберите саму папку.";
    case ListStatus::CloudOnly: return "Эта папка есть только в облаке.";
    default: return "Папка не читается.";
    }
}

// Нехватка памяти в фоновом потоке не должна закрывать программу молча.
template <class Shared, class F>
void run_in_background(std::shared_ptr<Shared> shared, F work) {
    std::thread([shared, work] {
        try {
            work(*shared);
        } catch (const std::exception&) {
            shared->finish(Loader::State::Failed, "Не хватило памяти на такой большой диск.");
        }
    }).detach();
}

} // namespace

Loader::Loader(std::u16string typed_path) : shared_(std::make_shared<Shared>()) {
    run_in_background(shared_, [path = std::move(typed_path)](Shared& s) {
        const std::u16string root = platform::normalize_path(path);
        if (root.empty()) return s.finish(State::Failed, "Это не похоже на путь к диску или папке.");
        s.used = platform::used_bytes(root);
        Scan scan(root, platform::disk_reader());
        while (scan.state() == ScanState::Running) {
            if (s.cancel) {
                scan.cancel();
                return s.finish(State::Cancelled);
            }
            {
                ScanProgress p = scan.progress();
                const std::lock_guard lock(s.mutex);
                s.progress = std::move(p);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
        }
        if (scan.state() == ScanState::Failed) return s.finish(State::Failed, reason(scan.root_status()));
        if (scan.state() != ScanState::Done || s.cancel) return s.finish(State::Cancelled);
        s.build(std::move(*scan.take_tree()), scan.progress());
    });
}

Loader::Loader(std::size_t demo_files) : shared_(std::make_shared<Shared>()) {
    run_in_background(shared_, [demo_files](Shared& s) {
        Tree tree = make_demo_tree(demo_files, std::time(nullptr));
        ScanProgress p;
        p.files = tree[0].file_count;
        p.bytes = tree[0].size;
        s.build(std::move(tree), p, true);
    });
}

Loader::~Loader() { cancel(); }
void Loader::cancel() { shared_->cancel = true; }

Loader::State Loader::state() const {
    const std::lock_guard lock(shared_->mutex);
    return shared_->state;
}
ScanProgress Loader::progress() const {
    const std::lock_guard lock(shared_->mutex);
    return shared_->progress;
}
std::uint64_t Loader::used_bytes() const { return shared_->used; }
std::string Loader::error() const {
    const std::lock_guard lock(shared_->mutex);
    return shared_->error;
}
std::unique_ptr<LoadedCity> Loader::take() {
    const std::lock_guard lock(shared_->mutex);
    return std::move(shared_->city);
}

} // namespace diskcity
