#include <diskcity/windows_fs.hpp>

#include <windows.h>

#include <algorithm>
#include <cstddef>
#include <cstring>

#ifndef FILE_ATTRIBUTE_RECALL_ON_OPEN
#define FILE_ATTRIBUTE_RECALL_ON_OPEN 0x00040000
#endif
#ifndef FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS
#define FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS 0x00400000
#endif
#ifndef FILE_FLAG_OPEN_NO_RECALL
#define FILE_FLAG_OPEN_NO_RECALL 0x00100000
#endif

namespace diskcity {
namespace {

const wchar_t* w(const std::u16string& s) { return reinterpret_cast<const wchar_t*>(s.c_str()); }

// По умолчанию Windows может прятать от программы, что файл лежит в облаке.
// Просим показывать это честно; настройка действует на текущий поток.
bool expose_placeholders() {
    using SetMode = char(NTAPI*)(char);
    static const auto set = reinterpret_cast<SetMode>(reinterpret_cast<void*>(GetProcAddress(
        GetModuleHandleW(L"ntdll.dll"), "RtlSetThreadPlaceholderCompatibilityMode")));
    constexpr char kExpose = 2; // PHCM_EXPOSE_PLACEHOLDERS
    return set && set(kExpose) >= 0;
}

bool is_link(DWORD attributes, DWORD tag) {
    return (attributes & FILE_ATTRIBUTE_REPARSE_POINT) && IsReparseTagNameSurrogate(tag);
}

// Список файлов такой папки ещё не получен, и её чтение заставило бы облако его
// прислать. Папки, которые OneDrive уже показывает, этого признака не имеют.
// RECALL_ON_OPEN у обычной папки означает расширенные атрибуты, поэтому с ним
// смотрим и на точку повторного анализа, если Windows её показывает.
bool is_cloud_folder(DWORD attributes, bool exposed) {
    return (attributes & FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS) ||
           ((attributes & FILE_ATTRIBUTE_RECALL_ON_OPEN) &&
            (!exposed || (attributes & FILE_ATTRIBUTE_REPARSE_POINT)));
}

bool is_cloud_file(DWORD attributes) {
    return attributes & (FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS | FILE_ATTRIBUTE_OFFLINE);
}

std::int64_t unix_seconds(LARGE_INTEGER t) {
    return t.QuadPart / 10000000 - 11644473600LL;
}

ListStatus status_of(DWORD error) {
    switch (error) {
    case ERROR_ACCESS_DENIED: return ListStatus::Denied;
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
    case ERROR_INVALID_NAME:
    case ERROR_BAD_NETPATH:
    case ERROR_BAD_NET_NAME:
    case ERROR_DIRECTORY: return ListStatus::NotFound;
    default: return ListStatus::Error;
    }
}

struct Closer {
    HANDLE h;
    ~Closer() { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); }
};

class WindowsReader final : public DirectoryReader {
public:
    ListStatus list(const std::u16string& path,
                    const std::function<bool(const Entry&)>& sink) override {
        static thread_local const bool exposed = expose_placeholders();
        // OPEN_REPARSE_POINT: даже если папку только что подменили ссылкой,
        // откроется сама ссылка, а не то, куда она ведёт.
        const HANDLE dir = CreateFileW(
            w(extended_path(path)), FILE_LIST_DIRECTORY,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_OPEN_NO_RECALL,
            nullptr);
        if (dir == INVALID_HANDLE_VALUE) return status_of(GetLastError());
        const Closer closer{dir};

        FILE_ATTRIBUTE_TAG_INFO self{};
        if (GetFileInformationByHandleEx(dir, FileAttributeTagInfo, &self, sizeof self)) {
            if (!(self.FileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return ListStatus::NotFound;
            if (is_link(self.FileAttributes, self.ReparseTag)) return ListStatus::Link;
            if (is_cloud_folder(self.FileAttributes, exposed)) return ListStatus::CloudOnly;
        }

        alignas(FILE_FULL_DIR_INFO) thread_local std::byte buffer[64 * 1024];
        while (GetFileInformationByHandleEx(dir, FileFullDirectoryInfo, buffer, sizeof buffer)) {
            const std::byte* at = buffer;
            for (;;) {
                const auto& info = *reinterpret_cast<const FILE_FULL_DIR_INFO*>(at);
                if (!emit(info, exposed, sink)) return ListStatus::Ok;
                if (info.NextEntryOffset == 0) break;
                at += info.NextEntryOffset;
            }
        }
        const DWORD error = GetLastError();
        // Пустой корень диска отвечает FILE_NOT_FOUND.
        if (error == ERROR_NO_MORE_FILES || error == ERROR_FILE_NOT_FOUND) return ListStatus::Ok;
        return status_of(error);
    }

private:
    static bool emit(const FILE_FULL_DIR_INFO& info, bool exposed,
                     const std::function<bool(const Entry&)>& sink) {
        Entry e;
        e.name = {reinterpret_cast<const char16_t*>(info.FileName),
                  info.FileNameLength / sizeof(wchar_t)};
        if (e.name == u"." || e.name == u"..") return true;
        const DWORD attributes = info.FileAttributes;
        e.directory = attributes & FILE_ATTRIBUTE_DIRECTORY;
        // У точек повторного анализа в EaSize лежит их вид (MS-FSA 2.1.5.6.3.3).
        e.link = is_link(attributes, info.EaSize);
        if (e.directory) {
            e.cloud = is_cloud_folder(attributes, exposed);
        } else {
            e.cloud = is_cloud_file(attributes);
            e.size = std::uint64_t(std::max<LONGLONG>(info.EndOfFile.QuadPart, 0));
            // Сжатый, разреженный или облачный файл занимает меньше, чем его длина.
            if (e.cloud || (attributes & (FILE_ATTRIBUTE_SPARSE_FILE | FILE_ATTRIBUTE_COMPRESSED)))
                e.size = std::min(e.size,
                                  std::uint64_t(std::max<LONGLONG>(info.AllocationSize.QuadPart, 0)));
            e.mtime = unix_seconds(info.LastWriteTime);
        }
        return sink(e);
    }
};

bool file_info(HANDLE h, FileInfo& out) {
    BY_HANDLE_FILE_INFORMATION info{};
    FILE_ID_INFO id{};
    if (!GetFileInformationByHandle(h, &info) || !GetFileInformationByHandleEx(h, FileIdInfo, &id, sizeof id)) return false;
    // Содержимое не на диске: чтение заставило бы облако его прислать.
    if ((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || is_cloud_file(info.dwFileAttributes) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_RECALL_ON_OPEN))
        return false;
    out.length = std::uint64_t(info.nFileSizeHigh) << 32 | info.nFileSizeLow;
    out.written = std::uint64_t(info.ftLastWriteTime.dwHighDateTime) << 32 | info.ftLastWriteTime.dwLowDateTime;
    out.volume = id.VolumeSerialNumber;
    static_assert(sizeof id.FileId == sizeof out.id);
    std::memcpy(out.id.data(), &id.FileId, sizeof out.id);
    return true;
}

class WindowsFile final : public OpenFile {
public:
    explicit WindowsFile(HANDLE h) : file_{h} {}
    bool info(FileInfo& out) const override { return file_info(file_.h, out); }
    bool read(std::uint64_t from, std::span<std::byte> out) override {
        while (!out.empty()) {
            OVERLAPPED at{};
            at.Offset = DWORD(from);
            at.OffsetHigh = DWORD(from >> 32);
            DWORD got = 0;
            if (!ReadFile(file_.h, out.data(), DWORD(std::min<std::size_t>(out.size(), 1u << 30)), &got, &at) || got == 0)
                return false;
            from += got;
            out = out.subspan(got);
        }
        return true;
    }

private:
    Closer file_;
};

class WindowsFileReader final : public FileReader {
public:
    std::unique_ptr<OpenFile> open(const std::u16string& path) override {
        static thread_local const bool exposed = expose_placeholders();
        (void)exposed;
        const std::u16string full = extended_path(path);
        const auto get = [&](DWORD access, DWORD flags) {
            return CreateFileW(w(full), access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                               OPEN_EXISTING, flags | FILE_FLAG_OPEN_NO_RECALL, nullptr);
        };
        // Сначала смотрим на сам файл, не читая: ссылки и облачные файлы отсеиваются здесь.
        const Closer look{get(FILE_READ_ATTRIBUTES, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS)};
        FILE_ATTRIBUTE_TAG_INFO tag{};
        FileInfo before, now;
        if (look.h == INVALID_HANDLE_VALUE || !GetFileInformationByHandleEx(look.h, FileAttributeTagInfo, &tag, sizeof tag) ||
            is_link(tag.FileAttributes, tag.ReparseTag) || !file_info(look.h, before))
            return nullptr;
        // Читаем уже без OPEN_REPARSE_POINT: с ним у файлов, сжатых самой Windows,
        // вместо содержимого могли бы прийти нули, и разные файлы совпали бы.
        const HANDLE h = get(GENERIC_READ, FILE_FLAG_SEQUENTIAL_SCAN);
        if (h == INVALID_HANDLE_VALUE) return nullptr;
        auto file = std::make_unique<WindowsFile>(h);
        if (!file->info(now) || !now.same_file(before)) return nullptr;
        return file;
    }
};

bool is_letter(char16_t c) { return (c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z'); }

} // namespace

std::u16string extended_path(const std::u16string& path) {
    if (path.starts_with(u"\\\\")) return u"\\\\?\\UNC\\" + path.substr(2);
    return u"\\\\?\\" + path;
}

std::u16string normalize_root(std::u16string_view input) {
    constexpr std::u16string_view kSpace = u" \t\r\n\"";
    const auto from = input.find_first_not_of(kSpace);
    if (from == input.npos) return {};
    std::u16string path(input.substr(from, input.find_last_not_of(kSpace) - from + 1));

    // Путь уже в длинном виде: только убираем префикс.
    if (path.starts_with(u"\\\\?\\UNC\\")) return u"\\\\" + path.substr(8);
    if (path.starts_with(u"\\\\?\\")) path.erase(0, 4);
    std::replace(path.begin(), path.end(), u'/', u'\\');
    if (path.starts_with(u"\\\\.\\")) return {};
    const bool drive = path.size() >= 2 && is_letter(path[0]) && path[1] == u':';
    if (!drive && !path.starts_with(u"\\\\")) return {};
    if (drive) {
        if (path.size() == 2) path += u'\\'; // «C:» означает текущую папку, а нужен диск
        if (path[2] != u'\\') return {};
        if (path[0] >= u'a') path[0] = char16_t(path[0] - 32);
    }

    std::u16string full(32768, u'\0');
    const DWORD n = GetFullPathNameW(w(path), DWORD(full.size()),
                                     reinterpret_cast<wchar_t*>(full.data()), nullptr);
    if (n == 0 || n >= full.size()) return {};
    full.resize(n);
    while (full.size() > 3 && full.back() == u'\\') full.pop_back();
    return full;
}

std::shared_ptr<DirectoryReader> make_windows_reader() { return std::make_shared<WindowsReader>(); }
std::shared_ptr<FileReader> make_windows_file_reader() { return std::make_shared<WindowsFileReader>(); }

std::uint64_t used_bytes_of_drive(const std::u16string& root) {
    if (root.size() != 3 || root[1] != u':') return 0;
    ULARGE_INTEGER total{}, free{};
    if (!GetDiskFreeSpaceExW(w(root), nullptr, &total, &free)) return 0;
    return total.QuadPart - free.QuadPart;
}

} // namespace diskcity
