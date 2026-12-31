#include <diskcity/scanner.hpp>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

namespace diskcity {

struct Scan::Shared {
    std::shared_ptr<DirectoryReader> reader;

    std::atomic<bool> stop{false};
    std::atomic<ScanState> state{ScanState::Running};
    std::atomic<std::uint64_t> files{0}, folders{0}, bytes{0}, denied{0}, failed{0}, links{0},
        cloud_files{0}, cloud_folders{0}, skipped{0};
    std::vector<std::u16string> skip;

    mutable std::mutex mutex; // всё, что ниже
    std::condition_variable wake;
    Tree tree;
    std::vector<NodeId> queue; // папки, которые ещё не прочитаны
    unsigned active = 0;       // сколько папок читается прямо сейчас
    bool finished = false;
    std::u16string current;
    ListStatus root_status = ListStatus::Ok;

    void set_state(ScanState next) {
        ScanState running = ScanState::Running;
        state.compare_exchange_strong(running, next);
    }

    // Содержимое одной папки до переноса в дерево.
    struct Batch {
        std::vector<Entry> entries;
        std::vector<std::size_t> offsets;
        std::u16string names;
        std::vector<std::uint32_t> folders; // номера вложенных папок, которые надо читать
        void clear() { entries.clear(); offsets.clear(); names.clear(); folders.clear(); }
    };

    ListStatus read(const std::u16string& path, Batch& batch) {
        const ListStatus status = reader->list(path, [&](const Entry& e) {
            if (stop.load(std::memory_order_relaxed)) return false;
            if (e.link) {
                ++links;
                return true;
            }
            if (e.directory) {
                ++folders;
                if (e.cloud) ++cloud_folders;
                else batch.folders.push_back(std::uint32_t(batch.entries.size()));
            } else {
                ++files;
                bytes += e.size;
                if (e.cloud) ++cloud_files;
            }
            batch.offsets.push_back(batch.names.size());
            batch.names += e.name;
            batch.entries.push_back(e);
            return true;
        });
        for (std::size_t i = 0; i < batch.entries.size(); ++i)
            batch.entries[i].name = std::u16string_view(batch.names)
                                        .substr(batch.offsets[i], batch.entries[i].name.size());
        return status;
    }

    void work() {
        Batch batch;
        std::unique_lock lock(mutex);
        for (;;) {
            wake.wait(lock, [&] { return stop || finished || !queue.empty() || active == 0; });
            if (stop || finished) return;
            if (queue.empty()) { // читать больше нечего, и никто ничего не добавит
                finished = true;
                tree.finish();
                set_state(ScanState::Done);
                wake.notify_all();
                return;
            }
            const NodeId id = queue.back();
            queue.pop_back();
            ++active;
            const std::u16string path = tree.path(id);
            if (id != tree.root() && std::any_of(skip.begin(), skip.end(), [&](const auto& s) { return same_path(s, path); })) {
                tree.mark_skipped(id);
                ++skipped;
                --active;
                wake.notify_all(); // эта папка могла быть последней
                continue;
            }
            current = path;
            lock.unlock();

            batch.clear();
            const ListStatus status = read(path, batch);

            lock.lock();
            --active;
            if (stop) return;
            if (status != ListStatus::Ok) {
                if (id == tree.root()) {
                    root_status = status;
                    fail();
                    return;
                }
                tree.mark_unread(id);
                if (status == ListStatus::Denied) ++denied;
                else if (status == ListStatus::Link) ++links; // подменили, пока шли к ней
                else if (status == ListStatus::CloudOnly) ++cloud_folders;
                else ++failed;
            }
            const NodeId first = tree.add_children(id, batch.entries);
            for (std::uint32_t i : batch.folders) queue.push_back(first + i);
            wake.notify_all();
        }
    }

    void fail() {
        set_state(ScanState::Failed);
        stop = true;
        wake.notify_all();
    }
};

Scan::Scan(std::u16string root, std::shared_ptr<DirectoryReader> reader, unsigned threads,
           std::vector<std::u16string> skip)
    : shared_(std::make_shared<Shared>()) {
    shared_->reader = std::move(reader);
    shared_->skip = std::move(skip);
    shared_->tree = Tree(root);
    shared_->queue.push_back(0);
    if (threads == 0) threads = std::clamp(std::thread::hardware_concurrency(), 2u, 8u);
    for (unsigned i = 0; i < threads; ++i)
        std::thread([s = shared_] {
            try {
                s->work();
            } catch (...) { // не хватило памяти
                std::lock_guard lock(s->mutex);
                s->root_status = ListStatus::Error;
                s->fail();
            }
        }).detach();
}

Scan::~Scan() { cancel(); }

void Scan::cancel() {
    shared_->set_state(ScanState::Cancelled);
    shared_->stop = true;
    // Пустой захват: поток, который как раз засыпает, не пропустит сигнал.
    { std::lock_guard lock(shared_->mutex); }
    shared_->wake.notify_all();
}

ScanState Scan::state() const { return shared_->state; }

ListStatus Scan::root_status() const {
    std::lock_guard lock(shared_->mutex);
    return shared_->root_status;
}

ScanProgress Scan::progress() const {
    const Shared& s = *shared_;
    ScanProgress p;
    p.files = s.files;
    p.folders = s.folders;
    p.bytes = s.bytes;
    p.denied = s.denied;
    p.failed = s.failed;
    p.links = s.links;
    p.cloud_files = s.cloud_files;
    p.cloud_folders = s.cloud_folders;
    p.skipped = s.skipped;
    // Окно не должно ждать, пока поток дописывает большую папку.
    if (std::unique_lock lock(s.mutex, std::try_to_lock); lock) p.current = s.current;
    return p;
}

std::optional<Tree> Scan::take_tree() {
    if (state() != ScanState::Done) return std::nullopt;
    std::lock_guard lock(shared_->mutex);
    if (shared_->tree.size() == 0) return std::nullopt;
    std::optional<Tree> out(std::move(shared_->tree));
    return out;
}

} // namespace diskcity
