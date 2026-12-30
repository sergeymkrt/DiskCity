#include "check.hpp"
#include "fake_disk.hpp"

using namespace diskcity;
using namespace std::chrono;

static NodeId find(const Tree& t, std::u16string_view path) {
    for (NodeId i = 0; i < t.size(); ++i)
        if (t.path(i) == path) return i;
    return kNoNode;
}

static std::shared_ptr<FakeDisk> sample() {
    auto d = std::make_shared<FakeDisk>();
    d->folders[u"C:\\"] = {{u"Видео", 0, true}, {u"steamapps", 0, true}, {u"закрыто", 0, true},
                           {u"сломано", 0, true}, {u"облако", 0, true, false, true},
                           {u"ссылка", 0, true, true}, {u"файл.lnk", 5, false, true},
                           {u"архив.ZIP", 1000, false, false, false, 50}};
    d->folders[u"C:\\Видео"] = {{u"фильм.mkv", 5000, false, false, false, 200},
                                {u"в облаке.mp4", 0, false, false, true, 100},
                                {u"пусто", 0, true}};
    d->folders[u"C:\\Видео\\пусто"] = {};
    d->folders[u"C:\\steamapps"] = {{u"common", 0, true}};
    d->folders[u"C:\\steamapps\\common"] = {{u"data.bin", 700}, {u"intro.mp4", 300}};
    d->folders[u"C:\\облако"] = {{u"не должно попасть", 1}};
    d->folders[u"C:\\ссылка"] = {{u"не должно попасть", 1}};
    d->errors[u"C:\\закрыто"] = ListStatus::Denied;
    d->errors[u"C:\\сломано"] = ListStatus::Error;
    return d;
}

int main() {
    {
        auto disk = sample();
        Scan scan(u"C:\\", disk);
        check(wait_for(scan) == ScanState::Done, "scan finishes");
        const ScanProgress p = scan.progress();
        check(p.files == 5 && p.bytes == 7000 && p.folders == 7, "files, folders and bytes are counted");
        check(p.denied == 1 && p.failed == 1, "unreadable folders are skipped and counted");
        check(p.links == 2, "links are counted");
        check(p.cloud_files == 1 && p.cloud_folders == 1, "cloud items are counted");
        check(disk->reads == 7, "links and cloud folders are never opened");

        auto taken = scan.take_tree();
        check(taken.has_value() && !scan.take_tree(), "tree is handed over once");
        Tree& t = *taken;
        check(t[0].size == 7000 && t[0].file_count == 5 && t[0].mtime == 200, "root sums up everything");
        const NodeId video = find(t, u"C:\\Видео"), film = find(t, u"C:\\Видео\\фильм.mkv");
        check(video != kNoNode && t[video].size == 5000 && t[video].file_count == 2, "folder sums");
        check(find(t, u"C:\\ссылка") == kNoNode, "link is not in the tree");
        check(t[find(t, u"C:\\закрыто")].unread, "closed folder is marked");
        check(t[find(t, u"C:\\архив.ZIP")].type == FileType::Archive, "type ignores letter case");
        check(t[find(t, u"C:\\steamapps\\common\\intro.mp4")].type == FileType::Game &&
              t[film].type == FileType::Video, "everything inside a game folder is a game");
        const auto top = t.largest_files(2);
        check(top.size() == 2 && top[0] == film && t.name(top[1]) == u"архив.ZIP", "largest files");

        check(!t.remove_file(video), "a folder cannot be removed");
        check(t.remove_file(film) && !t.remove_file(film), "a file is removed once");
        check(t[0].size == 2000 && t[video].size == 0 && t[0].file_count == 4, "removal updates sums");
        check(t[0].scanned_size == 7000, "scanned size is kept for the layout");
        check(t.largest_files(1)[0] != film, "removed file leaves the top");
    }
    {
        Tree t(u"D:\\SteamLibrary\\steamapps\\common");
        const Entry e{u"readme.zip", 1};
        t.add_children(0, {&e, 1});
        t.finish();
        check(t[1].type == FileType::Game, "game folder is recognised in the root path");
        check(file_type_of(u"main.cpp") == FileType::Code && file_type_of(u"фото.HEIC") == FileType::Image &&
              file_type_of(u"noext") == FileType::Other && file_type_of(u"a.") == FileType::Other &&
              file_type_of(u"a.toolongext") == FileType::Other, "types by extension");
    }
    {
        Scan scan(u"Z:\\нет", std::make_shared<FakeDisk>());
        check(wait_for(scan) == ScanState::Failed && scan.root_status() == ListStatus::NotFound,
              "missing root is reported");
        check(!scan.take_tree(), "failed scan has no tree");
    }
    {
        auto disk = sample();
        disk->hang_on = u"C:\\Видео";
        const auto start = steady_clock::now();
        {
            Scan scan(u"C:\\", disk);
            while (!disk->hanging) std::this_thread::sleep_for(milliseconds(1));
            check(scan.state() == ScanState::Running, "scan waits for a slow folder");
            const auto t0 = steady_clock::now();
            scan.cancel();
            check(scan.state() == ScanState::Cancelled, "cancel is immediate");
            check(!scan.take_tree(), "cancelled scan has no tree");
            check(steady_clock::now() - t0 < milliseconds(500), "cancel does not wait for the disk");
        }
        check(steady_clock::now() - start < seconds(5), "closing does not wait for the disk");
        disk->release = true;
        while (disk.use_count() > 1) std::this_thread::sleep_for(milliseconds(1));
        check(true, "worker threads leave after cancel");
    }
    { // Гонки: много мелких папок, много потоков, отмена в случайный момент.
        auto disk = std::make_shared<FakeDisk>();
        std::vector<FakeItem> top;
        for (int i = 0; i < 2000; ++i) {
            std::u16string name = u"d";
            for (char c : std::to_string(i)) name += char16_t(c);
            top.push_back({name, 0, true});
            disk->folders[u"C:\\" + name] = {{u"a", 1}, {u"b", 2}};
        }
        disk->folders[u"C:\\"] = top;
        bool ok = true;
        for (int i = 0; i < 100; ++i) {
            Scan scan(u"C:\\", disk, 8);
            std::this_thread::sleep_for(microseconds(i * 50));
            if (i % 2) scan.cancel();
            const ScanState s = wait_for(scan);
            if (s == ScanState::Done) {
                const auto t = scan.take_tree();
                ok = ok && t && (*t)[0].size == 6000 && t->size() == 6001;
            } else {
                ok = ok && s == ScanState::Cancelled && i % 2;
            }
        }
        check(ok, "repeated scans and cancels stay consistent");
    }
    return failures;
}
