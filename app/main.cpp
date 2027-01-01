// Окно: выбор папки, сканирование, город, поиск и удаление в корзину.
#include "demo.hpp"
#include "icons.hpp"
#include "loader.hpp"
#include "platform.hpp"
#include "widgets.hpp"

#include <diskcity/csv.hpp>
#include <diskcity/folders.hpp>
#include <diskcity/scene.hpp>
#include <diskcity/search.hpp>
#include <diskcity/text.hpp>

#include <bamboo/bamboo.hpp>
#include <bamboo/components/input/InputApi.hpp>
#include <bamboo/components/text/TextApi.hpp>
#include <bamboo/native/NativeModule.hpp>
#include <bamboo/native/NativeSurface.hpp>
#include <bamboo/platform/desktop/IconImage.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <map>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

using namespace bamboo;
namespace dc = diskcity;
namespace icons = diskcity::icons;
using namespace diskcity::widgets;

namespace {

constexpr int kRight = 1, kMiddle = 2;           // номера кнопок GLFW
constexpr int kEscape = 256, kTab = 258, kBackspace = 259, kDelete = 261, kHome = 268, kF1 = 290, kF5 = 294; // клавиши GLFW
constexpr int kMoveKeys[] = {'W', 'A', 'S', 'D', 'Q', 'E', 262, 263, 264, 265}; // и стрелки
constexpr int kUp = 265, kDown = 264, kLeftKey = 263, kRightKey = 262, kExtraBack = 3, kExtraForward = 4;
constexpr std::size_t kLabels = 16, kLabelled = 600; // сколько названий видно и из скольких районов выбираем
constexpr float kClickSlop = 5;                  // дальше этого нажатие уже сдвиг
constexpr float kPoll = 0.1f, kPollSoon = 0.02f; // как часто спрашивать фоновые потоки
constexpr float kRowStep = 49;                   // высота строки списка с промежутком
constexpr float kGrowSeconds = 1.7f, kFallSeconds = 2; // город вырастает, здание рушится
constexpr float kUpdateEvery = 6 * 3600;         // как часто искать обновление, пока окно открыто
constexpr std::size_t kFoundRows = 60;           // столько строк показывает поиск

double now_seconds() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

struct Options {
    std::u16string path;
    std::size_t demo_files = 0;
    bool vsync = true;
    bool spin = false;
    bool updated = false;     // нас открыл установщик после обновления
    double smoke_seconds = 0; // >0: показать город столько секунд и выйти (проверка в CI)
};

// На что смотрит человек: файл, папка или здание «ещё N файлов» этой папки.
struct Target {
    dc::NodeId node = dc::kNoNode;
    bool group = false;
    explicit operator bool() const { return node != dc::kNoNode; }
    bool operator==(const Target&) const = default;
};

// Окно удаления. Пока оно открыто, город и клавиши не отвечают.
struct Removal {
    enum class Step { Checking, Ask, Moving, Refused };
    Step step = Step::Checking;
    dc::NodeId node = dc::kNoNode;
    dc::TrashCheck check;
    std::string why;
    bool copied = false;   // файл из списка одинаковых
    std::u16string twin;   // его копия, которая точно на месте; пусто, если такой нет
};
struct Checked {
    dc::TrashCheck check;
    std::u16string twin;
};

// Очистка кэша одного вида. Пока окно открыто, город и клавиши не отвечают.
struct Cleaning {
    dc::JunkKind kind = dc::JunkKind::Temp;
    std::vector<dc::NodeId> places; // всё, что показано в вопросе, и ничего кроме
    std::uint64_t bytes = 0;
    std::shared_ptr<dc::SweepProgress> progress; // есть, когда очистка уже идёт
};

// Что означает цвет зданий.
enum class Colors { Type, Age, Growth };

// Результат поиска. marks: всё найденное по номеру узла, чтобы подсветить в городе.
struct SearchResult {
    dc::Found found;
    std::vector<bool> marks;
};

// Что показывает правая панель, пока ничего не ищут.
enum class Tab { Folders, Big, Old, Growth, Tips, Types, Junk, Copies };

// Обновление установленной программы.
struct Updating {
    enum class Step { Idle, Checking, Downloading, Latest, Failed, Ready };
    Step step = Step::Idle;
    dc::platform::ReadyUpdate update;
    std::string problem;
    bool hidden = false; // человек закрыл карточку о готовом обновлении
    bool reopen = false; // выходим, чтобы обновиться и открыться снова
};

const char* type_icon(dc::FileType t) {
    switch (t) {
    case dc::FileType::Video: return icons::kFilm;
    case dc::FileType::Game: return icons::kGame;
    case dc::FileType::Archive: return icons::kArchive;
    case dc::FileType::Code: return icons::kCode;
    case dc::FileType::Image: return icons::kImage;
    case dc::FileType::Other: break;
    }
    return icons::kFile;
}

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
    bool partial = false; // обновляем одну папку: если не вышло, прежний город остаётся
    std::unique_ptr<dc::LoadedCity> city;
    dc::Later<dc::Town> backdrop_later; // выдуманный город за начальным экраном
    bool backdrop_asked = false;
    desktop::IconBitmap logo; // рисунок программы, пуст, если файла нет
    std::string message; // почему прошлое сканирование не удалось
    std::uint32_t hovered = dc::kNoBox, selected_box = dc::kNoBox;
    Target selected;
    std::vector<dc::NodeId> group_items; // самое большое внутри выбранного «ещё N файлов»
    bool polling = false;

    // Переход в другую папку: город для неё строится в фоне.
    dc::Later<dc::Town> town_later;
    dc::NodeId go_after = dc::kNoNode; // к чему лететь, когда город построится

    // Что из панелей спрятано
    bool panels = true, list_open = true, help = false;

    // Где уже были: кнопки «назад» и «вперёд»
    std::vector<dc::NodeId> back_to, forward_to;
    bool travelling = false; // идём по истории, а не новым путём

    // Названия над районами
    struct Tag {
        std::uint32_t district = 0;
        Rect at;          // где название в окне сейчас; пустое, если не показано
        std::string text;
        float wide = 0;
    };
    struct Name {         // район, который может получить название
        std::uint32_t district = 0;
        float top = 0;
        std::string text; // готовится при первом показе
        float wide = 0;
    };
    std::vector<Name> names;
    std::vector<Tag> tags;
    bool labels = true;

    // Меню по правой кнопке
    struct Menu {
        float x = 0, y = 0;
    };
    std::optional<Menu> menu;
    float right_x = 0, right_y = 0;
    bool right_moved = false;

    // Подсказка у кнопки-значка
    std::string hint;
    float hint_x = 0, hint_y = 0;

    // Поиск
    std::size_t picked = 0; // строка, на которую поведёт Enter
    std::string query;
    int query_field = 0; // новый номер даёт пустое поле
    dc::Found found;
    std::string found_for;
    dc::Later<SearchResult> found_later;
    std::string searching_for;
    bool enter_pressed = false;
    std::shared_ptr<std::atomic<bool>> stop_search;
    bool filters_open = false;

    // Списки справа
    Tab tab = Tab::Big;
    std::size_t old_years = 0;  // номер в kOldYears
    int type_open = -1;         // тип, файлы которого раскрыты

    Colors colors = Colors::Type;
    // Подсветка: в городе горит то же, что в списке справа.
    std::vector<bool> marks;     // пусто, если подсвечивать нечего
    std::string marks_for;       // для какого списка они посчитаны или считаются
    dc::Later<std::vector<bool>> marks_later;
    int repaints = 0;            // сколько раз город перекрашен, для пробного запуска
    dc::Later<dc::platform::Room> room_later;
    std::optional<dc::platform::Room> room; // место на диске и корзина, для «Советов»

    dc::Later<std::string> save_later; // выгрузка в таблицу: что сказать человеку

    // Таблица папок
    std::vector<dc::FolderRow> folder_list;
    std::unordered_set<dc::NodeId> folders_open;
    dc::FolderSort folder_sort = dc::FolderSort::Size;
    dc::Later<dc::Comparison> compare_later;

    // Одинаковые файлы
    dc::Later<dc::Duplicates> copies_later;
    std::shared_ptr<dc::DuplicateProgress> copies_progress;
    std::optional<dc::Duplicates> copies;
    std::size_t selected_copies = 0; // сколько ещё есть таких же, как выбранный

    // Удаление
    std::optional<Removal> removal;
    dc::Later<Checked> check_later;
    dc::Later<dc::TrashResult> move_later;
    std::optional<Cleaning> cleaning;
    dc::Later<dc::SweepResult> sweep_later;
    std::string notice;
    bool notice_bin = false; // с кнопкой «Открыть корзину»
    std::uint64_t notice_timer = 0;
    dc::Later<bool> shell_later; // Проводник
    dc::Later<bool> menu_later;  // пункт в его меню

    // Настройки и обновление
    bool settings_open = false, just_updated = false;
    dc::Settings settings;
    Updating updating;
    dc::Later<dc::platform::FoundUpdate> find_later;
    dc::Later<dc::platform::ReadyUpdate> download_later;

    // Поверх окна открыт вопрос или настройки: город и клавиши не отвечают.
    bool modal() const { return removal.has_value() || cleaning.has_value() || settings_open || menu.has_value(); }

    // Камера и мышь
    dc::Camera camera, goal, home;
    dc::Flight flight;
    Rect area{0, 0, 1, 1};
    float mouse_x = 0, mouse_y = 0, press_x = 0, press_y = 0, grab_height = 0;
    bool mouse_inside = false, pressed = false, panning = false, drag_started = false;
    bool rotating = false, spinning = false;
    double last_click = -10;
    float last_click_x = 0, last_click_y = 0;

    // Анимации. Когда они закончились, кадры снова не рисуются.
    dc::scene::Effects effects;
    double grow_from = 0, fall_from = 0;
    bool growing = false, falling = false;
    bool wait_for_fall = false; // новый город покажем, когда обломки осядут

    // Кадры
    bool ticking = false;
    double last_tick = 0, sample_time = 0, shown_at = 0;
    std::uint64_t sample_frames = 0;
    int exit_code = 0, smoke_step = 0;
    std::string status;

    // Перестроить панели. Город перерисовываем вместе с ними: иначе BambouI
    // обновляет только изменившиеся куски, и новая карточка выходит с дырами.
    void refresh() {
        follow_list();
        surface->request_invalidate();
        ui->request_repaint();
    }

    // ---- Загрузка ----

    void open(std::unique_ptr<dc::Loader> next) {
        stop_copies(); // не мешаем сканированию читать диск
        loader = std::move(next);
        partial = false;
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
        if (!city && !std::exchange(backdrop_asked, true))
            backdrop_later = dc::Later<dc::Town>::run([] {
                dc::Disk disk;
                disk.tree = dc::make_demo_tree(1500, std::time(nullptr));
                disk.demo = true;
                return dc::build_town(disk, disk.tree.root());
            });
        set_hovered(dc::kNoBox);
        poll();
        refresh();
    }

    // Город за начальным экраном вырастает справа от списка дисков.
    void show_backdrop(const dc::Town& town) {
        if (city) return; // настоящий уже готов
        dc::scene::set_city(town.model.boxes, town.model.clusters);
        dc::Camera to;
        to.pitch = 0.5f;
        to.yaw = 0.62f;
        to.distance = 1900;
        to.target = to.basis().right * -420.0f;
        to.target.y = 0;
        camera = to;
        camera.distance = 2800;
        camera.yaw -= 0.6f;
        grow_from = now_seconds();
        growing = true;
        animate(grow_from);
        fly(to);
    }

    void back_to_city() {
        screen = Screen::City;
        message.clear();
        refresh();
    }

    void show_city(std::unique_ptr<dc::LoadedCity> next) {
        city = std::move(next);
        loader.reset();
        marks.clear(); // в новом дереве другие номера файлов
        marks_for.clear();
        marks_later = {};
        room.reset();
        if (!city->disk->demo && options.smoke_seconds <= 0) {
            dc::remember_place(settings, dc::utf8(tree().path(tree().root())));
            dc::platform::save_settings(settings);
        }
        screen = Screen::City;
        town_later = {};
        found_later = {};
        removal.reset();
        cleaning.reset();
        check_later = {};
        notice.clear();
        copies_later = {}; // в новом дереве другие номера файлов
        copies.reset();
        type_open = -1;
        folders_open.clear();
        compare_later = {};
        back_to.clear();
        forward_to.clear();
        travelling = false;
        menu.reset();
        clear_search();
        show_town();
        // Город открывается коротким снижением.
        camera = home;
        camera.distance = home.max_distance * 0.7f;
        camera.yaw -= 0.5f;
        shown_at = grow_from = now_seconds();
        growing = true;
        falling = false;
        animate(shown_at);
        fly(home);
        refresh();
    }

    const dc::Tree& tree() const { return city->tree(); }
    const dc::CityModel& model() const { return city->town.model; }

    // Красит здания из city->town. Сами здания остаются на местах.
    void paint() {
        dc::CityModel& m = city->town.model;
        const std::int64_t now = std::time(nullptr);
        dc::apply_paint(m, glowing()                   ? dc::paint_marked(m, tree(), marks)
                           : colors == Colors::Age         ? dc::paint_by_age(m, now)
                           : colors == Colors::Growth ? dc::paint_by_growth(m, tree(), city->town.growth)
                                                      : dc::paint_by_type(m, now));
    }
    void repaint() {
        paint();
        dc::scene::set_city(model().boxes, model().clusters);
        ++repaints;
    }
    void show_colors(Colors by) {
        if (colors == by && !glowing()) return;
        if (glowing()) settings.highlight = false;
        colors = by;
        remember_look();
        repaint();
        hint.clear();
        refresh();
    }
    void show_marks() {
        if (glowing()) return;
        settings.highlight = true;
        remember_look();
        repaint();
        refresh();
    }
    void next_colors() {
        if (!glowing() && colors == Colors::Growth && !marks.empty()) return show_marks();
        show_colors(glowing() ? Colors::Type : Colors((int(colors) + 1) % 3));
    }
    void remember_look() {
        settings.colors = int(colors);
        settings.labels = labels;
        if (options.smoke_seconds <= 0) dc::platform::save_settings(settings);
    }

    // ---- Подсветка найденного ----

    bool glowing() const { return settings.highlight && !marks.empty(); }

    // Название списка, который сейчас на виду. Пусто, если подсвечивать нечего.
    std::string shown_list() const {
        if (!query.empty()) return "поиск";
        if (!panels || !list_open) return {};
        const std::string here = " " + std::to_string(city->town.root);
        if (tab == Tab::Old) return "старые " + std::to_string(old_years) + here;
        if (tab == Tab::Junk) return "кэш" + here;
        if (tab == Tab::Types && type_open >= 0) return "тип " + std::to_string(type_open);
        if (tab == Tab::Copies && copies && !copies->groups.empty())
            return "копии " + std::to_string(copies->groups.size()) + " " + std::to_string(copies->extra());
        return {};
    }

    // Список сменился: город подсвечивает новый. Поиск приносит отметки сам.
    void follow_list() {
        if (!city || screen != Screen::City || town_later.pending()) return;
        std::string now = shown_list();
        if (now == marks_for) return;
        marks_for = std::move(now);
        marks_later = {};
        if (!query.empty()) return;
        if (marks_for.empty()) return set_marks({});
        std::vector<dc::NodeId> items;
        if (tab == Tab::Copies)
            for (const auto& g : copies->groups)
                for (const auto& c : g.copies) items.push_back(c.node);
        marks_later = dc::Later<std::vector<bool>>::run([disk = city->disk, folder = city->town.root, tab = tab, years = old_years,
                                                         type = type_open, shown = std::move(items)] {
            std::vector<dc::NodeId> items = shown;
            const std::shared_lock lock(disk->guard);
            const dc::Tree& t = disk->tree;
            std::vector<bool> out(t.size());
            if (tab == Tab::Types) {
                for (dc::NodeId i = 1; i < t.size(); ++i) out[i] = !t[i].directory && t[i].type == dc::FileType(type);
                return out;
            }
            if (tab != Tab::Copies) { // тот же отбор, что в списке, но без ограничения числа
                dc::Overview all = dc::make_overview(t, folder, disk->system, std::time(nullptr), t.size());
                if (tab == Tab::Old) items = std::move(all.old[years].best);
                else for (const dc::Junk& j : all.junk) items.insert(items.end(), j.best.begin(), j.best.end());
            }
            for (const dc::NodeId id : items) out[id] = true;
            dc::spread_marks(t, out);
            return out;
        });
        poll();
    }

    void set_marks(std::vector<bool> next) {
        if (std::find(next.begin(), next.end(), true) == next.end()) next.clear(); // гасить весь город незачем
        const bool was = glowing();
        marks = std::move(next);
        if (was || glowing()) repaint();
    }

    // Отдаёт рендеру город из city->town. Камеру не трогает.
    void show_town() {
        const dc::CityModel& m = model();
        if (colors != Colors::Type || glowing()) paint();
        dc::scene::set_city(m.boxes, m.clusters);
        effects.hidden = dc::kNoBox; // номера коробок теперь другие
        dc::scene::set_effects(effects);
        home = dc::Camera{};
        home.pitch = 0.8f;
        // Если файлов мало, здания огромные: отъезжаем, чтобы влезли и крыши.
        home.distance = 1550 + 2.1f * std::max(0.0f, m.clusters[0].top - 200);
        // Ближний угол из-за перспективы крупнее, поэтому центр кадра чуть ближе к нам.
        home.target = {std::sin(home.yaw) * 90, 0, std::cos(home.yaw) * 90};
        home.max_distance = 2.6f * home.distance;
        home.bound = 700;
        hovered = dc::kNoBox;
        list_folders();
        list_names();
        select({});
    }

    // ---- Переходы между папками ----

    // Входит в папку: она становится целым городом. then: к чему потом лететь.
    void enter(dc::NodeId folder, dc::NodeId then = dc::kNoNode) {
        if (folder == city->town.root && !town_later.pending()) {
            if (then != dc::kNoNode) go_to(then);
            else fly(home);
            return;
        }
        if (tree()[folder].size == 0)
            return tell("В этой папке нет файлов, которые занимают место.");
        go_after = then;
        build_town(folder);
    }

    void build_town(dc::NodeId folder) {
        wait_for_fall = false;
        town_later = dc::Later<dc::Town>::run([disk = city->disk, folder] { return dc::build_town(*disk, folder); });
        poll();
        refresh();
    }

    // Шаг по истории. Папки, которые с тех пор опустели, пропускаем.
    void travel(std::vector<dc::NodeId>& from, std::vector<dc::NodeId>& to) {
        if (town_later.pending()) return;
        while (!from.empty() && (tree()[from.back()].size == 0 || from.back() == city->town.root)) from.pop_back();
        if (from.empty()) return refresh();
        const dc::NodeId folder = from.back();
        from.pop_back();
        to.push_back(city->town.root);
        travelling = true;
        enter(folder);
    }
    void go_back() { travel(back_to, forward_to); }
    void go_forward() { travel(forward_to, back_to); }

    void go_up() {
        if (city->town.root != tree().root()) enter(tree()[city->town.root].parent);
    }

    void install(dc::Town next) {
        const dc::Town old = std::exchange(city->town, std::move(next));
        const Target keep = selected;
        const dc::Camera before = camera;
        show_town();
        const dc::NodeId now = city->town.root;
        if (now != old.root && !std::exchange(travelling, false)) {
            back_to.push_back(old.root);
            forward_to.clear();
        }
        if (now != old.root) falling = false; // обломки остались в прежнем городе
        // Камера продолжает смотреть туда же: район раздвигается до целого города
        // или, наоборот, снова становится районом.
        const auto district = [&](const dc::CityModel& m, dc::NodeId node) -> const dc::District* {
            const auto d = m.district_of(m.locate(tree(), node).box);
            return d != dc::CityModel::kNone && m.city.districts[d].node == node ? &m.city.districts[d] : nullptr;
        };
        dc::Camera from = before;
        if (now != old.root) {
            if (const auto* in = district(old.model, now)) from = dc::enter_district(before, *in);
            else if (const auto* out = district(model(), old.root)) from = dc::leave_district(before, *out);
            else from.target = home.target, from.distance = home.max_distance * 0.7f;
        }
        camera = home;
        camera.yaw = from.yaw;
        camera.pitch = from.pitch;
        camera.target = from.target;
        camera.shift({}); // не дальше границ
        camera.distance = std::clamp(from.distance, home.min_distance, home.max_distance);
        const dc::NodeId then = std::exchange(go_after, dc::kNoNode);
        if (now == old.root) { // удалили файл: город тот же
            if (keep && !tree()[keep.node].removed) select(keep);
            flight.stop();
            goal = camera;
            wake();
        } else if (then != dc::kNoNode) {
            go_to(then);
        } else {
            fly(home);
        }
        refresh();
    }

    // Ведёт камеру к файлу или папке, где бы они ни были.
    void go_to(dc::NodeId node) {
        if (tree()[node].removed) return;
        const auto place = model().locate(tree(), node);
        if (place.box == dc::kNoBox && city->town.root != tree().root()) return enter(tree().root(), node);
        select({node, false});
        if (place.box != dc::kNoBox) fly_to(place.box);
        refresh();
    }

    // ---- Поиск ----

    void clear_search() {
        query.clear();
        found_later = {}; // опоздавший ответ уже не нужен
        found = {};
        found_for.clear();
        ++query_field;
    }
    std::string field_name() const { return "search" + std::to_string(query_field); }

    void search(const std::string& text) {
        query = text;
        picked = 0;
        enter_pressed = false;
        if (stop_search) *stop_search = true;
        ui->set_scroll_offset("list", 0);
        start_search();
    }

    void start_search() {
        if (query.empty()) {
            found = {};
            found_for.clear();
            found_later = {};
        } else {
            stop_search = std::make_shared<std::atomic<bool>>(false);
            searching_for = query;
            found_later = dc::Later<SearchResult>::run([disk = city->disk, text = dc::utf16(query), stop = stop_search] {
                const std::shared_lock lock(disk->guard);
                SearchResult r;
                r.found = dc::find(disk->tree, dc::parse_query(text, std::time(nullptr)), kFoundRows, stop.get(), &r.marks);
                dc::spread_marks(disk->tree, r.marks);
                return r;
            });
            poll();
        }
        refresh();
    }

    // Условие из панели фильтров. Повторный щелчок его убирает.
    void set_filter(dc::Filter f, const std::string& text) {
        const std::u16string now = dc::utf16(query), want = dc::utf16(text);
        const bool on = dc::parse_query(now, 0).text_of(f) == want;
        ++query_field; // поле ввода берёт новый текст только под новым именем
        search(dc::utf8(dc::with_filter(now, f, on ? std::u16string() : want)));
    }

    void go_to_first() {
        if (!enter_pressed || found_later.pending()) return;
        enter_pressed = false;
        if (found_for == query && !found.best.empty()) go_to(found.best[std::min(picked, found.best.size() - 1)]);
    }

    void pick_row(int step) {
        if (found.best.empty()) return;
        const auto last = std::ptrdiff_t(found.best.size()) - 1;
        picked = std::size_t(std::clamp<std::ptrdiff_t>(std::ptrdiff_t(picked) + step, 0, last));
        // Строка остаётся на виду.
        const float from = float(picked) * kRowStep, seen = list_height() - kRowStep, now = ui->scroll_offset("list");
        if (from < now) ui->set_scroll_offset("list", from);
        else if (from > now + seen) ui->set_scroll_offset("list", from - seen);
        refresh();
    }

    // ---- Списки справа ----

    void show_tab(Tab t) {
        tab = t;
        type_open = -1;
        if (t == Tab::Tips) ask_room();
        ui->set_scroll_offset("list", 0);
        refresh();
    }

    void ask_room() {
        if (city->disk->demo) {
            room = dc::platform::Room{256ull << 30, 21ull << 30, 6ull << 30};
            return;
        }
        room_later = dc::Later<dc::platform::Room>::run([path = tree().path(tree().root())] { return dc::platform::room_of(path); });
        poll();
    }

    void list_folders() {
        constexpr std::size_t kPerFolder = 60;
        folder_list = dc::folder_rows(tree(), city->town.root, folders_open, folder_sort, kPerFolder);
    }
    void toggle_folder(dc::NodeId folder) {
        if (!folders_open.erase(folder)) folders_open.insert(folder);
        list_folders();
        refresh();
    }
    void sort_folders(dc::FolderSort by) {
        folder_sort = by;
        list_folders();
        ui->set_scroll_offset("list", 0);
        refresh();
    }

    // Сравнить с другим прошлым сканированием.
    void compare_with(std::int64_t time) {
        if (compare_later.pending() || town_later.pending()) return;
        compare_later = dc::Later<dc::Comparison>::run([disk = city->disk, folder = city->town.root, time] {
            return dc::compare_with(*disk, folder, time);
        });
        poll();
    }
    void compared(dc::Comparison c) {
        if (!c.base) return tell("Этот снимок не читается.");
        {
            const std::unique_lock lock(city->disk->guard);
            city->disk->base = c.base;
        }
        if (c.folder == city->town.root && !town_later.pending()) {
            city->town.growth = std::move(c.growth);
            if (colors == Colors::Growth && !glowing()) repaint();
        } else build_town(town_later.pending() ? tree().root() : city->town.root);
        ui->set_scroll_offset("list", 0);
        refresh();
    }

    void search_copies() {
        if (copies_later.pending()) return;
        copies.reset();
        copies_progress = std::make_shared<dc::DuplicateProgress>();
        copies_later = dc::Later<dc::Duplicates>::run([disk = city->disk, folder = city->town.root, progress = copies_progress] {
            return dc::search_duplicates(*disk, folder, *progress);
        });
        ui->set_scroll_offset("list", 0);
        poll();
        refresh();
    }

    void stop_copies() {
        if (copies_progress) copies_progress->stop = true;
    }

    bool copies_shown() const { return screen == Screen::City && panels && list_open && tab == Tab::Copies && query.empty(); }

    void found_copies(dc::Duplicates d) {
        copies = std::move(d);
        copies->drop_removed(tree()); // пока искали, что-то могли удалить
        // Панель растёт под неподвижным курсором, а BambouI об этом не сообщает.
        if (copies_shown()) mouse_inside = false, set_hovered(dc::kNoBox);
        count_copies();
        if (!copies_shown() && copies->finished)
            tell(copies->groups.empty() ? "Поиск закончен: одинаковых файлов нет."
                                        : "Поиск закончен: лишние копии занимают " + dc::human(copies->extra()) + ".");
        refresh();
    }

    void count_copies() {
        const auto* g = copies && selected && !selected.group ? copies->group_of(selected.node) : nullptr;
        selected_copies = g ? g->copies.size() - 1 : 0;
    }

    // Буквы идут в поле поиска, а не в управление камерой.
    bool typing() const { return screen == Screen::City && !modal() && ui->text_input_focused(); }

    // ---- Удаление ----

    bool can_remove() const { return city->disk->demo || dc::platform::can_trash(); }

    // Остальные копии файла, если его нашёл поиск одинаковых.
    std::vector<dc::Twin> twins_of(dc::NodeId node) const {
        std::vector<dc::Twin> out;
        if (const auto* g = copies ? copies->group_of(node) : nullptr)
            for (const auto& c : g->copies)
                if (c.node != node && !tree()[c.node].removed) out.push_back({tree().path(c.node), c.info});
        return out;
    }

    void ask_removal() {
        if (!selected || selected.group || tree()[selected.node].directory || !can_remove()) return;
        removal.emplace().node = selected.node;
        removal->check.path = tree().path(selected.node);
        const auto twins = twins_of(selected.node);
        removal->copied = !twins.empty();
        if (city->disk->demo) { // выдуманный файл: проверять на диске нечего
            removal->check.refusal = dc::TrashRefusal::None;
            removal->check.size = tree()[selected.node].size;
            removal->check.mtime = tree()[selected.node].mtime;
            removal->step = Removal::Step::Ask;
            if (!twins.empty()) removal->twin = twins[0].path;
        } else {
            check_later = dc::Later<Checked>::run([path = removal->check.path, twins] {
                Checked c{dc::platform::check_trash(path), {}};
                if (c.check.ok()) c.twin = dc::living_twin(twins);
                return c;
            });
            poll();
        }
        set_hovered(dc::kNoBox);
        refresh();
    }

    void close_removal() {
        if (!removal || removal->step == Removal::Step::Moving) return; // уже не остановить
        check_later = {};
        removal.reset();
        refresh();
    }

    void confirm_removal() {
        if (!removal || removal->step != Removal::Step::Ask) return;
        removal->step = Removal::Step::Moving;
        move_later = dc::Later<dc::TrashResult>::run([check = removal->check, demo = city->disk->demo] {
            return demo ? dc::TrashResult{dc::TrashResult::State::Moved, dc::TrashRefusal::None}
                        : dc::platform::move_to_trash(check);
        });
        poll();
        refresh();
    }

    void refuse(dc::TrashRefusal why) {
        removal->check.refusal = why;
        removal->why = dc::refusal_text(removal->check);
        removal->step = Removal::Step::Refused;
        refresh();
    }

    void finish_removal(const dc::TrashResult& r) {
        if (r.state == dc::TrashResult::State::Kept) return refuse(r.refusal);
        const dc::NodeId node = removal->node;
        const std::string name = "«" + dc::utf8(tree().name(node)) + "»";
        const std::string size = dc::human(removal->check.size);
        const std::uint64_t bytes = tree()[node].size;
        const auto place = model().locate(tree(), node);
        removal.reset();
        {
            const std::unique_lock lock(city->disk->guard);
            city->disk->tree.remove_file(node);
        }
        if (copies) copies->drop_removed(tree());
        if (city->disk->demo)
            tell(name + " убран из города. Это демонстрация: на диске ничего не изменилось.");
        else if (r.state == dc::TrashResult::State::Moved)
            tell(name + " в корзине. Чтобы освободить " + size + ", очистите корзину.", true);
        else
            tell("Windows удалила " + name + ", но в корзине его нет.", true);
        select({});
        // Папка опустела: поднимаемся туда, где ещё что-то есть.
        dc::NodeId root = town_later.pending() ? tree().root() : city->town.root;
        while (root != tree().root() && tree()[root].size == 0) root = tree()[root].parent;
        go_after = dc::kNoNode;
        build_town(root);
        if (r.state == dc::TrashResult::State::Moved) collapse(place, bytes);
        wait_for_fall = falling && root != city->town.root;
        if (!query.empty()) start_search();
    }

    // ---- Очистка кэша ----

    // Что из этого вида можно убрать: системные папки остаются Windows.
    std::vector<dc::NodeId> sweepable(const dc::Junk& j) const {
        std::vector<dc::NodeId> out;
        if (!dc::can_sweep(j.kind) || !can_remove()) return out;
        const auto& system = city->disk->system;
        for (const dc::NodeId id : j.best)
            if (!tree()[id].removed && tree()[id].size > 0 &&
                std::none_of(system.begin(), system.end(), [&](dc::NodeId s) { return tree().inside(id, s); }))
                out.push_back(id);
        return out;
    }

    void ask_cleaning(const dc::Junk& j) {
        Cleaning c;
        c.kind = j.kind;
        c.places = sweepable(j);
        for (const dc::NodeId id : c.places) c.bytes += tree()[id].size;
        if (c.places.empty() || town_later.pending()) return;
        cleaning = std::move(c);
        set_hovered(dc::kNoBox);
        refresh();
    }

    // До начала закрывает вопрос, потом останавливает очистку.
    void stop_cleaning() {
        if (!cleaning) return;
        if (cleaning->progress) cleaning->progress->stop = true;
        else cleaning.reset();
        refresh();
    }

    void start_cleaning() {
        if (!cleaning || cleaning->progress) return;
        std::vector<dc::SweepPlace> places;
        for (const dc::NodeId id : cleaning->places) places.push_back({tree().path(id), tree()[id].directory, tree()[id].size});
        dc::SweepRules rules;
        // Свежие временные файлы могут быть нужны тому, что сейчас открыто.
        if (cleaning->kind == dc::JunkKind::Temp) rules.newest = std::int64_t(std::time(nullptr)) - 86400;
        stop_copies(); // не держит файлы открытыми
        cleaning->progress = std::make_shared<dc::SweepProgress>();
        sweep_later = dc::Later<dc::SweepResult>::run([places, rules, progress = cleaning->progress, demo = city->disk->demo] {
            if (demo) { // выдуманные файлы исчезают только из города
                dc::SweepResult r;
                for (const auto& p : places) r.moved.push_back(p.path), r.bytes += p.size;
                return r;
            }
            return dc::sweep(places, *dc::platform::disk_reader(), *dc::platform::bin_mover(), rules, *progress);
        });
        poll();
        refresh();
    }

    void finish_cleaning(const dc::SweepResult& r) {
        cleaning.reset();
        {
            const auto gone = dc::nodes_at(tree(), r.moved);
            const std::unique_lock lock(city->disk->guard);
            for (const dc::NodeId id : gone) city->disk->tree.remove_all(id);
        }
        if (copies) copies->drop_removed(tree());
        std::string text;
        if (r.lost) text = "Windows стёрла один файл или папку мимо корзины, поэтому очистка остановлена. ";
        else if (!r.halt.ok()) text = "Очистка прервана. " + dc::refusal_text(r.halt) + " ";
        else if (r.stopped) text = "Очистка остановлена. ";
        if (city->disk->demo) text += "Убрано из города: " + dc::human(r.bytes) + ". Это демонстрация: на диске ничего не изменилось.";
        else if (r.moved.empty()) text += "Ничего не убрано: файлы заняты, свежие или закрыты.";
        else {
            text += "В корзине " + dc::human(r.bytes) + ". Чтобы освободить место, очистите корзину.";
            if (r.left) text += " Осталось на месте: " + dc::files_count(r.left) + ", они заняты, свежие или закрыты.";
        }
        tell(text, !r.moved.empty() || r.halt.refusal == dc::TrashRefusal::BinFull);
        if (r.moved.empty()) return;
        select({});
        dc::NodeId root = city->town.root;
        while (root != tree().root() && tree()[root].size == 0) root = tree()[root].parent;
        go_after = dc::kNoNode;
        build_town(root);
        if (!query.empty()) start_search();
    }

    // Здание рушится. Только после того, как файл действительно убран.
    void collapse(dc::CityModel::Place place, std::uint64_t bytes) {
        const dc::CityModel& m = model();
        if (m.building_of(place.box) == dc::CityModel::kNone) return; // файл не занимал места
        dc::Box& b = effects.ruin = m.boxes[place.box];
        if (place.own) {
            effects.hidden = place.box;
        } else { // от здания «ещё N файлов» отваливается только верхушка
            const float lost = std::min(b.height, float(double(bytes) * m.city.volume_per_byte / (double(b.width) * b.depth)));
            b.base += b.height - lost;
            b.height = lost;
        }
        fall_from = now_seconds();
        falling = true;
        set_hovered(dc::kNoBox);
        animate(fall_from);
        wake();
    }

    // Возвращает true, пока что-то движется.
    bool animate(double now) {
        effects.grown = growing ? std::min(1.0f, float(now - grow_from) / kGrowSeconds) : 1;
        growing = effects.grown < 1;
        effects.falling = falling ? std::clamp(float(now - fall_from) / kFallSeconds, 0.001f, 1.0f) : 0;
        falling = falling && effects.falling < 1;
        dc::scene::set_effects(effects);
        return growing || falling;
    }

    // Короткое сообщение в углу, само исчезает.
    void tell(std::string text, bool bin = false) {
        notice = std::move(text);
        notice_bin = bin;
        if (notice_timer) ui->cancel_scheduled(notice_timer);
        notice_timer = ui->schedule_after(12, [this] {
            notice.clear();
            notice_timer = 0;
            refresh();
        });
        refresh();
    }

    void show_in_folder(dc::NodeId node) {
        if (shell_later.pending()) return;
        shell_later = dc::Later<bool>::run([path = tree().path(node)] { return dc::platform::show_in_folder(path); });
        poll();
    }
    void open_trash() {
        if (shell_later.pending()) return;
        shell_later = dc::Later<bool>::run([] { return dc::platform::open_trash(); });
        poll();
    }

    void rescan() {
        open(city->disk->demo ? std::make_unique<dc::Loader>(tree()[tree().root()].file_count)
                              : std::make_unique<dc::Loader>(tree().path(tree().root()), skipped_paths()));
    }

    // Только эта папка, остальной диск остаётся как был.
    void rescan_folder(dc::NodeId folder) {
        if (city->disk->demo) return tell("Это выдуманный диск, обновлять в нём нечего.");
        if (folder == tree().root()) return rescan();
        open(std::make_unique<dc::Loader>(city->disk, folder, city->town.root, skipped_paths()));
        partial = true;
    }

    std::vector<std::u16string> skipped_paths() const {
        std::vector<std::u16string> out;
        for (const std::string& path : settings.skip) out.push_back(dc::utf16(path));
        return out;
    }

    // Больше не заходить в папку. С диска ничего не удаляется.
    void skip_folder(dc::NodeId folder) {
        if (folder == tree().root() || town_later.pending()) return;
        const std::string path = dc::utf8(tree().path(folder)), name = "«" + dc::utf8(tree().name(folder)) + "»";
        if (!city->disk->demo) {
            if (std::find(settings.skip.begin(), settings.skip.end(), path) == settings.skip.end()) settings.skip.push_back(path);
            dc::platform::save_settings(settings);
        }
        {
            const std::unique_lock lock(city->disk->guard);
            const dc::LeftOut was = dc::left_out(tree(), folder);
            city->disk->tree.remove_all(folder);
            city->disk->tree.mark_skipped(folder);
            city->disk->scan.skipped += 1 - std::min(was.skipped, city->disk->scan.skipped + 1);
        }
        if (copies) copies->drop_removed(tree());
        select({});
        dc::NodeId root = city->town.root;
        if (tree().inside(root, folder)) root = tree()[folder].parent;
        while (root != tree().root() && tree()[root].size == 0) root = tree()[root].parent;
        go_after = dc::kNoNode;
        build_town(root);
        if (!query.empty()) start_search();
        tell(name + " больше не сканируется. На диске ничего не изменилось, вернуть папку можно в настройках.");
    }
    void unskip_folder(std::size_t i) {
        if (i >= settings.skip.size()) return;
        const std::string path = settings.skip[i];
        settings.skip.erase(settings.skip.begin() + std::ptrdiff_t(i));
        dc::platform::save_settings(settings);
        // Если она есть в этом городе, сразу её и сканируем.
        const dc::NodeId here = city && !city->disk->demo ? dc::folder_at(tree(), dc::utf16(path)) : dc::kNoNode;
        if (screen == Screen::City && here != dc::kNoNode && here != tree().root() && tree()[here].skipped) {
            settings_open = false;
            return rescan_folder(here);
        }
        refresh();
    }

    // ---- Выгрузка в таблицу ----

    // Всё найденное или все папки внутри текущей, а не только то, что видно в списке.
    bool can_save_table() const { return query.empty() ? list_open && tab == Tab::Folders : found.files + found.folders > 0; }
    void save_table() {
        if (save_later.pending() || !can_save_table()) return;
        save_later = dc::Later<std::string>::run([disk = city->disk, text = dc::utf16(query), folder = city->town.root]() -> std::string {
            const auto path = dc::platform::choose_save_file(text.empty() ? u"DiskCity папки.csv" : u"DiskCity поиск.csv");
            if (path.empty()) return {};
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            std::size_t rows = 0;
            {
                const std::shared_lock lock(disk->guard);
                const auto items = text.empty() ? dc::all_folders(disk->tree, folder)
                                                : dc::find(disk->tree, dc::parse_query(text, std::time(nullptr)), disk->tree.size()).best;
                rows = items.size();
                dc::write_csv(out, disk->tree, items);
            }
            out.close();
            if (out.fail()) return "Не удалось записать таблицу. Возможно, файл открыт в другой программе или на диске нет места.";
            return "Таблица сохранена, строк: " + dc::grouped(rows) + ".";
        });
        poll();
    }

    // Фоновые потоки не будят окно сами, поэтому спрашиваем их, пока есть кого.
    void poll() {
        if (polling) return;
        polling = true;
        const bool soon = town_later.pending() || found_later.pending() || marks_later.pending() || check_later.pending() || move_later.pending() || compare_later.pending();
        ui->schedule_after(soon ? kPollSoon : kPoll, [this] {
            polling = false;
            if (!(wait_for_fall && falling))
                if (auto t = town_later.take()) install(std::move(*t));
            if (auto f = found_later.take()) {
                found = std::move(f->found);
                found_for = searching_for;
                set_marks(std::move(f->marks));
                refresh();
                go_to_first();
            }
            if (auto m = marks_later.take()) set_marks(std::move(*m)), refresh();
            if (auto r = room_later.take()) room = *r, refresh();
            if (auto t = save_later.take(); t && !t->empty()) tell(*t);
            if (auto c = compare_later.take()) compared(std::move(*c));
            if (auto c = check_later.take(); c && removal) {
                removal->check = std::move(c->check);
                removal->twin = std::move(c->twin);
                if (removal->check.ok()) removal->step = Removal::Step::Ask;
                else refuse(removal->check.refusal);
                refresh();
            }
            if (auto r = move_later.take(); r && removal) finish_removal(*r);
            if (auto r = sweep_later.take()) finish_cleaning(*r);
            else if (sweep_later.pending()) refresh(); // ход очистки
            if (auto d = copies_later.take()) found_copies(std::move(*d));
            else if (copies_later.pending() && copies_shown()) refresh(); // ход поиска
            if (auto ok = shell_later.take(); ok && !*ok) tell("Не удалось открыть.");
            if (auto ok = menu_later.take(); ok && !*ok) tell("Не удалось изменить меню Проводника.");
            if (auto f = find_later.take()) found_update(std::move(*f));
            if (auto u = download_later.take()) downloaded(std::move(*u));
            if (auto t = backdrop_later.take()) show_backdrop(*t);
            if (auto d = drives_later.take()) {
                drives = std::move(*d);
                refresh();
            }
            if (auto f = folder_later.take()) {
                if (!f->empty()) open(std::make_unique<dc::Loader>(*f, skipped_paths()));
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
                    if (partial) keep_city("Не удалось обновить папку. " + std::string(loader->error()));
                    else show_start(loader->error());
                    break;
                case State::Cancelled: partial ? keep_city() : show_start(); break;
                default: break;
                }
                refresh();
            }
            if (loader || backdrop_later.pending() || drives_later.pending() || folder_later.pending() || town_later.pending() ||
                found_later.pending() || check_later.pending() || move_later.pending() || shell_later.pending() ||
                find_later.pending() || download_later.pending() || copies_later.pending() || sweep_later.pending() ||
                compare_later.pending() || menu_later.pending() || save_later.pending() || marks_later.pending() || room_later.pending())
                poll();
        });
    }

    // ---- Обновление ----

    void start_updates() {
        if (!dc::platform::installed() || options.smoke_seconds > 0) return;
        // При каждом запуске приводим меню к настройке: программу могли и переставить в другую папку.
        apply_explorer_menu();
        just_updated = options.updated;
        look_for_updates();
    }

    // Сразу при запуске и потом изредка. С выключенной настройкой в сеть не ходим.
    void look_for_updates() {
        if (settings.auto_update) check_updates();
        ui->schedule_after(kUpdateEvery, [this] { look_for_updates(); });
    }

    void check_updates() {
        if (find_later.pending() || download_later.pending() || updating.step == Updating::Step::Ready) return;
        updating.step = Updating::Step::Checking;
        find_later = dc::Later<dc::platform::FoundUpdate>::run(dc::platform::find_update);
        poll();
        refresh();
    }

    void found_update(dc::platform::FoundUpdate f) {
        updating.problem = f.problem;
        if (!f.problem.empty()) {
            updating.step = Updating::Step::Failed;
        } else if (f.info.version.empty()) {
            updating.step = Updating::Step::Latest;
        } else {
            updating.step = Updating::Step::Downloading;
            updating.update.info = f.info;
            download_later = dc::Later<dc::platform::ReadyUpdate>::run(
                [info = f.info] { return dc::platform::download_update(info); });
        }
        refresh();
    }

    void downloaded(dc::platform::ReadyUpdate u) {
        updating.problem = u.problem;
        updating.step = u.setup.empty() ? Updating::Step::Failed : Updating::Step::Ready;
        updating.update = std::move(u);
        refresh();
    }

    // Эту версию уже ставили, но программа осталась старой: сами больше не пробуем.
    bool tried_already() const { return settings.tried == updating.update.info.version; }
    bool update_waiting() const { return updating.step == Updating::Step::Ready && !updating.hidden; }

    void update_now() {
        if (dc::platform::other_copy_open()) {
            updating.problem = "Сначала закройте остальные окна DiskCity.";
            return refresh();
        }
        updating.reopen = true;
        ui->window_close();
    }

    // Окно уже закрыто.
    void finish_update() {
        if (updating.step != Updating::Step::Ready) return;
        if (!updating.reopen && (!settings.auto_update || tried_already())) return;
        if (!dc::platform::start_update(updating.update, updating.reopen) && updating.reopen)
            dc::platform::show_error("Не удалось запустить установщик обновления. Скачайте его со страницы релизов.");
    }

    void open_settings() {
        hint.clear();
        settings_open = true;
        set_hovered(dc::kNoBox);
        refresh();
    }
    void close_settings() {
        settings_open = false;
        refresh();
    }
    void set_auto_update(bool on) {
        settings.auto_update = on;
        dc::platform::save_settings(settings);
        if (on) check_updates();
        refresh();
    }

    void set_explorer_menu(bool on) {
        if (menu_later.pending()) return;
        settings.explorer_menu = on;
        dc::platform::save_settings(settings);
        apply_explorer_menu();
        refresh();
    }
    void apply_explorer_menu() {
        menu_later = dc::Later<bool>::run([on = settings.explorer_menu] { return dc::platform::set_explorer_menu(on); });
        poll();
    }

    // ---- Город под курсором ----

    std::optional<dc::PickIndex::Hit> hit_at(float x, float y) const {
        if (!city || screen != Screen::City) return std::nullopt;
        const auto h = model().pick.hit(camera.ray(x, y, area.w, area.h));
        return h && h->box == effects.hidden ? std::nullopt : h; // рухнувшее здание уже не выбрать
    }

    void mark() {
        dc::scene::set_marks(hovered, selected_box);
        refresh();
    }

    void set_hovered(std::uint32_t box) {
        if (std::exchange(hovered, box) != box) mark();
    }

    // ---- Названия районов ----

    // Крупные районы, которым вообще может понадобиться название.
    void list_names() {
        names.clear();
        tags.clear();
        const dc::CityModel& m = model();
        const auto side = [&](std::uint32_t d) {
            const dc::District& k = m.city.districts[d];
            return (k.x1 - k.x0) * (k.z1 - k.z0);
        };
        for (const dc::Cluster& c : m.clusters)
            if (const auto d = m.district_of(c.first_box); d != dc::CityModel::kNone && d != 0) names.push_back({d, c.top, {}, 0});
        const std::size_t keep = std::min(names.size(), kLabelled);
        std::partial_sort(names.begin(), names.begin() + std::ptrdiff_t(keep), names.end(),
                          [&](const Name& a, const Name& b) { return side(a.district) > side(b.district); });
        names.resize(keep);
        // Сначала внешние районы, внутри одного уровня большие.
        std::stable_sort(names.begin(), names.end(), [&](const Name& a, const Name& b) {
            return m.city.districts[a.district].level < m.city.districts[b.district].level;
        });
    }

    // Раскладывает названия для нынешней камеры. Издали видны внешние районы,
    // вблизи вместо них подписаны внутренние.
    void place_tags() {
        tags.clear();
        if (!labels || !city || screen != Screen::City || growing) return;
        const auto view = camera.view_projection(area.w / area.h);
        const auto put = [&](float x, float y, float z, float& sx, float& sy) {
            const float* m = view.m;
            const float w = m[3] * x + m[7] * y + m[11] * z + m[15];
            if (w <= camera.distance * 0.02f) return false; // за спиной
            sx = ((m[0] * x + m[4] * y + m[8] * z + m[12]) / w + 1) * 0.5f * area.w;
            sy = (1 - (m[1] * x + m[5] * y + m[9] * z + m[13]) / w) * 0.5f * area.h;
            return true;
        };
        // Панели, под которые названия не заходят.
        std::vector<Rect> cards;
        for (const char* name : {"card0", "card1", "card2", "card3"})
            if (const Element e = ui->find(name); e.valid() && e.rect().w > 0) cards.push_back(e.rect());
        for (Name& n : names) {
            if (tags.size() == kLabels) break;
            const dc::District& d = model().city.districts[n.district];
            if (tree()[d.node].size == 0) continue;
            const float cx = (d.x0 + d.x1) / 2, cz = (d.z0 + d.z1) / 2;
            float x, y, left = 1e9f, right = -1e9f;
            bool seen = put(cx, n.top, cz, x, y);
            for (int i = 0; seen && i < 4; ++i) {
                float px_, py_;
                seen = put(i & 1 ? d.x1 : d.x0, 0, i & 2 ? d.z1 : d.z0, px_, py_);
                left = std::min(left, px_), right = std::max(right, px_);
            }
            // Слишком мелкий район не подписать, а внутри слишком крупного мы уже находимся.
            if (!seen || right - left < 90 || right - left > area.w * 0.75f) continue;
            if (n.text.empty()) {
                n.text = short_name(dc::utf8(tree().name(d.node)), 13, 150) + "  " + dc::human(tree()[d.node].size);
                n.wide = txt::api::measure(n.text, 12.5f, 0, "Inter", FontWeight::SemiBold).width + 22;
            }
            const Rect at{std::round(x - n.wide / 2), std::round(y - 30), n.wide, 24};
            if (at.x < 4 || at.y < 4 || at.x + at.w > area.w - 4 || at.y + at.h > area.h - 4) continue;
            const bool covered = std::any_of(cards.begin(), cards.end(), [&](const Rect& c) {
                return at.x < c.x + c.w + 4 && c.x < at.x + at.w + 4 && at.y < c.y + c.h + 4 && c.y < at.y + at.h + 4;
            });
            if (covered) continue;
            const bool busy = std::any_of(tags.begin(), tags.end(), [&](const Tag& t) {
                return at.x < t.at.x + t.at.w + 6 && t.at.x < at.x + at.w + 6 && at.y < t.at.y + t.at.h + 4 && t.at.y < at.y + at.h + 4;
            });
            if (!busy) tags.push_back({n.district, at, n.text, n.wide});
        }
    }

    void toggle_labels() {
        labels = !labels;
        remember_look();
        tags.clear();
        hint.clear();
        refresh();
    }

    // Название под курсором работает как сам район.
    std::uint32_t box_at(float x, float y) const {
        for (const Tag& t : tags)
            if (x >= t.at.x && x < t.at.x + t.at.w && y >= t.at.y && y < t.at.y + t.at.h) return model().district_box[t.district];
        const auto h = hit_at(x, y);
        return h ? h->box : dc::kNoBox;
    }

    // Надписи двигаются вместе с городом в каждом кадре, без перестройки панелей.
    void move_tags() {
        place_tags();
        for (std::size_t i = 0; i < kLabels; ++i) {
            Element e = ui->find("tag" + std::to_string(i));
            if (!e.valid()) return;
            if (i < tags.size()) e.text_value(tags[i].text).set_bounds(tags[i].at);
            e.opacity(i < tags.size() ? 1.0f : 0.0f);
        }
    }

    void add_tags(Element& root) {
        for (std::size_t i = 0; i < kLabels; ++i) {
            Element e = strong("", 12.5f, kBright);
            e.key("tag" + std::to_string(i)).absolute().top(0).left(0).w(px(120)).h(px(24)).px(10).py(3).rounded(12);
            e.bg(rgba(kGlass, 205)).border(1, rgba(kCyan, 90)).text_wrap(TextWrap::NoWrap).text_align(TextAlign::Center);
            e.ignore_pointer().opacity(0);
            root.child(e);
        }
    }

    // ---- Меню ----

    void open_menu(Target t) {
        if (!t || modal()) return;
        const auto at = ui->pointer_position();
        select(t);
        menu = Menu{at.x, at.y};
        hint.clear();
        set_hovered(dc::kNoBox);
        refresh();
    }
    void close_menu() {
        menu.reset();
        refresh();
    }

    void copy_path() {
        ui->set_clipboard_text(dc::utf8(tree().path(selected.node)));
        tell("Путь скопирован.");
    }

    Element menu_layer() {
        const dc::Node& n = tree()[selected.node];
        const bool folder = selected.group || n.directory;
        const std::string name = facts(selected).title;
        std::vector<Element> rows;
        const auto add = [&](const char* svg, const char* text, const char* key, std::uint32_t color, auto action) {
            Element r = strip(10);
            r.w(px(264)).h(px(34)).px(10).rounded(9).cursor(Cursor::Hand);
            on_hover(r, [](Style& s) { s.bg = rgba(0xA9B8FF, 48); });
            r.on_click([this, action] {
                menu.reset();
                action();
                refresh();
            });
            r.child(icon(svg, 16, color)).child(label(text, 14, color == kCyan ? kBright : color)).child(spacer());
            if (*key) r.child(label(key, 12, kDim));
            rows.push_back(r);
        };
        if (folder && selected.node != city->town.root)
            add(icons::kEnter, "Войти в папку", "", kCyan, [this] { enter(selected.node); });
        if (!folder && n.parent != city->town.root)
            add(icons::kEnter, "Войти в папку файла", "", kCyan, [this] { enter(tree()[selected.node].parent, selected.node); });
        if (selected_box != dc::kNoBox) add(icons::kFly, "Подлететь", "", kCyan, [this] { fly_to(selected_box); });
        if (!city->disk->demo)
            add(icons::kExplorer, dc::platform::show_in_folder_label(), "", kCyan, [this] { show_in_folder(selected.node); });
        if (n.directory && !selected.group && !city->disk->demo)
            add(icons::kRefresh, "Обновить эту папку", selected.node == city->town.root ? "Ctrl+F5" : "", kCyan, [this] { rescan_folder(selected.node); });
        if (n.directory && !selected.group && selected.node != tree().root())
            add(icons::kEyeOff, "Не сканировать", "", kCyan, [this] { skip_folder(selected.node); });
        add(icons::kCopy, "Скопировать путь", "", kCyan, [this] { copy_path(); });
        if (!folder && can_remove()) add(icons::kTrash, "В корзину…", "Delete", 0xFF8FAE, [this] { ask_removal(); });

        Element c = card(), top = strong(short_name(name, 13, 240), 13, kDim);
        const float high = 44 + 36 * float(rows.size());
        c.absolute().gap(2).px(8).py(8).rounded(14).shadow(30, 10, rgba(0x000000, 150));
        c.left(std::clamp(menu->x + 2, 8.0f, std::max(8.0f, area.w - 290))).top(std::clamp(menu->y + 2, 8.0f, std::max(8.0f, area.h - high - 12)));
        c.child(top.px(10).py(4));
        for (Element& r : rows) c.child(r);
        Element layer = div(); // щелчок мимо меню закрывает его
        layer.absolute().top(0).left(0).size_full().index(2).ignore_drag().cursor(Cursor::Arrow);
        layer.on_click([this] { close_menu(); }).on_hover_move([](float, float) {}).on_wheel([](float, float) { return false; });
        layer.on_pointer_button([this](int button, int action, int, float, float) {
            if (button == kRight && action != 0) close_menu();
            return true;
        });
        return layer.child(c);
    }

    // Подсказка для кнопки, на которой только значок.
    Element hinted(Element&& e, const char* text) {
        e.on_hover_enter([this, text] {
            const auto at = ui->pointer_position();
            hint = text;
            hint_x = at.x;
            hint_y = at.y;
            refresh();
        });
        e.on_hover_leave([this, text] {
            if (hint != text) return;
            hint.clear();
            refresh();
        });
        return std::move(e);
    }
    Element hint_card() {
        Element c = card();
        c.absolute().px(10).py(6).rounded(9).ignore_pointer().index(3);
        if (hint_x > area.w - 260) c.right(area.w - hint_x - 14);
        else c.left(hint_x - 10);
        if (hint_y > area.h - 70) c.bottom(area.h - hint_y + 22);
        else c.top(hint_y + 26);
        return c.child(label(hint, 12.5f, kBright));
    }

    void update_hover() {
        const bool look = mouse_inside && !modal() && !panning && !rotating && !flight.active();
        set_hovered(look ? box_at(mouse_x, mouse_y) : dc::kNoBox);
    }

    void click(float x, float y) {
        const double now = now_seconds();
        const bool twice = now - last_click < dc::platform::double_click_seconds() &&
                           std::hypot(x - last_click_x, y - last_click_y) < kClickSlop * 2;
        last_click = twice ? -10 : now;
        last_click_x = x;
        last_click_y = y;
        if (twice && selected) {
            const bool folder = selected.group || tree()[selected.node].directory;
            return folder ? enter(selected.node) : fly_to(selected_box);
        }
        const auto box = box_at(x, y);
        select(box != dc::kNoBox ? target_of(box) : Target{});
    }

    Target target_of(std::uint32_t box) const {
        const dc::CityModel& m = model();
        if (const auto d = m.district_of(box); d != dc::CityModel::kNone) return {m.city.districts[d].node, false};
        if (const auto b = m.building_of(box); b != dc::CityModel::kNone)
            return {m.city.buildings[b].node, m.city.buildings[b].group};
        return {};
    }

    void select(Target t) {
        selected = t;
        selected_box = dc::kNoBox;
        group_items.clear();
        if (t.group) {
            const dc::City& c = model().city;
            for (std::uint32_t i = 0; i < c.buildings.size(); ++i)
                if (c.buildings[i].group && c.buildings[i].node == t.node) selected_box = model().building_box[i];
            const dc::Node& dir = tree()[t.node];
            for (std::uint32_t k = 0; k < dir.child_count; ++k) {
                const dc::NodeId id = dir.first_child + k;
                if (tree()[id].scanned_size < c.group_below && tree()[id].size > 0) group_items.push_back(id);
            }
            const auto top = group_items.begin() + std::ptrdiff_t(std::min<std::size_t>(group_items.size(), 6));
            std::partial_sort(group_items.begin(), top, group_items.end(),
                              [&](dc::NodeId a, dc::NodeId b) { return tree()[a].size > tree()[b].size; });
            group_items.erase(top, group_items.end());
        } else if (t) {
            selected_box = model().locate(tree(), t.node).box;
        }
        count_copies();
        mark();
    }

    void fly_to(std::uint32_t box) {
        if (!city) return;
        const dc::CityModel& m = model();
        if (const auto d = m.district_of(box); d != dc::CityModel::kNone) {
            const auto c = std::find_if(m.clusters.begin(), m.clusters.end(), [&](const auto& k) { return k.first_box == box; });
            const float height = c == m.clusters.end() ? 0 : c->top - c->base;
            fly(d == 0 ? home : dc::clear_view(m, dc::frame_district(camera, m.city.districts[d], height), box));
        }
        else if (m.building_of(box) != dc::CityModel::kNone)
            fly(dc::clear_view(m, dc::frame_box(camera, m.boxes[box]), box));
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
        if (screen != Screen::City || panning || modal() || typing()) return false;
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
        moving |= animate(now);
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
        if (options.smoke_seconds > 0 && city && smoke(now - shown_at)) return finish_smoke();

        if (moving || flight.active() || spinning || panning || rotating) {
            ui->schedule_after(0.0f, [this] { tick(); });
        } else {
            ticking = false;
            status = describe(0);
        }
    }

    // Пробный запуск заодно входит в район, ищет файл и возвращается.
    bool smoke(double seconds) {
        const double share = seconds / options.smoke_seconds;
        const auto& districts = model().city.districts;
        if (smoke_step == 0 && share > 0.4) {
            ++smoke_step;
            tab = Tab::Copies;
            search_copies();
            if (districts.size() > 1) enter(districts[1].node);
        } else if (smoke_step == 1 && share > 0.6 && !town_later.pending()) {
            ++smoke_step;
            smoke_inside = city->town.root != tree().root();
            search(dc::utf8(tree().name(tree().largest_files(1)[0])));
        } else if (smoke_step == 2 && share > 0.75 && !found_later.pending()) {
            ++smoke_step;
            smoke_found = found.files;
            enter(tree().root(), found.best.empty() ? dc::kNoNode : found.best[0]);
        }
        if (smoke_step == 3 && share > 1 && !town_later.pending()) {
            ++smoke_step;
            smoke_selected = bool(selected);
            // Удаление пробуем только на выдуманном диске.
            if (city->disk->demo && selected) ask_removal(), confirm_removal();
        }
        smoke_fell |= falling;
        return smoke_step == 4 && !removal && !town_later.pending() && !falling && !copies_later.pending();
    }
    bool smoke_inside = false, smoke_selected = false, smoke_fell = false;
    std::uint64_t smoke_found = 0;

    void finish_smoke() {
        const auto s = dc::scene::stats();
        const auto centre = hit_at(area.w / 2, area.h / 2);
        // На настоящем диске здесь системная папка: в ней копии не ищутся.
        const bool copies_ok = copies && copies->finished && copies->groups.empty() != city->disk->demo;
        const std::uint64_t expected = city->disk->demo ? 4 : 3; // без перекрашиваний
        const bool ok = copies_ok && s.frames > 3 && s.uploads >= expected && s.uploads <= expected + std::uint64_t(repaints) && repaints > 0 && s.boxes > 0 && centre && !surface->failed() &&
                        smoke_inside && smoke_found > 0 && smoke_selected && smoke_fell == city->disk->demo && city->town.root == tree().root();
        std::fprintf(stderr, "smoke: frames=%llu uploads=%llu repaints=%d boxes=%u size=%ux%u pick=%d failed=%d\n",
                     (unsigned long long)s.frames, (unsigned long long)s.uploads, repaints, s.boxes,
                     s.pixel_width, s.pixel_height, int(centre.has_value()), int(surface->failed()));
        std::fprintf(stderr, "smoke: buildings=%zu files=%llu bytes=%llu denied=%llu\n",
                     model().city.buildings.size(), (unsigned long long)city->disk->scan.files,
                     (unsigned long long)city->disk->scan.bytes, (unsigned long long)city->disk->scan.denied);
        std::fprintf(stderr, "smoke: entered=%d found=%llu selected=%d fell=%d\n", int(smoke_inside),
                     (unsigned long long)smoke_found, int(smoke_selected), int(smoke_fell));
        const dc::Overview& view = city->town.overview;
        std::fprintf(stderr, "smoke: copies=%zu extra=%llu old=%llu junk=%zu\n", copies ? copies->groups.size() : 0,
                     (unsigned long long)(copies ? copies->extra() : 0), (unsigned long long)view.old[0].files, view.junk.size());
        const dc::Growth& g = city->town.growth;
        std::fprintf(stderr, "smoke: folders=%zu scans=%zu grew=%zu shrank=%zu\n", folder_list.size(), city->disk->scans.size(), g.grew.size(), g.shrank.size());
        exit_code = ok && !folder_list.empty() && (!city->disk->demo || !g.grew.empty()) ? 0 : 3;
        ui->window_close();
    }

    // ---- Мышь ----

    void pointer(float x, float y) {
        if (rotating && dc::platform::secondary_button_down()) {
            if (!right_moved && std::hypot(x - right_x, y - right_y) <= kClickSlop) return; // может, это щелчок для меню
            right_moved = true;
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
            if (button == kExtraBack || button == kExtraForward) {
                if (action != 0) button == kExtraBack ? go_back() : go_forward();
                return true;
            }
            if (button != kRight && button != kMiddle) return false;
            if (action == 0 && button == kRight && !right_moved && !modal()) {
                rotating = false;
                if (const auto box = box_at(x, y); box != dc::kNoBox) open_menu(target_of(box));
                return true;
            }
            rotating = action != 0;
            right_moved = button == kMiddle;
            right_x = x;
            right_y = y;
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

    // Рисунок программы. Уменьшаем сами: видеокарта сделала бы края рваными.
    Element picture(int size) {
        const int pixels = std::min(logo.width, int(std::lround(float(size) * ui->scale())));
        auto& ready = pictures[pixels];
        if (!ready) ready = std::make_shared<const std::vector<std::uint8_t>>(desktop::resize_icon_bitmap(logo, pixels).rgba);
        Element e = div();
        e.w(px(float(size))).h(px(float(size))).shrink(0);
        return e.image_rgba(ready, pixels, pixels, 1).image_key("logo" + std::to_string(pixels));
    }
    std::map<int, std::shared_ptr<const std::vector<std::uint8_t>>> pictures;

    // Слева название и список, справа за ними виден город.
    static constexpr float kStartWidth = 480;

    Element start_page(Element&& content) {
        Element page = div(), column = div(), name = strip(16), words = div();
        page.absolute().top(0).left(0).size_full().flex().items_center();
        page.px(area.w > 1100 ? 72.0f : 32.0f);
        page.bg_gradient(rgba(0x070817, 235), rgba(0x070817, 0));
        if (logo.valid()) name.child(picture(84));
        Element big = title("DiskCity", 42);
        Gradient holo;
        holo.enabled = true;
        holo.angle = 12;
        holo.from = rgb(kCyan);
        holo.to = rgb(kPink);
        holo.stop_count = 3;
        holo.stops[0] = {rgb(kCyan), 0.0f};
        holo.stops[1] = {rgb(kViolet), 0.5f};
        holo.stops[2] = {rgb(kPink), 1.0f};
        big.text_gradient(holo);
        words.flex_col().gap(2).child(big).child(label("Ваш диск в виде ночного города", 15, kText));
        column.flex_col().gap(22).w(px(kStartWidth));
        column.child(name.child(words)).child(std::move(content));
        page.child(column);
        return page;
    }

    Element drive_row(const dc::platform::Drive& d) {
        constexpr float kInner = kStartWidth - 34, kWords = kInner - 24 - 40 - 12 - 12 - 16;
        Element row = strip(12), words = div(), top = strip();
        row.w(px(kInner)).h(px(62)).px(12).shrink(0).rounded(13).cursor(Cursor::Hand);
        row.bg(rgba(0xA9B8FF, 18)).border(1, rgba(0xA9B8FF, 26));
        on_hover(row, [](Style& s) {
            s.bg = rgba(0xA9B8FF, 48);
            s.border_color = rgba(kCyan, 170);
        });
        row.on_click([this, root = d.root] { open(std::make_unique<dc::Loader>(root, skipped_paths())); });
        const std::string used = d.total ? dc::human(d.used) + " из " + dc::human(d.total) : std::string();
        const float right = used.empty() ? 0 : text_width(used, 13) + 4, left = kWords - right - 8;
        Element name = strong(short_name(dc::utf8(d.root) + (d.label.empty() ? "" : "  " + dc::utf8(d.label)), 15, left * 0.94f), 15, kBright);
        name.w(px(left)).ellipsis();
        top.child(name);
        if (!used.empty()) top.child(label(used, 13, kDim).w(px(right)).text_align(TextAlign::End));
        words.flex_col().gap(8).w(px(kWords)).child(top);
        if (d.total) {
            const float share = float(double(d.used) / double(d.total));
            const bool full = share > 0.9f; // места почти не осталось
            words.child(meter(kWords, 5, share, rgb(full ? 0xFFB03A : kCyan), rgb(full ? 0xFF5E86 : kViolet)));
        }
        row.child(badge(d.root == u"/" || d.total ? icons::kDrive : d.root.starts_with(u"/") ? icons::kFolder : icons::kNetwork, 40, kCyan));
        row.child(words).child(icon(icons::kRight, 16, kDim));
        return row;
    }

    // Диски и так в списке выше.
    std::vector<std::string> recent_places() const {
        std::vector<std::string> out;
        const std::size_t room_for = area.h < 760 ? 2 : 4;
        for (const std::string& path : settings.recent)
            if (out.size() < room_for && std::none_of(drives.begin(), drives.end(), [&](const auto& d) { return dc::same_path(d.root, dc::utf16(path)); }))
                out.push_back(path);
        return out;
    }
    void forget_place(const std::string& path) {
        std::erase(settings.recent, path);
        dc::platform::save_settings(settings);
        refresh();
    }

    Element start_card() {
        constexpr float kInner = kStartWidth - 34;
        Element c = card();
        c.w(px(kStartWidth)).gap(14).py(16);
        c.child(strong("Что показать?", 16, kBright));
        if (!message.empty()) {
            Element why = label(wrapped(message, 13, kInner - 30), 13, kWarn);
            why.w(px(kInner - 26));
            c.child(strip(10).child(icon(icons::kWarning, 16, kWarn)).child(why));
        }
        if (drives.empty() && drives_later.pending()) c.child(label("Ищу диски…", 13, kDim));
        Element list = div();
        list.flex_col().gap(8).w(px(kInner));
        const auto recent = recent_places();
        const float below = recent.empty() ? 0 : 30 + 36 * float(recent.size());
        list.h(px(std::min(float(drives.size()) * 70 - 8, std::max(132.0f, area.h - 400 - below))));
        list.scroll_enabled(true).scroll_key("drives");
        list.scroll_options(ScrollOptions{.enabled = true, .mode = ScrollbarMode::Auto});
        for (const auto& d : drives) list.child(drive_row(d));
        if (!drives.empty()) c.child(list);
        if (!recent.empty()) {
            Element places = div();
            places.flex_col().gap(4).w(px(kInner)).child(label("Недавние папки", 13, kDim));
            for (const std::string& path : recent) {
                Element r = strip(10);
                r.w(px(kInner)).h(px(32)).pl(12).pr(6).shrink(0).rounded(9).cursor(Cursor::Hand).bg(rgba(0xA9B8FF, 12));
                on_hover(r, [](Style& s) { s.bg = rgba(0xA9B8FF, 48); });
                r.on_click([this, path] { open(std::make_unique<dc::Loader>(dc::utf16(path), skipped_paths())); });
                const float wide = kInner - 18 - 16 - 28 - 20;
                r.child(icon(icons::kFolder, 16, kCyan)).child(line(path_tail(path, 13, wide), 13, kText, wide));
                r.child(small_button(icons::kClose, [this, path] { forget_place(path); }));
                places.child(r);
            }
            c.child(places);
        }
        Element row = strip();
        const bool choosing = folder_later.pending();
        row.child(button(icons::kFolderOpen, choosing ? "Окно выбора открыто…" : "Выбрать папку…", choosing ? Look::Quiet : Look::Main, [this] {
            if (folder_later.pending()) return;
            message = dc::platform::no_folder_dialog();
            if (!message.empty()) return refresh();
            folder_later = dc::Later<std::u16string>::run(dc::platform::choose_folder);
            poll();
            refresh();
        }));
        if (city) row.child(button(icons::kBack, "Назад к городу", Look::Quiet, [this] { back_to_city(); }));
        row.child(spacer()).child(button(icons::kSettings, "", Look::Quiet, [this] { open_settings(); }));
        c.child(row);
        Element note = label(wrapped("Программа читает только список файлов. Содержимое она открывает, лишь когда вы просите "
                                     "найти одинаковые файлы.", 12, kInner - 4), 12, kDim);
        c.child(note.w(px(kInner)));
        return c;
    }

    Element loading_card() {
        constexpr float kInner = kStartWidth - 42;
        Element c = card();
        c.w(px(kStartWidth)).gap(14).px(20).py(18);
        const dc::ScanProgress p = loader->progress();
        const std::uint64_t used = loader->used_bytes();
        const bool building = loader->state() == dc::Loader::State::Building;
        const float share = building ? 1.0f : used ? std::min(0.99f, float(double(p.bytes) / double(used))) : 0;
        Element top = strip();
        top.w(px(kInner)).child(strong(building ? "Строю город…" : "Сканирую…", 16, kBright)).child(spacer());
        if (used > 0) top.child(title(std::to_string(int(share * 100)) + "%", 22, kCyan));
        c.child(top);
        if (used > 0) c.child(meter(kInner, 8, share, rgb(kCyan), rgb(kPink)));
        c.child(label(dc::files_count(p.files) + "  ·  " + dc::human(p.bytes), 15, kText));
        c.child(line(path_tail(dc::utf8(p.current), 12, kInner), 12, kDim, kInner));
        c.child(strip().child(button(icons::kClose, "Отмена (Esc)", Look::Quiet, [this] { cancel_loading(); })));
        return c;
    }

    void keep_city(const std::string& why = {}) {
        loader.reset();
        back_to_city();
        if (!why.empty()) tell(why);
    }
    void cancel_loading() {
        loader->cancel();
        if (partial) keep_city();
        else show_start();
    }

    // Путь от диска до папки, в которой мы сейчас. Щелчок поднимает на этот уровень.
    Element breadcrumbs() {
        std::vector<dc::NodeId> chain;
        for (dc::NodeId i = city->town.root; i != dc::kNoNode; i = tree()[i].parent) chain.push_back(i);
        std::reverse(chain.begin(), chain.end());
        Element r = strip(3);
        r.wrap().max_w(px(500));
        for (std::size_t i = 0; i < chain.size(); ++i) {
            if (chain.size() > 6 && i == 2) { // середину длинного пути прячем
                i = chain.size() - 3;
                r.child(icon(icons::kRight, 14, kDim)).child(label("…", 14, kDim));
                continue;
            }
            const bool last = i + 1 == chain.size();
            if (i > 0) r.child(icon(icons::kRight, 14, kDim));
            const std::string full = dc::utf8(tree().name(chain[i]));
            Element crumb = div();
            crumb.px(6).py(3).rounded(7);
            if (last) {
                crumb.child(strong(short_name(full, 16, 360), 16, kBright));
            } else {
                crumb.child(label(short_name(full, 14, 180), 14, kCyan)).cursor(Cursor::Hand);
                on_hover(crumb, [](Style& s) { s.bg = rgba(0xA9B8FF, 48); });
                crumb.on_click([this, node = chain[i]] { enter(node); });
            }
            r.child(crumb);
        }
        return r;
    }

    // Из чего состоит папка: полоса в цветах зданий. Щелчок открывает «Типы».
    Element types_bar() {
        Element bar = div();
        bar.flex().gap(2).full_width().h(px(8)).cursor(Cursor::Hand);
        bar.on_click([this] {
            list_open = true;
            clear_search();
            show_tab(Tab::Types);
        });
        const auto& types = city->town.overview.types;
        std::uint64_t all = 0;
        for (const dc::Found& f : types) all += f.bytes;
        for (int i = 0; all && i < dc::kFileTypeCount; ++i) {
            const int k = (i + 1) % dc::kFileTypeCount; // «прочее» последним, как в подписи внизу
            const std::uint64_t bytes = types[std::size_t(k)].bytes;
            if (!bytes) continue;
            Element part = div();
            part.grow(float(double(bytes) / double(all))).basis(px(4)).h(px(8)).rounded(3);
            bar.child(part.bg(rgb(dc::type_color(dc::FileType(k)))));
        }
        return bar;
    }

    Element summary_card() {
        const dc::Node& root = tree()[city->town.root];
        const dc::ScanProgress& scan = city->disk->scan;
        const bool inside = city->town.root != tree().root();
        Element c = card();
        c.key("card0").absolute().top(16).left(16).max_w(px(580)).gap(12);
        Element top = strip(12), words = div(), sums = strip(10);
        if (logo.valid()) top.child(picture(48));
        sums.px(6).child(title(dc::human(root.size), 18)).child(label(dc::files_count(root.file_count), 13, kDim));
        words.flex_col().gap(3).child(breadcrumbs()).child(sums);
        c.child(top.child(words));
        c.child(types_bar());
        std::string left_out; // что не вошло в размер
        if (const auto n = scan.denied + scan.failed) left_out = "Не прочитано: " + dc::folders_count(n);
        if (const auto n = scan.cloud_files)
            left_out += (left_out.empty() ? "Только в облаке: " : "  ·  только в облаке: ") + dc::files_count(n);
        if (const auto n = scan.skipped) left_out += (left_out.empty() ? "Пропущено: " : "  ·  пропущено: ") + dc::folders_count(n);
        if (!left_out.empty()) c.child(label(left_out, 12, kDim));
        Element r = strip();
        const auto step = [&](const char* svg, const char* what, bool on, auto action) {
            Element b = button(svg, "", Look::Quiet, action);
            if (!on) {
                b.opacity(0.35f).cursor(Cursor::Arrow);
                on_hover(b, [](Style& s) { s.bg = rgba(0xA9B8FF, 26); });
            }
            r.child(hinted(std::move(b), what));
        };
        step(icons::kBack, "Назад (Alt + ←)", !back_to.empty(), [this] { go_back(); });
        step(icons::kForward, "Вперёд (Alt + →)", !forward_to.empty(), [this] { go_forward(); });
        step(icons::kUp, "На папку выше (Backspace)", inside, [this] { go_up(); });
        step(icons::kOverview, "Общий вид (Home)", true, [this] { fly(home); });
        step(icons::kTag, labels ? "Убрать названия папок (L)" : "Показать названия папок (L)", true, [this] { toggle_labels(); });
        r.child(button(icons::kRefresh, "Обновить", Look::Quiet, [this] { rescan(); }));
        r.child(button(icons::kDrive, "Другая папка", Look::Quiet, [this] { show_start(); }));
        step(icons::kSettings, "Настройки", true, [this] { open_settings(); });
        c.child(r);
        return c;
    }

    // Где лежит файл, считая от папки, в которой мы сейчас.
    std::string place_of(dc::NodeId folder) const {
        const dc::NodeId here = city->town.root;
        if (folder == here) return "прямо в этой папке";
        const std::u16string path = tree().path(folder);
        if (!tree().inside(folder, here)) return dc::utf8(path);
        std::size_t skip = tree().path(here).size();
        while (skip < path.size() && (path[skip] == u'\\' || path[skip] == u'/')) ++skip;
        return dc::utf8(path.substr(skip));
    }

    // Правая кнопка на строке открывает меню этого файла или папки.
    void menu_on_right(Element& row, dc::NodeId id) {
        row.on_pointer_button([this, id](int button, int action, int, float, float) {
            if (button != kRight) return false;
            if (action == 0) open_menu({id, false});
            return true;
        });
    }

    // Файл или папка в списке. Щелчок ведёт к ним камеру.
    Element item_row(dc::NodeId id, float width, bool with_path, bool with_date = false) {
        const dc::Node& n = tree()[id];
        Element r = strip(10);
        r.w(px(width)).px(8).py(6).rounded(11).cursor(Cursor::Hand);
        if (selected == Target{id, false}) r.bg(rgba(kCyan, 40)).border(1, rgba(kCyan, 120));
        else on_hover(r, [](Style& s) { s.bg = rgba(0xA9B8FF, 34); });
        r.on_click([this, id] { go_to(id); });
        menu_on_right(r, id);
        Element names = div();
        const float text = width - 16 - 28 - 70 - 20;
        names.flex_col().gap(1).w(px(text));
        names.child(line(short_name(dc::utf8(tree().name(id)), 14, text), 14, kBright, text));
        if (with_path) {
            const std::string when = with_date ? dc::date(n.mtime) + "  ·  " : std::string();
            const float left = text - (when.empty() ? 0 : text_width(when, 12) + 2);
            names.child(line(when + path_tail(place_of(n.parent), 12, left), 12, kDim, text));
        }
        Element size = strong(n.cloud ? "в облаке" : dc::human(n.size), 13, kText);
        size.w(px(70)).text_align(TextAlign::End);
        r.child(badge(n.directory ? icons::kFolder : type_icon(n.type), 28, n.directory ? kDim : dc::type_color(n.type)));
        r.child(names).child(size);
        return r;
    }

    float list_height() const {
        const float above = (filters_open ? 3 * 46.0f : 0) + (list_open && query.empty() ? 34.0f : 0); // фильтры и второй ряд вкладок
        return std::max(120.0f, area.h - (help ? 784 : 316) - above);
    }

    Element search_card() {
        // Таблице папок нужны четыре столбца: в широком окне панель раздвигается.
        const bool table = query.empty() && list_open && tab == Tab::Folders;
        const float kInner = table && area.w > 1200 ? 440.0f : 360.0f;
        Element c = card();
        c.key("card1").absolute().top(16).right(16).px(14).py(14);
        field::InputProps p;
        p.name = field_name();
        p.value = query;
        p.placeholder = "Имя, *.mp4, > 1 ГБ (Ctrl+F)";
        p.width = kInner - (query.empty() ? 26 : 62) - 32;
        p.height = 38;
        p.size = 14;
        p.padding_x = 8;
        p.background = "none";
        p.border = 0;
        p.text_color = "#F1F4FF";
        p.placeholder_color = "#94A2CC";
        Element input = field::build(p);
        input.on_text_change([this](const std::string& s) { search(s); });
        input.on_enter([this] {
            enter_pressed = true; // результат мог ещё не прийти
            go_to_first();
        });
        input.on_escape([this] {
            clear_search();
            refresh();
        });
        Element top = strip(2);
        top.w(px(kInner)).h(px(40)).pl(12).rounded(12).bg(rgba(0x04061A, 150)).border(1, rgba(0xA9B8FF, 60));
        top.child(icon(icons::kSearch, 16, kCyan)).child(input);
        Element filter = small_button(icons::kFilter, [this] { toggle(filters_open); });
        if (filters_open) filter.bg(rgba(kCyan, 60));
        top.child(filter);
        if (!query.empty())
            top.child(small_button(icons::kClose, [this] {
                clear_search();
                refresh();
            }));
        c.child(top);
        if (filters_open) add_filters(c, kInner);

        // Подсказка по управлению высокая: в невысоком окне список уступает ей место.
        const bool open = (list_open || !query.empty()) && !(help && area.h < 930);
        if (open && query.empty()) c.child(tabs(kInner));
        Element head = strip();
        const float buttons = (query.empty() ? 36.0f : 0) + (can_save_table() ? 36.0f : 0);
        Element caption = label(wrapped(list_title(), 13, kInner - buttons - 4), 13, kDim);
        caption.w(px(kInner - buttons));
        head.child(caption);
        if (can_save_table())
            head.child(hinted(small_button(icons::kDownload, [this] { save_table(); }), "Сохранить таблицей (CSV)"));
        if (query.empty()) {
            Element side = div();
            side.w(px(28)).flex().justify_end();
            if (open && tab == Tab::Types && type_open >= 0)
                side.child(small_button(icons::kBack, [this] { show_tab(Tab::Types); }));
            else
                side.child(hinted(small_button(open ? icons::kChevronUp : icons::kChevronDown, [this] { hint.clear(), toggle(list_open); }), open ? "Свернуть список" : "Показать список"));
            head.child(side);
        }
        c.child(head);
        if (!open) return c;
        Element list = div();
        list.flex_col().gap(2).w(px(kInner));
        list.max_h(px(list_height()));
        list.scroll_enabled(true).scroll_key("list");
        list.scroll_options(ScrollOptions{.enabled = true, .mode = ScrollbarMode::Auto});
        const float row = kInner - 10;
        if (!query.empty()) add_items(list, found.best, row, false, int(picked));
        else if (tab == Tab::Folders) add_folders(list, row);
        else if (tab == Tab::Growth) add_growth(list, row);
        else if (tab == Tab::Big) add_items(list, city->town.largest, row);
        else if (tab == Tab::Old) add_old(list, row);
        else if (tab == Tab::Junk) add_junk(list, row);
        else if (tab == Tab::Tips) add_tips(list, row);
        else if (tab == Tab::Copies) add_copies(list, row);
        else add_types(list, row);
        c.child(list);
        return c;
    }

    Element tabs(float width) {
        const std::vector<std::pair<Tab, const char*>> rows[] = {
            {{Tab::Folders, "Папки"}, {Tab::Big, "Большие"}, {Tab::Old, "Старые"}, {Tab::Growth, "Рост"}},
            {{Tab::Tips, "Советы"}, {Tab::Types, "Типы"}, {Tab::Junk, "Кэш"}, {Tab::Copies, "Копии"}}};
        Element all = div();
        all.flex_col().gap(4);
        for (const auto& names : rows) {
            Element r = segments(width);
            for (const auto& [t, name] : names) r.child(segment(name, tab == t, [this, t = t] { show_tab(t); }));
            all.child(r);
        }
        return all;
    }

    // Готовые условия поиска. Щелчок дописывает их в поле, там же их можно поправить.
    void add_filters(Element& c, float width) {
        using Choice = std::pair<const char*, const char*>; // подпись и что попадёт в поле
        const std::pair<dc::Filter, std::vector<Choice>> rows[] = {
            {dc::Filter::Size, {{"> 100 МБ", "> 100 МБ"}, {"> 1 ГБ", "> 1 ГБ"}, {"> 10 ГБ", "> 10 ГБ"}}},
            {dc::Filter::Age, {{"Старше года", "старше года"}, {"Старше 3 лет", "старше 3 лет"}, {"Новее недели", "новее недели"}}},
            {dc::Filter::Type, {{"Видео", "тип:видео"}, {"Игры", "тип:игры"}, {"Архивы", "тип:архивы"}, {"Код", "тип:код"}, {"Фото", "тип:фото"}}}};
        const dc::Query now = dc::parse_query(dc::utf16(query), 0);
        for (const auto& [filter, choices] : rows) {
            Element r = segments(width);
            const std::string is = dc::utf8(now.text_of(filter));
            for (const auto& [name, text] : choices)
                r.child(segment(name, is == text, [this, filter = filter, text = std::string(text)] { set_filter(filter, text); }));
            c.child(r);
        }
    }

    std::string list_title() const {
        if (!query.empty()) {
            if (found_for.empty()) return "Ищу…";
            if (dc::parse_query(dc::utf16(query), 0).empty()) return "Допишите условие, например: > 1 ГБ, старше года, тип:видео";
            if (found.files + found.folders == 0) return "Ничего не нашлось";
            std::string title = dc::files_count(found.files) + ", " + dc::human(found.bytes);
            if (found.folders) title += "  ·  " + dc::folders_count(found.folders);
            if (found.files + found.folders > found.best.size())
                title += ". Показаны самые большие: " + std::to_string(found.best.size());
            return title;
        }
        const dc::Overview& view = city->town.overview;
        const auto amount = [](const dc::Found& f) { return dc::files_count(f.files) + ", " + dc::human(f.bytes); };
        switch (list_open ? tab : Tab::Big) {
        case Tab::Folders: return "Папки внутри, доля от " + dc::human(tree()[city->town.root].size);
        case Tab::Growth: {
            const dc::Growth& g = city->town.growth;
            if (!g.since) return "Что выросло";
            if (!g.known) return "Тогда этой папки не было или она не читалась";
            return "Было " + dc::human(g.before) + ", стало " + dc::human(g.now) + ": " + signed_size(std::int64_t(g.now) - std::int64_t(g.before));
        }
        case Tab::Big: return city->town.root == tree().root() ? "Самые большие файлы" : "Самые большие в этой папке";
        case Tab::Old: return amount(view.old[old_years]);
        case Tab::Junk: {
            std::uint64_t sum = 0;
            for (const dc::Junk& j : view.junk) sum += j.bytes;
            return sum ? "Кэш и временные файлы: " + dc::human(sum) : "Кэша и временных файлов здесь нет";
        }
        case Tab::Copies:
            if (copies_later.pending()) return "Сравниваю файлы…";
            if (!copies) return "Одинаковые файлы";
            if (copies->groups.empty()) return copies->finished ? "Одинаковых файлов нет" : "Поиск остановлен";
            return (copies->finished ? "Лишние копии занимают " : "Поиск остановлен. Пока нашлось лишнего ") + dc::human(copies->extra());
        case Tab::Tips:
            if (!room || room->total == 0) return "Где искать место";
            return "Свободно " + dc::human(room->free) + " из " + dc::human(room->total);
        case Tab::Types:
            if (type_open >= 0)
                return capital(dc::type_name(dc::FileType(type_open))) + ": " + amount(view.types[std::size_t(type_open)]);
            return "Что занимает место";
        }
        return {};
    }

    static std::string signed_size(std::int64_t delta) {
        if (delta == 0) return "без изменений";
        return (delta > 0 ? "+" : "−") + dc::human(std::uint64_t(delta > 0 ? delta : -delta));
    }

    // «видео» -> «Видео»
    static std::string capital(const std::string& s) {
        std::u16string w = dc::utf16(s);
        if (!w.empty() && w[0] >= u'а' && w[0] <= u'я') w[0] = char16_t(w[0] - 32);
        return dc::utf8(w);
    }

    void add_items(Element& list, const std::vector<dc::NodeId>& items, float width, bool dates = false, int marked = -1) {
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (tree()[items[i]].removed) continue;
            Element row = item_row(items[i], width, true, dates);
            if (int(i) == marked && ui->text_input_focused()) row.border(1, rgba(kViolet, 190)); // сюда ведёт Enter
            list.child(row);
        }
    }

    void add_text(Element& list, const std::string& s, float width, std::uint32_t color = kDim, float size = 12) {
        Element e = label(wrapped(s, size, width - 28), size, color);
        e.w(px(width - 12)).px(6);
        list.child(e);
    }

    // С чего начать, если место кончается. Суммы пересекаются, поэтому их не складываем.
    void add_tips(Element& list, float width) {
        const auto tip = [&](const char* svg, std::uint32_t color, const std::string& name, const std::string& amount,
                             const std::string& what, auto act) {
            const float words = width - 24 - 36 - 12;
            Element row = strip(12), column = div(), top = strip();
            row.w(px(width)).px(12).py(10).shrink(0).rounded(13).cursor(Cursor::Hand);
            row.bg(rgba(0xA9B8FF, 18)).border(1, rgba(0xA9B8FF, 26));
            on_hover(row, [](Style& s) {
                s.bg = rgba(0xA9B8FF, 48);
                s.border_color = rgba(kCyan, 170);
            });
            row.on_click(act);
            const float right = amount.empty() ? 0 : text_width(amount, 14) * 1.08f + 4;
            top.child(strong(name, 14, kBright).w(px(words - right - 8)).ellipsis());
            if (right > 0) top.child(strong(amount, 14, color).w(px(right)).text_align(TextAlign::End));
            column.flex_col().gap(3).w(px(words)).child(top);
            column.child(label(wrapped(what, 12, words - 4), 12, kDim).w(px(words)));
            list.child(row.child(badge(svg, 36, color)).child(column));
        };
        const dc::Overview& view = city->town.overview;
        if (room && room->total > 0) {
            const float used = float(1 - double(room->free) / double(room->total));
            const bool full = used > 0.9f;
            list.child(div().px(6).py(4).child(meter(width - 12, 8, used, rgb(full ? 0xFFB03A : kCyan), rgb(full ? 0xFF5E86 : kViolet))));
            if (full) add_text(list, "Места почти не осталось.", width, kWarn, 13);
        }
        if (room && room->bin > 0)
            tip(icons::kTrash, kCyan, "Корзина", dc::human(room->bin), "Это место освободится, когда вы её очистите. Нажмите, чтобы открыть.",
                [this] { city->disk->demo ? tell("Это выдуманный диск, корзины у него нет.") : open_trash(); });
        std::uint64_t cache = 0;
        for (const dc::Junk& j : view.junk)
            if (j.kind != dc::JunkKind::Bin) cache += j.bytes;
        if (cache > 0)
            tip(icons::kClean, kCyan, "Кэш и временные файлы", dc::human(cache), "Программы создадут их заново. У каждого вида написано, как его убрать.",
                [this] { show_tab(Tab::Junk); });
        const bool here = copies && copies->folder == city->town.root && copies->finished;
        if (!here || !copies->groups.empty())
            tip(icons::kCopy, kViolet, "Одинаковые файлы", here ? dc::human(copies->extra()) : "",
                here ? "Столько занимают лишние копии." : copies_later.pending() ? "Поиск ещё идёт." : "Ещё не искали: нужно прочитать файлы, это может быть долго.",
                [this] { show_tab(Tab::Copies); });
        if (view.old[0].files > 0)
            tip(icons::kArchive, 0xFFB03A, "Не менялись больше года", dc::human(view.old[0].bytes),
                dc::files_count(view.old[0].files) + ". Их можно перенести на другой диск.", [this] {
                    old_years = 0;
                    show_tab(Tab::Old);
                });
        const dc::Growth& g = city->town.growth;
        if (g.known && g.now > g.before)
            tip(icons::kUp, kPink, "Выросло с прошлого раза", signed_size(std::int64_t(g.now - g.before)), "Папки, в которых прибавилось больше всего.",
                [this] { show_tab(Tab::Growth); });
        add_text(list, "Одни и те же файлы могут попасть в несколько строк. Сама программа ничего не удаляет.", width);
    }

    void add_old(Element& list, float width) {
        Element years = segments(width);
        const char* names[] = {"1 год и дольше", "2 года", "5 лет"};
        for (std::size_t i = 0; i < dc::kOldYears.size(); ++i)
            years.child(segment(names[i], old_years == i, [this, i] {
                old_years = i;
                refresh();
            }));
        list.child(years);
        add_items(list, city->town.overview.old[old_years].best, width, true);
        add_text(list, "Смотрим на дату изменения: файл могли открывать и позже. Системные папки и игры пропущены.", width);
    }

    void add_junk(Element& list, float width) {
        constexpr std::size_t kRows = 6;
        const bool linux_paths = tree().name(tree().root()).starts_with(u'/');
        for (const dc::Junk& j : city->town.overview.junk) {
            Element head = strip();
            head.w(px(width)).px(6).py(4);
            Element size = strong(dc::human(j.bytes), 14, kBright), name = strong(dc::junk_title(j.kind), 14, kCyan);
            size.w(px(80)).text_align(TextAlign::End);
            head.child(name.w(px(width - 100)).ellipsis()).child(size);
            list.child(head);
            add_text(list, dc::junk_advice(j.kind, linux_paths), width);
            add_items(list, {j.best.begin(), j.best.begin() + std::ptrdiff_t(std::min(kRows, j.best.size()))}, width);
            if (j.places > kRows) add_text(list, "И ещё мест: " + dc::grouped(j.places - kRows), width);
            if (!sweepable(j).empty()) {
                Element r = strip();
                r.px(6).py(4).child(button(icons::kClean, "Очистить…", Look::Quiet, [this, kind = j.kind] {
                    for (const dc::Junk& now : city->town.overview.junk)
                        if (now.kind == kind) return ask_cleaning(now);
                }));
                list.child(r);
            }
        }
    }

    void add_copies(Element& list, float width) {
        constexpr std::size_t kGroups = 30, kRows = 6;
        const auto again = [&](const char* name) {
            Element r = strip();
            r.px(6).py(4).child(button(icons::kSearch, name, Look::Main, [this] { search_copies(); }));
            list.child(r);
        };
        if (copies_later.pending()) {
            const auto done = copies_progress->done.load(), total = copies_progress->total.load();
            const float share = total ? float(double(done) / double(total)) : 0, whole = width - 12;
            list.child(div().px(6).py(4).child(meter(whole, share)));
            add_text(list, total ? "Проверено " + dc::human(done) + " из " + dc::human(total) + ". Можно пока смотреть город."
                                 : "Отбираю файлы одного размера…", width);
            Element r = strip();
            r.px(6).py(4).child(button(icons::kClose, "Остановить", Look::Quiet, [this] { stop_copies(); }));
            list.child(r);
            return;
        }
        if (!copies) {
            add_text(list, "Программа откроет файлы от 1 МБ, у которых совпал размер, и сравнит их целиком. Она только читает и ничего "
                           "не удаляет. На большом диске это может занять много минут.", width);
            add_text(list, "Системные папки, игры и файлы, которые есть только в облаке, пропускаются.", width);
            return again("Найти в этой папке");
        }
        if (copies->folder != city->town.root) {
            add_text(list, "Искали в папке " + dc::utf8(tree().name(copies->folder)), width);
            again("Искать в этой папке");
        } else if (!copies->finished) {
            again("Искать заново");
        }
        if (copies->unread) add_text(list, "Не удалось прочитать: " + dc::files_count(copies->unread), width);
        if (!copies->groups.empty())
            add_text(list, "Файлы совпали полностью. Копии из папок программ лучше не трогать: они могут быть нужны.", width);
        for (std::size_t i = 0; i < std::min(kGroups, copies->groups.size()); ++i) {
            const dc::DuplicateGroup& g = copies->groups[i];
            Element head = strip();
            head.w(px(width)).px(6).py(4);
            head.child(strong("Одинаковых: " + std::to_string(g.copies.size()) + "  ·  лишнее " + dc::human(g.extra()), 13, kCyan));
            list.child(head);
            for (std::size_t k = 0; k < std::min(kRows, g.copies.size()); ++k)
                list.child(item_row(g.copies[k].node, width, true));
            if (g.copies.size() > kRows) add_text(list, "И ещё " + dc::files_count(g.copies.size() - kRows), width);
        }
        if (copies->groups.size() > kGroups)
            add_text(list, "Показаны первые " + std::to_string(kGroups) + " наборов из " + dc::grouped(copies->groups.size()) + ".", width);
    }

    void add_types(Element& list, float width) {
        const auto& types = city->town.overview.types;
        if (type_open >= 0) return add_items(list, types[std::size_t(type_open)].best, width);
        std::vector<int> order;
        for (int i = 0; i < dc::kFileTypeCount; ++i)
            if (types[std::size_t(i)].files) order.push_back(i);
        std::sort(order.begin(), order.end(), [&](int a, int b) { return types[std::size_t(a)].bytes > types[std::size_t(b)].bytes; });
        const double all = double(std::max<std::uint64_t>(1, tree()[city->town.root].size));
        for (const int i : order) {
            const dc::Found& f = types[std::size_t(i)];
            const float share = float(double(f.bytes) / all), inner = width - 12;
            const std::uint32_t color = dc::type_color(dc::FileType(i));
            Element row = strip(10), words = div(), top = strip();
            row.w(px(width)).px(8).py(8).rounded(11).cursor(Cursor::Hand);
            on_hover(row, [](Style& s) { s.bg = rgba(0xA9B8FF, 34); });
            row.on_click([this, i] {
                type_open = i;
                ui->set_scroll_offset("list", 0);
                refresh();
            });
            const float text = inner - 4 - 38 - 10;
            Element size = strong(dc::human(f.bytes) + "  ·  " + std::to_string(int(share * 100 + 0.5f)) + "%", 13, kText);
            size.w(px(136)).text_align(TextAlign::End);
            top.child(line(capital(dc::type_name(dc::FileType(i))), 14, kBright, text - 144)).child(size);
            words.flex_col().gap(5).w(px(text)).child(top);
            words.child(meter(text, 5, std::min(1.0f, share), rgba(color, 150), rgb(color)));
            words.child(label(dc::files_count(f.files), 12, kDim));
            list.child(row.child(badge(type_icon(dc::FileType(i)), 38, color)).child(words));
        }
    }

    void add_folders(Element& list, float width) {
        constexpr float kFiles = 66, kShare = 44, kSize = 72, kArrow = 22, kStep = 12;
        constexpr std::size_t kRows = 400; // больше за раз не показываем
        const float names = width - 16 - kFiles - kShare - kSize - kArrow;
        const auto cell = [](const std::string& s, float w, std::uint32_t color) {
            Element e = label(s, 12.5f, color);
            return Element(e.w(px(w)).text_align(TextAlign::End));
        };
        Element head = strip(0);
        head.w(px(width)).px(8).py(4);
        const auto column = [&](const char* name, float w, dc::FolderSort by, bool right) {
            Element e = folder_sort == by ? strong(std::string(name) + (by == dc::FolderSort::Name ? " ↑" : " ↓"), 12, kCyan) : label(name, 12, kDim);
            e.w(px(w)).cursor(Cursor::Hand);
            if (right) e.text_align(TextAlign::End);
            e.on_click([this, by] { sort_folders(by); });
            head.child(e);
        };
        column("Папка", names + kArrow, dc::FolderSort::Name, false);
        column("Файлы", kFiles, dc::FolderSort::Files, true);
        head.child(cell("Доля", kShare, kDim));
        column("Размер", kSize, dc::FolderSort::Size, true);
        list.child(head);

        const double all = double(std::max<std::uint64_t>(1, tree()[city->town.root].size));
        for (std::size_t i = 0; i < std::min(kRows, folder_list.size()); ++i) {
            using Kind = dc::FolderRow::Kind;
            const dc::FolderRow& f = folder_list[i];
            const bool folder = f.kind == Kind::Folder;
            const float share = float(double(f.size) / all);
            const float indent = std::min(8, f.depth) * kStep, text = names - indent - 6;
            Element row = strip(0), arrow = div(), line_box = strip(0);
            row.w(px(width)).px(8).h(px(30)).rounded(9);
            if (indent > 0) row.child(div().w(px(indent)).shrink(0));
            arrow.w(px(kArrow)).h(px(28)).flex().items_center().shrink(0);
            if (folder && f.folders) {
                arrow.child(icon(folders_open.contains(f.node) ? icons::kChevronDown : icons::kRight, 14, kCyan));
                arrow.cursor(Cursor::Hand).on_click([this, id = f.node] { toggle_folder(id); });
            }
            const std::string name = folder                 ? dc::utf8(tree().name(f.node))
                                     : f.kind == Kind::Files ? "Файлы прямо здесь"
                                                             : "Ещё " + (f.folders ? dc::folders_count(f.folders) : dc::files_count(f.files));
            char percent[16];
            std::snprintf(percent, sizeof percent, share >= 0.0995f ? "%.0f%%" : "%.1f%%", double(share) * 100);
            if (f.size && share < 0.0005f) std::snprintf(percent, sizeof percent, "<0.1%%");
            for (char& c : percent)
                if (c == '.') c = ',';
            Element title = div();
            title.flex_col().gap(3).w(px(text + 6));
            title.child(line(short_name(name, 13, text), 13, folder ? kBright : kDim, text));
            title.child(meter(text, 3, std::min(1.0f, share), rgba(kCyan, folder ? 150 : 60), rgba(kPink, folder ? 220 : 90)));
            line_box.h(px(30)).child(title).child(cell(dc::grouped(f.files), kFiles, kDim)).child(cell(percent, kShare, kDim));
            line_box.child(cell(dc::human(f.size), kSize, kText));
            if (folder) {
                if (selected == Target{f.node, false}) row.bg(rgba(kCyan, 40));
                else on_hover(row, [](Style& s) { s.bg = rgba(0xA9B8FF, 34); });
                line_box.cursor(Cursor::Hand).on_click([this, id = f.node] { go_to(id); });
                menu_on_right(line_box, f.node);
            }
            list.child(row.child(arrow).child(line_box));
        }
        if (folder_list.size() > kRows) add_text(list, "Раскрыто слишком много: остальные строки не показаны.", width);
    }

    void add_growth(Element& list, float width) {
        const dc::Growth& g = city->town.growth;
        const auto& scans = city->disk->scans;
        if (scans.size() > 1) {
            Element when = segments(width);
            for (const std::int64_t t : scans)
                when.child(segment(dc::moment(t), g.since == t, [this, t] { compare_with(t); }));
            list.child(when);
        }
        const auto rows = [&](const char* title, const std::vector<dc::Change>& changes, std::uint32_t color) {
            bool first = true;
            for (const dc::Change& change : changes) {
                const dc::Node& n = tree()[change.node];
                if (n.removed) continue;
                if (std::exchange(first, false)) {
                    Element head = strong(title, 13, color);
                    list.child(head.px(8).py(4));
                }
                const float text = width - 16 - 28 - 84 - 20;
                const bool gone = !change.gone.empty(), here = change.node == city->town.root;
                Element row = strip(10), names = div();
                row.w(px(width)).px(8).py(6).rounded(11);
                if (!here || gone) {
                    row.cursor(Cursor::Hand).on_click([this, id = change.node, here] { here ? fly(home) : go_to(id); });
                    on_hover(row, [](Style& s) { s.bg = rgba(0xA9B8FF, 34); });
                }
                if (!here && !gone) menu_on_right(row, change.node);
                const std::string name = gone ? dc::utf8(change.gone) : here ? "Файлы и мелкие папки здесь" : dc::utf8(tree().name(change.node));
                const std::string note = gone ? "папки больше нет  ·  " : change.fresh ? "новая  ·  " : "";
                const std::string place = place_of(gone ? change.node : here ? change.node : n.parent);
                names.flex_col().gap(1).w(px(text));
                names.child(line(short_name(name, 14, text), 14, kBright, text));
                names.child(line(note + path_tail(place, 12, text - (note.empty() ? 0 : text_width(note, 12) + 2)), 12, kDim, text));
                Element size = strong(signed_size(change.delta), 13, color);
                size.w(px(84)).text_align(TextAlign::End);
                list.child(row.child(badge(icons::kFolder, 28, color)).child(names).child(size));
            }
        };
        if (g.known) {
            rows("Стало больше", g.grew, kWarn);
            rows("Стало меньше", g.shrank, kGood);
            if (g.grew.empty() && g.shrank.empty()) add_text(list, "Заметных изменений нет.", width);
        }
        add_text(list, g.since ? "Сравниваем с " + dc::moment(g.since) + ". Размеры папок хранятся только на этом компьютере."
                               : "Это место программа видит впервые. Она запомнила размеры папок на этом компьютере и покажет, что выросло, "
                                 "когда вы просканируете его снова.", width);
    }

    void toggle(bool& what) {
        what = !what;
        refresh();
    }

    // Когда панели спрятаны, остаётся только способ их вернуть.
    Element panels_pill() {
        Element c = card();
        c.key("card2").absolute().bottom(16).right(16).px(6).py(6);
        c.child(button(icons::kEye, "Показать панели (Tab)", Look::Quiet, [this] { toggle(panels); }));
        return c;
    }

    Element legend() {
        Element c = card();
        c.key("card2").absolute().bottom(16).right(16).gap(8).px(16).py(10);
        Element types = strip(14);
        // В узком окне цвета не помещаются рядом с карточкой файла.
        const bool room = help || !selected || area.w > 1100;
        const auto item = [&](const std::string& name, std::uint32_t color) {
            Element e = strip(6), dot = div();
            dot.w(px(9)).h(px(9)).shrink(0).rounded(3).bg(rgb(color)).shadow(8, 0, rgba(color, 170));
            types.child(e.child(dot).child(label(name, 12, kText)));
        };
        if (!room) {
        } else if (glowing()) {
            item(query.empty() ? "файлы из списка справа" : "найденное", dc::kFoundColor);
            item("остальное", dc::kDimColor);
        } else if (colors == Colors::Type) {
            for (int i = 0; i < dc::kFileTypeCount; ++i) {
                const auto type = dc::FileType((i + 1) % dc::kFileTypeCount); // «прочее» последним
                item(dc::type_name(type), dc::type_color(type));
            }
        } else if (colors == Colors::Age) {
            const char* names[] = {"до месяца", "до года", "до 3 лет", "старше"};
            for (std::size_t i = 0; i < 4; ++i) item(names[i], dc::kAgeColors[i]);
        } else if (!city->town.growth.known) {
            types.child(label("Сравнить пока не с чем: нужно второе сканирование", 12, kText));
        } else {
            item("выросло", dc::kGrewColor);
            item("новое", dc::kNewColor);
            item("уменьшилось", dc::kShrankColor);
            item("без перемен", dc::kPlainColor);
        }
        types.child(button(icons::kKeyboard, help ? "Скрыть (F1)" : "Управление", Look::Quiet, [this] { toggle(help); }));
        if (help) {
            const std::pair<std::vector<const char*>, const char*> rows[] = {
                {{"Щелчок"}, "выбрать здание или район"},
                {{"Двойной щелчок"}, "войти в папку, подлететь к файлу"},
                {{"Левая кнопка"}, "тянуть город"},
                {{"Правая кнопка"}, "вращать, а щелчок открывает меню"},
                {{"Колесо"}, "ближе и дальше"},
                {{"W", "A", "S", "D", "Q", "E"}, "движение и поворот, с Shift быстрее"},
                {{"Home"}, "общий вид"},
                {{"Backspace"}, "на папку выше"},
                {{"Alt", "←", "→"}, "назад и вперёд по папкам"},
                {{"L"}, "названия папок над городом"},
                {{"C"}, "что означает цвет зданий"},
                {{"Ctrl", "F5"}, "обновить только эту папку"},
                {{"Tab"}, "спрятать или вернуть панели"},
            };
            c.child(strong("Управление", 15, kBright));
            for (const auto& [keys, does] : rows) {
                Element row = strip(0), caps = strip(3);
                caps.w(px(176));
                for (const char* k : keys) caps.child(keycap(k));
                c.child(row.child(caps).child(label(does, 13, kText)));
            }
            if (colors == Colors::Type && !glowing()) c.child(label("Чем свежее файл, тем ярче здание.", 13, kDim));
            Element meter = label(status, 12, kDim);
            meter.key("status").w(px(400));
            c.child(meter);
        }
        Element by = strip(10), modes = segments(marks.empty() ? 252.0f : 350.0f);
        const std::pair<Colors, const char*> all[] = {{Colors::Type, "Тип"}, {Colors::Age, "Возраст"}, {Colors::Growth, "Рост"}};
        for (const auto& [mode, name] : all) modes.child(segment(name, !glowing() && colors == mode, [this, mode = mode] { show_colors(mode); }));
        if (!marks.empty()) modes.child(segment(query.empty() ? "Список" : "Найденное", glowing(), [this] { show_marks(); }));
        c.child(by.child(label("Цвет зданий", 12, kDim)).child(modes));
        c.child(types);
        return c;
    }

    struct Facts {
        std::string title, line;
    };
    Facts facts(Target t) const {
        Facts f;
        if (!t) return f;
        const dc::Node& n = tree()[t.node];
        if (t.group) {
            std::uint64_t size = 0, files = 0;
            const dc::City& c = model().city;
            for (std::uint32_t k = 0; k < n.child_count; ++k) {
                const dc::Node& child = tree()[n.first_child + k];
                if (child.scanned_size >= c.group_below) continue;
                size += child.size;
                files += child.file_count;
            }
            f.title = "Ещё " + dc::files_count(files);
            f.line = dc::human(size) + "  ·  мелкие файлы, показаны вместе";
        } else if (n.directory) {
            f.title = (t.node == tree().root() ? "" : "Папка ") + dc::utf8(tree().name(t.node));
            f.line = dc::human(n.size) + "  ·  " + dc::files_count(n.file_count);
        } else {
            f.title = dc::utf8(tree().name(t.node));
            f.line = (n.cloud ? "только в облаке" : dc::human(n.size)) + "  ·  " + dc::type_of_file(n.type);
            if (const std::string when = dc::date(n.mtime); !when.empty()) f.line += "  ·  изменён " + when;
        }
        return f;
    }

    Element tooltip() {
        const Facts f = facts(target_of(hovered));
        Element c = card();
        c.absolute().gap(3).px(13).py(9).rounded(12).max_w(px(420));
        c.ignore_pointer().index(2); // свой слой: иначе буквы панелей видны поверх подсказки
        // У края окна подсказка переходит на другую сторону от курсора.
        if (mouse_x > area.w - 440) c.right(area.w - mouse_x + 14);
        else c.left(mouse_x + 16);
        if (mouse_y > area.h - 90) c.bottom(area.h - mouse_y + 10);
        else c.top(mouse_y + 18);
        c.child(strong(short_name(f.title, 14, 370), 14, kBright)).child(label(f.line, 13, kDim));
        return c;
    }

    Element selection_card() {
        constexpr float kInner = 452;
        const Facts f = facts(selected);
        const dc::Node& n = tree()[selected.node];
        const bool folder = selected.group || n.directory;
        Element c = card();
        c.w(px(kInner + 34)).gap(12);
        Element top = strip(12), words = div(), name = strong(short_name(f.title, 16, 335), 16, kBright);
        words.flex_col().gap(2).w(px(kInner - 44 - 28 - 24));
        words.child(name.w(px(356)).ellipsis()).child(line(f.line, 13, kText, 356));
        top.items_start();
        top.child(badge(selected.group ? icons::kBuildings : folder ? icons::kFolder : type_icon(n.type), 44,
                        folder ? kCyan : dc::type_color(n.type)));
        c.child(top.child(words).child(small_button(icons::kClose, [this] { select({}); })));
        Element path = label(wrapped(dc::utf8(tree().path(selected.node)), 13, kInner - 28, 6), 13, kDim), box = div();
        path.w(px(kInner - 24));
        c.child(box.w(px(kInner)).px(12).py(9).rounded(11).bg(rgba(0x04061A, 130)).child(path));
        const bool own = selected.group || model().locate(tree(), selected.node).own;
        if (!own && !n.directory && n.size > 0)
            c.child(label("Мелкий файл: стоит внутри здания «Ещё N файлов».", 12, kDim));
        if (selected_copies)
            c.child(label("Точно такой же файл лежит ещё в других местах: " + dc::grouped(selected_copies), 12, kCyan));
        if (!group_items.empty()) {
            Element items = div();
            items.flex_col().gap(1);
            for (const dc::NodeId id : group_items) items.child(item_row(id, kInner, false));
            c.child(items);
        }
        Element r = strip();
        r.w(px(kInner));
        if (folder && selected.node != city->town.root)
            r.child(button(icons::kEnter, "Войти", Look::Main, [this] { enter(selected.node); }));
        if (!folder && n.parent != city->town.root)
            r.child(button(icons::kEnter, "В папку", Look::Quiet, [this] { enter(tree()[selected.node].parent, selected.node); }));
        if (folder && selected_box != dc::kNoBox) // к файлу ведёт двойной щелчок
            r.child(button(icons::kFly, "Подлететь", Look::Quiet, [this] { fly_to(selected_box); }));
        if (!city->disk->demo)
            r.child(button(icons::kExplorer, dc::platform::show_in_folder_label(), Look::Quiet, [this] { show_in_folder(selected.node); }));
        if (!folder && can_remove())
            r.child(spacer()).child(button(icons::kTrash, "В корзину", Look::Danger, [this] { ask_removal(); }));
        c.child(r);
        return c;
    }

    // Сообщение со значком и строкой кнопок под ним.
    Element message_card(const char* svg, const std::string& text, Element&& buttons) {
        Element c = card(), row = strip(12);
        c.w(px(486)).gap(12);
        Element words = label(wrapped(text, 14, 378), 14, kBright);
        c.child(row.child(badge(svg, 36, kCyan)).child(words.w(px(384)))).child(std::move(buttons));
        return c;
    }

    Element notice_card() {
        Element r = strip();
        if (notice_bin && dc::platform::can_trash())
            r.child(button(icons::kTrash, "Открыть корзину", Look::Quiet, [this] { open_trash(); }));
        r.child(button(icons::kClose, "Закрыть", Look::Quiet, [this] {
            notice.clear();
            refresh();
        }));
        return message_card(icons::kInfo, notice, std::move(r));
    }

    // Окно вопроса: плотный фон, чтобы город не мешал читать.
    Element dialog(const char* svg, std::uint32_t color, const std::string& name, float inner) {
        Element c = card(), top = strip(14);
        c.w(px(inner + 50)).gap(14).px(24).py(22);
        c.bg_gradient(rgb(0x131736), rgb(0x0B0E24), 90);
        c.shadow(48, 18, rgba(0x000000, 170));
        c.child(top.child(badge(svg, 44, color)).child(title(name, 17)));
        return c;
    }

    // Кнопки вопроса стоят справа, главная последней.
    static Element answers(float inner) {
        Element r = strip(10);
        return r.w(px(inner)).justify_end().pt(2);
    }

    Element removal_card() {
        using Step = Removal::Step;
        constexpr float kInner = 512;
        const dc::TrashCheck& k = removal->check;
        const bool refused = removal->step == Step::Refused;
        Element c = refused ? dialog(icons::kWarning, kWarn, "Файл не удалён", kInner)
                            : dialog(icons::kTrash, 0xFF7A9A, "Переместить файл в корзину?", kInner);
        // Путь целиком: человек должен видеть, что именно удаляет.
        Element path = label(wrapped(dc::utf8(k.path), 14, kInner - 40), 14, kBright), box = div();
        path.w(px(kInner - 36));
        box.px(12).py(10).rounded(11).bg(rgba(0x04061A, 150)).border(1, rgba(0xA9B8FF, 30));
        box.flex_col().w(px(kInner)).max_h(px(180)).scroll_enabled(true).scroll_key("removal path");
        box.scroll_options(ScrollOptions{.enabled = true, .mode = ScrollbarMode::Auto});
        box.child(path);
        c.child(box);
        const auto paragraph = [&](const std::string& s, std::uint32_t color) {
            Element e = label(wrapped(s, 14, kInner - 4), 14, color);
            e.w(px(kInner));
            c.child(e);
        };
        Element r = answers(kInner);
        switch (removal->step) {
        case Step::Checking:
            paragraph("Проверяю файл…", kDim);
            r.child(button(nullptr, "Отмена (Esc)", Look::Quiet, [this] { close_removal(); }));
            break;
        case Step::Ask: {
            std::string facts = dc::human(k.size);
            if (k.size >= 1024) facts += " (" + dc::grouped(k.size) + " Б)";
            if (const std::string when = dc::date(k.mtime); !when.empty()) facts += "  ·  изменён " + when;
            c.child(strong(facts, 15, kBright));
            if (city->disk->demo) paragraph("Это выдуманный файл: он исчезнет только из города.", kDim);
            else paragraph("Файл можно будет вернуть из корзины. Место освободится, когда вы её очистите.", kDim);
            if (!removal->twin.empty())
                paragraph("Останется такая же копия: " + dc::utf8(removal->twin), kText);
            else if (removal->copied)
                paragraph("Других копий этого файла больше нет на месте, или они изменились. Возможно, это последняя.", kWarn);
            if (k.synced)
                paragraph("Файл лежит в облачной папке, например OneDrive. Он исчезнет из облака и на других "
                          "ваших устройствах.", kWarn);
            r.child(button(nullptr, "Отмена (Esc)", Look::Quiet, [this] { close_removal(); }));
            r.child(button(icons::kTrash, "В корзину", Look::Danger, [this] { confirm_removal(); }));
            break;
        }
        case Step::Moving: paragraph("Перемещаю в корзину…", kDim); break;
        case Step::Refused:
            paragraph(removal->why, kWarn);
            if (!city->disk->demo)
                r.child(button(icons::kExplorer, dc::platform::show_in_folder_label(), Look::Quiet, [this] { show_in_folder(removal->node); }));
            r.child(button(icons::kCheck, "Понятно (Esc)", Look::Main, [this] { close_removal(); }));
            break;
        }
        c.child(r);
        return c;
    }

    Element cleaning_card() {
        constexpr float kInner = 512;
        const Cleaning& k = *cleaning;
        const bool linux_paths = tree().name(tree().root()).starts_with(u'/');
        Element c = dialog(icons::kClean, kCyan, k.progress ? "Перемещаю в корзину…" : "Убрать всё это в корзину?", kInner);
        const auto paragraph = [&](const std::string& s, std::uint32_t color) {
            Element e = label(wrapped(s, 14, kInner - 4), 14, color);
            e.w(px(kInner));
            c.child(e);
        };
        c.child(strong(std::string(dc::junk_title(k.kind)) + "  ·  " + dc::human(k.bytes), 15, kBright));
        Element r = answers(kInner);
        if (k.progress) {
            const float share = float(std::min(1.0, double(k.progress->bytes.load()) / double(std::max<std::uint64_t>(1, k.bytes))));
            c.child(meter(kInner, 8, share, rgb(kCyan), rgb(kPink)));
            paragraph("Уже в корзине: " + dc::human(k.progress->bytes.load()), kDim);
            r.child(button(nullptr, k.progress->stop ? "Останавливаю…" : "Остановить (Esc)", Look::Quiet, [this] { stop_cleaning(); }));
            c.child(r);
            return c;
        }
        // Все места целиком: человек должен видеть, что именно убирает.
        Element list = div();
        list.flex_col().gap(8).w(px(kInner)).max_h(px(std::max(80.0f, std::min(260.0f, area.h - 450))));
        list.scroll_enabled(true).scroll_key("cleaning");
        list.scroll_options(ScrollOptions{.enabled = true, .mode = ScrollbarMode::Auto});
        for (const dc::NodeId id : k.places) {
            Element row = strip();
            row.w(px(kInner - 12));
            Element path = label(wrapped(dc::utf8(tree().path(id)), 13, kInner - 112), 13, kText);
            path.w(px(kInner - 104));
            Element size = label(dc::human(tree()[id].size), 13, kText);
            size.w(px(80)).text_align(TextAlign::End);
            list.child(row.child(path).child(size));
        }
        c.child(list);
        if (city->disk->demo) paragraph("Это выдуманные файлы: они исчезнут только из города.", kDim);
        else paragraph(k.kind == dc::JunkKind::Temp
                           ? "Уйдёт содержимое папок, а сами папки останутся. Занятые файлы и файлы моложе суток не тронем."
                           : "Уйдёт содержимое папок, а сами папки останутся. Сначала закройте программы, чей это кэш: занятые файлы не тронем.", kDim);
        paragraph("Место освободится, когда вы очистите корзину. До этого всё можно вернуть.", kDim);
        if (k.kind == dc::JunkKind::Packages || k.kind == dc::JunkKind::Apps || k.kind == dc::JunkKind::Launchers)
            paragraph(dc::junk_advice(k.kind, linux_paths), kWarn);
        r.child(button(nullptr, "Отмена (Esc)", Look::Quiet, [this] { stop_cleaning(); }));
        r.child(button(icons::kTrash, "В корзину", Look::Danger, [this] { start_cleaning(); }));
        c.child(r);
        return c;
    }

    std::string update_text() const {
        const std::string version = "Версия " + updating.update.info.version;
        switch (updating.step) {
        case Updating::Step::Idle: return "Обновления ещё не искали.";
        case Updating::Step::Checking: return "Ищу обновление…";
        case Updating::Step::Downloading: return version + " скачивается…";
        case Updating::Step::Latest: return "Это последняя версия.";
        case Updating::Step::Failed: return "Не удалось обновить: " + updating.problem + ".";
        case Updating::Step::Ready: break;
        }
        if (!updating.problem.empty()) return updating.problem;
        if (tried_already()) return version + " в прошлый раз не установилась. Можно попробовать ещё раз.";
        if (settings.auto_update) return version + " скачана и установится, когда вы закроете программу.";
        return version + " скачана.";
    }

    Element update_card() {
        const bool waiting = update_waiting();
        Element r = strip();
        if (waiting) r.child(button(icons::kDownload, "Обновить сейчас", Look::Main, [this] { update_now(); }));
        r.child(button(nullptr, waiting ? "Позже" : "Закрыть", Look::Quiet, [this, waiting] {
            (waiting ? updating.hidden : just_updated) = waiting;
            refresh();
        }));
        return message_card(waiting ? icons::kDownload : icons::kCheck,
                            waiting ? update_text() : "DiskCity обновлён до версии " DISKCITY_VERSION ".", std::move(r));
    }

    // Папки, в которые не заходим. Крестик возвращает папку.
    void add_skipped(Element& c, float width) {
        if (settings.skip.empty()) {
            c.child(label(wrapped("Чтобы не сканировать папку, выберите это в её меню по правой кнопке мыши.", 13, width - 4), 13, kDim).w(px(width)));
            return;
        }
        c.child(strong("Не сканируются", 14, kBright));
        Element list = div();
        list.flex_col().gap(2).w(px(width)).max_h(px(132)).scroll_enabled(true).scroll_key("skipped");
        list.scroll_options(ScrollOptions{.enabled = true, .mode = ScrollbarMode::Auto});
        for (std::size_t i = 0; i < settings.skip.size(); ++i) {
            Element row = strip(8);
            row.w(px(width - 12)).px(10).h(px(32)).rounded(9).bg(rgba(0xA9B8FF, 18));
            row.child(line(path_tail(settings.skip[i], 13, width - 80), 13, kText, width - 80)).child(spacer());
            row.child(small_button(icons::kClose, [this, i] { unskip_folder(i); }));
            list.child(row);
        }
        c.child(list);
    }

    Element settings_card() {
        constexpr float kInner = 480;
        Element c = dialog(icons::kSettings, kCyan, "Настройки", kInner);
        const auto paragraph = [&](const std::string& s, std::uint32_t color) {
            Element e = label(wrapped(s, 13, kInner - 4), 13, color);
            e.w(px(kInner));
            c.child(e);
        };
        Element r = answers(kInner);
        r.child(button(icons::kGlobe, "Страница релизов", Look::Quiet, [this] {
            if (shell_later.pending()) return;
            shell_later = dc::Later<bool>::run([] { return dc::platform::open_releases(); });
            poll();
        }));
        if (dc::platform::installed()) {
            c.child(label("Версия " DISKCITY_VERSION, 14, kText));
            c.child(switch_row("Обновлять автоматически", settings.auto_update, kInner, [this] { set_auto_update(!settings.auto_update); }));
            paragraph("Программа сама скачивает новую версию с GitHub и ставит её, когда вы закрываете окно. "
                      "О вас и ваших файлах она ничего не отправляет. Если выключить, в сеть она не ходит.", kDim);
            paragraph(update_text(), updating.step == Updating::Step::Failed ? kWarn : kText);
            c.child(switch_row("Пункт в меню Проводника", settings.explorer_menu, kInner, [this] { set_explorer_menu(!settings.explorer_menu); }));
            paragraph("Правый щелчок по папке или диску, «Сканировать в DiskCity». В Windows 11 пункт спрятан за «Показать дополнительные параметры».", kDim);
            add_skipped(c, kInner);
            r.child(button(nullptr, "Закрыть (Esc)", Look::Quiet, [this] { close_settings(); }));
            if (updating.step == Updating::Step::Ready)
                r.child(button(icons::kDownload, "Обновить сейчас", Look::Main, [this] { update_now(); }));
            else if (!find_later.pending() && !download_later.pending())
                r.child(button(icons::kRefresh, "Проверить", Look::Main, [this] { check_updates(); }));
            c.child(r);
            return c;
        }
        c.child(label("Версия " DISKCITY_VERSION ", без установки", 14, kText));
        add_skipped(c, kInner);
        paragraph("Эта копия сама не обновляется и в сеть не ходит. Новую версию можно скачать на странице релизов. "
                  "В Windows там же есть установщик: с ним программа обновляется сама.", kDim);
        c.child(r.child(button(nullptr, "Закрыть (Esc)", Look::Main, [this] { close_settings(); })));
        return c;
    }

    // Затемняет город и не пропускает к нему мышь.
    Element modal_layer(Element&& content) {
        Element layer = centered(std::move(content));
        layer.index(2).bg(rgba(0x05060F, 165)).ignore_drag().cursor(Cursor::Arrow);
        layer.on_click([] {}).on_hover_move([](float, float) {}).on_wheel([](float, float) { return false; });
        return layer;
    }

    bool key(int code, bool ctrl, bool alt) {
        if (menu) {
            close_menu();
            if (code != kDelete) return true;
        }
        if (removal) {
            if (code == kEscape) close_removal();
            return code != kEscape || removal.has_value();
        }
        if (cleaning) return code == kEscape ? (stop_cleaning(), true) : true;
        if (settings_open) return code == kEscape ? (close_settings(), true) : true;
        if (screen == Screen::Loading && code == kEscape) return cancel_loading(), true;
        if (screen == Screen::Start && code == kEscape && city) return back_to_city(), true;
        if (screen != Screen::City) return false;
        if (ctrl && code == 'F') panels = true, help = false, refresh();
        if (ctrl && code == 'F') return ui->focus_edit(field_name()), true;
        if (ctrl && code == kF5) return rescan_folder(city->town.root), true;
        if (alt && code == kLeftKey) return go_back(), true;
        if (alt && code == kRightKey) return go_forward(), true;
        if (typing() && !query.empty() && (code == kUp || code == kDown)) return pick_row(code == kDown ? 1 : -1), true;
        if (ctrl || alt || (typing() && code != kF1)) return false; // Esc в поле ловит on_escape
        switch (code) {
        case kEscape:
            if (selected) select({});
            else if (!query.empty()) clear_search(), refresh();
            else return false;
            return true;
        case kTab: toggle(panels); return true;
        case kF1: panels = true, toggle(help); return true;
        case kHome: fly(home); return true;
        case kBackspace: go_up(); return true;
        case kDelete: ask_removal(); return true;
        case 'L': toggle_labels(); return true;
        case 'C': next_colors(); return true;
        case kF5: rescan(); return true;
        default: break;
        }
        if (std::find(std::begin(kMoveKeys), std::end(kMoveKeys), code) == std::end(kMoveKeys)) return false;
        // Дальше tick() сам смотрит, какие клавиши ещё зажаты.
        if (!dc::platform::held_moves()) return false;
        take_control();
        wake();
        return true;
    }

    // Шрифты, значок и заголовок окна. Без папки assets всё работает, только проще на вид.
    void dress_up() {
        const std::string folder = dc::platform::app_folder() + "assets/";
        for (const char* font : {"Unbounded-SemiBold.ttf", "Inter-SemiBold.ttf"})
            if (!txt::api::load_font_file(folder + font)) std::fprintf(stderr, "assets: no %s\n", font);
        std::string problem;
        if (desktop::load_png_bitmap_file(folder + "logo.png", logo, &problem)) {
#if !defined(_WIN32) // в Windows значок берётся из самой программы
            desktop::AppIcon icon;
            for (const int size : {32, 64, 128})
                if (auto small = desktop::resize_icon_bitmap(logo, size); small.valid()) icon.bitmaps.push_back(std::move(small));
            ui->set_window_icon(icon);
#endif
        } else {
            std::fprintf(stderr, "assets: %s\n", problem.c_str());
        }
        dc::platform::style_window();
    }

    Element build(Ui& host) {
        if (!ui) {
            ui = &host;
            host.add_global_key_handler([this](const GlobalKeyEvent& e) {
                return KeyResult{.handled = (e.pressed() || (typing() && e.repeat())) && key(e.key, e.ctrl(), e.alt())};
            });
            dress_up();
            if (options.smoke_seconds <= 0) settings = dc::platform::load_settings();
            colors = Colors(settings.colors);
            labels = settings.labels;
            start_updates();
            if (options.demo_files) open(std::make_unique<dc::Loader>(options.demo_files));
            else if (!options.path.empty()) open(std::make_unique<dc::Loader>(options.path, skipped_paths()));
            else show_start();
        }
        surface->set_scale(host.scale());

        Element world = div();
        world.key("city").absolute().top(0).left(0).size_full();
        world.custom_paint(surface);
        world.cursor(Cursor::Arrow);
        world.on_layout([this](Rect r) {
            const bool resized = r.w != area.w || r.h != area.h;
            area = r;
            // Высота списка и место для подписей зависят от окна.
            if (resized) ui->schedule_after(0.0f, [this] { refresh(); });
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
            move_tags();
        });
        if (screen == Screen::City && labels && !cleaning && !settings_open) add_tags(root);
        if (cleaning && screen == Screen::City) {
            root.child(modal_layer(cleaning_card()));
            return root;
        }
        if (settings_open) {
            // Остальные панели прячем: BambouI рисует их буквы поверх карточки.
            root.child(modal_layer(settings_card()));
            return root;
        }
        if (screen == Screen::Start) root.child(start_page(start_card()));
        if (screen == Screen::Loading) root.child(start_page(loading_card()));
        if (screen == Screen::City) {
            if (panels) {
                root.child(summary_card().index(1));
                if (!help || area.h >= 800) root.child(search_card().index(1)); // в низком окне справка занимает его место
                root.child(legend().index(1));
            }
            else root.child(panels_pill().index(1));
            Element corner = div(); // сообщение, под ним карточка
            corner.key("card3").absolute().bottom(16).left(16).flex_col().gap(10).index(1);
            if (just_updated || update_waiting()) corner.child(update_card());
            if (!notice.empty()) corner.child(notice_card());
            if (selected && panels) corner.child(selection_card());
            root.child(corner);
            if (hovered != dc::kNoBox && !modal()) root.child(tooltip());
            if (removal) root.child(modal_layer(removal_card()));
            if (menu && selected) root.child(menu_layer());
            if (!hint.empty() && !modal()) root.child(hint_card());
        } else if (just_updated || update_waiting()) {
            Element corner = div();
            corner.absolute().bottom(16).left(16).child(update_card());
            root.child(corner);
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
        else if (args[i] == u"--updated") o.updated = true;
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
    if (!options.updated && dc::platform::being_updated()) return 0; // откроет установщик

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
    window.size_limits = {1000, 640, 0, 0}; // меньше панели налезают друг на друга
    const int code = App::run(window, Theme::dark(), [&view](Ui& ui) { return view.build(ui); });
    surface->set_repaint_callback({});
    if (code != 0) {
        dc::platform::show_error(
            "Не удалось открыть окно или подключиться к видеокарте.\n"
            "Подробности в журнале: " + dc::platform::log_place());
        return code;
    }
    view.finish_update();
    return view.exit_code;
}
