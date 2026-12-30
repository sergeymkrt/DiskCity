// Что находится под курсором: луч по коробкам города через дерево объёмов (BVH).
#pragma once

#include <diskcity/box.hpp>
#include <diskcity/camera.hpp>

#include <span>

namespace diskcity {

class PickIndex {
public:
    struct Hit {
        std::uint32_t box = kNoBox;
        float distance = 0;
        Vec3 point;
    };
    PickIndex() = default;
    explicit PickIndex(std::span<const Box> boxes);
    // Ближайшая коробка на луче.
    [[nodiscard]] std::optional<Hit> hit(const Ray& ray) const;

private:
    struct Bounds {
        float lo[3], hi[3];
    };
    struct Item {
        Bounds bounds;
        std::uint32_t box;
    };
    struct Node {
        Bounds bounds;
        std::uint32_t first = 0; // лист: первая коробка; узел: правый ребёнок
        std::uint32_t count = 0; // 0 у узла, левый ребёнок идёт сразу за ним
    };
    std::uint32_t build(std::uint32_t from, std::uint32_t to);

    std::vector<Item> items_;
    std::vector<Node> nodes_;
};

} // namespace diskcity
