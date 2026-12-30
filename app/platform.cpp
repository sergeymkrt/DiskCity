#include "platform.hpp"

#include <cstdio>
#include <cstdlib>

#if defined(_WIN32)
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>

#include <diskcity/windows_fs.hpp>
#include <diskcity/windows_trash.hpp>

#include <filesystem>

namespace diskcity::platform {
namespace {
std::wstring widen(const std::string& s) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring out(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), out.data(), n);
    return out;
}
} // namespace

void init_process() {
    // У оконной программы нет консоли, поэтому сообщения BambouI и Dawn пишем
    // в локальный файл. Никуда не отправляется.
    PWSTR base = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &base))) {
        std::error_code ec;
        const auto dir = std::filesystem::path(base) / L"DiskCity";
        std::filesystem::create_directories(dir, ec);
        // Не _wfreopen_s: она не даёт читать журнал, пока программа работает.
        if (FILE* f = _wfreopen((dir / L"log.txt").c_str(), L"w", stderr))
            setvbuf(f, nullptr, _IONBF, 0);
    }
    CoTaskMemFree(base);
    // На ноутбуке с двумя видеокартами берём быструю. Явный выбор не трогаем.
    if (!std::getenv("BAMBOO_GPU_POWER") && !std::getenv("BAMBOO_GPU_ADAPTER"))
        _putenv_s("BAMBOO_GPU_POWER", "high");
}

void show_error(const std::string& text) {
    std::fprintf(stderr, "DiskCity: %s\n", text.c_str());
    MessageBoxW(nullptr, widen(text).c_str(), L"DiskCity", MB_OK | MB_ICONERROR);
}

bool secondary_button_down() {
    // Физические кнопки: учитываем, что левую и правую могли поменять местами.
    const int right = GetSystemMetrics(SM_SWAPBUTTON) ? VK_LBUTTON : VK_RBUTTON;
    return (GetAsyncKeyState(right) & 0x8000) || (GetAsyncKeyState(VK_MBUTTON) & 0x8000);
}

double double_click_seconds() { return GetDoubleClickTime() / 1000.0; }

Moves held_moves() {
    Moves m;
    DWORD owner = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &owner);
    if (owner != GetCurrentProcessId()) return m;
    const auto down = [](UINT key) { return key && (GetAsyncKeyState(int(key)) & 0x8000) != 0; };
    if (down(VK_CONTROL) || down(VK_MENU) || down(VK_LWIN) || down(VK_RWIN)) return m;
    // Буквы ищем по месту на клавиатуре: работает и в русской раскладке, и в AZERTY.
    const auto at = [&](UINT place) { return down(MapVirtualKeyW(place, MAPVK_VSC_TO_VK)); };
    const auto axis = [](bool plus, bool minus) { return float(plus) - float(minus); };
    m.forward = axis(at(0x11) || down(VK_UP), at(0x1f) || down(VK_DOWN));    // W, S
    m.right = axis(at(0x20) || down(VK_RIGHT), at(0x1e) || down(VK_LEFT));   // D, A
    m.turn = axis(at(0x12), at(0x10));                                      // E, Q
    m.fast = down(VK_SHIFT);
    return m;
}

std::vector<std::u16string> arguments(int, char**) {
    // argv у main приходит в старой кодировке и теряет часть Unicode.
    std::vector<std::u16string> out;
    int n = 0;
    if (wchar_t** list = CommandLineToArgvW(GetCommandLineW(), &n)) {
        for (int i = 1; i < n; ++i) out.emplace_back(reinterpret_cast<const char16_t*>(list[i]));
        LocalFree(list);
    }
    return out;
}

std::vector<Drive> drives() {
    // Пустой картридер не должен показывать окно «Вставьте диск».
    SetThreadErrorMode(SEM_FAILCRITICALERRORS, nullptr);
    std::vector<Drive> out;
    const DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
        if (!(mask >> i & 1)) continue;
        const wchar_t root[] = {wchar_t(L'A' + i), L':', L'\\', 0};
        const UINT type = GetDriveTypeW(root);
        if (type == DRIVE_NO_ROOT_DIR || type == DRIVE_UNKNOWN) continue;
        Drive d;
        d.root = reinterpret_cast<const char16_t*>(root);
        if (type == DRIVE_REMOTE) {
            d.label = u"сетевой диск";
        } else {
            ULARGE_INTEGER total{}, free{};
            if (!GetDiskFreeSpaceExW(root, nullptr, &total, &free)) continue; // нет носителя
            d.total = total.QuadPart;
            d.used = total.QuadPart - free.QuadPart;
            wchar_t label[MAX_PATH + 1] = L"";
            if (GetVolumeInformationW(root, label, DWORD(std::size(label)), nullptr, nullptr, nullptr, nullptr, 0))
                d.label = reinterpret_cast<const char16_t*>(label);
        }
        out.push_back(std::move(d));
    }
    return out;
}

std::u16string choose_folder() {
    std::u16string out;
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    IFileOpenDialog* dialog = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_PPV_ARGS(&dialog)))) {
        FILEOPENDIALOGOPTIONS options = 0;
        dialog->GetOptions(&options);
        dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_DONTADDTORECENT);
        dialog->SetTitle(L"Какую папку показать городом?");
        IShellItem* item = nullptr;
        if (SUCCEEDED(dialog->Show(nullptr)) && SUCCEEDED(dialog->GetResult(&item))) {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
                out = reinterpret_cast<const char16_t*>(path);
            CoTaskMemFree(path);
            item->Release();
        }
        dialog->Release();
    }
    if (SUCCEEDED(com)) CoUninitialize();
    return out;
}

std::u16string normalize_path(const std::u16string& typed) { return normalize_root(typed); }
std::uint64_t used_bytes(const std::u16string& root) { return used_bytes_of_drive(root); }
std::shared_ptr<DirectoryReader> disk_reader() { return make_windows_reader(); }
bool can_trash() { return true; }
TrashCheck check_trash(const std::u16string& path) { return diskcity::check_trash(path); }
TrashResult move_to_trash(const TrashCheck& check) { return diskcity::move_to_trash(check); }
bool show_in_folder(const std::u16string& path) { return show_in_explorer(path); }
bool open_trash() { return open_recycle_bin(); }
} // namespace diskcity::platform

#else // Linux: только для проверки окна, продукт выпускается под Windows.

#include <X11/Xlib.h>
#include <X11/keysym.h>

#include <chrono>
#include <filesystem>

namespace diskcity::platform {
namespace fs = std::filesystem;
namespace {
class PosixReader final : public DirectoryReader {
public:
    ListStatus list(const std::u16string& path, const std::function<bool(const Entry&)>& sink) override {
        std::string native = fs::path(path).string();
        for (char& c : native) c = c == '\\' ? '/' : c;
        std::error_code ec;
        fs::directory_iterator it(native, ec);
        if (ec) return ec == std::errc::permission_denied ? ListStatus::Denied : ListStatus::NotFound;
        for (; it != fs::directory_iterator(); it.increment(ec)) {
            const auto name = it->path().filename().u16string();
            Entry e{.name = name};
            e.link = it->is_symlink(ec);
            e.directory = !e.link && it->is_directory(ec);
            if (!e.link && it->is_regular_file(ec)) {
                e.size = it->file_size(ec);
                e.mtime = std::chrono::duration_cast<std::chrono::seconds>(
                              std::chrono::file_clock::to_sys(it->last_write_time(ec)).time_since_epoch()).count();
            }
            if (!sink(e)) break;
        }
        return ListStatus::Ok;
    }
};
} // namespace

void init_process() {}
void show_error(const std::string& text) { std::fprintf(stderr, "DiskCity: %s\n", text.c_str()); }
bool secondary_button_down() { return true; }
double double_click_seconds() { return 0.4; }
Moves held_moves() {
    static Display* display = XOpenDisplay(nullptr);
    Moves m;
    if (!display) return m;
    char keys[32];
    XQueryKeymap(display, keys);
    const auto down = [&](KeySym s) {
        const KeyCode c = XKeysymToKeycode(display, s);
        return float(keys[c / 8] >> (c % 8) & 1);
    };
    m.forward = down(XK_w) - down(XK_s);
    m.right = down(XK_d) - down(XK_a);
    m.turn = down(XK_e) - down(XK_q);
    m.fast = down(XK_Shift_L) > 0;
    return m;
}
std::vector<std::u16string> arguments(int argc, char** argv) {
    std::vector<std::u16string> out;
    for (int i = 1; i < argc; ++i) out.push_back(fs::path(argv[i]).u16string());
    return out;
}
std::vector<Drive> drives() {
    const auto s = fs::space("/");
    return {{u"/usr", u"Система", s.capacity - s.free, s.capacity}, {u"/home", u"", 0, 0}};
}
std::u16string choose_folder() { return u"/usr/share"; }
std::u16string normalize_path(const std::u16string& typed) { return typed; }
std::uint64_t used_bytes(const std::u16string&) { return 0; }
std::shared_ptr<DirectoryReader> disk_reader() { return std::make_shared<PosixReader>(); }
bool can_trash() { return false; }
TrashCheck check_trash(const std::u16string& path) {
    TrashCheck c;
    c.path = path;
    c.refusal = TrashRefusal::Unsupported;
    return c;
}
TrashResult move_to_trash(const TrashCheck&) { return {TrashResult::State::Kept, TrashRefusal::Unsupported}; }
bool show_in_folder(const std::u16string&) { return false; }
bool open_trash() { return false; }
} // namespace diskcity::platform
#endif
