// Сканер на настоящей файловой системе Linux. Всё происходит в одной временной
// папке, которую тест сам создал и сам удаляет.
#include "check.hpp"
#include "fake_disk.hpp"

#include <diskcity/linux_fs.hpp>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>

using namespace diskcity;
namespace fs = std::filesystem;

static void write(const fs::path& p, std::size_t size) {
    std::ofstream(p, std::ios::binary) << std::string(size, 'x');
}

static NodeId find(const Tree& t, const std::string& path) {
    for (NodeId i = 0; i < t.size(); ++i)
        if (to_native(t.path(i)) == path) return i;
    return kNoNode;
}

static void names() {
    for (const std::string s : {"просто имя", "emoji 😀.txt", "a\\b", "\xff\xfe.bin", "\xd0", "\xed\xa0\x80", "\xc0\xaf", "\xf4\x90\x80\x80"})
        check(to_native(from_native(s)) == s, "file name survives the round trip");
    check(from_native("я😀") == u"я😀", "valid UTF-8 becomes UTF-16");
}

static void scan(const fs::path& root) {
    const std::string bad = "плохое \xff имя";
    fs::create_directories(root / bad);
    fs::create_directories(root / "закрыто");
    write(root / "видео.mp4", 100000);
    write(root / bad / "внутри", 5000);
    write(root / "back\\slash", 7000);
    fs::create_directory_symlink("/usr", root / "ссылка");
    fs::create_symlink(root / "видео.mp4", root / "ссылка на файл");
    check(::mkfifo((root / "канал").c_str(), 0600) == 0, "fifo created");
    { // разреженный файл: длина 1 ГБ, на диске почти ничего
        const int fd = ::open((root / "пустой образ").c_str(), O_CREAT | O_WRONLY, 0600);
        check(fd >= 0 && ::ftruncate(fd, 1 << 30) == 0, "sparse file created");
        ::close(fd);
    }
    // Путь длиннее PATH_MAX: создаём, спускаясь по одной папке.
    const std::string part(200, 'd');
    std::string deep = (root / "глубоко").string();
    fs::create_directory(deep);
    int at = ::open(deep.c_str(), O_RDONLY | O_DIRECTORY);
    for (int i = 0; i < 30; ++i) {
        ::mkdirat(at, part.c_str(), 0700);
        const int next = ::openat(at, part.c_str(), O_RDONLY | O_DIRECTORY);
        ::close(at);
        at = next;
        deep += "/" + part;
    }
    const int file = ::openat(at, "дно", O_CREAT | O_WRONLY, 0600);
    check(::write(file, "12345", 5) == 5, "file created below PATH_MAX");
    ::fsync(file);
    ::close(file);
    ::close(at);
    fs::permissions(root / "закрыто", fs::perms::none);
    ::sync(); // иначе часть файловых систем ещё не знает, сколько занято

    Scan s(from_native(root.string()), make_linux_reader());
    check(wait_for(s) == ScanState::Done, "scan finishes");
    const ScanProgress p = s.progress();
    const auto tree = s.take_tree();
    if (!tree) return;
    const auto size = [&](const std::string& path) {
        const NodeId id = find(*tree, path);
        return id == kNoNode ? ~0ull : (unsigned long long)(*tree)[id].size;
    };
    check(p.files == 5, "five files: links and the fifo are not files");
    check(p.links == 2, "both symlinks are skipped");
    check(size(root / "видео.mp4") == 100000, "size is the file length");
    check(size((root / bad / "внутри").string()) == 5000, "file inside a folder with a broken name");
    check(size((root / "back\\slash").string()) == 7000, "backslash is part of a Linux name");
    check(size(root / "пустой образ") < 1 << 20, "sparse file counts what it occupies");
    check(find(*tree, deep + "/дно") != kNoNode, "path longer than PATH_MAX is read");
    check(::geteuid() == 0 ? p.denied == 0 : p.denied == 1, "closed folder is counted and skipped");
    const NodeId video = find(*tree, root / "видео.mp4");
    check(video != kNoNode && std::llabs((*tree)[video].mtime - (long long)std::time(nullptr)) < 600, "date is read");
    fs::permissions(root / "закрыто", fs::perms::owner_all);

    const auto status = [&](const fs::path& path) {
        return make_linux_reader()->list(from_native(path.string()), [](const Entry&) { return true; });
    };
    check(status(root / "ссылка") == ListStatus::Link, "a link is not opened");
    check(status(root / "нет такой") == ListStatus::NotFound, "missing folder");
    check(status(root / "видео.mp4") == ListStatus::NotFound, "a file is not a folder");
    check(normalize_linux_root(from_native((root / "ссылка").string())) == u"/usr", "chosen link leads to its folder");
    check(normalize_linux_root(from_native((root / "x/../закрыто/").string())) == from_native((root / "закрыто").string()),
          "path is cleaned up");
    check(normalize_linux_root(from_native((root / "нет/")
              .string())) == from_native((root / "нет").string()), "missing path is kept for the message");
    check(normalize_linux_root(u"").empty(), "empty path");

    // Точки монтирования: внутрь /proc из корня заходить нельзя.
    bool proc = false, inside = false;
    make_linux_reader()->list(u"/", [&](const Entry& e) {
        if (e.name == u"proc") proc = true, inside = !e.link;
        return true;
    });
    check(proc && !inside, "/proc is not entered from the root");
    check(used_bytes_of_mount(u"/") > 0 && used_bytes_of_mount(from_native((root / "глубоко").string())) == 0,
          "used space is known for a mount point only");
}

static void mounts() {
    const auto points = [](std::string_view text) {
        std::string out;
        for (const Mount& m : visible_mounts(text)) out += m.point + (m.network ? "(net) " : " ");
        return out;
    };
    check(points("21 1 8:2 / / rw shared:1 - ext4 /dev/sda2 rw\n"
                 "22 21 0:20 / /proc rw - proc proc rw\n"
                 "23 21 7:1 / /snap/core/1 ro - squashfs /dev/loop1 ro\n"
                 "24 21 8:1 / /boot/efi rw - vfat /dev/sda1 rw\n"
                 "25 21 8:17 / /media/me/My\\040Disk rw - fuseblk /dev/sdb1 rw\n"
                 "26 21 0:50 / /mnt/nas rw - cifs //nas/share rw\n"
                 "27 21 8:2 /srv/data /mnt/bind rw - ext4 /dev/sda2 rw\n") ==
              "/ /media/me/My Disk /mnt/nas(net) ", "ordinary disk list");
    check(points("30 1 0:30 /@home /home rw - btrfs /dev/nvme0n1p2 rw\n"
                 "29 1 0:30 /@ / rw - btrfs /dev/nvme0n1p2 rw\n"
                 "31 1 0:30 /@log /var/log rw - btrfs /dev/nvme0n1p2 rw\n") == "/ /home ", "btrfs subvolumes");
    check(points("40 1 0:40 / / rw - overlay overlay rw\n") == "/ ", "root is always shown");
}

// Одинаковые файлы на настоящем диске.
static void copies(const fs::path& root) {
    const auto put = [&](const char* name, char middle) {
        std::string text(3000000, 'a');
        text[1500000] = middle;
        std::ofstream(root / name, std::ios::binary) << text;
    };
    put("один", 'a');
    put("два", 'a');
    put("другой", 'b');
    fs::create_hard_link(root / "один", root / "второе имя");
    fs::create_symlink(root / "один", root / "ссылка");
    ::sync();
    const auto reader = make_linux_file_reader();
    check(!reader->open(from_native((root / "ссылка").string())), "a link is not opened for reading");
    check(!reader->open(from_native(root.string())), "a folder is not opened for reading");
    Scan s(from_native(root.string()), make_linux_reader());
    check(wait_for(s) == ScanState::Done, "folder with copies is scanned");
    const auto tree = s.take_tree();
    const auto candidates = duplicate_candidates(*tree, 0, {}, 1 << 20);
    check(candidates.size() == 4, "four files of one size");
    DuplicateProgress progress;
    const Duplicates d = find_duplicates(candidates, *reader, progress);
    check(d.finished && d.unread == 0 && d.groups.size() == 1 && d.groups[0].copies.size() == 2,
          "one pair of copies: neither a hard link nor a near copy counts");
}

int main() {
    names();
    mounts();
    std::string dir = (fs::temp_directory_path() / "diskcity-test-XXXXXX").string();
    if (!::mkdtemp(dir.data())) return 1;
    scan(dir);
    fs::create_directory(fs::path(dir) / "копии");
    copies(fs::path(dir) / "копии");
    std::error_code ec;
    fs::remove_all(dir, ec);
    check(!fs::exists(dir), "temporary folder is removed");
    return failures;
}
