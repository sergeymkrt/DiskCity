#include <diskcity/lod.hpp>

namespace diskcity {

void select_visible(const std::vector<Cluster>& clusters, const Camera& camera, float width_px,
                    float height_px, std::vector<std::uint32_t>& out) {
    out.clear();
    const Mat4 m = camera.view_projection(width_px / height_px);
    const Vec3 eye = camera.eye();
    const float focal = height_px * 0.5f / std::tan(camera.fov_y * 0.5f);

    struct Plane { float x, y, z, w; };
    Plane sides[4]; // левая, правая, нижняя, верхняя
    for (int i = 0; i < 4; ++i) {
        const int row = i / 2;
        const float s = i % 2 ? -1.0f : 1.0f;
        sides[i] = {m.m[3] + s * m.m[row], m.m[7] + s * m.m[4 + row], m.m[11] + s * m.m[8 + row],
                    m.m[15] + s * m.m[12 + row]};
    }

    for (std::uint32_t i = 0; i < clusters.size();) {
        const Cluster& c = clusters[i];
        bool outside = false;
        for (const Plane& p : sides) {
            const float x = p.x > 0 ? c.x1 : c.x0, y = p.y > 0 ? c.top : c.base,
                        z = p.z > 0 ? c.z1 : c.z0;
            outside |= p.x * x + p.y * y + p.z * z + p.w < 0;
        }
        if (outside) {
            i = c.next;
            continue;
        }
        const Vec3 gap{std::max({c.x0 - eye.x, eye.x - c.x1, 0.0f}),
                       std::max({c.base - eye.y, eye.y - c.top, 0.0f}),
                       std::max({c.z0 - eye.z, eye.z - c.z1, 0.0f})};
        const float limit = c.detail * focal / kMergePixels;
        if (c.merged != kNoBox && dot(gap, gap) > limit * limit) {
            out.push_back(c.merged);
            i = c.next;
            continue;
        }
        for (std::uint32_t b = 0; b < c.box_count; ++b) out.push_back(c.first_box + b);
        ++i;
    }
}

} // namespace diskcity
