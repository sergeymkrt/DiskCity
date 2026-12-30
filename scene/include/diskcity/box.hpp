// Что рисует рендер: коробки и районы. Без BambouI и без GPU.
#pragma once

#include <cstdint>
#include <vector>

namespace diskcity {

inline constexpr std::uint32_t kNoBox = 0xffffffffu;
inline constexpr std::uint32_t kSlab = 1; // Box::look: плита района

// Здание или плита района, 32 байта. Совпадает со struct Box в шейдере.
struct Box {
    float x = 0, z = 0;          // центр основания
    float width = 1, depth = 1;  // по x и по z
    float height = 1, base = 0;  // высота и отметка основания
    std::uint32_t color = 0xffffffff; // 0xAABBGGRR, в AA свежесть файла
    std::uint32_t look = 0;           // kSlab и с восьмого бита случайное число
};
static_assert(sizeof(Box) == 32);

// Район вместе со всем, что внутри. Районы лежат в порядке обхода в глубину,
// поэтому весь район можно пропустить одним переходом на next.
struct Cluster {
    float x0 = 0, z0 = 0, x1 = 0, z1 = 0, base = 0, top = 0;
    float detail = 0;             // самая большая сторона здания внутри
    std::uint32_t first_box = 0;  // плита района, за ней его собственные здания
    std::uint32_t box_count = 0;
    std::uint32_t next = 0;       // первый район за пределами этого
    std::uint32_t merged = kNoBox; // коробка, которая заменяет район издали
};

} // namespace diskcity
