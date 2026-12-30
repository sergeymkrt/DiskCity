// Настоящая корзина Windows. Удаляются только файлы из временной папки, которую
// тест сам создал. В корзине после него остаются два крошечных файла.
#include "check.hpp"

#include <diskcity/windows_fs.hpp>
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

// ВРЕМЕННО: что делает Windows с нашими флагами без наших проверок.
#include <shobjidl.h>
#include <atomic>
#include <thread>
static void raw_now(const char* what, const std::wstring& path, DWORD extra);
static void raw(const char* what, const std::wstring& path, DWORD extra) {
    auto done = std::make_shared<std::atomic<bool>>(false);
    std::printf("   PROBE %s start\n", what);
    std::thread([=] { raw_now(what, path, extra); *done = true; }).detach();
    for (int i = 0; i < 100 && !*done; ++i) Sleep(100);
    if (*done) return;
    std::printf("   PROBE %s hangs, there %d\n", what, int(there(path)));
    EnumWindows([](HWND w, LPARAM) -> BOOL {
        DWORD pid = 0;
        GetWindowThreadProcessId(w, &pid);
        char t[200] = "";
        GetWindowTextA(w, t, 200);
        if (pid == GetCurrentProcessId() && IsWindowVisible(w)) {
            std::printf("   PROBE window '%s'\n", t);
            PostMessageW(w, WM_CLOSE, 0, 0);
        }
        return TRUE;
    }, 0);
    Sleep(2000);
    std::printf("   PROBE %s after close: done %d, there %d\n", what, int(*done), int(there(path)));
}
static void raw_now(const char* what, const std::wstring& path, DWORD extra) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const HANDLE h = CreateFileW((L"\\\\?\\" + path).c_str(), FILE_READ_ATTRIBUTES, 7, nullptr, OPEN_EXISTING, 0, nullptr);
    IFileOperation* op = nullptr;
    IShellItem* item = nullptr;
    HRESULT a = CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&op));
    op->SetOperationFlags(FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT | FOF_NO_CONNECTED_ELEMENTS | FOFX_RECYCLEONDELETE | FOFX_EARLYFAILURE | extra);
    a = SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item));
    HRESULT b = E_FAIL;
    if (SUCCEEDED(a)) { op->DeleteItem(item, nullptr); b = op->PerformOperations(); }
    wchar_t where[2000] = L"";
    const DWORD n = GetFinalPathNameByHandleW(h, where, 2000, 0);
    std::wstring tail = where;
    std::printf("   PROBE %s: item 0x%08lx, op 0x%08lx, still there %d, final len %lu, in bin %d\n", what, (unsigned long)a, (unsigned long)b,
                int(there(path)), n, int(tail.find(L"ecycle") != tail.npos || tail.find(L"RECYCLE") != tail.npos));
    std::fflush(stdout);
    CloseHandle(h);
}
static void probe(const fs::path& base) {
    std::wstring deep = base.wstring();
    for (int i = 0; i < 5; ++i) deep += L"\\" + std::wstring(50, L'l');
    fs::create_directories(L"\\\\?\\" + deep);
    write(L"\\\\?\\" + deep + L"\\a.txt", "x");
    raw("long+warn", deep + L"\\a.txt", FOF_WANTNUKEWARNING);
    write(L"\\\\?\\" + deep + L"\\b.txt", "x");
    raw("long", deep + L"\\b.txt", 0);
    wchar_t volume[300], guid[300];
    GetVolumePathNameW(base.c_str(), volume, 300);
    GetVolumeNameForVolumeMountPointW(volume, guid, 300);
    std::wstring key = guid;
    key = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\BitBucket\\Volume\\" + key.substr(key.find(L'{'), 38);
    DWORD cap = 0, nuke = 0, size = 4;
    std::printf("   PROBE capacity read %ld", RegGetValueW(HKEY_CURRENT_USER, key.c_str(), L"MaxCapacity", RRF_RT_REG_DWORD, nullptr, &cap, &size));
    size = 4;
    std::printf(", nuke read %ld", RegGetValueW(HKEY_CURRENT_USER, key.c_str(), L"NukeOnDelete", RRF_RT_REG_DWORD, nullptr, &nuke, &size));
    ULARGE_INTEGER total{};
    GetDiskFreeSpaceExW(volume, nullptr, &total, nullptr);
    std::printf(": cap %lu MB, nuke %lu, ours %llu MB\n", cap, nuke, (unsigned long long)default_bin_capacity(total.QuadPart) >> 20);
    // Файл больше корзины по-настоящему: разреженный.
    for (const DWORD extra : {DWORD(FOF_WANTNUKEWARNING), DWORD(0)}) {
        const fs::path f = base / L"big.bin";
        const HANDLE h = CreateFileW(f.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        DWORD n = 0;
        DeviceIoControl(h, 0x900c4, nullptr, 0, nullptr, 0, &n, nullptr);
        LARGE_INTEGER end;
        end.QuadPart = 1ll << 40;
        SetFilePointerEx(h, end, nullptr, FILE_BEGIN);
        SetEndOfFile(h);
        CloseHandle(h);
        raw(extra ? "big+warn" : "big", f.wstring(), extra);
    }
}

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
        for (const std::size_t length : {240, 247, 248, 255, 258, 259}) {
            fs::path p = base;
            while (p.wstring().size() + 60 < length) p /= std::wstring(40, L'п');
            fs::create_directories(p);
            p /= std::wstring(length - p.wstring().size() - 1, L'к');
            write(L"\\\\?\\" + p.wstring(), "edge");
            const TrashResult r = move_to_trash(ask(p));
            std::printf("   length %zu: %d, %d\n", length, int(r.state), int(r.refusal));
            check(p.wstring().size() == length && r.state == S::Moved, "path just under the limit goes to the bin");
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

    if (std::getenv("GITHUB_ACTIONS")) probe(base); // ВРЕМЕННО
    fs::remove_all(L"\\\\?\\" + base.wstring(), ec);
    check(!fs::exists(base), "temp folder is cleaned up");
    return failures;
}
