// Сканер на настоящей файловой системе. Всё происходит в одной временной папке,
// которую тест сам создал и сам удаляет.
#include "check.hpp"
#include "fake_disk.hpp"

#include <diskcity/windows_fs.hpp>

#include <windows.h>
#include <winioctl.h>
#if defined(_MSC_VER)
#include <winternl.h> // NTSTATUS для cfapi.h
#include <cfapi.h>
#endif

#include <cstdlib>
#include <filesystem>
#include <fstream>

using namespace diskcity;
namespace fs = std::filesystem;

static void write(const fs::path& p, std::size_t size) {
    std::ofstream f(p, std::ios::binary);
    f << std::string(size, 'x');
}

static NodeId find(const Tree& t, const fs::path& path) {
    const std::u16string want = path.u16string();
    for (NodeId i = 0; i < t.size(); ++i)
        if (t.path(i) == want) return i;
    return kNoNode;
}

static int shell(const std::wstring& command) { return _wsystem((command + L" >nul 2>&1").c_str()); }

#if defined(_MSC_VER)
// Имитация OneDrive: своя облачная папка без подключённого облака. Любая попытка
// скачать файл или запросить список файлов здесь закончилась бы ошибкой.
static void cloud(const fs::path& root) {
    fs::create_directory(root);
    CF_SYNC_REGISTRATION reg{};
    reg.StructSize = sizeof reg;
    reg.ProviderName = L"DiskCityTest";
    reg.ProviderVersion = L"1";
    CF_SYNC_POLICIES policies{};
    policies.StructSize = sizeof policies;
    policies.Hydration.Primary = CF_HYDRATION_POLICY_FULL;
    policies.Population.Primary = CF_POPULATION_POLICY_FULL;
    policies.PlaceholderManagement = CF_PLACEHOLDER_MANAGEMENT_POLICY_CREATE_UNRESTRICTED;
    HRESULT hr = CfRegisterSyncRoot(root.c_str(), &reg, &policies,
                                    CF_REGISTER_FLAG_DISABLE_ON_DEMAND_POPULATION_ON_ROOT);
    if (FAILED(hr)) {
        std::printf("SKIP cloud test: CfRegisterSyncRoot 0x%08lx\n", (unsigned long)hr);
        return;
    }
    const char id[] = "id";
    CF_PLACEHOLDER_CREATE_INFO items[2]{};
    for (auto& i : items) {
        i.FileIdentity = id;
        i.FileIdentityLength = sizeof id;
        i.Flags = CF_PLACEHOLDER_CREATE_FLAG_MARK_IN_SYNC;
        FILETIME now;
        GetSystemTimeAsFileTime(&now);
        const LARGE_INTEGER t{{now.dwLowDateTime, LONG(now.dwHighDateTime)}};
        i.FsMetadata.BasicInfo.CreationTime = i.FsMetadata.BasicInfo.LastWriteTime = t;
        i.FsMetadata.BasicInfo.LastAccessTime = i.FsMetadata.BasicInfo.ChangeTime = t;
    }
    items[0].RelativeFileName = L"фильм.mp4";
    items[0].FsMetadata.FileSize.QuadPart = 5ll << 30;
    items[0].FsMetadata.BasicInfo.FileAttributes = FILE_ATTRIBUTE_NORMAL;
    items[1].RelativeFileName = L"папка";
    items[1].FsMetadata.BasicInfo.FileAttributes = FILE_ATTRIBUTE_DIRECTORY;
    DWORD done = 0;
    hr = CfCreatePlaceholders(root.c_str(), items, 2, CF_CREATE_FLAG_NONE, &done);
    if (FAILED(hr) || done != 2) {
        std::printf("SKIP cloud test: CfCreatePlaceholders 0x%08lx, %lu\n", (unsigned long)hr, done);
    } else {
        write(root / L"обычный.txt", 100);
        for (int mode = 0; mode < 3; ++mode) {
            using SetMode = char(NTAPI*)(char);
            const auto set = reinterpret_cast<SetMode>(reinterpret_cast<void*>(
                GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlSetThreadPlaceholderCompatibilityMode")));
            const int was = set ? set(char(mode)) : -9;
            WIN32_FIND_DATAW d{};
            const HANDLE h = FindFirstFileW((root / L"папка").c_str(), &d);
            if (h != INVALID_HANDLE_VALUE) FindClose(h);
            const HANDLE o = CreateFileW((root / L"папка").c_str(), FILE_LIST_DIRECTORY, 7, nullptr, OPEN_EXISTING,
                                         FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            const DWORD opened = o == INVALID_HANDLE_VALUE ? GetLastError() : 0;
            FILE_ATTRIBUTE_TAG_INFO tag{};
            GetFileInformationByHandleEx(o, FileAttributeTagInfo, &tag, sizeof tag);
            alignas(8) char buf[4096];
            const DWORD listed = GetFileInformationByHandleEx(o, FileFullDirectoryInfo, buf, sizeof buf) ? 0 : GetLastError();
            if (o != INVALID_HANDLE_VALUE) CloseHandle(o);
            std::printf("   mode %d (was %d): entry 0x%lx tag 0x%lx, open %lu, handle 0x%lx tag 0x%lx, list %lu\n",
                        mode, was, d.dwFileAttributes, d.dwReserved0, opened, tag.FileAttributes, tag.ReparseTag, listed);
        }
        Scan scan(root.u16string(), make_windows_reader());
        check(wait_for(scan, 30) == ScanState::Done, "cloud folder is scanned without the cloud");
        const ScanProgress p = scan.progress();
        std::printf("   files %llu, bytes %llu, cloud files %llu, cloud folders %llu, failed %llu\n",
                    (unsigned long long)p.files, (unsigned long long)p.bytes,
                    (unsigned long long)p.cloud_files, (unsigned long long)p.cloud_folders,
                    (unsigned long long)p.failed);
        check(p.files == 2 && p.cloud_files == 1, "cloud file is recognised");
        check(p.bytes == 100, "cloud file takes no disk space");
        check(p.cloud_folders == 1, "unfetched cloud folder is not opened");
        const DWORD a = GetFileAttributesW((root / L"фильм.mp4").c_str());
        check(a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS),
              "file is still only in the cloud after the scan");
    }
    CfUnregisterSyncRoot(root.c_str());
}
#endif

int main() {
    const fs::path base = fs::temp_directory_path() /
                          (L"DiskCity тест 🏙 " + std::to_wstring(GetCurrentProcessId()));
    if (!fs::create_directory(base)) {
        std::printf("FAIL temp folder already exists\n");
        return 1;
    }
    const fs::path root = base / L"root";
    fs::create_directories(root / L"Папка");
    fs::create_directories(root / L"closed");
    fs::create_directories(base / L"outside");
    write(root / L"Папка" / L"файл 🎬.mkv", 1234);
    write(root / L"closed" / L"secret", 50);
    write(base / L"outside" / L"never", 99999);

    // Путь длиннее 260 символов.
    fs::path deep = L"\\\\?\\" + root.wstring();
    for (int i = 0; i < 10; ++i) deep /= std::wstring(50, L'д');
    fs::create_directories(deep);
    write(deep / L"глубоко.zip", 777);
    // Имя, которое обычные программы не открывают, и имя с непарным суррогатом.
    write(L"\\\\?\\" + root.wstring() + L"\\точка.", 11);
    write(L"\\\\?\\" + root.wstring() + L"\\bad\xd800name", 22);
    // Разреженный файл: длина 1 ГБ, на диске почти ничего.
    const HANDLE sparse = CreateFileW((root / L"sparse.bin").c_str(), GENERIC_WRITE, 0, nullptr,
                                      CREATE_NEW, 0, nullptr);
    DWORD ignored = 0;
    const bool has_sparse = DeviceIoControl(sparse, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &ignored, nullptr);
    LARGE_INTEGER end;
    end.QuadPart = 1 << 30;
    SetFilePointerEx(sparse, end, nullptr, FILE_BEGIN);
    SetEndOfFile(sparse);
    CloseHandle(sparse);

    fs::current_path(root);
    const bool junction = shell(L"mklink /J junction ..\\outside") == 0;
    const bool loop = shell(L"mklink /J loop .") == 0;
    std::error_code ec;
    fs::create_directory_symlink(base / L"outside", root / L"symlink", ec);
    const bool symlink = !ec;
    fs::create_symlink(base / L"outside" / L"never", root / L"symlink file", ec);
    const bool symlink_file = !ec;
    const bool denied = shell(L"icacls closed /deny *S-1-1-0:(RD)") == 0;
    fs::current_path(base);
    std::printf("junction %d, loop %d, symlink %d, symlink to file %d, denied %d, sparse %d\n",
                junction, loop, symlink, symlink_file, denied, has_sparse);

    {
        Scan scan(root.u16string(), make_windows_reader());
        check(wait_for(scan) == ScanState::Done, "real folder is scanned");
        const ScanProgress p = scan.progress();
        const auto taken = scan.take_tree();
        const Tree& t = *taken;
        check(p.links == unsigned(junction + loop + symlink + symlink_file), "links are not followed");
        check(junction && loop && denied, "junctions and a closed folder were really made");
        check(p.denied == 1 && p.failed == 0, "closed folder is counted");
        const NodeId film = find(t, root / L"Папка" / L"файл 🎬.mkv");
        check(film != kNoNode && t[film].size == 1234, "unicode names");
        const auto now = std::chrono::duration_cast<std::chrono::seconds>(
                             std::chrono::system_clock::now().time_since_epoch()).count();
        check(film != kNoNode && std::llabs(t[film].mtime - now) < 600, "modification date");
        const NodeId zip = find(t, root / fs::path(deep.wstring().substr(4 + root.wstring().size() + 1)) / L"глубоко.zip");
        check(zip != kNoNode && t[zip].size == 777 && t.path(zip).size() > 500, "paths over 260 characters");
        check(find(t, root / L"точка.") != kNoNode, "name with a trailing dot");
        check(find(t, root / L"bad\xd800name") != kNoNode, "broken UTF-16 name");
        const NodeId hole = find(t, root / L"sparse.bin");
        check(hole != kNoNode && (!has_sparse || t[hole].size < 1 << 20), "sparse file counts what it takes on disk");
        check(p.files == 5, "nothing extra is found");
    }
    {
        Scan link((root / L"junction").u16string(), make_windows_reader());
        check(wait_for(link) == ScanState::Failed && link.root_status() == ListStatus::Link,
              "a link is refused as a root");
        Scan file((root / L"sparse.bin").u16string(), make_windows_reader());
        check(wait_for(file) == ScanState::Failed, "a file is refused as a root");
        Scan none((root / L"нет такой").u16string(), make_windows_reader());
        check(wait_for(none) == ScanState::Failed && none.root_status() == ListStatus::NotFound,
              "missing folder is reported");
    }
#if defined(_MSC_VER)
    cloud(base / L"cloud");
#endif

    check(normalize_root(u"c:") == u"C:\\" && normalize_root(u" \"C:/Windows/\" ") == u"C:\\Windows",
          "typed paths are cleaned up");
    check(normalize_root(u"\\\\?\\D:\\x") == u"D:\\x" && normalize_root(u"\\\\srv\\share\\a") == u"\\\\srv\\share\\a",
          "long and network paths");
    check(normalize_root(u"").empty() && normalize_root(u"Windows").empty() &&
          normalize_root(u"C:x").empty() && normalize_root(u"\\\\.\\C:").empty(), "not a path");
    check(used_bytes_of_drive(u"C:\\") > 0 && used_bytes_of_drive(u"C:\\Windows") == 0, "used space");

    fs::current_path(root);
    shell(L"icacls closed /remove:d *S-1-1-0");
    fs::current_path(base.parent_path());
    // Ссылки снимаем первыми, чтобы очистка точно не вышла за пределы папки.
    for (const wchar_t* l : {L"junction", L"loop", L"symlink"}) RemoveDirectoryW((root / l).c_str());
    fs::remove_all(L"\\\\?\\" + base.wstring(), ec);
    check(!fs::exists(base), "temp folder is cleaned up");
    return failures;
}
