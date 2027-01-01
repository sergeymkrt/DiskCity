#include "platform.hpp"

#include <diskcity/linux_fs.hpp>

#include <X11/Xatom.h>
#include <X11/Xlib.h>

#include <fcntl.h>
#include <spawn.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>

extern char** environ;

namespace diskcity::platform {
namespace fs = std::filesystem;
namespace {

std::string env(const char* name) {
    const char* value = std::getenv(name);
    return value ? value : "";
}

fs::path log_path() {
    const std::string state = env("XDG_STATE_HOME"), home = env("HOME");
    const fs::path base = state.starts_with('/') ? fs::path(state)
                          : home.empty()         ? fs::path("/tmp")
                                                 : fs::path(home) / ".local/state";
    return base / "DiskCity/log.txt";
}

bool has_program(const std::string& name) {
    const std::string path = env("PATH");
    for (std::size_t from = 0; from <= path.size();) {
        const std::size_t to = std::min(path.find(':', from), path.size());
        if (to > from && ::access((path.substr(from, to - from) + "/" + name).c_str(), X_OK) == 0) return true;
        from = to + 1;
    }
    return false;
}

// Запускает программу без оболочки, ждёт её и возвращает, что она напечатала.
std::string run(std::vector<std::string> words) {
    int ends[2];
    if (::pipe2(ends, O_CLOEXEC) != 0) return {};
    std::vector<char*> argv;
    for (std::string& w : words) argv.push_back(w.data());
    argv.push_back(nullptr);
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, ends[1], STDOUT_FILENO);
    pid_t child = 0;
    const int error = ::posix_spawnp(&child, argv[0], &actions, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    ::close(ends[1]);
    std::string out;
    if (error == 0) {
        char buf[4096];
        for (ssize_t n; (n = ::read(ends[0], buf, sizeof buf)) > 0 || (n < 0 && errno == EINTR);)
            if (n > 0) out.append(buf, std::size_t(n));
        while (::waitpid(child, nullptr, 0) < 0 && errno == EINTR) {}
    }
    ::close(ends[0]);
    return out;
}

// В KDE окно kdialog своё, в остальных средах привычнее zenity.
std::string dialog_program() {
    const bool kde = env("XDG_CURRENT_DESKTOP").find("KDE") != std::string::npos;
    for (const char* name : {kde ? "kdialog" : "zenity", kde ? "zenity" : "kdialog"})
        if (has_program(name)) return name;
    return {};
}

// Своё подключение: состояние мыши и клавиш спрашиваем только из потока окна.
Display* display() {
    static Display* d = XOpenDisplay(nullptr);
    return d;
}

unsigned pointer_mask() {
    Window root, child;
    int rx, ry, x, y;
    unsigned mask = 0;
    if (Display* d = display()) XQueryPointer(d, DefaultRootWindow(d), &root, &child, &rx, &ry, &x, &y, &mask);
    return mask;
}

bool our_window_active() {
    Display* d = display();
    Window focus = None;
    int revert = 0;
    XGetInputFocus(d, &focus, &revert);
    if (focus == None || focus == PointerRoot) return false;
    const Atom pid = XInternAtom(d, "_NET_WM_PID", False); // его ставит GLFW
    Atom type = None;
    int format = 0;
    unsigned long count = 0, left = 0;
    unsigned char* data = nullptr;
    bool ours = false;
    if (XGetWindowProperty(d, focus, pid, 0, 1, False, XA_CARDINAL, &type, &format, &count, &left, &data) == Success &&
        data && format == 32 && count == 1)
        ours = *reinterpret_cast<unsigned long*>(data) == static_cast<unsigned long>(::getpid());
    if (data) XFree(data);
    return ours;
}

} // namespace

void init_process() {
    // Из меню сообщений BambouI и Dawn не видно, поэтому пишем их в локальный файл.
    // Никуда не отправляется. В терминале оставляем на экране.
    if (!::isatty(STDERR_FILENO)) {
        std::error_code ec;
        fs::create_directories(log_path().parent_path(), ec);
        if (FILE* f = std::freopen(log_path().c_str(), "w", stderr)) std::setvbuf(f, nullptr, _IONBF, 0);
    }
    // На ноутбуке с двумя видеокартами берём быструю. Явный выбор не трогаем.
    if (!std::getenv("BAMBOO_GPU_POWER") && !std::getenv("BAMBOO_GPU_ADAPTER"))
        ::setenv("BAMBOO_GPU_POWER", "high", 1);
    // Окно с фокусом может закрыться между двумя вопросами к X11. По умолчанию
    // такая ошибка завершает всю программу.
    XSetErrorHandler([](Display*, XErrorEvent* e) {
        std::fprintf(stderr, "X11: ошибка %d, запрос %d\n", e->error_code, e->request_code);
        return 0;
    });
}

std::string log_place() { return log_path().string(); }

std::string app_folder() {
    std::error_code ec;
    return fs::read_symlink("/proc/self/exe", ec).parent_path().string() + "/";
}
void style_window() {} // рамку рисует рабочий стол

void show_error(const std::string& text) {
    std::fprintf(stderr, "DiskCity: %s\n", text.c_str());
    if (env("DISPLAY").empty() && env("WAYLAND_DISPLAY").empty()) return;
    const std::string program = dialog_program();
    if (program == "zenity") run({program, "--error", "--no-markup", "--title=DiskCity", "--text=" + text});
    else if (program == "kdialog") run({program, "--title", "DiskCity", "--error", text});
}

bool secondary_button_down() { return (pointer_mask() & (Button2Mask | Button3Mask)) != 0; }
double double_click_seconds() { return 0.4; } // столько же в GNOME и KDE

Moves held_moves() {
    Moves m;
    Display* d = display();
    if (!d || !our_window_active()) return m;
    if (pointer_mask() & (ControlMask | Mod1Mask | Mod4Mask)) return m;
    char keys[32];
    XQueryKeymap(d, keys);
    const auto down = [&](int code) { return (keys[code / 8] >> (code % 8) & 1) != 0; };
    const auto axis = [](bool plus, bool minus) { return float(plus) - float(minus); };
    // Номера клавиш по месту на клавиатуре: работает и в русской раскладке.
    m.forward = axis(down(25) || down(111), down(39) || down(116)); // W ↑, S ↓
    m.right = axis(down(40) || down(114), down(38) || down(113));   // D →, A ←
    m.turn = axis(down(26), down(24));                              // E, Q
    m.fast = down(50) || down(62);                                  // Shift
    return m;
}

std::vector<std::u16string> arguments(int argc, char** argv) {
    std::vector<std::u16string> out;
    for (int i = 1; i < argc; ++i) out.push_back(from_native(argv[i]));
    return out;
}

std::vector<Drive> drives() {
    std::vector<Drive> out;
    if (const std::string home = env("HOME"); home.size() > 1 && ::access(home.c_str(), R_OK) == 0)
        out.push_back({from_native(home), u"домашняя папка", 0, 0});
    std::ifstream file("/proc/self/mountinfo");
    const std::string text{std::istreambuf_iterator<char>(file), {}};
    for (const Mount& m : visible_mounts(text)) {
        Drive d;
        d.root = from_native(m.point);
        if (m.network) { // сервер может не отвечать
            d.label = u"сетевой диск";
        } else {
            struct statvfs s{};
            if (::statvfs(m.point.c_str(), &s) != 0 || s.f_blocks == 0) continue;
            d.total = std::uint64_t(s.f_blocks) * s.f_frsize;
            d.used = std::uint64_t(s.f_blocks - s.f_bfree) * s.f_frsize;
            if (m.point == "/") d.label = u"система";
        }
        out.push_back(std::move(d));
    }
    return out;
}

std::string no_folder_dialog() {
    if (!dialog_program().empty()) return {};
    return "Окно выбора папки открыть нечем: установите zenity или kdialog. "
           "Можно и без него: ./DiskCity /путь/к/папке";
}

std::u16string choose_folder() {
    const std::string program = dialog_program(), title = "Какую папку показать городом?";
    const std::string home = env("HOME").empty() ? "/" : env("HOME");
    std::string path;
    if (program == "zenity") path = run({program, "--file-selection", "--directory", "--title=" + title});
    else if (program == "kdialog") path = run({program, "--title", title, "--getexistingdirectory", home});
    if (path.ends_with('\n')) path.pop_back();
    return from_native(path);
}

fs::path choose_save_file(const std::u16string& suggested) {
    const std::string program = dialog_program(), home = env("HOME").empty() ? "/" : env("HOME");
    const std::string start = home + "/" + to_native(suggested);
    std::string path;
    if (program == "zenity") path = run({program, "--file-selection", "--save", "--confirm-overwrite", "--filename=" + start});
    else if (program == "kdialog") path = run({program, "--getsavefilename", start});
    if (path.ends_with('\n')) path.pop_back();
    return path;
}

std::u16string normalize_path(const std::u16string& typed) { return normalize_linux_root(typed); }
std::uint64_t used_bytes(const std::u16string& root) { return used_bytes_of_mount(root); }
Room room_of(const std::u16string& path) {
    struct statvfs s{};
    if (::statvfs(to_native(path).c_str(), &s) != 0) return {};
    return {std::uint64_t(s.f_blocks) * s.f_frsize, std::uint64_t(s.f_bavail) * s.f_frsize, 0};
}
std::shared_ptr<DirectoryReader> disk_reader() { return make_linux_reader(); }
std::shared_ptr<FileReader> file_reader() { return make_linux_file_reader(); }
std::vector<std::u16string> system_folders() {
    return {u"/bin", u"/boot", u"/etc", u"/lib", u"/lib32", u"/lib64", u"/opt", u"/sbin", u"/snap", u"/usr", u"/var/lib"};
}

// Корзины Linux программа пока не умеет: кнопки удаления нет.
bool can_trash() { return false; }
TrashCheck check_trash(const std::u16string& path) {
    TrashCheck c;
    c.path = path;
    c.refusal = TrashRefusal::Unsupported;
    return c;
}
TrashResult move_to_trash(const TrashCheck&) { return {TrashResult::State::Kept, TrashRefusal::Unsupported}; }
std::shared_ptr<Mover> bin_mover() { return nullptr; }
bool open_trash() { return false; }
fs::path scans_folder() { return log_path().parent_path() / "scans"; }
bool set_explorer_menu(bool) { return false; }

const char* show_in_folder_label() { return "Открыть папку"; }
bool show_in_folder(const std::u16string& path) {
    // Единого способа выделить файл нет, поэтому открываем папку, где он лежит.
    std::error_code ec;
    const fs::path file = to_native(path);
    const fs::path folder = fs::is_directory(file, ec) ? file : file.parent_path();
    if (!has_program("xdg-open") || !fs::is_directory(folder, ec)) return false;
    run({"xdg-open", folder.string()});
    return true;
}

// Архив для Linux сам не обновляется.
bool installed() { return false; }
bool being_updated() { return false; }
Settings load_settings() {
    std::ifstream file(log_path().parent_path() / "settings.txt", std::ios::binary);
    return parse_settings(std::string{std::istreambuf_iterator<char>(file), {}});
}
void save_settings(const Settings& s) {
    std::error_code ec;
    fs::create_directories(log_path().parent_path(), ec);
    std::ofstream(log_path().parent_path() / "settings.txt", std::ios::binary) << format_settings(s);
}
bool other_copy_open() { return false; }
FoundUpdate find_update() { return {}; }
ReadyUpdate download_update(const UpdateInfo&) { return {}; }
bool start_update(const ReadyUpdate&, bool) { return false; }
bool open_releases() {
    if (!has_program("xdg-open")) return false;
    run({"xdg-open", DISKCITY_RELEASES "/latest"});
    return true;
}

} // namespace diskcity::platform
