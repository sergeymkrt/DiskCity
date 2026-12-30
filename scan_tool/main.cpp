// Проверочная программа этапа 1: сканирует диск и рисует план города сверху.
// Только читает списки файлов. Ничего не удаляет и не отправляет.
#include "plan.hpp"

#include <diskcity/windows_fs.hpp>

#include <windows.h>
#include <conio.h>
#include <shellapi.h>
#include <shlobj.h>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <string>

using namespace diskcity;
using Clock = std::chrono::steady_clock;

namespace {

const char* reason(ListStatus s) {
    switch (s) {
    case ListStatus::Denied: return "нет доступа к этой папке";
    case ListStatus::NotFound: return "такой папки нет";
    case ListStatus::Link: return "это ссылка на другую папку, укажите саму папку";
    case ListStatus::CloudOnly: return "папка есть только в облаке";
    default: return "папка не читается";
    }
}

std::u16string ask_path() {
    std::printf("Введите диск или папку (например, C:\\) или перетащите папку сюда и нажмите Enter:\n> ");
    std::fflush(stdout);
    static wchar_t buf[32768];
    DWORD n = 0;
    if (!ReadConsoleW(GetStdHandle(STD_INPUT_HANDLE), buf, DWORD(std::size(buf)), &n, nullptr)) return {};
    return {reinterpret_cast<const char16_t*>(buf), n};
}

int run(const std::u16string& typed, std::filesystem::path out, bool open) {
    const std::u16string root = normalize_root(typed);
    if (root.empty()) {
        std::printf("Это не похоже на путь к диску или папке.\n");
        return 2;
    }
    const std::uint64_t used = used_bytes_of_drive(root);
    std::printf("Сканирую %s. Esc: отмена.\n", utf8(root).c_str());
    const auto start = Clock::now();
    Scan scan(root, make_windows_reader());
    const auto line = [&] {
        const ScanProgress p = scan.progress();
        std::string percent;
        if (used) percent = std::to_string(std::min<std::uint64_t>(99, p.bytes * 100 / used)) + "%, ";
        std::printf("\r%sфайлов: %llu, папок: %llu, %s          ", percent.c_str(),
                    (unsigned long long)p.files, (unsigned long long)p.folders, human(p.bytes).c_str());
        std::fflush(stdout);
    };
    auto shown = start - std::chrono::seconds(1);
    while (scan.state() == ScanState::Running) {
        if (open && _kbhit() && _getch() == 27) scan.cancel();
        if (Clock::now() - shown > std::chrono::milliseconds(200)) {
            line();
            shown = Clock::now();
        }
        Sleep(15);
    }
    line();
    std::printf("\n");
    if (scan.state() == ScanState::Cancelled) {
        std::printf("Отменено.\n");
        return 3;
    }
    if (scan.state() == ScanState::Failed) {
        std::printf("Не получилось: %s.\n", reason(scan.root_status()));
        return 2;
    }
    const double seconds = std::chrono::duration<double>(Clock::now() - start).count();
    const auto tree = scan.take_tree();
    const ScanProgress p = scan.progress();
    const auto n = [](std::uint64_t v) { return (unsigned long long)v; };
    std::printf("Готово за %.1f с. Размер: %s (%llu байт), файлов: %llu.\n", seconds,
                human(p.bytes).c_str(), n(p.bytes), n(p.files));
    if (used) std::printf("Занято на диске по данным Windows: %s.\n", human(used).c_str());
    if (used > p.bytes)
        std::printf("Не видно в городе: %s. Это закрытые папки и служебные данные Windows.\n",
                    human(used - p.bytes).c_str());
    std::printf("Пропущено: папок без доступа %llu, не удалось прочитать %llu, ссылок %llu.\n", n(p.denied),
                n(p.failed), n(p.links));
    std::printf("Только в облаке, не скачивались: файлов %llu, папок %llu.\n\n", n(p.cloud_files),
                n(p.cloud_folders));

    std::printf("Самые большие файлы:\n");
    for (NodeId id : tree->largest_files(20))
        std::printf("%10s  %s\n", human((*tree)[id].size).c_str(), utf8(tree->path(id)).c_str());

    const auto before = Clock::now();
    const City city = build_city(*tree, tree->root());
    std::printf("\nГород: зданий %zu, районов %zu, раскладка за %.0f мс. Файлы меньше %s объединены.\n",
                city.buildings.size(), city.districts.size(),
                std::chrono::duration<double, std::milli>(Clock::now() - before).count(),
                human(city.group_below).c_str());
    if (out.empty()) {
        PWSTR base = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &base))) {
            std::error_code ec;
            out = std::filesystem::path(base) / L"DiskCity";
            std::filesystem::create_directories(out, ec);
            out /= L"plan.html";
        }
        CoTaskMemFree(base);
    }
    if (!write_plan(out, *tree, city)) {
        std::printf("Не удалось записать план.\n");
        return 1;
    }
    std::printf("План города: %s\n", utf8(out.u16string()).c_str());
    if (open) ShellExecuteW(nullptr, L"open", out.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    return 0;
}

} // namespace

// DiskCityScan [путь] [--out файл]. С --out не ждёт клавиш и не открывает браузер.
int main() {
    SetConsoleOutputCP(CP_UTF8);
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::u16string path;
    std::filesystem::path out;
    for (int i = 1; i < argc; ++i) {
        if (std::wstring_view(argv[i]) == L"--out" && i + 1 < argc) out = argv[++i];
        else path = std::filesystem::path(argv[i]).u16string();
    }
    LocalFree(argv);
    const bool interactive = out.empty();
    if (path.empty() && interactive) path = ask_path();
    const int code = run(path, out, interactive);
    if (interactive) {
        std::printf("\nНажмите любую клавишу, чтобы закрыть окно.");
        std::fflush(stdout);
        _getch();
    }
    return code;
}
