// Модель города, выбор мышью и упрощение вдали на большом выдуманном диске.
#include "../app/demo.hpp"
#include "check.hpp"

#include <diskcity/city_model.hpp>
#include <diskcity/lod.hpp>
#include <diskcity/search.hpp>
#include <diskcity/text.hpp>

#include <chrono>
#include <cstdio>
#include <random>

using namespace diskcity;

static double ms_since(std::chrono::steady_clock::time_point t) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
}

// Проверка в лоб, без дерева.
static std::uint32_t brute_hit(const std::vector<Box>& boxes, std::size_t count, const Ray& r, float& best) {
    std::uint32_t found = kNoBox;
    best = 1e30f;
    for (std::uint32_t i = 0; i < count; ++i) {
        const Box& b = boxes[i];
        const float lo[3] = {b.x - b.width / 2, b.base, b.z - b.depth / 2};
        const float hi[3] = {b.x + b.width / 2, b.base + b.height, b.z + b.depth / 2};
        const float o[3] = {r.origin.x, r.origin.y, r.origin.z}, d[3] = {r.dir.x, r.dir.y, r.dir.z};
        float a = 0, z = 1e30f;
        for (int k = 0; k < 3; ++k) {
            const float p = (lo[k] - o[k]) / d[k], q = (hi[k] - o[k]) / d[k];
            a = std::max(a, std::min(p, q));
            z = std::min(z, std::max(p, q));
        }
        if (a <= z && a < best) best = a, found = i;
    }
    return found;
}

// Раскраска по возрасту и по росту.
void paints() {
    constexpr std::int64_t kNow = 1800000000, kDay = 86400;
    constexpr std::uint64_t kMB = 1 << 20;
    Tree t(u"C:\\");
    const Entry top[] = {{.name = u"Выросла", .directory = true}, {.name = u"Новая", .directory = true},
                         {.name = u"Прежняя", .directory = true}, {.name = u"root.bin", .size = 90 * kMB, .mtime = kNow}};
    const NodeId a = t.add_children(0, top);
    const Entry grew[] = {{.name = u"old", .size = 100 * kMB, .mtime = kNow - 2000 * kDay}, {.name = u"new", .size = 200 * kMB, .mtime = kNow - kDay},
                          {.name = u"внутри", .directory = true}};
    const NodeId g = t.add_children(a, grew);
    const Entry inner[] = {{.name = u"x", .size = 150 * kMB, .mtime = kNow - 100 * kDay}};
    const NodeId x = t.add_children(g + 2, inner);
    const Entry fresh[] = {{.name = u"папка", .directory = true}, {.name = u"y", .size = 70 * kMB}};
    const NodeId f = t.add_children(a + 1, fresh);
    const Entry deep[] = {{.name = u"z", .size = 80 * kMB, .mtime = kNow - 500 * kDay}};
    const NodeId z = t.add_children(f, deep);
    const Entry same[] = {{.name = u"s", .size = 60 * kMB, .mtime = kNow}};
    const NodeId s = t.add_children(a + 2, same);
    t.finish();
    CityModel m = make_city_model(build_city(t, 0), kNow);
    const auto rgb = [&](NodeId n) {
        const std::uint32_t c = m.boxes[m.locate(t, n).box].color;
        return (c & 255) << 16 | (c >> 8 & 255) << 8 | (c >> 16 & 255);
    };
    const auto glow = [&](NodeId n) { return m.boxes[m.locate(t, n).box].color >> 24; };
    const auto typed = m.boxes;

    apply_paint(m, paint_by_age(m, kNow));
    check(rgb(g + 1) == kAgeColors[0] && rgb(x) == kAgeColors[1] && rgb(z) == kAgeColors[2] && rgb(g) == kAgeColors[3], "four ages");
    check(rgb(f + 1) == kPlainColor && glow(g) > glow(g + 1), "no date is grey, the oldest stand out");
    bool still = true;
    for (std::size_t i = 0; i < typed.size(); ++i) still &= typed[i].height == m.boxes[i].height && typed[i].look == m.boxes[i].look;
    check(still, "paint moves nothing");

    Growth now;
    now.since = kNow - 10 * kDay;
    now.grew = {{a, {}, 200, false}, {a + 1, {}, 150, true}};
    now.shrank = {{0, u"исчезла", -5, false}};
    apply_paint(m, paint_by_growth(m, t, now));
    check(rgb(g) == kGrewColor && rgb(g + 1) == kGrewColor && glow(g + 1) > glow(g), "files of the grown folder, recent ones brighter");
    check(rgb(x) == kPlainColor && rgb(s) == kPlainColor && rgb(a + 3) == kPlainColor, "the rest stays grey");
    check(rgb(z) == kNewColor && rgb(f + 1) == kNewColor, "new folder as a whole");
    std::vector<bool> marks(t.size());
    marks[a] = marks[s] = true;
    spread_marks(t, marks);
    apply_paint(m, paint_marked(m, t, marks));
    check(rgb(g) == kFoundColor && rgb(x) == kFoundColor && rgb(s) == kFoundColor, "marked folder glows with all it has");
    check(rgb(z) == kDimColor && rgb(a + 3) == kDimColor && glow(g) > glow(z), "the rest goes dark");
    {
        LayoutOptions few;
        few.max_buildings = 3; // остальное попадает в «ещё N файлов»
        CityModel small = make_city_model(build_city(t, 0, few), kNow);
        std::vector<bool> one(t.size());
        one[z] = true;
        const auto paint = paint_marked(small, t, one);
        const auto b = small.building_of(small.locate(t, z).box);
        std::size_t lit = 0;
        for (const Paint& p : paint) lit += p.color != kDimColor;
        check(b != CityModel::kNone && small.city.buildings[b].group && lit == 1 && paint[b].color != kDimColor && paint[b].glow < 0.95f,
              "only the building that holds a marked small file is lit, and partly");
        t.remove_file(z);
        check(paint_marked(small, t, one)[b].color == kDimColor, "a removed file does not glow");
    }
    apply_paint(m, paint_by_type(m, kNow));
    bool back = true;
    for (std::size_t i = 0; i < typed.size(); ++i) back &= typed[i].color == m.boxes[i].color;
    check(back, "back to the types");
}

int main() {
    constexpr std::int64_t kNow = 1800000000;
    const Tree tree = make_demo_tree(600000, kNow);
    City city = build_city(tree, tree.root());
    const auto start = std::chrono::steady_clock::now();
    const CityModel m = make_city_model(std::move(city), kNow);
    std::printf("зданий %zu, районов %zu, модель за %.0f мс\n", m.city.buildings.size(),
                m.city.districts.size(), ms_since(start));
    check(m.city.buildings.size() > 50000, "demo city is big enough to be a test");

    bool links = true;
    for (std::uint32_t i = 0; i < m.city.buildings.size(); ++i) {
        const Box& b = m.boxes[m.building_box[i]];
        links &= m.building_of(m.building_box[i]) == i && b.height == m.city.buildings[i].height &&
                 b.x == m.city.buildings[i].x;
    }
    for (std::uint32_t i = 0; i < m.city.districts.size(); ++i)
        links &= m.district_of(m.district_box[i]) == i && m.building_of(m.district_box[i]) == CityModel::kNone;
    check(links, "every box leads back to its file or folder");
    check(m.building_of(kNoBox) == CityModel::kNone && m.district_of(kNoBox) == CityModel::kNone,
          "no box means no file");

    // Любой файл находится: сам, внутри «ещё N файлов» или в районе.
    bool own = true, near_by = true;
    std::size_t grouped_files = 0;
    for (NodeId i = 0; i < tree.size(); i += 7) {
        const auto p = m.locate(tree, i);
        near_by &= p.box != kNoBox;
        const auto b = m.building_of(p.box);
        const auto d = m.district_of(p.box);
        const NodeId at = b != CityModel::kNone ? m.city.buildings[b].node : m.city.districts[d].node;
        if (p.own) own &= at == i && (b == CityModel::kNone || !m.city.buildings[b].group);
        else own &= b != CityModel::kNone && m.city.buildings[b].group && at != i && tree.inside(i, at), ++grouped_files;
    }
    check(near_by && own && grouped_files > 100, "every file leads to its building");

    // После удаления соседи стоят на месте и выглядят так же.
    {
        Tree after = make_demo_tree(20000, kNow);
        const CityModel before = make_city_model(build_city(after, after.root()), kNow);
        const NodeId gone = after.largest_files(1)[0];
        after.remove_file(gone);
        const CityModel now = make_city_model(build_city(after, after.root()), kNow);
        bool same = true, slabs = true;
        for (std::uint32_t i = 0; i < now.city.buildings.size(); ++i) {
            const auto& b = now.city.buildings[i];
            if (b.group) continue;
            const Box& x = now.boxes[now.building_box[i]];
            const Box& y = before.boxes[before.locate(after, b.node).box];
            same &= x.x == y.x && x.z == y.z && x.height == y.height && x.look == y.look && x.color == y.color;
            slabs &= !(x.look & kSlab);
        }
        for (const auto box : now.district_box) slabs &= (now.boxes[box].look & kSlab) != 0;
        check(same && now.city.buildings.size() < before.city.buildings.size(), "neighbours keep their look after a removal");
        check(slabs, "only district ground is marked as a slab");
    }
    const NodeId inner = m.city.districts[1].node;
    const CityModel part = make_city_model(build_city(tree, inner), kNow);
    check(part.locate(tree, inner).own && part.locate(tree, 0).box == kNoBox &&
          part.locate(tree, m.city.districts[2].node).box == kNoBox, "nothing outside the entered district is found");
    {
        Camera c;
        c.target = {120, 0, -40};
        const District& d = m.city.districts[1];
        const Camera back = leave_district(enter_district(c, d), d);
        check(std::fabs(back.target.x - 120) < 0.01f && std::fabs(back.target.z + 40) < 0.01f &&
              std::fabs(back.distance - c.distance) < 0.01f, "leaving a district undoes entering it");
    }

    // После полёта объект не закрыт соседями.
    int blocked_before = 0, blocked = 0, flights = 0;
    for (std::uint32_t i = 0; i < m.city.buildings.size(); i += 211) {
        const std::uint32_t box = m.building_box[i];
        const Box& b = m.boxes[box];
        const auto hidden = [&](const Camera& c) {
            const Vec3 e = c.eye();
            const auto hit = m.pick.hit({e, normalize(Vec3{b.x, b.base + b.height * 0.8f, b.z} - e)});
            return hit && hit->box != box;
        };
        const Camera plain = frame_box(Camera{}, b);
        ++flights;
        blocked_before += hidden(plain);
        blocked += hidden(clear_view(m, plain, box));
    }
    std::printf("полётов %d: загорожено было %d, стало %d\n", flights, blocked_before, blocked);
    check(blocked * 50 < flights, "a flight ends with a clear view of the building");

    bool standing = true;
    for (std::uint32_t i = 0; i < m.city.buildings.size(); ++i) {
        const Box& slab = m.boxes[m.district_box[m.city.buildings[i].district]];
        standing &= m.boxes[m.building_box[i]].base == slab.base + slab.height;
    }
    check(standing, "buildings stand on their district");

    // Выбор мышью: то же, что в лоб, с разных точек.
    std::mt19937 rng(1);
    std::uniform_real_distribution<float> unit(0, 1);
    const std::size_t pickable = m.city.buildings.size() + m.city.districts.size();
    int wrong = 0, buildings = 0, sky = 0;
    std::vector<Ray> rays;
    for (int i = 0; i < 600; ++i) {
        Camera c;
        c.target = {unit(rng) * 800 - 400, 0, unit(rng) * 800 - 400};
        c.yaw = unit(rng) * 6.28f;
        c.pitch = 0.15f + unit(rng) * 1.3f;
        c.distance = 5 * std::pow(300.0f, unit(rng));
        rays.push_back(c.ray(unit(rng) * 1280, unit(rng) * 800, 1280, 800));
        float best;
        const std::uint32_t expect = brute_hit(m.boxes, pickable, rays.back(), best);
        const auto hit = m.pick.hit(rays.back());
        const bool same = hit ? hit->box == expect || std::fabs(hit->distance - best) < 1e-3f * best
                              : expect == kNoBox;
        wrong += !same;
        buildings += hit && m.building_of(hit->box) != CityModel::kNone;
        sky += !hit;
    }
    std::printf("лучей 600: в здания %d, в небо %d\n", buildings, sky);
    check(wrong == 0, "tree finds the same box as brute force");
    check(buildings > 100 && sky > 0, "rays hit buildings and miss the city");
    const auto t = std::chrono::steady_clock::now();
    std::size_t used = 0;
    for (int k = 0; k < 20; ++k)
        for (const Ray& r : rays) used += m.pick.hit(r).has_value();
    std::printf("один выбор: %.4f мс (%zu)\n", ms_since(t) / (20.0 * double(rays.size())), used);

    // Прямо сверху над центром здания под курсором именно оно.
    bool direct = true;
    for (std::uint32_t i = 0; i < m.city.buildings.size(); i += 97) {
        const Box& b = m.boxes[m.building_box[i]];
        const auto hit = m.pick.hit({{b.x, 5000, b.z}, {0, -1, 0}});
        direct &= hit && hit->box == m.building_box[i];
    }
    check(direct, "looking straight down picks the building below");
    check(!PickIndex().hit(rays[0]), "empty city has nothing to pick");

    // Всё, что попадает в окно, нарисовано само или в составе мелкого района.
    bool complete = true, fine = true, once = true;
    std::size_t least = m.boxes.size(), most = 0;
    std::vector<std::uint32_t> visible;
    for (int i = 0; i < 40; ++i) {
        Camera c;
        c.target = {unit(rng) * 800 - 400, 0, unit(rng) * 800 - 400};
        c.yaw = unit(rng) * 6.28f;
        c.pitch = 0.15f + unit(rng) * 1.3f;
        c.distance = 10 * std::pow(400.0f, unit(rng));
        const float w = 1280, h = 800;
        select_visible(m.clusters, c, w, h, visible);
        least = std::min(least, visible.size());
        most = std::max(most, visible.size());
        std::vector<int> drawn(m.boxes.size());
        for (std::uint32_t b : visible) ++drawn[b];
        for (int d : drawn) once &= d <= 1;
        const Mat4 vp = c.view_projection(w / h);
        const Vec3 eye = c.eye();
        std::vector<std::uint32_t> above; // кластеры, внутри которых мы сейчас
        for (std::uint32_t k = 0; k < m.clusters.size(); ++k) {
            while (!above.empty() && m.clusters[above.back()].next <= k) above.pop_back();
            above.push_back(k);
            bool merged = false;
            for (std::uint32_t a : above) merged |= m.clusters[a].merged != kNoBox && drawn[m.clusters[a].merged];
            const Cluster& cl = m.clusters[k];
            for (std::uint32_t b = cl.first_box + 1; b < cl.first_box + cl.box_count; ++b) {
                const Box& box = m.boxes[b];
                const Vec3 p{box.x, box.base + box.height / 2, box.z};
                float r[4];
                for (int q = 0; q < 4; ++q)
                    r[q] = vp.m[q] * p.x + vp.m[4 + q] * p.y + vp.m[8 + q] * p.z + vp.m[12 + q];
                if (r[3] <= 0 || std::fabs(r[0]) > r[3] || std::fabs(r[1]) > r[3]) continue;
                complete &= drawn[b] || merged;
                if (merged) {
                    const Vec3 g = p - eye;
                    const float px = std::max({box.width, box.depth, box.height}) * h * 0.5f /
                                     std::tan(c.fov_y * 0.5f) / std::sqrt(dot(g, g));
                    fine &= px <= kMergePixels * 1.01f && !drawn[b];
                }
            }
        }
    }
    std::printf("коробок в кадре: от %zu до %zu из %zu\n", least, most, m.boxes.size());
    check(complete, "nothing on screen is lost");
    check(fine, "only tiny buildings are merged, and never drawn twice");
    check(once, "no box is drawn twice");
    Camera away;
    away.distance = 60000;
    away.max_distance = 60000;
    select_visible(m.clusters, away, 1280, 800, visible);
    check(visible.size() < 2000, "a far city is drawn as a few blocks");
    const auto t2 = std::chrono::steady_clock::now();
    away.distance = 1150;
    for (int i = 0; i < 20; ++i) select_visible(m.clusters, away, 1280, 800, visible);
    std::printf("отбор для кадра: %.2f мс, коробок %zu\n", ms_since(t2) / 20, visible.size());

    paints();

    const CityModel none = make_city_model(City{}, kNow);
    check(none.boxes.empty() && none.clusters.empty(), "empty folder is an empty city");
    select_visible(none.clusters, away, 1280, 800, visible);
    check(visible.empty(), "empty city draws nothing");

    check(files_count(1) == "1 файл" && files_count(22) == "22 файла" && files_count(11) == "11 файлов",
          "Russian plural forms");
    check(human(1536) == "1,5 КБ" && human(7) == "7 Б", "sizes use a decimal comma");
    check(wrapped_path(u"C:\\one\\two", 40) == "C:\\one\\two", "short path stays on one line");
    check(wrapped_path(u"C:\\one\\two", 8) == "C:\\one\\\ntwo", "path breaks after a slash");
    check(wrapped_path(u"/one/two", 6) == "/one/\ntwo", "Linux path breaks after a slash too");
    check(wrapped_path(u"abcdefgh", 3) == "abc\ndef\ngh", "long name breaks anywhere");
    check(wrapped_path(u"ab\xd83d\xde00z", 3) == "ab\n\xf0\x9f\x98\x80z", "emoji is not torn apart");
    check(wrapped_path(std::u16string(5000, u'x'), 50).size() < 420, "endless path is shortened");
    check(grouped(1304310) == "1\u00a0304\u00a0310" && grouped(999) == "999", "digits are grouped");
    return failures;
}
