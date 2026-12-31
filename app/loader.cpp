#include "loader.hpp"

#include "demo.hpp"
#include "platform.hpp"

#include <algorithm>
#include <chrono>
#include <ctime>

namespace diskcity {

namespace {

constexpr std::size_t kListed = 60;

Growth growth_of(const Disk& disk, NodeId folder, const Snapshot* base) {
    constexpr std::uint64_t kMB = 1 << 20;
    if (!base) return {};
    return compare(disk.tree, folder, *base, std::clamp(disk.tree[folder].size / 1000, kMB, 10 * kMB), kListed);
}

std::shared_ptr<const Snapshot> load_snapshot(const Disk& disk, std::int64_t time) {
    if (time == 0) return nullptr;
    if (disk.demo) return std::make_shared<Snapshot>(make_demo_snapshot(disk.tree, time));
    auto s = History(platform::scans_folder()).load(disk.tree.name(disk.tree.root()), time);
    return s ? std::make_shared<Snapshot>(std::move(*s)) : nullptr;
}

} // namespace

Comparison compare_with(const Disk& disk, NodeId folder, std::int64_t time) {
    const std::shared_lock lock(disk.guard);
    Comparison c{load_snapshot(disk, time), folder, {}};
    c.growth = growth_of(disk, folder, c.base.get());
    return c;
}

Town build_town(const Disk& disk, NodeId root) {
    constexpr std::size_t kLargest = 20;
    const std::shared_lock lock(disk.guard);
    return {root, make_city_model(build_city(disk.tree, root), std::time(nullptr)),
            disk.tree.largest_files(kLargest, root),
            make_overview(disk.tree, root, disk.system, std::time(nullptr), kListed),
            growth_of(disk, root, disk.base.get())};
}

Duplicates search_duplicates(const Disk& disk, NodeId folder, DuplicateProgress& progress) {
    constexpr std::uint64_t kSmallest = 1 << 20; // мелочь места почти не занимает
    std::vector<Candidate> files;
    {
        const std::shared_lock lock(disk.guard);
        files = duplicate_candidates(disk.tree, folder, disk.system, kSmallest);
    }
    const auto reader = disk.demo ? make_demo_reader(files) : platform::file_reader();
    Duplicates out = find_duplicates(files, *reader, progress);
    out.folder = folder;
    return out;
}

std::u16string living_twin(const std::vector<Twin>& twins) {
    const auto reader = platform::file_reader();
    for (const Twin& t : twins) {
        FileInfo now;
        if (const auto f = reader->open(t.path); f && f->info(now) && now == t.info) return t.path;
    }
    return {};
}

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

} // namespace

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

    // Пусто, если не вышло: причина уже записана.
    std::optional<Tree> scan(const std::u16string& root, const std::vector<std::u16string>& skip, ScanProgress& p) {
        Scan scan(root, platform::disk_reader(), 0, skip);
        while (scan.state() == ScanState::Running) {
            if (cancel) {
                scan.cancel();
                return finish(State::Cancelled), std::nullopt;
            }
            {
                ScanProgress now = scan.progress();
                const std::lock_guard lock(mutex);
                progress = std::move(now);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
        }
        if (scan.state() == ScanState::Failed) return finish(State::Failed, reason(scan.root_status())), std::nullopt;
        if (scan.state() != ScanState::Done || cancel) return finish(State::Cancelled), std::nullopt;
        p = scan.progress();
        return scan.take_tree();
    }

    void start_building(const ScanProgress& p) {
        const std::lock_guard lock(mutex);
        state = State::Building;
        progress = p;
    }

    void show(std::unique_ptr<LoadedCity> ready) {
        if (ready->town.model.city.buildings.empty())
            return finish(State::Failed, "Здесь нет файлов, которые занимают место.");
        const std::lock_guard lock(mutex);
        city = std::move(ready);
        state = cancel ? State::Cancelled : State::Ready;
    }

    // Снимок для «Роста» не сохраняется: диск в нём был бы снят в разное время.
    void refresh(const Disk& old, NodeId folder, const Tree& part, const std::u16string& shown) {
        auto ready = std::make_unique<LoadedCity>();
        ready->disk = std::make_shared<Disk>();
        Disk& disk = *ready->disk;
        {
            const std::shared_lock lock(old.guard);
            start_building(old.scan);
            const LeftOut was = left_out(old.tree, folder), now = left_out(part, part.root());
            disk.tree = with_folder(old.tree, folder, part);
            disk.scan = old.scan;
            const std::uint64_t unread = old.scan.denied + old.scan.failed + now.unread;
            disk.scan.denied = unread - std::min(unread, was.unread);
            disk.scan.failed = 0;
            disk.scan.skipped += now.skipped - std::min(was.skipped, disk.scan.skipped + now.skipped);
            disk.scan.cloud_files += now.cloud_files - std::min(was.cloud_files, disk.scan.cloud_files + now.cloud_files);
            disk.scans = old.scans;
            disk.base = old.base;
        }
        disk.scan.files = disk.tree[0].file_count;
        disk.scan.bytes = disk.tree[0].size;
        disk.system = find_folders(disk.tree, platform::system_folders());
        // Папку могли удалить или опустошить: тогда показываем ту, где ещё что-то есть.
        NodeId view = folder_at(disk.tree, shown);
        if (view == kNoNode) view = disk.tree.root();
        while (view != disk.tree.root() && disk.tree[view].size == 0) view = disk.tree[view].parent;
        ready->town = build_town(disk, view);
        show(std::move(ready));
    }

    void build(Tree tree, const ScanProgress& p, bool demo = false) {
        start_building(p);
        auto ready = std::make_unique<LoadedCity>();
        ready->disk = std::make_shared<Disk>();
        ready->disk->tree = std::move(tree);
        ready->disk->scan = p;
        ready->disk->demo = demo;
        if (!demo) ready->disk->system = find_folders(ready->disk->tree, platform::system_folders());
        // Прошлые снимки читаем до того, как сохранить новый.
        const std::int64_t now = std::time(nullptr);
        const History history(platform::scans_folder());
        Disk& disk = *ready->disk;
        if (demo) disk.scans = {now - 30 * 86400, now - 7 * 86400};
        else disk.scans = history.times(disk.tree.name(disk.tree.root()));
        disk.base = load_snapshot(disk, best_time(disk.scans, now));
        ready->town = build_town(disk, disk.tree.root());
        if (!demo && !cancel && disk.tree[0].size) history.save(take_snapshot(disk.tree, now));
        show(std::move(ready));
    }
};

namespace {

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

Loader::Loader(std::u16string typed_path, std::vector<std::u16string> skip) : shared_(std::make_shared<Shared>()) {
    run_in_background(shared_, [path = std::move(typed_path), skip = std::move(skip)](Shared& s) {
        const std::u16string root = platform::normalize_path(path);
        if (root.empty()) return s.finish(State::Failed, "Это не похоже на путь к диску или папке.");
        s.used = platform::used_bytes(root);
        ScanProgress p;
        if (auto tree = s.scan(root, skip, p)) s.build(std::move(*tree), p);
    });
}

Loader::Loader(std::shared_ptr<const Disk> disk, NodeId folder, NodeId view, std::vector<std::u16string> skip)
    : shared_(std::make_shared<Shared>()) {
    run_in_background(shared_, [disk = std::move(disk), folder, view, skip = std::move(skip)](Shared& s) {
        std::u16string path, shown;
        {
            const std::shared_lock lock(disk->guard);
            path = disk->tree.path(folder);
            shown = disk->tree.path(view);
            s.used = disk->tree[folder].size;
        }
        ScanProgress p;
        const auto part = s.scan(path, skip, p);
        if (part) s.refresh(*disk, folder, *part, shown);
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
