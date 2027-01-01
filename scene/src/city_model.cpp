#include <diskcity/city_model.hpp>

#include <algorithm>
#include <cmath>

namespace diskcity {
namespace {

constexpr std::uint32_t kDistrictBit = 0x80000000u;

struct Rgb {
    float r = 0, g = 0, b = 0;
};
Rgb from_hex(std::uint32_t c) {
    return {float(c >> 16 & 255), float(c >> 8 & 255), float(c & 255)};
}
std::uint32_t pack(Rgb c, float glow) {
    const auto byte = [](float v) { return std::uint32_t(std::clamp(v, 0.0f, 255.0f) + 0.5f); };
    return byte(c.r) | byte(c.g) << 8 | byte(c.b) << 16 | byte(glow * 255) << 24;
}

// 1 у файла, изменённого только что, 0 у нетронутого три года и дольше.
float freshness(std::int64_t mtime, std::int64_t now) {
    if (mtime <= 0) return 0;
    const double days = double(std::max<std::int64_t>(now - mtime, 0)) / 86400;
    return float(std::clamp(1 - std::log2(1 + days / 7) / std::log2(1 + 1095.0 / 7), 0.0, 1.0));
}

// Случайное число для узора. От номера в дереве, поэтому после удаления соседа
// окна у здания остаются те же.
std::uint32_t pattern(NodeId node, bool group) {
    std::uint32_t h = (node * 2 + group) * 2654435761u;
    h ^= h >> 15;
    return h * 2246822519u & 0xffffff00u;
}

Rgb building_color(const Building& b, float fresh) {
    const Rgb c = from_hex(type_color(b.type));
    const float grey = (c.r + c.g + c.b) / 3;
    const float vivid = 0.50f + 0.50f * fresh, light = 0.58f + 0.42f * fresh;
    const auto mix = [&](float v) { return (grey + (v - grey) * vivid) * light; };
    return {mix(c.r), mix(c.g), mix(c.b)};
}

} // namespace

std::uint32_t type_color(FileType type) {
    constexpr std::uint32_t colors[kFileTypeCount] = {0x7c86a8, 0xff5aa9, 0x9a6bff,
                                                      0xffb03a, 0x3ad6c0, 0x5ab0ff};
    return colors[int(type)];
}

const char* type_name(FileType type) {
    constexpr const char* names[kFileTypeCount] = {"прочее", "видео", "игры",
                                                   "архивы", "код",   "картинки"};
    return names[int(type)];
}

const char* type_of_file(FileType type) {
    constexpr const char* names[kFileTypeCount] = {"файл", "видео", "файл игры",
                                                   "архив", "код",  "картинка"};
    return names[int(type)];
}

std::uint32_t CityModel::building_of(std::uint32_t box) const {
    return box < owner_.size() && !(owner_[box] & kDistrictBit) ? owner_[box] : kNone;
}
std::uint32_t CityModel::district_of(std::uint32_t box) const {
    return box < owner_.size() && (owner_[box] & kDistrictBit) ? owner_[box] & ~kDistrictBit : kNone;
}

std::uint32_t CityModel::spot(NodeId node, bool group) const {
    const auto it = std::lower_bound(spots_.begin(), spots_.end(), std::pair(node, group),
                                     [](const Spot& s, const auto& want) {
                                         return std::pair(s.node, s.group) < want;
                                     });
    return it != spots_.end() && it->node == node && it->group == group ? it->box : kNoBox;
}

CityModel::Place CityModel::locate(const Tree& tree, NodeId node) const {
    if (city.districts.empty() || node >= tree.size() || !tree.inside(node, city.districts[0].node)) return {};
    if (const auto box = spot(node, false); box != kNoBox) return {box, true};
    for (NodeId up = tree[node].parent; up != kNoNode; up = tree[up].parent) {
        if (const auto box = spot(up, true); box != kNoBox) return {box, false};
        if (const auto box = spot(up, false); box != kNoBox) return {box, false};
    }
    return {};
}

CityModel make_city_model(City source, std::int64_t now) {
    CityModel m;
    m.city = std::move(source);
    const auto& districts = m.city.districts;
    const auto& buildings = m.city.buildings;
    const std::size_t n = districts.size();
    if (n == 0) return m;

    // Вложенные районы и здания одного района в City идут подряд.
    struct Range { std::uint32_t first = 0, count = 0; };
    std::vector<Range> children(n), houses(n);
    for (std::uint32_t i = 1; i < n; ++i) {
        Range& r = children[districts[i].parent];
        if (r.count++ == 0) r.first = i;
    }
    for (std::uint32_t i = 0; i < buildings.size(); ++i) {
        Range& r = houses[buildings[i].district];
        if (r.count++ == 0) r.first = i;
    }

    m.boxes.reserve(buildings.size() + 2 * n);
    m.clusters.reserve(n);
    m.owner_.reserve(buildings.size() + n);
    m.building_box.resize(buildings.size());
    m.district_box.resize(n);
    std::vector<std::uint32_t> above; // по номеру кластера: в каком он кластере
    above.reserve(n);
    std::vector<double> volumes(n); // по номеру кластера

    struct Step { std::uint32_t district, above; };
    std::vector<Step> stack{{0, 0}};
    while (!stack.empty()) {
        const Step step = stack.back();
        stack.pop_back();
        const District& d = districts[step.district];
        const auto id = std::uint32_t(m.clusters.size());
        const float width = d.x1 - d.x0, depth = d.z1 - d.z0;

        // Плита района: каждый вложенный район чуть выше соседних улиц.
        Box slab;
        slab.x = (d.x0 + d.x1) / 2;
        slab.z = (d.z0 + d.z1) / 2;
        slab.width = width;
        slab.depth = depth;
        slab.height = id == 0 ? 2.0f : std::min(0.4f, std::min(width, depth) * 0.02f);
        slab.base = id == 0 ? -2.0f
                            : m.boxes[m.clusters[step.above].first_box].base +
                                  m.boxes[m.clusters[step.above].first_box].height;
        const float l = std::min(float(d.level), 10.0f) * 4;
        slab.color = pack({14 + l * 0.8f, 16 + l, 34 + l * 1.5f}, 0);
        slab.look = kSlab | pattern(d.node, true);

        Cluster c;
        c.x0 = d.x0, c.z0 = d.z0, c.x1 = d.x1, c.z1 = d.z1;
        c.base = slab.base;
        c.top = slab.base + slab.height;
        c.first_box = std::uint32_t(m.boxes.size());
        c.box_count = 1 + houses[step.district].count;
        m.district_box[step.district] = c.first_box;
        m.boxes.push_back(slab);
        m.owner_.push_back(step.district | kDistrictBit);

        const float floor = c.top;
        for (std::uint32_t k = 0; k < houses[step.district].count; ++k) {
            const std::uint32_t index = houses[step.district].first + k;
            const Building& b = buildings[index];
            m.building_box[index] = std::uint32_t(m.boxes.size());
            m.owner_.push_back(index);
            m.boxes.push_back({b.x, b.z, b.width, b.depth, b.height, floor, 0,
                               pattern(b.node, b.group)});
            c.top = std::max(c.top, floor + b.height);
            c.detail = std::max({c.detail, b.width, b.depth, b.height});
            volumes[id] += double(b.width) * b.depth * b.height;
        }
        m.clusters.push_back(c);
        above.push_back(step.above);
        const Range inner = children[step.district];
        for (std::uint32_t k = inner.count; k-- > 0;) stack.push_back({inner.first + k, id});
    }

    // Снизу вверх: границы, итоги и конец каждого района.
    for (std::uint32_t i = std::uint32_t(n); i-- > 0;) {
        Cluster& c = m.clusters[i];
        c.next = std::max(c.next, i + 1);
        if (i == 0) break;
        Cluster& p = m.clusters[above[i]];
        p.next = std::max(p.next, c.next);
        p.top = std::max(p.top, c.top);
        p.detail = std::max(p.detail, c.detail);
        volumes[above[i]] += volumes[i];
    }

    m.spots_.reserve(n + buildings.size());
    for (std::uint32_t i = 0; i < n; ++i) m.spots_.push_back({districts[i].node, false, m.district_box[i]});
    for (std::uint32_t i = 0; i < buildings.size(); ++i)
        m.spots_.push_back({buildings[i].node, buildings[i].group, m.building_box[i]});
    std::sort(m.spots_.begin(), m.spots_.end(), [](const auto& a, const auto& b) {
        return std::pair(a.node, a.group) < std::pair(b.node, b.group);
    });

    m.pick = PickIndex(m.boxes); // дальние блоки в поиске не участвуют
    for (std::uint32_t i = 0; i < n; ++i) {
        Cluster& c = m.clusters[i];
        if (volumes[i] <= 0) continue;
        const Box& slab = m.boxes[c.first_box];
        Box b;
        b.x = slab.x;
        b.z = slab.z;
        b.width = slab.width * 0.94f;
        b.depth = slab.depth * 0.94f;
        b.base = slab.base;
        b.height = slab.height + float(volumes[i] / (double(b.width) * b.depth));
        b.look = pattern(m.city.districts[m.district_of(c.first_box)].node, false);
        c.merged = std::uint32_t(m.boxes.size());
        m.boxes.push_back(b);
    }
    apply_paint(m, paint_by_type(m, now));
    return m;
}

void apply_paint(CityModel& m, const std::vector<Paint>& buildings) {
    // Дальний район одного цвета: средний по объёму зданий внутри.
    struct Sum { double volume = 0, r = 0, g = 0, b = 0, glow = 0; };
    std::vector<Sum> sums(m.city.districts.size());
    for (std::size_t i = 0; i < m.city.buildings.size(); ++i) {
        const Building& b = m.city.buildings[i];
        const Paint& p = buildings[i];
        const Rgb c = from_hex(p.color);
        m.boxes[m.building_box[i]].color = pack(c, p.glow);
        const double volume = double(b.width) * b.depth * b.height;
        Sum& s = sums[b.district];
        s.volume += volume;
        s.r += c.r * volume, s.g += c.g * volume, s.b += c.b * volume;
        s.glow += p.glow * volume;
    }
    for (std::size_t i = sums.size(); i-- > 1;) {
        Sum& up = sums[m.city.districts[i].parent];
        const Sum& s = sums[i];
        up.volume += s.volume, up.r += s.r, up.g += s.g, up.b += s.b, up.glow += s.glow;
    }
    for (const Cluster& c : m.clusters) {
        if (c.merged == kNoBox) continue;
        const Sum& s = sums[m.district_of(c.first_box)];
        const double k = s.volume > 0 ? 1 / s.volume : 0;
        m.boxes[c.merged].color = pack({float(s.r * k), float(s.g * k), float(s.b * k)}, float(s.glow * k));
    }
}

std::vector<Paint> paint_by_type(const CityModel& m, std::int64_t now) {
    std::vector<Paint> out;
    out.reserve(m.city.buildings.size());
    for (const Building& b : m.city.buildings) {
        const float fresh = freshness(b.mtime, now);
        const Rgb c = building_color(b, fresh);
        const auto byte = [](float v) { return std::uint32_t(std::clamp(v, 0.0f, 255.0f) + 0.5f); };
        out.push_back({byte(c.r) << 16 | byte(c.g) << 8 | byte(c.b), fresh});
    }
    return out;
}

int age_group(std::int64_t mtime, std::int64_t now) {
    if (mtime <= 0) return -1;
    const std::int64_t days = (now - mtime) / 86400;
    return days < 30 ? 0 : days < 365 ? 1 : days < 3 * 365 ? 2 : 3;
}

std::vector<Paint> paint_by_age(const CityModel& m, std::int64_t now) {
    std::vector<Paint> out;
    out.reserve(m.city.buildings.size());
    for (const Building& b : m.city.buildings) {
        const int group = age_group(b.mtime, now);
        out.push_back(group < 0 ? Paint{kPlainColor, 0.1f} : Paint{kAgeColors[std::size_t(group)], group == 3 ? 0.75f : 0.45f});
    }
    return out;
}

std::vector<Paint> paint_by_growth(const CityModel& m, const Tree& tree, const Growth& growth) {
    std::vector<Paint> out(m.city.buildings.size(), {kPlainColor, 0.18f});
    if (m.city.districts.empty()) return out;
    // Что покрасить: район целиком или только здания прямо в нём.
    struct Wish { std::uint32_t color = 0; bool inside = false; };
    std::vector<Wish> wishes(m.city.districts.size());
    const auto mark = [&](const Change& c, std::uint32_t color) {
        if (!c.gone.empty() || tree[c.node].removed) return;
        const auto place = m.locate(tree, c.node);
        if (const auto d = m.district_of(place.box); d != CityModel::kNone) {
            // Папка сама район. В более крупном районе она потерялась бы: не красим чужое.
            if (place.own) wishes[d] = {color, c.fresh};
        } else if (const auto b = m.building_of(place.box); b != CityModel::kNone) {
            out[b] = {color, 0.7f};
        }
    };
    for (const Change& c : growth.shrank) mark(c, kShrankColor);
    for (const Change& c : growth.grew) mark(c, c.fresh ? kNewColor : kGrewColor);
    for (std::size_t i = 1; i < wishes.size(); ++i) // новая папка новая вся
        if (const Wish& up = wishes[m.city.districts[i].parent]; up.inside && !wishes[i].color) wishes[i] = up;
    for (std::size_t i = 0; i < out.size(); ++i) {
        const Building& b = m.city.buildings[i];
        const Wish& w = wishes[b.district];
        // Файлы новее прошлого сканирования скорее всего и есть причина.
        if (w.color) out[i] = {w.color, w.inside || b.mtime >= growth.since ? 0.8f : 0.3f};
    }
    return out;
}

std::vector<Paint> paint_marked(const CityModel& m, const Tree& tree, const std::vector<bool>& marks) {
    std::vector<Paint> out(m.city.buildings.size(), {kDimColor, 0.06f});
    if (m.city.districts.empty()) return out;
    constexpr Paint kFound{kFoundColor, 0.95f};
    // Район каждого узла: свой или тот, в который папка вошла целиком.
    std::vector<std::uint32_t> home(tree.size(), CityModel::kNone);
    std::vector<bool> own(tree.size()); // у файла своё здание
    for (std::uint32_t i = 0; i < m.city.districts.size(); ++i) home[m.city.districts[i].node] = i;
    for (std::size_t i = 0; i < out.size(); ++i) {
        const Building& b = m.city.buildings[i];
        if (b.group) continue;
        own[b.node] = true;
        if (b.node < marks.size() && marks[b.node]) out[i] = kFound;
    }
    std::vector<std::uint64_t> merged(m.city.districts.size()); // сколько отмечено внутри «ещё N файлов»
    for (NodeId i = m.city.districts[0].node + 1; i < tree.size(); ++i) { // родитель всегда раньше
        if (home[i] == CityModel::kNone) home[i] = home[tree[i].parent];
        if (home[i] != CityModel::kNone && i < marks.size() && marks[i] && !own[i] && !tree[i].directory && !tree[i].removed)
            merged[home[i]] += tree[i].size;
    }
    const Rgb dim = from_hex(kDimColor), bright = from_hex(kFoundColor);
    for (std::size_t i = 0; i < out.size(); ++i) {
        const Building& b = m.city.buildings[i];
        if (!b.group || merged[b.district] == 0 || b.size == 0) continue;
        const float k = 0.3f + 0.7f * float(std::min(1.0, double(merged[b.district]) / double(b.size)));
        const auto mix = [&](float from, float to) { return std::uint32_t(from + (to - from) * k + 0.5f); };
        out[i] = {mix(dim.r, bright.r) << 16 | mix(dim.g, bright.g) << 8 | mix(dim.b, bright.b), kFound.glow * k};
    }
    return out;
}

namespace {
Camera look_at(const Camera& now, float x, float z, float distance) {
    Camera c = now;
    c.target = {x, 0, z};
    c.distance = std::clamp(distance, c.min_distance, c.max_distance);
    c.pitch = std::clamp(c.pitch, 0.7f, 1.1f); // сверху соседи не закрывают объект
    return c;
}
} // namespace

Camera frame_box(const Camera& now, const Box& box) {
    return look_at(now, box.x, box.z, 2.4f * (box.height + std::max(box.width, box.depth)) + box.base * 2);
}
Camera frame_district(const Camera& now, const District& d, float height) {
    return look_at(now, (d.x0 + d.x1) / 2, (d.z0 + d.z1) / 2,
                   1.35f * std::max(d.x1 - d.x0, d.z1 - d.z0) + 1.5f * height);
}

Camera clear_view(const CityModel& m, const Camera& goal, std::uint32_t box) {
    if (box >= m.boxes.size()) return goal;
    const Box& b = m.boxes[box];
    const bool district = m.district_of(box) != CityModel::kNone;
    const Vec3 middle{b.x, b.base + b.height * (district ? 1.0f : 0.8f), b.z};
    const auto open = [&](const Camera& c) {
        const Vec3 eye = c.eye();
        const auto hit = m.pick.hit({eye, normalize(middle - eye)});
        if (!hit) return true;
        // Здания самого района смотреть на него не мешают.
        const float slack = std::max(b.width, b.depth) * 0.01f;
        return hit->box == box || (district && std::fabs(hit->point.x - b.x) <= b.width / 2 + slack &&
                                   std::fabs(hit->point.z - b.z) <= b.depth / 2 + slack);
    };
    for (const float further : {1.0f, 1.6f, 2.5f})
        for (const float pitch : {goal.pitch, 1.1f, 1.35f, Camera::kMaxPitch})
            for (const float turn : {0.0f, 0.8f, -0.8f, 1.6f, -1.6f, 2.4f, -2.4f, 3.14f}) {
                Camera c = goal;
                c.pitch = pitch;
                c.yaw += turn;
                c.distance = std::min(goal.distance * further, goal.max_distance);
                if (open(c)) return c;
            }
    Camera above = goal; // со всех сторон стены: только сверху
    above.pitch = Camera::kMaxPitch;
    return above;
}

Camera enter_district(const Camera& now, const District& d, float side) {
    const float k = side / std::max({d.x1 - d.x0, d.z1 - d.z0, 1e-6f});
    Camera c = now;
    c.target = {(now.target.x - (d.x0 + d.x1) / 2) * k, 0, (now.target.z - (d.z0 + d.z1) / 2) * k};
    c.distance = now.distance * k;
    return c;
}
Camera leave_district(const Camera& now, const District& d, float side) {
    const float k = std::max({d.x1 - d.x0, d.z1 - d.z0, 1e-6f}) / side;
    Camera c = now;
    c.target = {now.target.x * k + (d.x0 + d.x1) / 2, 0, now.target.z * k + (d.z0 + d.z1) / 2};
    c.distance = now.distance * k;
    return c;
}

} // namespace diskcity
