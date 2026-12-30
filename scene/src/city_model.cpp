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
    struct Sum { double volume = 0; Rgb color; double fresh = 0; };
    std::vector<Sum> sums(n);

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
            const float fresh = freshness(b.mtime, now);
            const Rgb color = building_color(b, fresh);
            m.building_box[index] = std::uint32_t(m.boxes.size());
            m.owner_.push_back(index);
            m.boxes.push_back({b.x, b.z, b.width, b.depth, b.height, floor, pack(color, fresh),
                               pattern(b.node, b.group)});
            c.top = std::max(c.top, floor + b.height);
            c.detail = std::max({c.detail, b.width, b.depth, b.height});
            const double volume = double(b.width) * b.depth * b.height;
            Sum& s = sums[id];
            s.volume += volume;
            s.color.r += float(color.r * volume);
            s.color.g += float(color.g * volume);
            s.color.b += float(color.b * volume);
            s.fresh += fresh * volume;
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
        Sum& s = sums[above[i]];
        s.volume += sums[i].volume;
        s.color.r += sums[i].color.r;
        s.color.g += sums[i].color.g;
        s.color.b += sums[i].color.b;
        s.fresh += sums[i].fresh;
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
        const Sum& s = sums[i];
        if (s.volume <= 0) continue;
        const Box& slab = m.boxes[c.first_box];
        Box b;
        b.x = slab.x;
        b.z = slab.z;
        b.width = slab.width * 0.94f;
        b.depth = slab.depth * 0.94f;
        b.base = slab.base;
        b.height = slab.height + float(s.volume / (double(b.width) * b.depth));
        const float k = float(1 / s.volume);
        b.color = pack({s.color.r * k, s.color.g * k, s.color.b * k}, float(s.fresh / s.volume));
        b.look = pattern(m.city.districts[m.district_of(c.first_box)].node, false);
        c.merged = std::uint32_t(m.boxes.size());
        m.boxes.push_back(b);
    }
    return m;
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
