#include "platform.hpp"

#include <cstdio>
#include <cstdlib>

#include <windows.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>

#include <diskcity/windows_fs.hpp>
#include <diskcity/windows_trash.hpp>
#include <diskcity/windows_update.hpp>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string_view>

namespace diskcity::platform {
namespace {
std::wstring widen(const std::string& s) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring out(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), out.data(), n);
    return out;
}

namespace fs = std::filesystem;

// Настройки, журнал и скачанный установщик.
fs::path data_folder() {
    static const fs::path folder = [] {
        PWSTR base = nullptr;
        const bool ok = SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &base));
        const fs::path out = ok ? fs::path(base) / L"DiskCity" : fs::path{};
        CoTaskMemFree(base);
        return out;
    }();
    return folder;
}

// Те же имена в installer/DiskCity.iss.
constexpr const wchar_t* kRunningMutex = L"DiskCity.Running";
constexpr const wchar_t* kUpdatingMutex = L"DiskCity.Updating";
constexpr const wchar_t* kReopenFile = L"reopen";
constexpr const wchar_t* kUninstallKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\DiskCity_is1";

HANDLE running = nullptr; // пока держим, установщик не трогает файлы

bool mutex_exists(const wchar_t* name) {
    HANDLE h = OpenMutexW(SYNCHRONIZE, FALSE, name);
    if (h) CloseHandle(h);
    return h != nullptr;
}
} // namespace

void init_process() {
    // У оконной программы нет консоли, поэтому сообщения BambouI и Dawn пишем
    // в локальный файл. Никуда не отправляется.
    if (const fs::path dir = data_folder(); !dir.empty()) {
        std::error_code ec;
        fs::create_directories(dir, ec);
        // Не _wfreopen_s: она не даёт читать журнал, пока программа работает.
        if (FILE* f = _wfreopen((dir / L"log.txt").c_str(), L"w", stderr))
            setvbuf(f, nullptr, _IONBF, 0);
    }
    if (installed()) running = CreateMutexW(nullptr, FALSE, kRunningMutex);
    // На ноутбуке с двумя видеокартами берём быструю. Явный выбор не трогаем.
    if (!std::getenv("BAMBOO_GPU_POWER") && !std::getenv("BAMBOO_GPU_ADAPTER"))
        _putenv_s("BAMBOO_GPU_POWER", "high");
}

std::string app_folder() {
    wchar_t exe[32768];
    const DWORD n = GetModuleFileNameW(nullptr, exe, DWORD(std::size(exe)));
    const auto folder = fs::path(std::wstring(exe, n)).parent_path().u8string();
    return std::string(folder.begin(), folder.end()) + "\\";
}

void style_window() {
    EnumThreadWindows(GetCurrentThreadId(), [](HWND window, LPARAM) -> BOOL {
        wchar_t name[16] = L"";
        if (GetWindowTextW(window, name, int(std::size(name))); std::wstring_view(name) != L"DiskCity") return TRUE;
        // Номера из dwmapi.h для Windows 11: в старых SDK имён ещё нет. Windows 10
        // понимает только первый, остальные вежливо отклоняет.
        const auto set = [&](DWORD what, DWORD value) { return SUCCEEDED(DwmSetWindowAttribute(window, what, &value, sizeof value)); };
        const bool dark = set(20, TRUE);                    // DWMWA_USE_IMMERSIVE_DARK_MODE
        const bool colors = set(35, RGB(0x0B, 0x0E, 0x24)); // DWMWA_CAPTION_COLOR, как kGlass
        set(36, RGB(0xF1, 0xF4, 0xFF));                     // DWMWA_TEXT_COLOR
        set(34, RGB(0x4A, 0x4F, 0x8C));                     // DWMWA_BORDER_COLOR
        std::fprintf(stderr, "window: dark title %d, title colour %d\n", int(dark), int(colors));
        // Windows 10 сама не перерисовывает заголовок уже открытого окна.
        SetWindowPos(window, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        return TRUE;
    }, 0);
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

std::string log_place() { return "%LOCALAPPDATA%\\DiskCity\\log.txt"; }
std::string no_folder_dialog() { return {}; }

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

fs::path choose_save_file(const std::u16string& suggested) {
    fs::path out;
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    IFileSaveDialog* dialog = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) {
        FILEOPENDIALOGOPTIONS options = 0;
        dialog->GetOptions(&options);
        dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_OVERWRITEPROMPT | FOS_DONTADDTORECENT);
        const COMDLG_FILTERSPEC types[] = {{L"Таблица CSV", L"*.csv"}};
        dialog->SetFileTypes(1, types);
        dialog->SetDefaultExtension(L"csv");
        dialog->SetFileName(reinterpret_cast<const wchar_t*>(suggested.c_str()));
        IShellItem* item = nullptr;
        if (SUCCEEDED(dialog->Show(nullptr)) && SUCCEEDED(dialog->GetResult(&item))) {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) out = path;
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
Room room_of(const std::u16string& path) {
    SetThreadErrorMode(SEM_FAILCRITICALERRORS, nullptr);
    Room r;
    wchar_t root[1024];
    if (!GetVolumePathNameW(reinterpret_cast<const wchar_t*>(path.c_str()), root, DWORD(std::size(root)))) return r;
    ULARGE_INTEGER total{}, free{};
    if (GetDiskFreeSpaceExW(root, &free, &total, nullptr)) r.total = total.QuadPart, r.free = free.QuadPart;
    if (GetDriveTypeW(root) == DRIVE_REMOTE) return r; // у сетевых дисков корзины нет
    SHQUERYRBINFO bin{};
    bin.cbSize = sizeof bin;
    if (SUCCEEDED(SHQueryRecycleBinW(root, &bin)) && bin.i64Size > 0) r.bin = std::uint64_t(bin.i64Size);
    return r;
}
std::shared_ptr<DirectoryReader> disk_reader() { return make_windows_reader(); }
std::shared_ptr<FileReader> file_reader() { return make_windows_file_reader(); }
std::vector<std::u16string> system_folders() { return diskcity::system_folders(); }
bool can_trash() { return true; }
TrashCheck check_trash(const std::u16string& path) { return diskcity::check_trash(path); }
TrashResult move_to_trash(const TrashCheck& check) { return diskcity::move_to_trash(check); }
const char* show_in_folder_label() { return "Показать в проводнике"; }
bool show_in_folder(const std::u16string& path) { return show_in_explorer(path); }
std::shared_ptr<Mover> bin_mover() { return make_bin_mover(); }
bool open_trash() { return open_recycle_bin(); }

bool installed() {
    // Установщик записал, куда поставил программу. Копия в другой папке портативная.
    static const bool yes = [] {
        wchar_t place[1024], exe[1024];
        DWORD size = sizeof place;
        if (RegGetValueW(HKEY_CURRENT_USER, kUninstallKey, L"InstallLocation", RRF_RT_REG_SZ, nullptr, place, &size) != ERROR_SUCCESS)
            return false;
        const DWORD n = GetModuleFileNameW(nullptr, exe, DWORD(std::size(exe)));
        std::error_code ec;
        return n > 0 && n < std::size(exe) && fs::equivalent(fs::path(exe).parent_path(), fs::path(place), ec) && !ec;
    }();
    return yes;
}

fs::path scans_folder() { return data_folder() / L"scans"; }

// Всё в разделе текущего пользователя, поэтому без прав администратора. Те же
// ключи убирает установщик при удалении программы.
bool set_explorer_menu(bool on) {
    if (!installed()) return false;
    wchar_t exe[1024];
    const DWORD n = GetModuleFileNameW(nullptr, exe, DWORD(std::size(exe)));
    if (n == 0 || n >= std::size(exe)) return false;
    const std::wstring program(exe, n);
    bool ok = true;
    // Папка, диск и пустое место внутри открытой папки.
    for (const wchar_t* place : {L"Directory", L"Drive", L"Directory\\Background"}) {
        const std::wstring key = std::wstring(L"Software\\Classes\\") + place + L"\\shell\\DiskCity";
        if (!on) {
            const LSTATUS s = RegDeleteTreeW(HKEY_CURRENT_USER, key.c_str());
            ok &= s == ERROR_SUCCESS || s == ERROR_FILE_NOT_FOUND;
            continue;
        }
        const auto set = [&](const std::wstring& where, const wchar_t* name, const std::wstring& value) {
            ok &= RegSetKeyValueW(HKEY_CURRENT_USER, where.c_str(), name, REG_SZ, value.c_str(),
                                  DWORD((value.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
        };
        set(key, nullptr, L"Сканировать в DiskCity");
        set(key, L"Icon", L"\"" + program + L"\",0");
        // Точка в конце нужна дискам: в "C:\" черта съела бы закрывающую кавычку.
        set(key + L"\\command", nullptr, L"\"" + program + L"\" \"%V\\.\"");
    }
    std::fprintf(stderr, "explorer menu: %s %s\n", on ? "on" : "off", ok ? "ok" : "failed");
    return ok;
}

bool being_updated() {
    if (!installed() || !mutex_exists(kUpdatingMutex)) return false;
    std::ofstream(data_folder() / L"update" / kReopenFile) << "1";
    return true;
}

Settings load_settings() {
    std::ifstream file(data_folder() / L"settings.txt", std::ios::binary);
    return parse_settings(std::string{std::istreambuf_iterator<char>(file), {}});
}
void save_settings(const Settings& s) {
    std::ofstream(data_folder() / L"settings.txt", std::ios::binary) << format_settings(s);
}

bool other_copy_open() {
    if (running) CloseHandle(running);
    const bool other = mutex_exists(kRunningMutex);
    running = CreateMutexW(nullptr, FALSE, kRunningMutex);
    return other;
}

FoundUpdate find_update() {
    FoundUpdate f;
    if (auto info = latest_release(DISKCITY_RELEASES, f.problem); info && newer(info->version, DISKCITY_VERSION))
        f.info = *info;
    if (!f.problem.empty()) std::fprintf(stderr, "update: %s\n", f.problem.c_str());
    else std::fprintf(stderr, "update: %s\n", f.info.version.empty() ? "nothing newer" : f.info.version.c_str());
    return f;
}

ReadyUpdate download_update(const UpdateInfo& info) {
    ReadyUpdate r;
    r.info = info;
    const auto setup = download_setup(DISKCITY_RELEASES, info, data_folder() / L"update", r.problem).u8string();
    r.setup.assign(setup.begin(), setup.end());
    if (r.setup.empty()) std::fprintf(stderr, "update: %s\n", r.problem.c_str());
    else std::fprintf(stderr, "update: ready %s\n", info.version.c_str());
    return r;
}

bool start_update(const ReadyUpdate& update, bool reopen) {
    if (update.setup.empty() || other_copy_open()) return false;
    const fs::path folder = data_folder() / L"update";
    std::error_code ec;
    fs::remove(folder / kReopenFile, ec);
    // Если не выйдет, во второй раз без спроса не пробуем.
    Settings s = load_settings();
    s.tried = update.info.version;
    save_settings(s);
    // Установщик сам ждёт, пока эта программа закроется.
    const std::wstring arguments = std::wstring(reopen ? L"/SILENT /REOPEN=1" : L"/VERYSILENT") +
                                   L" /SP- /SUPPRESSMSGBOXES /NOCANCEL /NORESTART /LOG=\"" + (folder / L"setup.log").wstring() + L"\"";
    const bool ok = run_setup(widen(update.setup), update.info, arguments);
    std::fprintf(stderr, "update: setup %s\n", ok ? "started" : "did not start");
    return ok;
}

bool open_releases() {
    return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", L"" DISKCITY_RELEASES "/latest", nullptr, nullptr, SW_SHOWNORMAL)) > 32;
}
} // namespace diskcity::platform
