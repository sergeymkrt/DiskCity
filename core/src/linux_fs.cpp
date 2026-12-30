#include <diskcity/linux_fs.hpp>

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/sysmacros.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <sstream>

namespace diskcity {
namespace {

struct Fd {
    int value = -1;
    ~Fd() { if (value >= 0) ::close(value); }
};

ListStatus status_of(int error) {
    switch (error) {
    case EACCES:
    case EPERM: return ListStatus::Denied;
    case ENOENT:
    case ENOTDIR: return ListStatus::NotFound;
    case ELOOP: return ListStatus::Link;
    default: return ListStatus::Error;
    }
}

// Сама папка, даже если её только что подменили ссылкой, наружу не выведет.
// Путь длиннее PATH_MAX ядро не принимает, поэтому такой проходим по частям.
int open_folder(std::string_view path) {
    constexpr int kFlags = O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NONBLOCK;
    Fd at;
    while (path.size() >= PATH_MAX) {
        const auto cut = path.rfind('/', PATH_MAX - 2);
        if (cut == path.npos || cut == 0) return errno = ENAMETOOLONG, -1;
        const int next = ::openat(at.value < 0 ? AT_FDCWD : at.value, std::string(path.substr(0, cut)).c_str(), kFlags);
        if (next < 0) return -1;
        if (at.value >= 0) ::close(at.value);
        at.value = next;
        path.remove_prefix(cut + 1);
    }
    const std::string rest(path);
    const int where = at.value < 0 ? AT_FDCWD : at.value;
    const int fd = ::openat(where, rest.c_str(), kFlags | O_NOFOLLOW);
    if (fd < 0 && errno == ENOTDIR) { // так ядро отвечает и на ссылку
        struct stat s{};
        if (::fstatat(where, rest.c_str(), &s, AT_SYMLINK_NOFOLLOW) == 0 && S_ISLNK(s.st_mode)) errno = ELOOP;
        else errno = ENOTDIR;
    }
    return fd;
}

class LinuxReader final : public DirectoryReader {
public:
    ListStatus list(const std::u16string& path,
                    const std::function<bool(const Entry&)>& sink) override {
        const int fd = open_folder(to_native(path));
        if (fd < 0) return status_of(errno);
        const std::unique_ptr<DIR, int (*)(DIR*)> dir(::fdopendir(fd), ::closedir);
        if (!dir) {
            const int error = errno;
            ::close(fd);
            return status_of(error);
        }
        struct stat self{};
        if (::fstat(fd, &self) != 0) return status_of(errno);

        for (;;) {
            errno = 0;
            const dirent* item = ::readdir(dir.get());
            if (!item) return errno ? status_of(errno) : ListStatus::Ok;
            const std::string_view raw = item->d_name;
            if (raw == "." || raw == "..") continue;
            if (!emit(fd, item->d_name, self.st_dev, sink)) return ListStatus::Ok;
        }
    }

private:
    static bool emit(int fd, const char* raw, dev_t device,
                     const std::function<bool(const Entry&)>& sink) {
        struct statx s{};
        // Автомонтирование не запускаем, у сетевого диска лишнего не спрашиваем.
        if (::statx(fd, raw, AT_SYMLINK_NOFOLLOW | AT_NO_AUTOMOUNT | AT_STATX_DONT_SYNC,
                    STATX_TYPE | STATX_SIZE | STATX_BLOCKS | STATX_MTIME, &s) != 0)
            return true; // файл успели удалить
        const std::u16string name = from_native(raw);
        Entry e;
        e.name = name;
        if (S_ISLNK(s.stx_mode)) {
            e.link = true;
        } else if (S_ISDIR(s.stx_mode)) {
            e.directory = true;
            // Чужой диск внутри папки, а также /proc и /sys. Старое ядро не говорит
            // про точку монтирования прямо, тогда сравниваем номера дисков.
            e.link = (s.stx_attributes_mask & STATX_ATTR_MOUNT_ROOT)
                         ? (s.stx_attributes & STATX_ATTR_MOUNT_ROOT) != 0
                         : makedev(s.stx_dev_major, s.stx_dev_minor) != device;
        } else if (S_ISREG(s.stx_mode)) {
            // Разреженный файл занимает меньше, чем его длина.
            e.size = std::min<std::uint64_t>(s.stx_size, s.stx_blocks * 512);
            e.mtime = s.stx_mtime.tv_sec;
        } else {
            return true; // устройства, сокеты и каналы места не занимают
        }
        return sink(e);
    }
};

class LinuxFile final : public OpenFile {
public:
    explicit LinuxFile(int fd) { fd_.value = fd; }
    bool info(FileInfo& out) const override {
        struct stat s{};
        if (::fstat(fd_.value, &s) != 0 || !S_ISREG(s.st_mode)) return false;
        out.length = std::uint64_t(s.st_size);
        out.written = std::uint64_t(s.st_mtim.tv_sec) * 1000000000u + std::uint64_t(s.st_mtim.tv_nsec);
        out.volume = s.st_dev;
        out.id = {};
        std::memcpy(out.id.data(), &s.st_ino, sizeof s.st_ino);
        return true;
    }
    bool read(std::uint64_t from, std::span<std::byte> out) override {
        while (!out.empty()) {
            const ssize_t got = ::pread(fd_.value, out.data(), out.size(), off_t(from));
            if (got < 0 && errno == EINTR) continue;
            if (got <= 0) return false;
            from += std::uint64_t(got);
            out = out.subspan(std::size_t(got));
        }
        return true;
    }

private:
    Fd fd_;
};

class LinuxFileReader final : public FileReader {
public:
    std::unique_ptr<OpenFile> open(const std::u16string& path) override {
        const std::string name = to_native(path);
        constexpr int kFlags = O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK;
        // O_NOATIME: дату последнего чтения не трогаем. Для чужих файлов он запрещён.
        int fd = ::open(name.c_str(), kFlags | O_NOATIME);
        if (fd < 0 && errno == EPERM) fd = ::open(name.c_str(), kFlags);
        if (fd < 0) return nullptr;
        auto file = std::make_unique<LinuxFile>(fd);
        FileInfo info;
        if (!file->info(info)) return nullptr;
        return file;
    }
};

// В mountinfo пробел и похожие знаки записаны как \040.
std::string unescaped(std::string_view s) {
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const auto digit = [&](std::size_t k) { return k < s.size() && s[k] >= '0' && s[k] <= '7'; };
        if (s[i] == '\\' && digit(i + 1) && digit(i + 2) && digit(i + 3)) {
            out += char((s[i + 1] - '0') * 64 + (s[i + 2] - '0') * 8 + (s[i + 3] - '0'));
            i += 3;
        } else {
            out += s[i];
        }
    }
    return out;
}

bool one_of(std::string_view s, std::initializer_list<std::string_view> list) {
    return std::find(list.begin(), list.end(), s) != list.end();
}

} // namespace

std::u16string from_native(std::string_view s) {
    std::u16string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size();) {
        const auto lead = static_cast<unsigned char>(s[i]);
        const std::size_t length = lead < 0x80 ? 1 : lead >= 0xc2 && lead < 0xe0 ? 2
                                   : lead >= 0xe0 && lead < 0xf0 ? 3 : lead >= 0xf0 && lead < 0xf5 ? 4 : 0;
        char32_t c = length == 1 ? lead : lead & (0x7f >> length);
        bool ok = length > 0 && i + length <= s.size();
        for (std::size_t k = 1; ok && k < length; ++k) {
            const auto next = static_cast<unsigned char>(s[i + k]);
            ok = (next & 0xc0) == 0x80;
            c = (c << 6) | (next & 0x3f);
        }
        // Слишком длинная запись и суррогаты в UTF-8 тоже ошибка.
        ok = ok && !(length == 3 && (c < 0x800 || (c >= 0xd800 && c < 0xe000))) &&
             !(length == 4 && (c < 0x10000 || c > 0x10ffff));
        if (!ok) {
            out += char16_t(0xdc00 + lead);
            ++i;
        } else {
            if (c < 0x10000) {
                out += char16_t(c);
            } else {
                out += char16_t(0xd800 + ((c - 0x10000) >> 10));
                out += char16_t(0xdc00 + ((c - 0x10000) & 0x3ff));
            }
            i += length;
        }
    }
    return out;
}

std::string to_native(std::u16string_view s) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        char32_t c = s[i];
        if (c >= 0xd800 && c < 0xdc00 && i + 1 < s.size() && s[i + 1] >= 0xdc00 && s[i + 1] < 0xe000)
            c = 0x10000 + ((c - 0xd800) << 10) + (s[++i] - 0xdc00u);
        else if (c >= 0xdc80 && c < 0xdd00) { // байт, который не был UTF-8
            out += char(c - 0xdc00);
            continue;
        }
        if (c < 0x80) out += char(c);
        else if (c < 0x800) out += {char(0xc0 | (c >> 6)), char(0x80 | (c & 63))};
        else if (c < 0x10000) out += {char(0xe0 | (c >> 12)), char(0x80 | ((c >> 6) & 63)), char(0x80 | (c & 63))};
        else out += {char(0xf0 | (c >> 18)), char(0x80 | ((c >> 12) & 63)), char(0x80 | ((c >> 6) & 63)), char(0x80 | (c & 63))};
    }
    return out;
}

std::u16string normalize_linux_root(std::u16string_view input) {
    if (input.empty()) return {};
    const std::string typed = to_native(input);
    if (const std::unique_ptr<char, void (*)(void*)> real(::realpath(typed.c_str(), nullptr), ::free); real)
        return from_native(real.get());
    // Папки нет или она закрыта: причину назовёт сканер.
    std::error_code ec;
    std::string full = std::filesystem::absolute(typed, ec).lexically_normal().string();
    while (full.size() > 1 && full.back() == '/') full.pop_back();
    return from_native(full);
}

std::shared_ptr<DirectoryReader> make_linux_reader() { return std::make_shared<LinuxReader>(); }
std::shared_ptr<FileReader> make_linux_file_reader() { return std::make_shared<LinuxFileReader>(); }

std::uint64_t used_bytes_of_mount(const std::u16string& root) {
    const std::string path = to_native(root);
    struct stat self{}, parent{};
    if (::stat(path.c_str(), &self) != 0 || ::stat((path + "/..").c_str(), &parent) != 0) return 0;
    if (path != "/" && self.st_dev == parent.st_dev) return 0;
    struct statvfs s{};
    if (::statvfs(path.c_str(), &s) != 0) return 0;
    return std::uint64_t(s.f_blocks - s.f_bfree) * s.f_frsize;
}

std::vector<Mount> visible_mounts(std::string_view text) {
    struct Row {
        Mount mount;
        bool whole; // не bind и не подтом btrfs
    };
    std::vector<Row> rows;
    std::istringstream lines{std::string(text)};
    for (std::string line; std::getline(lines, line);) {
        // 36 35 98:0 /корень /точка rw,noatime master:1 - ext4 /dev/sda1 rw
        std::istringstream words(line);
        std::string id, parent, device, root, point, word, type, source;
        words >> id >> parent >> device >> root >> point;
        while (words >> word && word != "-") {}
        if (!(words >> type >> source)) continue;
        Row r{{unescaped(point), unescaped(source), type, false}, root == "/"};
        r.mount.network = one_of(type, {"nfs", "nfs4", "cifs", "smb3", "9p", "ceph", "fuse.sshfs", "fuse.rclone"});
        const bool disk = one_of(type, {"ext2", "ext3", "ext4", "btrfs", "xfs", "f2fs", "zfs", "bcachefs", "jfs",
                                        "ntfs", "ntfs3", "fuseblk", "vfat", "exfat", "hfsplus", "udf"});
        const std::string& at = r.mount.point;
        if (at != "/" && !disk && !r.mount.network) continue;
        if (at == "/boot" || at.starts_with("/boot/") || at == "/efi" || at.starts_with("/snap/") ||
            at.starts_with("/var/lib/") || at.starts_with("/etc/"))
            continue;
        // Поверх этой точки могли смонтировать другой диск: виден последний.
        std::erase_if(rows, [&](const Row& old) { return old.mount.point == at; });
        rows.push_back(std::move(r));
    }
    // Один диск может быть смонтирован много раз. Оставляем «/», /home и целый диск,
    // а если ничего из этого нет, то первую точку.
    std::vector<Mount> out;
    const auto main_point = [](const Row& r) {
        return r.mount.point == "/" || r.mount.point == "/home" || r.whole;
    };
    for (const Row& r : rows) {
        const auto same = [&](const Row& o) { return o.mount.source == r.mount.source; };
        const bool any_main = std::any_of(rows.begin(), rows.end(), [&](const Row& o) { return same(o) && main_point(o); });
        const bool first = &*std::find_if(rows.begin(), rows.end(), same) == &r;
        if (main_point(r) || (!any_main && first)) out.push_back(r.mount);
    }
    std::stable_sort(out.begin(), out.end(), [](const Mount& a, const Mount& b) {
        return (a.point == "/") > (b.point == "/");
    });
    return out;
}

} // namespace diskcity
