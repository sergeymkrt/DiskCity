#include <diskcity/pick.hpp>

#include <limits>

namespace diskcity {
namespace {

constexpr float kFar = std::numeric_limits<float>::max();
constexpr std::uint32_t kLeaf = 4;

// Где луч входит в коробку; kFar, если проходит мимо или дальше best.
// Сравнения записаны так, чтобы NaN (луч лежит ровно в плоскости грани) их не менял.
template <class Bounds>
float enter(const Bounds& b, const float origin[3], const float inverse[3], float best) {
    float near = 0, far = best;
    for (int i = 0; i < 3; ++i) {
        float a = (b.lo[i] - origin[i]) * inverse[i], c = (b.hi[i] - origin[i]) * inverse[i];
        if (a > c) std::swap(a, c);
        if (a > near) near = a;
        if (c < far) far = c;
    }
    return near <= far ? near : kFar;
}

} // namespace

PickIndex::PickIndex(std::span<const Box> boxes) {
    items_.reserve(boxes.size());
    for (std::uint32_t i = 0; i < boxes.size(); ++i) {
        const Box& b = boxes[i];
        items_.push_back({{{b.x - b.width / 2, b.base, b.z - b.depth / 2},
                           {b.x + b.width / 2, b.base + b.height, b.z + b.depth / 2}},
                          i});
    }
    if (items_.empty()) return;
    nodes_.reserve(items_.size());
    build(0, std::uint32_t(items_.size()));
}

std::uint32_t PickIndex::build(std::uint32_t from, std::uint32_t to) {
    const auto id = std::uint32_t(nodes_.size());
    Node node{items_[from].bounds, from, to - from};
    float lo[3], hi[3]; // границы центров
    for (int k = 0; k < 3; ++k) lo[k] = kFar, hi[k] = -kFar;
    for (std::uint32_t i = from; i < to; ++i) {
        const Bounds& b = items_[i].bounds;
        for (int k = 0; k < 3; ++k) {
            node.bounds.lo[k] = std::min(node.bounds.lo[k], b.lo[k]);
            node.bounds.hi[k] = std::max(node.bounds.hi[k], b.hi[k]);
            const float c = b.lo[k] + b.hi[k];
            lo[k] = std::min(lo[k], c);
            hi[k] = std::max(hi[k], c);
        }
    }
    nodes_.push_back(node);
    if (to - from <= kLeaf) return id;

    int axis = 0;
    for (int k = 1; k < 3; ++k)
        if (hi[k] - lo[k] > hi[axis] - lo[axis]) axis = k;
    const std::uint32_t mid = from + (to - from) / 2;
    std::nth_element(items_.begin() + from, items_.begin() + mid, items_.begin() + to,
                     [axis](const Item& a, const Item& b) {
                         return a.bounds.lo[axis] + a.bounds.hi[axis] <
                                b.bounds.lo[axis] + b.bounds.hi[axis];
                     });
    build(from, mid);
    const std::uint32_t right = build(mid, to);
    nodes_[id].first = right;
    nodes_[id].count = 0;
    return id;
}

std::optional<PickIndex::Hit> PickIndex::hit(const Ray& ray) const {
    if (nodes_.empty()) return std::nullopt;
    const float origin[3] = {ray.origin.x, ray.origin.y, ray.origin.z};
    const float inverse[3] = {1 / ray.dir.x, 1 / ray.dir.y, 1 / ray.dir.z};
    float best = kFar;
    std::uint32_t found = kNoBox;
    std::uint32_t stack[64]; // делим пополам, поэтому глубина не больше 32
    int top = 0;
    stack[top++] = 0;
    while (top > 0) {
        const std::uint32_t id = stack[--top];
        const Node& n = nodes_[id];
        if (enter(n.bounds, origin, inverse, best) == kFar) continue;
        if (n.count == 0) {
            const float left = enter(nodes_[id + 1].bounds, origin, inverse, best);
            const float right = enter(nodes_[n.first].bounds, origin, inverse, best);
            // Ближнего ребёнка смотрим первым: он чаще сразу закрывает дальнего.
            const bool left_first = left <= right;
            if (std::max(left, right) != kFar) stack[top++] = left_first ? n.first : id + 1;
            if (std::min(left, right) != kFar) stack[top++] = left_first ? id + 1 : n.first;
            continue;
        }
        for (std::uint32_t i = n.first; i < n.first + n.count; ++i) {
            const float t = enter(items_[i].bounds, origin, inverse, best);
            if (t < best) best = t, found = items_[i].box;
        }
    }
    if (found == kNoBox) return std::nullopt;
    return Hit{found, best, ray.origin + ray.dir * best};
}

} // namespace diskcity
