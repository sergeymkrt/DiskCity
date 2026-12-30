#include "platform.hpp"

#include <cstdio>
#include <cstdlib>

#if defined(_WIN32)
#include <windows.h>
#include <shlobj.h>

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
        FILE* f = nullptr;
        if (_wfreopen_s(&f, (dir / L"log.txt").c_str(), L"w", stderr) == 0 && f)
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
} // namespace diskcity::platform

#else // Linux: только для проверки сборки, продукт выпускается под Windows.

namespace diskcity::platform {
void init_process() {}
void show_error(const std::string& text) { std::fprintf(stderr, "DiskCity: %s\n", text.c_str()); }
bool secondary_button_down() { return true; }
} // namespace diskcity::platform
#endif
