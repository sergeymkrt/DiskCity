// Окно: выбор папки, сканирование, город с камерой и выбором зданий.
#include "loader.hpp"
#include "platform.hpp"

#include <diskcity/scene.hpp>
#include <diskcity/text.hpp>

#include <bamboo/bamboo.hpp>
#include <bamboo/native/NativeModule.hpp>
#include <bamboo/native/NativeSurface.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

using namespace bamboo;
namespace dc = diskcity;

namespace {

constexpr int kRight = 1, kMiddle = 2;           // номера кнопок GLFW
constexpr int kEscape = 256, kHome = 268;        // клавиши GLFW
constexpr int kMoveKeys[] = {'W', 'A', 'S', 'D', 'Q', 'E', 262, 263, 264, 265}; // и стрелки
constexpr float kClickSlop = 5;                  // дальше этого нажатие уже сдвиг
constexpr float kPoll = 0.1f;                    // как часто спрашивать фоновые потоки

double now_seconds() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

struct Options {
    std::u16string path;
    std::size_t demo_files = 0;
    bool vsync = true;
    bool spin = false;
    double smoke_seconds = 0; // >0: показать город столько секунд и выйти (проверка в CI)
};

struct View {
    enum class Screen { Start, Loading, City };

    Options options;
    std::shared_ptr<native::NativeSurface> surface;
    Ui* ui = nullptr;

    // Что показываем
    Screen screen = Screen::Start;
    std::vector<dc::platform::Drive> drives;
    dc::Later<std::vector<dc::platform::Drive>> drives_later;
    dc::Later<std::u16string> folder_later;
    std::unique_ptr<dc::Loader> loader;
    std::unique_ptr<dc::LoadedCity> city;
    std::string message; // почему прошлое сканирование не удалось
    std::uint32_t hovered = dc::kNoBox, selected = dc::kNoBox;
    bool polling = false;

    // Камера и мышь
    dc::Camera camera, goal, home;
    dc::Flight flight;
    Rect area{0, 0, 1, 1};
    float mouse_x = 0, mouse_y = 0, press_x = 0, press_y = 0, grab_height = 0;
    bool mouse_inside = false, pressed = false, panning = false, drag_started = false;
    bool rotating = false, spinning = false;
    double last_click = -10;
    float last_click_x = 0, last_click_y = 0;

    // Кадры
    bool ticking = false;
    double last_tick = 0, sample_time = 0, shown_at = 0;
    std::uint64_t sample_frames = 0;
    int exit_code = 0;
    std::string status;

    // Перестроить панели. Город перерисовываем вместе с ними: иначе BambouI
    // обновляет только изменившиеся куски, и новая карточка выходит с дырами.
    void refresh() {
        surface->request_invalidate();
        ui->request_repaint();
    }

    // ---- Загрузка ----

    void open(std::unique_ptr<dc::Loader> next) {
        loader = std::move(next);
        message.clear();
        screen = Screen::Loading;
        poll();
        refresh();
    }

    void show_start(std::string why = {}) {
        loader.reset();
        message = std::move(why);
        screen = Screen::Start;
        drives_later = dc::Later<std::vector<dc::platform::Drive>>::run(dc::platform::drives);
        set_hovered(dc::kNoBox);
        poll();
        refresh();
    }

    void back_to_city() {
        screen = Screen::City;
        message.clear();
        refresh();
    }

    void show_city(std::unique_ptr<dc::LoadedCity> next) {
        city = std::move(next);
        loader.reset();
        screen = Screen::City;
        hovered = selected = dc::kNoBox;
        dc::scene::set_marks(hovered, selected);
        dc::scene::set_city(city->model.boxes, city->model.clusters);
        home = dc::Camera{};
        home.pitch = 0.8f;
        // Если файлов мало, здания огромные: отъезжаем, чтобы влезли и крыши.
        home.distance = 1550 + 1.6f * std::max(0.0f, city->model.clusters[0].top - 200);
        // Ближний угол из-за перспективы крупнее, поэтому центр кадра чуть ближе к нам.
        home.target = {std::sin(home.yaw) * 90, 0, std::cos(home.yaw) * 90};
        home.max_distance = 2.6f * home.distance;
        home.bound = 700;
        // Город открывается коротким снижением.
        camera = home;
        camera.distance = home.max_distance * 0.7f;
        camera.yaw -= 0.5f;
        shown_at = now_seconds();
        fly(home);
        refresh();
    }

    // Фоновые потоки не будят окно сами, поэтому спрашиваем их, пока есть кого.
    void poll() {
        if (polling) return;
        polling = true;
        ui->schedule_after(kPoll, [this] {
            polling = false;
            if (auto d = drives_later.take()) {
                drives = std::move(*d);
                refresh();
            }
            if (auto f = folder_later.take()) {
                if (!f->empty()) open(std::make_unique<dc::Loader>(*f));
                refresh();
            }
            if (loader) {
                using State = dc::Loader::State;
                switch (loader->state()) {
                case State::Ready: show_city(loader->take()); break;
                case State::Failed:
                    if (options.smoke_seconds > 0) {
                        std::fprintf(stderr, "smoke: %s\n", loader->error().c_str());
                        exit_code = 4;
                        ui->window_close();
                    }
                    show_start(loader->error());
                    break;
                case State::Cancelled: show_start(); break;
                default: break;
                }
                refresh();
            }
            if (loader || drives_later.pending() || folder_later.pending()) poll();
        });
    }

    // ---- Город под курсором ----

    std::optional<dc::PickIndex::Hit> hit_at(float x, float y) const {
        if (!city || screen != Screen::City) return std::nullopt;
        return city->model.pick.hit(camera.ray(x, y, area.w, area.h));
    }

    void mark() {
        dc::scene::set_marks(hovered, selected);
        refresh();
    }

    void set_hovered(std::uint32_t box) {
        if (std::exchange(hovered, box) != box) mark();
    }

    void update_hover() {
        const bool look = mouse_inside && !panning && !rotating && !flight.active();
        const auto h = look ? hit_at(mouse_x, mouse_y) : std::nullopt;
        set_hovered(h ? h->box : dc::kNoBox);
    }

    void click(float x, float y) {
        const double now = now_seconds();
        const bool twice = now - last_click < dc::platform::double_click_seconds() &&
                           std::hypot(x - last_click_x, y - last_click_y) < kClickSlop * 2;
        last_click = twice ? -10 : now;
        last_click_x = x;
        last_click_y = y;
        if (twice) return fly_to(selected);
        const auto h = hit_at(x, y);
        selected = h ? h->box : dc::kNoBox;
        mark();
    }

    void fly_to(std::uint32_t box) {
        if (!city) return;
        const dc::CityModel& m = city->model;
        if (const auto d = m.district_of(box); d != dc::CityModel::kNone)
            fly(d == 0 ? home : dc::frame_district(camera, m.city.districts[d]));
        else if (m.building_of(box) != dc::CityModel::kNone)
            fly(dc::frame_box(camera, m.boxes[box]));
    }

    void fly(const dc::Camera& to) {
        flight.start(camera, to);
        goal = to;
        wake();
    }

    // Человек взялся за камеру сам: полёт прерывается там, где застали.
    void take_control() {
        if (!flight.active()) return;
        flight.stop();
        goal = camera;
    }

    // ---- Кадры ----

    std::string describe(double fps) const {
        const auto s = dc::scene::stats();
        if (fps <= 0) return "Город неподвижен, кадры не рисуются";
        char buf[160];
        std::snprintf(buf, sizeof buf, "%.0f fps  ·  %u×%u  ·  блоков в кадре: ", fps, s.pixel_width,
                      s.pixel_height);
        return buf + dc::grouped(s.boxes);
    }

    // Кадры идут только пока что-то движется.
    void wake() {
        if (ticking || !ui) return;
        ticking = true;
        last_tick = sample_time = now_seconds();
        sample_frames = dc::scene::stats().frames;
        surface->request_invalidate();
        ui->schedule_after(0.0f, [this] { tick(); });
    }

    // Движение с клавиатуры. Скорость растёт с высотой: издалека быстрее.
    bool drive(float dt) {
        if (screen != Screen::City || panning) return false;
        const auto m = dc::platform::held_moves();
        if (!m) return false;
        const float step = goal.distance * (m.fast ? 1.5f : 0.5f) * dt /
                           std::max(1.0f, std::hypot(m.right, m.forward));
        goal.walk(m.right * step, m.forward * step);
        goal.yaw += m.turn * dt * 1.2f;
        return true;
    }

    void tick() {
        const double now = now_seconds();
        const float dt = float(std::min(now - last_tick, 0.1));
        last_tick = now;
        // Отпускание кнопки за пределами окна до нас не доходит.
        if (rotating && !dc::platform::secondary_button_down()) rotating = false;
        bool moving = true;
        if (flight.active()) {
            camera = flight.advance(dt);
        } else {
            if (spinning) {
                goal.yaw += dt * 0.35f;
                camera.yaw += dt * 0.35f;
            }
            const bool walking = drive(dt);
            moving = camera.approach(goal, dt) || walking;
        }
        dc::scene::set_camera(camera);
        surface->request_invalidate();
        update_hover();

        if (now - sample_time >= 0.5) {
            const auto frames = dc::scene::stats().frames;
            const double fps = double(frames - sample_frames) / (now - sample_time);
            status = describe(fps);
            if (options.smoke_seconds > 0) std::fprintf(stderr, "smoke: %.1f fps\n", fps);
            sample_time = now;
            sample_frames = frames;
        }
        if (options.smoke_seconds > 0 && city && now - shown_at > options.smoke_seconds)
            return finish_smoke();

        if (moving || flight.active() || spinning || panning || rotating) {
            ui->schedule_after(0.0f, [this] { tick(); });
        } else {
            ticking = false;
            status = describe(0);
        }
    }

    void finish_smoke() {
        const auto s = dc::scene::stats();
        const auto centre = hit_at(area.w / 2, area.h / 2);
        const bool ok = s.frames > 3 && s.uploads == 1 && s.boxes > 0 && centre && !surface->failed();
        std::fprintf(stderr, "smoke: frames=%llu uploads=%llu boxes=%u size=%ux%u pick=%d failed=%d\n",
                     (unsigned long long)s.frames, (unsigned long long)s.uploads, s.boxes,
                     s.pixel_width, s.pixel_height, int(centre.has_value()), int(surface->failed()));
        std::fprintf(stderr, "smoke: buildings=%zu files=%llu bytes=%llu denied=%llu\n",
                     city->model.city.buildings.size(), (unsigned long long)city->scan.files,
                     (unsigned long long)city->scan.bytes, (unsigned long long)city->scan.denied);
        exit_code = ok ? 0 : 3;
        ui->window_close();
    }

    // ---- Мышь ----

    void pointer(float x, float y) {
        if (rotating && dc::platform::secondary_button_down()) {
            goal.rotate(x - mouse_x, y - mouse_y);
            wake();
        } else if (pressed) {
            if (!panning && std::hypot(x - press_x, y - press_y) > kClickSlop) {
                panning = true;
                goal = camera; // не тащим землю посреди докрутки зума
                const auto h = hit_at(press_x, press_y);
                // Держим за ту высоту, за которую схватились, но не выше глаз.
                grab_height = h ? std::clamp(h->point.y, 0.0f, camera.eye().y * 0.7f) : 0;
                mouse_x = press_x;
                mouse_y = press_y;
            }
            if (panning) {
                // Сдвиг без сглаживания: город держится точно под курсором.
                goal.pan(mouse_x, mouse_y, x, y, area.w, area.h, grab_height);
                camera = goal;
                wake();
            }
        }
        mouse_x = x;
        mouse_y = y;
        if (!ticking) update_hover();
        if (hovered != dc::kNoBox) { // подсказка идёт за курсором
            refresh();
        }
    }

    void bind_mouse(Element& e) {
        // Не on_pointer_down: он требует focusable, а окно с фокусом BambouI
        // будит дважды в секунду ради мигания каретки, даже в покое.
        e.on_drag_begin([this](float) {
            pressed = drag_started = true;
            panning = false;
            take_control();
        });
        e.on_drag_xy([this](float nx, float ny) {
            const float x = nx * area.w, y = ny * area.h;
            if (std::exchange(drag_started, false)) {
                mouse_x = press_x = x;
                mouse_y = press_y = y;
            }
            pointer(x, y);
        });
        e.on_drag_end([this](float) {
            pressed = false;
            if (!std::exchange(panning, false)) click(press_x, press_y);
            wake();
        });
        e.on_hover_move([this](float x, float y) {
            mouse_inside = true;
            if (!pressed) pointer(x, y);
        });
        e.on_hover_leave([this] {
            mouse_inside = false;
            if (!pressed) update_hover();
        });
        e.on_pointer_button([this](int button, int action, int, float x, float y) {
            if (button != kRight && button != kMiddle) return false;
            rotating = action != 0;
            take_control();
            mouse_x = x;
            mouse_y = y;
            wake();
            return true;
        });
        e.on_wheel([this](float, float dy) {
            if (!city) return true;
            take_control();
            const auto h = hit_at(mouse_x, mouse_y);
            const auto ground = goal.ground_at(mouse_x, mouse_y, area.w, area.h);
            goal.zoom_to(std::pow(0.85f, dy), h ? h->point : ground.value_or(goal.target));
            wake();
            return true;
        });
    }

    // ---- Интерфейс ----

    static Element label(const std::string& s, float size, std::uint32_t color) {
        Element e = text(s);
        e.text_size(size).text_color(rgb(color)).text_selectable(false);
        return e;
    }

    static Element card() {
        Element c = div();
        c.flex_col().gap(8).px(16).py(14).rounded(14);
        c.bg(rgba(0x0A0F22, 214)).border(1.0f, rgba(0x9FE8FF, 51));
        c.ignore_drag(); // иначе сдвиг города перехватит нажатия на кнопки
        return c;
    }

    static Element button(const std::string& name, bool active, std::function<void()> action) {
        Element box = div();
        box.flex().items_center().px(12).py(7).rounded(9);
        box.bg(active ? rgb(0x9FE8FF) : rgba(0x9FE8FF, 34));
        box.cursor(Cursor::Hand).on_click(std::move(action));
        box.child(label(name, 13, active ? 0x0B0E1A : 0xDDE6FF));
        return box;
    }

    // Слой на всё окно, который ставит карточку по центру.
    static Element centered(Element&& content) {
        Element layer = div();
        layer.absolute().top(0).left(0).size_full().flex().items_center().justify_center();
        layer.child(std::move(content));
        return layer;
    }

    Element start_card() {
        Element c = card();
        c.w(px(440)).gap(12).px(24).py(22);
        c.child(label("DiskCity", 26, 0xEAF2FF));
        c.child(label("Выберите диск или папку. Программа читает только список файлов: "
                      "сами файлы она не открывает и не меняет.", 13, 0x9FB0D8));
        if (!message.empty()) c.child(label(message, 14, 0xFFB03A));
        if (drives.empty() && drives_later.pending()) c.child(label("Ищу диски…", 13, 0x9FB0D8));
        for (const auto& d : drives) {
            Element row = div();
            row.flex().items_center().justify_between().px(14).py(10).rounded(10);
            row.bg(rgba(0x9FE8FF, 28)).cursor(Cursor::Hand);
            row.on_click([this, root = d.root] { open(std::make_unique<dc::Loader>(root)); });
            row.child(label(dc::utf8(d.root) + (d.label.empty() ? "" : "  " + dc::utf8(d.label)), 15,
                            0xEAF2FF));
            if (d.total)
                row.child(label("занято " + dc::human(d.used) + " из " + dc::human(d.total), 13, 0x9FB0D8));
            c.child(row);
        }
        Element row = div();
        row.flex().gap(8);
        const bool choosing = folder_later.pending();
        row.child(button(choosing ? "Окно выбора открыто…" : "Выбрать папку…", !choosing, [this] {
            if (folder_later.pending()) return;
            message = dc::platform::no_folder_dialog();
            if (!message.empty()) return refresh();
            folder_later = dc::Later<std::u16string>::run(dc::platform::choose_folder);
            poll();
            refresh();
        }));
        if (city) row.child(button("Назад к городу", false, [this] { back_to_city(); }));
        c.child(row);
        return c;
    }

    Element loading_card() {
        Element c = card();
        c.w(px(440)).gap(12).px(24).py(22);
        const dc::ScanProgress p = loader->progress();
        const std::uint64_t used = loader->used_bytes();
        const bool building = loader->state() == dc::Loader::State::Building;
        c.child(label(building ? "Строю город…" : "Сканирую…", 20, 0xEAF2FF));
        if (used > 0) {
            const float share = building ? 1.0f : std::min(0.99f, float(double(p.bytes) / double(used)));
            Element track = div(), fill = div();
            track.w(px(392)).h(px(6)).rounded(3).bg(rgba(0x9FE8FF, 34));
            fill.w(px(std::max(6.0f, 392 * share))).h(px(6)).rounded(3).bg(rgb(0x9FE8FF));
            track.child(fill);
            c.child(track);
        }
        c.child(label(dc::files_count(p.files) + "  ·  " + dc::human(p.bytes), 15, 0xEAF2FF));
        Element where = label(dc::utf8(p.current), 12, 0x9FB0D8);
        where.w(px(392)).ellipsis();
        c.child(where);
        Element row = div();
        row.flex().child(button("Отмена (Esc)", false, [this] { cancel_loading(); }));
        c.child(row);
        return c;
    }

    void cancel_loading() {
        loader->cancel();
        show_start();
    }

    Element summary_card() {
        const dc::Node& root = city->tree[city->tree.root()];
        Element c = card();
        c.absolute().top(16).left(16).max_w(px(560));
        Element name = label(dc::utf8(city->tree.path(city->tree.root())), 17, 0xEAF2FF);
        name.max_w(px(528)).ellipsis();
        c.child(name);
        c.child(label(dc::human(root.size) + "  ·  " + dc::files_count(root.file_count), 13, 0x9FB0D8));
        if (const auto n = city->scan.denied + city->scan.failed)
            c.child(label("Не удалось прочитать папок: " + dc::grouped(n), 12, 0x9FB0D8));
        if (const auto n = city->scan.cloud_files)
            c.child(label("Только в облаке, без размера: " + dc::files_count(n), 12, 0x9FB0D8));
        Element row = div();
        row.flex().gap(8);
        row.child(button("Весь город", false, [this] { fly(home); }));
        row.child(button("Другая папка", false, [this] { show_start(); }));
        c.child(row);
        return c;
    }

    Element legend() {
        Element c = card();
        c.absolute().bottom(16).right(16).gap(6).px(14).py(10);
        Element row = div();
        row.flex().items_center().gap(14);
        for (int i = 0; i < dc::kFileTypeCount; ++i) {
            const auto type = dc::FileType((i + 1) % dc::kFileTypeCount); // «прочее» последним
            Element item = div(), dot = div();
            dot.w(px(10)).h(px(10)).rounded(3).bg(rgb(dc::type_color(type)));
            item.flex().items_center().gap(6);
            item.child(dot).child(label(dc::type_name(type), 12, 0xDDE6FF));
            row.child(item);
        }
        c.child(row);
        c.child(label("Чем свежее файл, тем ярче здание", 11, 0x9FB0D8));
        c.child(label("WASD: движение, с Shift быстрее  ·  Q и E: поворот", 11, 0x9FB0D8));
        return c;
    }

    struct Facts {
        std::string title, line, path;
    };
    Facts facts(std::uint32_t box) const {
        const dc::Tree& tree = city->tree;
        const dc::CityModel& m = city->model;
        Facts f;
        if (const auto d = m.district_of(box); d != dc::CityModel::kNone) {
            const dc::NodeId id = m.city.districts[d].node;
            const dc::Node& n = tree[id];
            f.title = (id == tree.root() ? "" : "Папка ") + dc::utf8(tree.name(id));
            f.line = dc::human(n.size) + "  ·  " + dc::files_count(n.file_count);
            f.path = dc::wrapped_path(tree.path(id), 56);
        } else if (const auto i = m.building_of(box); i != dc::CityModel::kNone) {
            const dc::Building& b = m.city.buildings[i];
            f.title = b.group ? "Ещё " + dc::files_count(b.file_count) : dc::utf8(tree.name(b.node));
            f.line = dc::human(b.size) + (b.group ? "  ·  мелкие файлы, показаны вместе"
                                                  : std::string("  ·  ") + dc::type_of_file(b.type));
            if (const std::string when = dc::date(b.mtime); !when.empty() && !b.group)
                f.line += "  ·  изменён " + when;
            f.path = dc::wrapped_path(tree.path(b.node), 56);
        }
        return f;
    }

    Element tooltip() {
        const Facts f = facts(hovered);
        Element c = card();
        c.absolute().gap(3).px(12).py(8).rounded(10).max_w(px(420));
        c.ignore_pointer();
        // У края окна подсказка переходит на другую сторону от курсора.
        if (mouse_x > area.w - 440) c.right(area.w - mouse_x + 14);
        else c.left(mouse_x + 16);
        if (mouse_y > area.h - 90) c.bottom(area.h - mouse_y + 10);
        else c.top(mouse_y + 18);
        Element title = label(f.title, 14, 0xEAF2FF);
        title.max_w(px(396)).ellipsis();
        c.child(title).child(label(f.line, 12, 0x9FB0D8));
        return c;
    }

    Element selection_card() {
        const Facts f = facts(selected);
        Element c = card();
        c.absolute().bottom(16).left(16).w(px(440));
        Element title = label(f.title, 16, 0xEAF2FF);
        title.w(px(408)).ellipsis();
        Element path = label(f.path, 12, 0x9FB0D8);
        path.w(px(408));
        c.child(title).child(label(f.line, 13, 0xDDE6FF)).child(path);
        Element row = div();
        row.flex().gap(8);
        row.child(button("Подлететь", false, [this] { fly_to(selected); }));
        row.child(button("Снять выбор (Esc)", false, [this] { deselect(); }));
        c.child(row);
        return c;
    }

    void deselect() {
        selected = dc::kNoBox;
        mark();
    }

    bool key(int code) {
        if (code == kEscape && screen == Screen::Loading) cancel_loading();
        else if (code == kEscape && screen == Screen::Start && city) back_to_city();
        else if (code == kEscape && screen == Screen::City && selected != dc::kNoBox) deselect();
        else if (code == kHome && screen == Screen::City) fly(home);
        else if (screen == Screen::City &&
                 std::find(std::begin(kMoveKeys), std::end(kMoveKeys), code) != std::end(kMoveKeys)) {
            // Дальше tick() сам смотрит, какие клавиши ещё зажаты.
            if (!dc::platform::held_moves()) return false;
            take_control();
            wake();
        } else return false;
        return true;
    }

    Element build(Ui& host) {
        if (!ui) {
            ui = &host;
            host.add_global_key_handler([this](const GlobalKeyEvent& e) {
                return KeyResult{.handled = e.pressed() && key(e.key)};
            });
            if (options.demo_files) open(std::make_unique<dc::Loader>(options.demo_files));
            else if (!options.path.empty()) open(std::make_unique<dc::Loader>(options.path));
            else show_start();
        }
        surface->set_scale(host.scale());

        Element world = div();
        world.key("city").absolute().top(0).left(0).size_full();
        world.custom_paint(surface);
        world.cursor(Cursor::Arrow);
        world.on_layout([this](Rect r) {
            area = r;
            surface->resize(std::uint32_t(r.w + 0.5f), std::uint32_t(r.h + 0.5f));
        });
        if (screen == Screen::City) bind_mouse(world);

        Element root = div();
        root.size_full().bg(rgb(0x090A17));
        root.child(world);
        // Не Signal: BambouI при обновлении через Signal перерисовывает только
        // прямоугольник подписи, и сдвиг города в том же кадре теряется.
        host.set_paint_update([this] {
            if (Element e = ui->find("status"); e.valid()) e.text_value(status);
        });
        if (screen == Screen::Start) root.child(centered(start_card()));
        if (screen == Screen::Loading) root.child(centered(loading_card()));
        if (screen == Screen::City) {
            root.child(summary_card()).child(legend());
            Element meter = label(status, 12, 0x9FB0D8);
            meter.key("status").absolute().top(16).right(16).w(px(330));
            meter.px(12).py(6).rounded(9).bg(rgba(0x0A0F22, 180));
            meter.ignore_pointer();
            root.child(meter);
            if (selected != dc::kNoBox) root.child(selection_card());
            if (hovered != dc::kNoBox) root.child(tooltip());
        }
        return root;
    }
};

Options parse(const std::vector<std::u16string>& args) {
    Options o;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const auto number = [&] { return std::atof(dc::utf8(args[++i]).c_str()); };
        const bool more = i + 1 < args.size();
        if (args[i] == u"--no-vsync") o.vsync = false;
        else if (args[i] == u"--spin") o.spin = true;
        else if (args[i] == u"--demo" && more) o.demo_files = std::size_t(std::clamp(number(), 1.0, 5e6));
        else if (args[i] == u"--smoke" && more) o.smoke_seconds = number();
        else o.path = args[i];
    }
    if (o.smoke_seconds > 0) o.spin = true;
    return o;
}

} // namespace

int main(int argc, char** argv) {
    dc::platform::init_process();
    const Options options = parse(dc::platform::arguments(argc, argv));

    std::string error;
    // DLL рендера уже загружена вместе с программой, поэтому имени без пути
    // достаточно. Это работает и из папки с кириллицей в пути.
    auto module = native::NativeModule::load(dc::scene::module_name(), &error);
    native::NativeSurfaceOptions so;
    so.mode = native::NativeSurfaceMode::GpuCommands;
    auto surface = module ? native::NativeSurface::create(module, so, &error) : nullptr;
    if (!surface) {
        dc::platform::show_error("Не удалось запустить отрисовку города: " + error);
        return 1;
    }

    View view;
    view.options = options;
    view.surface = surface;
    view.spinning = options.spin;
    surface->set_repaint_callback([&view] {
        if (view.ui) view.ui->request_paint();
    });

    WindowOptions window;
    window.title = "DiskCity";
    window.width = 1280;
    window.height = 800;
    window.vsync = options.vsync;
    const int code = App::run(window, Theme::dark(), [&view](Ui& ui) { return view.build(ui); });
    surface->set_repaint_callback({});
    if (code != 0) {
        dc::platform::show_error(
            "Не удалось открыть окно или подключиться к видеокарте.\n"
            "Подробности в журнале: " + dc::platform::log_place());
        return code;
    }
    return view.exit_code;
}
