// Этап 0: 10 тыс. кубов через BambouI, камера и счётчик кадров.
#include "platform.hpp"

#include <diskcity/scene.hpp>

#include <bamboo/bamboo.hpp>
#include <bamboo/native/NativeModule.hpp>
#include <bamboo/native/NativeSurface.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <utility>
#include <vector>

using namespace bamboo;
namespace dc = diskcity;

namespace {

constexpr int kRight = 1, kMiddle = 2; // номера кнопок GLFW

double now_seconds() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

std::vector<dc::scene::Box> make_boxes(int count) {
    constexpr std::uint32_t kPalette[] = {0xffff8c5a, 0xffd06bff, 0xff5ad1ff,
                                          0xff9dff7a, 0xffb48cff, 0xffd8c8b0};
    std::mt19937 rng(7);
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    const int side = int(std::ceil(std::sqrt(double(count))));
    const float step = 4.0f, half = side * step * 0.5f;
    std::vector<dc::scene::Box> out;
    out.reserve(size_t(count) + 1);
    for (int i = 0; i < count; ++i) {
        dc::scene::Box b;
        b.x = (i % side + 0.5f) * step - half;
        b.z = (i / side + 0.5f) * step - half;
        b.width = 1.8f + unit(rng) * 1.2f;
        b.depth = 1.8f + unit(rng) * 1.2f;
        const float t = unit(rng);
        b.height = 1.0f + 16.0f * t * t * t;
        b.color = kPalette[rng() % std::size(kPalette)];
        out.push_back(b);
    }
    dc::scene::Box ground;
    ground.width = ground.depth = side * step + 8.0f;
    ground.height = 1.0f;
    ground.base = -1.0f;
    ground.color = 0xff3a2420;
    out.push_back(ground);
    return out;
}

struct Options {
    int count = 10000;
    bool vsync = true;
    bool spin = false;
    double smoke_seconds = 0; // >0: поработать столько и выйти (проверка в CI)
};

struct View {
    Options options;
    std::shared_ptr<native::NativeSurface> surface;
    Ui* ui = nullptr;

    dc::Camera camera, goal, home;
    Rect area{0, 0, 1, 1};
    float mouse_x = 0, mouse_y = 0;
    bool panning = false, drag_started = false, rotating = false, spinning = false;

    bool ticking = false;
    double last_tick = 0, sample_time = 0;
    std::uint64_t sample_frames = 0;
    double started = 0;
    int exit_code = 0;
    std::string status = "Запуск…";

    void load(int count) {
        options.count = count;
        dc::scene::set_boxes(make_boxes(count));
        home = dc::Camera{};
        home.distance = std::sqrt(float(count)) * 4.0f * 1.15f;
        home.max_distance = home.distance * 6.0f;
        camera = goal = home;
        dc::scene::set_camera(camera);
        wake();
    }

    std::string describe(double fps) const {
        const auto s = dc::scene::stats();
        char buf[192];
        if (fps > 0)
            std::snprintf(buf, sizeof buf, "%.0f fps  ·  %.2f мс  ·  %d кубов  ·  %ux%u  ·  кадр %llu",
                          fps, 1000.0 / fps, options.count, s.pixel_width, s.pixel_height,
                          (unsigned long long)s.frames);
        else
            std::snprintf(buf, sizeof buf, "Покой: кадры не рисуются  ·  %d кубов  ·  кадр %llu",
                          options.count, (unsigned long long)s.frames);
        return buf;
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

    void tick() {
        const double now = now_seconds();
        const float dt = float(std::min(now - last_tick, 0.1));
        last_tick = now;
        // Отпускание кнопки за пределами окна до нас не доходит.
        if (rotating && !dc::platform::secondary_button_down()) rotating = false;
        if (spinning) {
            goal.yaw += dt * 0.35f;
            camera.yaw += dt * 0.35f;
        }
        const bool moving = camera.approach(goal, dt);
        dc::scene::set_camera(camera);
        surface->request_invalidate();

        if (now - sample_time >= 0.5) {
            const auto frames = dc::scene::stats().frames;
            const double fps = double(frames - sample_frames) / (now - sample_time);
            status = describe(fps);
            if (options.smoke_seconds > 0) std::fprintf(stderr, "smoke: %.1f fps\n", fps);
            sample_time = now;
            sample_frames = frames;
        }
        if (options.smoke_seconds > 0 && now - started > options.smoke_seconds) return finish_smoke();

        if (moving || spinning || panning || rotating) {
            ui->schedule_after(0.0f, [this] { tick(); });
        } else {
            ticking = false;
            status = describe(0);
        }
    }

    void finish_smoke() {
        const auto s = dc::scene::stats();
        const bool ok = s.frames > 3 && s.uploads == 1 && !surface->failed();
        std::fprintf(stderr, "smoke: frames=%llu uploads=%llu boxes=%u size=%ux%u failed=%d\n",
                     (unsigned long long)s.frames, (unsigned long long)s.uploads, s.boxes,
                     s.pixel_width, s.pixel_height, int(surface->failed()));
        exit_code = ok ? 0 : 3;
        ui->window_close();
    }

    void pointer(float x, float y) {
        if (rotating && dc::platform::secondary_button_down()) {
            goal.rotate(x - mouse_x, y - mouse_y);
            wake();
        } else if (panning) {
            // Сдвиг без сглаживания: земля держится точно под курсором.
            goal.pan(mouse_x, mouse_y, x, y, area.w, area.h);
            camera = goal;
            wake();
        }
        mouse_x = x;
        mouse_y = y;
    }

    Element button(const char* label, bool active, std::function<void()> action) {
        Element b = text(label);
        b.text_size(13).text_color(active ? rgb(0x0B0E1A) : rgb(0xDDE6FF));
        b.text_selectable(false);
        Element box = div();
        box.flex().items_center().px(12).py(7).rounded(9);
        box.bg(active ? rgb(0x9FE8FF) : rgba(0x9FE8FF, 34));
        box.cursor(Cursor::Hand);
        box.on_click(std::move(action));
        box.child(b);
        return box;
    }

    Element build(Ui& host) {
        ui = &host;
        surface->set_scale(host.scale());

        Element city = div();
        city.key("city").absolute().top(0).left(0).size_full();
        city.custom_paint(surface);
        city.cursor(Cursor::Arrow);
        city.on_layout([this](Rect r) {
            area = r;
            surface->resize(std::uint32_t(r.w + 0.5f), std::uint32_t(r.h + 0.5f));
        });
        // Не on_pointer_down: он требует focusable, а окно с фокусом BambouI
        // будит дважды в секунду ради мигания каретки, даже в покое.
        city.on_drag_begin([this](float) {
            panning = drag_started = true;
            camera = goal; // не тащим землю посреди докрутки зума
        });
        city.on_drag_xy([this](float nx, float ny) {
            const float x = nx * area.w, y = ny * area.h;
            if (std::exchange(drag_started, false)) {
                mouse_x = x;
                mouse_y = y;
            }
            pointer(x, y);
        });
        city.on_drag_end([this](float) { panning = false; });
        city.on_hover_move([this](float x, float y) {
            if (!panning) pointer(x, y);
        });
        city.on_pointer_button([this](int button, int action, int, float x, float y) {
            if (button != kRight && button != kMiddle) return false;
            rotating = action != 0;
            mouse_x = x;
            mouse_y = y;
            return true;
        });
        city.on_wheel([this](float, float dy) {
            goal.zoom_at(std::pow(0.85f, dy), mouse_x, mouse_y, area.w, area.h);
            wake();
            return true;
        });

        Element label = text(status);
        label.text_size(15).text_color(rgb(0xEAF2FF)).text_selectable(false);
        label.w(px(620)).key("status");
        // Не Signal: BambouI при обновлении через Signal перерисовывает только
        // прямоугольник подписи, и сдвиг города в том же кадре теряется.
        host.set_paint_update([this] {
            if (Element e = ui->find("status"); e.valid()) e.text_value(status);
        });
        Element hint = text("Левая кнопка: сдвиг  ·  правая или средняя: вращение  ·  колесо: зум к курсору");
        hint.text_size(12).text_color(rgb(0x9FB0D8)).text_selectable(false);

        Element row = div();
        row.flex().gap(8);
        row.child(button("10 тыс. кубов", options.count == 10000, [this] {
            load(10000);
            ui->request_repaint();
        }));
        row.child(button("100 тыс. кубов", options.count == 100000, [this] {
            load(100000);
            ui->request_repaint();
        }));
        row.child(button("Непрерывное вращение", spinning, [this] {
            spinning = !spinning;
            wake();
            ui->request_repaint();
        }));
        row.child(button("Сбросить камеру", false, [this] {
            goal = home;
            wake();
        }));

        Element panel = div();
        panel.absolute().top(16).left(16).flex_col().gap(10).px(16).py(14).rounded(14);
        panel.bg(rgba(0x0A0F22, 204)).border(1.0f, rgba(0x9FE8FF, 51));
        panel.ignore_drag(); // иначе перетаскивание города перехватит нажатия на кнопки
        panel.child(label).child(hint).child(row);

        Element root = div();
        root.size_full().bg(rgb(0x090A17));
        root.child(city).child(panel);
        if (started == 0) {
            started = now_seconds();
            wake();
        }
        return root;
    }
};

Options parse(int argc, char** argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--no-vsync") o.vsync = false;
        else if (a == "--spin") o.spin = true;
        else if (a == "--cubes" && i + 1 < argc) o.count = std::clamp(std::atoi(argv[++i]), 1, 1000000);
        else if (a == "--smoke" && i + 1 < argc) o.smoke_seconds = std::atof(argv[++i]);
    }
    if (o.smoke_seconds > 0) o.spin = true;
    return o;
}

} // namespace

int main(int argc, char** argv) {
    const Options options = parse(argc, argv);
    dc::platform::init_process();

    std::string error;
    // DLL рендера уже загружена вместе с программой, поэтому имени без пути
    // достаточно. Это работает и из папки с кириллицей в пути.
    auto module = native::NativeModule::load(dc::scene::module_name(), &error);
    native::NativeSurfaceOptions so;
    so.mode = native::NativeSurfaceMode::GpuCommands;
    auto surface = module ? native::NativeSurface::create(module, so, &error) : nullptr;
    if (!surface) {
        dc::platform::show_error("Не удалось запустить рендер: " + error);
        return 1;
    }

    View view;
    view.options = options;
    view.surface = surface;
    view.spinning = options.spin;
    surface->set_repaint_callback([&view] {
        if (view.ui) view.ui->request_paint();
    });
    view.load(options.count);

    WindowOptions window;
    window.title = "DiskCity · этап 0";
    window.width = 1280;
    window.height = 800;
    window.vsync = options.vsync;
    const int code = App::run(window, Theme::dark(), [&view](Ui& ui) { return view.build(ui); });
    surface->set_repaint_callback({});
    if (code != 0) {
        dc::platform::show_error(
            "Не удалось открыть окно или запустить видеокарту.\n"
            "Подробности в файле %LOCALAPPDATA%\\DiskCity\\log.txt");
        return code;
    }
    return view.exit_code;
}
