// Настоящая корзина Windows. Удаляются только файлы из временной папки, которую
// тест сам создал. В корзине после него остаётся несколько крошечных файлов.
#include "check.hpp"

#include <diskcity/windows_fs.hpp>
#include <diskcity/sweep.hpp>
#include <diskcity/windows_trash.hpp>

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace diskcity;
namespace fs = std::filesystem;
using R = TrashRefusal;
using S = TrashResult::State;

static void write(const fs::path& p, const std::string& what) {
    std::ofstream(p, std::ios::binary) << what;
}
static bool there(const fs::path& p) {
    return GetFileAttributesW((L"\\\\?\\" + p.wstring()).c_str()) != INVALID_FILE_ATTRIBUTES;
}
static TrashCheck ask(const fs::path& p) {
    const TrashCheck c = check_trash(p.u16string());
    std::printf("   verdict %d, size %llu, bin %llu of %llu\n", int(c.refusal), (unsigned long long)c.size,
                (unsigned long long)c.bin_used, (unsigned long long)c.bin_capacity);
    return c;
}
static int shell(const std::wstring& command) { return _wsystem((command + L" >nul 2>&1").c_str()); }

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::error_code ec;
    const fs::path base = fs::temp_directory_path() / (L"DiskCity корзина 🏙 " + std::to_wstring(GetCurrentProcessId()));
    if (!fs::create_directory(base)) {
        std::printf("FAIL temp folder already exists\n");
        return 1;
    }

    { // Обычный файл, а рядом «связанная» папка, которую Проводник удалил бы вместе с ним.
        const fs::path page = base / L"страница 🎬.html", files = base / L"страница 🎬_files";
        write(page, "hello");
        fs::create_directory(files);
        write(files / L"a.png", "x");
        const TrashCheck c = ask(page);
        check(c.ok() && c.size == 5 && c.path.ends_with(u"страница 🎬.html"), "a file of ours may be deleted");
        check(there(page), "a check deletes nothing");
        const TrashResult r = move_to_trash(c);
        std::printf("   result %d, %d\n", int(r.state), int(r.refusal));
        check(r.state == S::Moved && !there(page), "file goes to the bin");
        check(there(files / L"a.png"), "only one file goes, not its companion folder");
        check(move_to_trash(c).refusal == R::NotFound, "deleting twice is refused");
    }
    { // Файл подменили между вопросом и ответом.
        const fs::path f = base / L"changed.txt";
        write(f, "one");
        const TrashCheck c = ask(f);
        write(f, "something else");
        TrashResult r = move_to_trash(c);
        check(r.state == S::Kept && r.refusal == R::Changed && there(f), "a changed file stays");
        const TrashCheck again = ask(f);
        const auto time = fs::last_write_time(f);
        fs::rename(f, base / L"moved.txt");
        write(f, "something ELSE");
        fs::last_write_time(f, time);
        r = move_to_trash(again);
        check(r.state == S::Kept && r.refusal == R::Changed && there(f), "another file under the same name stays");
    }
    { // Занятый и защищённый от удаления.
        const fs::path f = base / L"busy.txt";
        write(f, "x");
        const TrashCheck before = ask(f);
        const HANDLE h = CreateFileW(f.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        check(ask(f).refusal == R::Busy, "an open file is reported");
        check(move_to_trash(before).state == S::Kept && there(f), "an open file stays");
        CloseHandle(h);
        const fs::path readonly = base / L"readonly.txt";
        write(readonly, "x");
        SetFileAttributesW(readonly.c_str(), FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN);
        const TrashCheck c = ask(readonly);
        const TrashResult r = move_to_trash(c);
        std::printf("   read-only: %d, %d\n", int(r.state), int(r.refusal));
        check(r.state == S::Moved && !there(readonly), "read-only file goes to the bin without questions");
        const fs::path closed = base / L"closed";
        fs::create_directory(closed);
        write(closed / L"a.txt", "x");
        const std::wstring q = L"\"" + closed.wstring() + L"\"";
        shell(L"icacls " + q + L" /deny *S-1-1-0:(DE,DC) /T");
        check(ask(closed / L"a.txt").refusal == R::Denied, "no right to delete is reported");
        shell(L"icacls " + q + L" /remove:d *S-1-1-0 /T");
    }
    { // Имена, которые оболочка Windows понимает неправильно: рядом стоит жертва.
        const fs::path victim = base / L"точка", dotted = base / L"точка.";
        write(victim, "victim");
        write(L"\\\\?\\" + dotted.wstring(), "dot");
        check(ask(dotted).refusal == R::BadName, "name with a trailing dot is refused");
        check(there(victim) && there(dotted), "and nothing is lost");
    }
    { // Длинный путь.
        fs::path deep = base;
        for (int i = 0; i < 5; ++i) deep /= std::wstring(50, L'д');
        fs::create_directories(L"\\\\?\\" + deep.wstring());
        const fs::path f = deep / L"глубоко.txt";
        write(L"\\\\?\\" + f.wstring(), "deep");
        check(ask(f).refusal == R::PathTooLong && there(f), "path over 260 characters is refused, not erased");
        // Почти предельная длина ещё годится. Длиннее Windows стёрла бы файл молча.
        for (const std::size_t length : {247, 255, 258, 259, 260}) {
            fs::path p = fs::canonical(base); // без коротких имён вида RUNNER~1
            while (p.wstring().size() + 60 < length) p /= std::wstring(40, L'п');
            fs::create_directories(p);
            p /= std::wstring(length - p.wstring().size() - 1, L'к');
            write(L"\\\\?\\" + p.wstring(), "edge");
            const TrashResult r = move_to_trash(ask(p));
            std::printf("   length %zu: %d, %d\n", length, int(r.state), int(r.refusal));
            check(p.wstring().size() == length, "test path has the right length");
            if (length < 260) check(r.state == S::Moved, "path just under the limit goes to the bin");
            else check(r.refusal == R::PathTooLong && there(p), "a longer one stays");
        }
    }
    { // Папки, ссылки и обходные пути к системным файлам.
        check(ask(base).refusal == R::NotAFile, "a folder is refused");
        check(ask(base / L"нет").refusal == R::NotFound, "a missing file is reported");
        const fs::path link = base / L"link.txt";
        fs::create_symlink(base / L"changed.txt", link, ec);
        if (!ec) check(ask(link).refusal == R::Link, "a link is refused");
        wchar_t windows[MAX_PATH];
        GetWindowsDirectoryW(windows, MAX_PATH);
        const fs::path dir = windows, ini = dir / L"win.ini";
        check(ask(ini).refusal == R::SystemFolder, "Windows is protected");
        std::wstring lower = ini.wstring();
        for (wchar_t& c : lower) c = wchar_t(towlower(c));
        check(ask(lower).refusal == R::SystemFolder, "letter case does not help");
        const fs::path junction = base / L"junction";
        shell(L"mklink /J \"" + junction.wstring() + L"\" \"" + dir.wstring() + L"\"");
        check(ask(junction / L"win.ini").refusal == R::SystemFolder, "a junction does not help");
        RemoveDirectoryW(junction.c_str());
        shell(L"subst W: " + dir.wstring());
        check(ask(L"W:\\win.ini").refusal == R::SystemFolder, "a subst drive does not help");
        shell(L"subst W: /d");
        const std::wstring root = dir.root_path().wstring();
        wchar_t shorter[MAX_PATH] = L"";
        if (GetShortPathNameW((root + L"Program Files").c_str(), shorter, MAX_PATH) && std::wstring(shorter).find(L'~') != std::wstring::npos)
            check(ask(fs::path(shorter) / L"desktop.ini").refusal == R::SystemFolder, "a short name does not help");
        check(ask(root + L"pagefile.sys").refusal != R::None, "root of the system disk is protected");
        PWSTR data = nullptr;
        SHGetKnownFolderPath(FOLDERID_ProgramData, 0, nullptr, &data);
        WIN32_FIND_DATAW found;
        const HANDLE h = FindFirstFileW((std::wstring(data) + L"\\Microsoft\\Windows\\Start Menu\\Programs\\*.*").c_str(), &found);
        do {
            if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
                check(ask(std::wstring(data) + L"\\Microsoft\\Windows\\Start Menu\\Programs\\" + found.cFileName).refusal ==
                          R::SystemFolder, "ProgramData is protected");
                break;
            }
        } while (FindNextFileW(h, &found));
        FindClose(h);
        CoTaskMemFree(data);
        // Тот же диск, но как сетевой.
        std::wstring net = (base / L"changed.txt").wstring();
        net = L"\\\\localhost\\" + net.substr(0, 1) + L"$" + net.substr(2);
        if (there(net) || GetFileAttributesW(net.c_str()) != INVALID_FILE_ATTRIBUTES) {
            check(ask(net).refusal == R::NetworkDrive, "a network drive has no bin");
            check(there(base / L"changed.txt"), "network file stays");
        }
    }
    { // Файл больше корзины: разреженный, на диске места не занимает.
        const fs::path f = base / L"huge.bin";
        const HANDLE h = CreateFileW(f.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr);
        DWORD n = 0;
        DeviceIoControl(h, 0x900c4 /* FSCTL_SET_SPARSE */, nullptr, 0, nullptr, 0, &n, nullptr);
        LARGE_INTEGER end;
        end.QuadPart = 1ll << 40;
        SetFilePointerEx(h, end, nullptr, FILE_BEGIN);
        const bool made = SetEndOfFile(h);
        CloseHandle(h);
        if (made) {
            const TrashCheck c = ask(f);
            check(c.refusal == R::TooBig, "a file bigger than the bin is refused");
            check(move_to_trash(c).state == S::Kept && there(f), "and it stays");
        }
        fs::remove(f, ec);
    }

    { // Очистка кэша: папки уходят целиком, а занятое, ссылки и длинные пути остаются.
        const fs::path cache = fs::canonical(base) / L"Cache";
        const fs::path good = cache / L"хороший" / L"внутри", busy = cache / L"busy", distant = cache / L"far";
        fs::create_directories(good);
        write(good / L"1.bin", "one");
        write(cache / L"хороший" / L"2.bin", "two");
        fs::create_directories(busy);
        write(busy / L"open.bin", "open");
        write(busy / L"free.bin", "free");
        fs::path deep = distant;
        for (int i = 0; i < 5; ++i) deep /= std::wstring(50, L'д');
        fs::create_directories(L"\\\\?\\" + deep.wstring());
        write(L"\\\\?\\" + (deep / L"глубоко").wstring(), "deep");
        write(distant / L"near", "near");
        const fs::path outside = fs::canonical(base) / L"outside";
        fs::create_directory(outside);
        write(outside / L"precious", "precious");
        shell(L"mklink /J \"" + (cache / L"junction").wstring() + L"\" \"" + outside.wstring() + L"\"");
        write(cache / L"loose.tmp", "loose");

        const HANDLE open = CreateFileW((busy / L"open.bin").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        // По этой ручке потом видно, куда папка попала.
        const HANDLE moved = CreateFileW((cache / L"хороший").c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                         nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        SweepProgress progress;
        const auto reader = make_windows_reader();
        const auto mover = make_bin_mover();
        const SweepResult r = sweep({{cache.u16string()}}, *reader, *mover, {}, progress);
        CloseHandle(open);
        std::printf("   moved %zu, left %llu, halt %d, lost %d\n", r.moved.size(), (unsigned long long)r.left, int(r.halt.refusal), int(r.lost));
        wchar_t where[1024] = L"";
        GetFinalPathNameByHandleW(moved, where, 1024, FILE_NAME_NORMALIZED);
        CloseHandle(moved);
        check(std::wstring(where).find(L"$Recycle.Bin") != std::wstring::npos, "a whole folder is in the bin");
        check(there(fs::path(std::wstring(where).substr(4)) / L"внутри" / L"1.bin") && there(fs::path(std::wstring(where).substr(4)) / L"2.bin"),
              "with everything inside");
        check(there(busy / L"open.bin") && !there(busy / L"free.bin"), "a busy file stays, its neighbour goes");
        check(there(deep / L"глубоко") && !there(distant / L"near"), "a file with a long path stays");
        check(there(cache / L"junction") && there(outside / L"precious"), "a junction and what it leads to stay");
        check(there(cache) && !there(cache / L"loose.tmp") && !r.lost && r.halt.ok() && r.left == 2, "the cache folder itself stays");
        RemoveDirectoryW((cache / L"junction").c_str());
        wchar_t windows[MAX_PATH];
        GetWindowsDirectoryW(windows, MAX_PATH);
        check(mover->move(fs::path(windows).u16string(), true, 1).result.refusal != R::None, "Windows itself is refused");
        check(mover->move((fs::path(windows) / L"Fonts").u16string(), true, 1).result.refusal == R::SystemFolder, "and its folders");
        PWSTR users = nullptr;
        SHGetKnownFolderPath(FOLDERID_UserProfiles, 0, nullptr, &users);
        check(mover->move(fs::path(users).u16string(), true, 1).result.refusal != R::None, "and folders in the root of the system disk");
        CoTaskMemFree(users);
    }

    fs::remove_all(L"\\\\?\\" + base.wstring(), ec);
    check(!fs::exists(base), "temp folder is cleaned up");
    return failures;
}
