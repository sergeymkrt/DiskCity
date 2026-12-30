// Диск в памяти: проверяет сканер там, где настоящие ошибки не подстроить.
#pragma once
#include <diskcity/scanner.hpp>

#include <atomic>
#include <chrono>
#include <map>
#include <string>
#include <thread>
#include <vector>

struct FakeItem {
    std::u16string name;
    std::uint64_t size = 0;
    bool directory = false, link = false, cloud = false;
    std::int64_t mtime = 0;
};

class FakeDisk final : public diskcity::DirectoryReader {
public:
    std::map<std::u16string, std::vector<FakeItem>> folders;
    std::map<std::u16string, diskcity::ListStatus> errors;
    std::u16string hang_on;            // чтение этой папки «зависает», пока не release
    std::atomic<bool> release{false}, hanging{false};
    std::atomic<int> reads{0};

    diskcity::ListStatus list(const std::u16string& path,
                              const std::function<bool(const diskcity::Entry&)>& sink) override {
        ++reads;
        if (path == hang_on) {
            hanging = true;
            while (!release) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        if (auto e = errors.find(path); e != errors.end()) return e->second;
        const auto it = folders.find(path);
        if (it == folders.end()) return diskcity::ListStatus::NotFound;
        for (const FakeItem& f : it->second)
            if (!sink({f.name, f.size, f.mtime, f.directory, f.link, f.cloud})) break;
        return diskcity::ListStatus::Ok;
    }
};

inline diskcity::ScanState wait_for(const diskcity::Scan& scan, int seconds = 60) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    while (scan.state() == diskcity::ScanState::Running && std::chrono::steady_clock::now() < until)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    return scan.state();
}
