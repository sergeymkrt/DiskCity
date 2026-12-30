#include <diskcity/layout.hpp>

#include <algorithm>
#include <cmath>
#include <numeric>

namespace diskcity {
namespace {

constexpr std::uint32_t kNoOpen = 0xffffffffu;

// Папка, которая станет районом. Всё, что меньше порога, сложено в одно здание.
struct Open {
    NodeId node = kNoNode;
    std::uint32_t parent = 0;
    std::uint32_t first_open = kNoOpen; // вложенные районы идут подряд
    std::uint32_t small_items = 0;      // сколько детей мельче порога
    NodeId last_small = kNoNode;
    std::uint64_t small_size = 0;       // при сканировании
    double weight = 0;
};

struct Rect {
    double x0, z0, x1, z1;
    double width() const { return x1 - x0; }
    double depth() const { return z1 - z0; }
};

struct Item {
    double weight;
    NodeId node;
    std::uint32_t open; // номер района или kNoOpen
    bool group;
};

double weight_of(std::uint64_t size) {
    const double side = std::cbrt(double(size));
    return side * side;
}

// Собирает районы для данного порога. Возвращает число зданий.
std::size_t collect(const Tree& tree, NodeId root, std::uint64_t threshold,
                    std::vector<Open>& open) {
    open.assign(1, Open{.node = root});
    std::size_t buildings = 0;
    for (std::size_t i = 0; i < open.size(); ++i) {
        Open o = open[i];
        const Node& dir = tree[o.node];
        for (std::uint32_t k = 0; k < dir.child_count; ++k) {
            const NodeId id = dir.first_child + k;
            const Node& n = tree[id];
            if (n.scanned_size < threshold) {
                // Пустые папки не считаем: в них нет файлов.
                if (n.directory && n.child_count == 0) continue;
                ++o.small_items;
                o.last_small = id;
                o.small_size += n.scanned_size;
            } else if (n.directory) {
                if (o.first_open == kNoOpen) o.first_open = std::uint32_t(open.size());
                open.push_back(Open{.node = id, .parent = std::uint32_t(i)});
            } else {
                ++buildings;
            }
        }
        if (o.small_size > 0) ++buildings;
        open[i] = o;
    }
    return buildings;
}

double worst_ratio(double largest, double smallest, double sum, double side) {
    const double s2 = sum * sum, side2 = side * side;
    return std::max(side2 * largest / s2, s2 / (side2 * smallest));
}

// Делит area между items (по убыванию веса) и отдаёт каждому свой участок.
template <class Place>
void squarify(const std::vector<Item>& items, std::vector<double>& rest, Rect area, Place place) {
    const std::size_t n = items.size();
    // rest[i]: сумма весов с i до конца. Последний ряд точно закрывает остаток.
    rest.assign(n + 1, 0);
    for (std::size_t i = n; i-- > 0;) rest[i] = rest[i + 1] + items[i].weight;

    for (std::size_t i = 0; i < n;) {
        const bool tall = area.width() >= area.depth(); // ряд встаёт вдоль короткой стороны
        const double side = tall ? area.depth() : area.width();
        const double scale = area.width() * area.depth() / rest[i];
        const double largest = items[i].weight * scale;
        double sum = largest, ratio = worst_ratio(largest, largest, sum, side);
        std::size_t end = i + 1;
        while (end < n) {
            const double next = items[end].weight * scale;
            const double r = worst_ratio(largest, next, sum + next, side);
            if (r > ratio) break;
            ratio = r;
            sum += next;
            ++end;
        }
        const double row = rest[i] - rest[end];
        const double thickness =
            (tall ? area.width() : area.depth()) * (end == n ? 1.0 : row / rest[i]);
        const double from = tall ? area.z0 : area.x0;
        double used = 0;
        for (std::size_t k = i; k < end; ++k) {
            const double a = from + side * (used / row);
            used += items[k].weight;
            const double b = k + 1 == end ? from + side : from + side * (used / row);
            place(items[k], tall ? Rect{area.x0, a, area.x0 + thickness, b}
                                 : Rect{a, area.z0, b, area.z0 + thickness});
        }
        (tall ? area.x0 : area.z0) += thickness;
        i = end;
    }
}

// Крошечный остаток рядом с огромным соседом получил бы участок-нитку. Даём ему
// немного чужой земли: на объём зданий это не влияет.
void widen_tail(std::vector<Item>& items) {
    constexpr double kMinShare = 0.04; // не меньше такой доли от соседа крупнее
    double rest = 0, factor = 1;
    // Множитель накапливается с конца, поэтому применяется вторым проходом.
    std::vector<double> scale(items.size(), 1);
    for (std::size_t i = items.size(); i-- > 0;) {
        if (rest > 0 && rest < kMinShare * items[i].weight) {
            scale[i] = kMinShare * items[i].weight / rest;
            rest *= scale[i];
        }
        rest += items[i].weight;
    }
    for (std::size_t i = 0; i < items.size(); ++i) {
        items[i].weight *= factor;
        factor *= scale[i];
    }
}

Rect inset(Rect r, double share, double limit) {
    const double m = std::min(std::min(r.width(), r.depth()) * share, limit);
    return {r.x0 + m, r.z0 + m, r.x1 - m, r.z1 - m};
}

} // namespace

City build_city(const Tree& tree, NodeId root, const LayoutOptions& options) {
    City city;
    if (root >= tree.size() || !tree[root].directory) return city;
    const double half = options.city_side / 2;
    const Rect whole{-half, -half, half, half};
    const std::uint64_t total = tree[root].scanned_size;

    // Самый низкий порог, при котором зданий не больше max_buildings.
    std::vector<Open> open;
    std::uint64_t low = std::max<std::uint64_t>(1, std::uint64_t(double(total) * options.min_share));
    if (collect(tree, root, low, open) > options.max_buildings) {
        std::uint64_t high = total + 1; // всё в одном здании
        while (high - low > low / 64 + 1) {
            const auto mid = std::clamp(std::uint64_t(std::sqrt(double(low)) * std::sqrt(double(high))),
                                        low + 1, high - 1);
            (collect(tree, root, mid, open) > options.max_buildings ? low : high) = mid;
        }
        low = high;
        collect(tree, root, low, open);
    }
    const std::uint64_t threshold = low;
    city.group_below = threshold;

    // Вес района: сумма весов всего, что в нём стоит. Вложенные всегда позже.
    for (std::size_t i = open.size(); i-- > 0;) {
        Open& o = open[i];
        const Node& dir = tree[o.node];
        for (std::uint32_t k = 0; k < dir.child_count; ++k) {
            const Node& n = tree[dir.first_child + k];
            if (!n.directory && n.scanned_size >= threshold) o.weight += weight_of(n.scanned_size);
        }
        o.weight += weight_of(o.small_size);
        if (i > 0) open[o.parent].weight += o.weight;
    }

    const double area = options.city_side * options.city_side;
    if (open[0].weight > 0)
        city.volume_per_byte = options.height_scale * std::pow(area / open[0].weight, 1.5);

    std::vector<Rect> rects(open.size(), whole);
    std::vector<Item> items;
    std::vector<double> rest;
    city.districts.reserve(open.size());
    for (std::uint32_t i = 0; i < open.size(); ++i) {
        const Open& o = open[i];
        const Rect r = rects[i];
        city.districts.push_back({o.node, o.parent, i ? city.districts[o.parent].level + 1 : 0,
                                  float(r.x0), float(r.z0), float(r.x1), float(r.z1)});

        items.clear();
        const Node& dir = tree[o.node];
        std::uint32_t next_open = o.first_open;
        for (std::uint32_t k = 0; k < dir.child_count; ++k) {
            const NodeId id = dir.first_child + k;
            const Node& n = tree[id];
            if (n.scanned_size < threshold) continue;
            if (n.directory) {
                items.push_back({open[next_open].weight, id, next_open, false});
                ++next_open;
            } else {
                items.push_back({weight_of(n.scanned_size), id, kNoOpen, false});
            }
        }
        if (o.small_size > 0) {
            // Единственный мелкий файл показываем сам по себе, а не «ещё 1 файл».
            const bool one = o.small_items == 1 && !tree[o.last_small].directory;
            items.push_back({weight_of(o.small_size), one ? o.last_small : o.node, kNoOpen, !one});
        }
        if (items.empty()) continue;
        // Порядок не зависит от того, в каком порядке потоки прочитали папки.
        std::sort(items.begin(), items.end(), [&](const Item& a, const Item& b) {
            if (a.weight != b.weight) return a.weight > b.weight;
            if (a.group != b.group) return b.group;
            return tree.name(a.node) < tree.name(b.node);
        });

        widen_tail(items);

        // Чем глубже район, тем уже улицы: сколько бы ни было вложений, дороги не
        // съедают всё место.
        const double street = 0.02 * std::pow(0.85, city.districts.back().level);
        squarify(items, rest, inset(r, street, options.city_side * 0.004), [&](const Item& it, Rect cell) {
            if (it.open != kNoOpen) {
                rects[it.open] = cell;
                return;
            }
            const Node& n = tree[it.node];
            Building b;
            b.node = it.node;
            b.district = i;
            b.group = it.group;
            b.type = n.type;
            b.mtime = n.mtime;
            b.size = n.size;
            b.file_count = n.file_count;
            if (it.group) { // то, что сейчас осталось от мелких файлов этой папки
                b.size = 0;
                b.file_count = 0;
                b.mtime = 0;
                for (std::uint32_t k = 0; k < dir.child_count; ++k) {
                    const Node& c = tree[dir.first_child + k];
                    if (c.scanned_size >= threshold) continue;
                    b.size += c.size;
                    b.file_count += c.file_count;
                    b.mtime = std::max(b.mtime, c.mtime);
                }
            }
            if (b.size == 0) return; // удалён: участок пустует
            // Дом близок к кубу: на длинном или слишком просторном участке он не
            // растягивается, а стоит посередине. Основание от удалений не меняется.
            const Rect base = inset(cell, 0.06, options.city_side * 0.002);
            const double scanned = double(it.group ? o.small_size : n.scanned_size);
            const double longest = 1.5 * std::cbrt(scanned * city.volume_per_byte / options.height_scale);
            const double width = std::min(base.width(), longest);
            const double depth = std::min(base.depth(), longest);
            b.x = float((base.x0 + base.x1) / 2);
            b.z = float((base.z0 + base.z1) / 2);
            b.width = float(width);
            b.depth = float(depth);
            b.height = float(double(b.size) * city.volume_per_byte / (width * depth));
            city.buildings.push_back(b);
        });
    }
    return city;
}

} // namespace diskcity
