// Что из города попадает в кадр: районы за краем экрана пропускаются, а район,
// где даже самое большое здание меньше полутора пикселей, рисуется одним блоком.
#pragma once

#include <diskcity/box.hpp>
#include <diskcity/camera.hpp>

namespace diskcity {

inline constexpr float kMergePixels = 1.5f;

// Номера коробок для рисования. out очищается, память используется повторно.
void select_visible(const std::vector<Cluster>& clusters, const Camera& camera, float width_px,
                    float height_px, std::vector<std::uint32_t>& out);

} // namespace diskcity
