// Орбитальная камера города. Чистая математика: без BambouI и без GPU.
#pragma once

#include <algorithm>
#include <cmath>
#include <optional>

namespace diskcity {

struct Vec3 {
    float x = 0, y = 0, z = 0;
    Vec3 operator+(Vec3 o) const { return {x + o.x, y + o.y, z + o.z}; }
    Vec3 operator-(Vec3 o) const { return {x - o.x, y - o.y, z - o.z}; }
    Vec3 operator*(float s) const { return {x * s, y * s, z * s}; }
};
inline float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 cross(Vec3 a, Vec3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline Vec3 normalize(Vec3 v) {
    const float len = std::sqrt(dot(v, v));
    return len > 1e-9f ? v * (1.0f / len) : Vec3{};
}

struct Ray {
    Vec3 origin, dir;
};

// Матрица по столбцам, как ждёт WGSL: m[столбец * 4 + строка].
struct Mat4 {
    float m[16]{};
};
inline Mat4 operator*(const Mat4& a, const Mat4& b) {
    Mat4 r;
    for (int c = 0; c < 4; ++c)
        for (int row = 0; row < 4; ++row)
            for (int k = 0; k < 4; ++k) r.m[c * 4 + row] += a.m[k * 4 + row] * b.m[c * 4 + k];
    return r;
}

struct Camera {
    static constexpr float kPi = 3.14159265f;
    static constexpr float kMinPitch = 0.12f;
    static constexpr float kMaxPitch = 1.53f;

    Vec3 target{0, 0, 0}; // точка на земле, вокруг которой вращаемся
    float yaw = 0.7f;     // радианы
    float pitch = 0.6f;   // радианы над горизонтом
    float distance = 400.0f;
    float fov_y = 0.785398f; // 45 градусов
    float min_distance = 3.0f;
    float max_distance = 20000.0f;

    [[nodiscard]] Vec3 eye() const {
        const float cp = std::cos(pitch);
        return target + Vec3{std::sin(yaw) * cp, std::sin(pitch), std::cos(yaw) * cp} * distance;
    }

    struct Basis {
        Vec3 right, up, forward;
    };
    [[nodiscard]] Basis basis() const {
        const Vec3 f = normalize(target - eye());
        const Vec3 r = normalize(cross(f, Vec3{0, 1, 0}));
        return {r, cross(r, f), f};
    }

    // Глубина 0..1, как в WebGPU.
    [[nodiscard]] Mat4 view_projection(float aspect) const {
        const auto [r, u, f] = basis();
        const Vec3 e = eye();
        Mat4 v;
        v.m[0] = r.x; v.m[4] = r.y; v.m[8] = r.z;   v.m[12] = -dot(r, e);
        v.m[1] = u.x; v.m[5] = u.y; v.m[9] = u.z;   v.m[13] = -dot(u, e);
        v.m[2] = -f.x; v.m[6] = -f.y; v.m[10] = -f.z; v.m[14] = dot(f, e);
        v.m[15] = 1;
        const float zn = std::max(0.05f, distance * 0.01f);
        const float zf = distance * 20.0f + 8000.0f;
        const float t = 1.0f / std::tan(fov_y * 0.5f);
        Mat4 p;
        p.m[0] = t / aspect;
        p.m[5] = t;
        p.m[10] = zf / (zn - zf);
        p.m[11] = -1;
        p.m[14] = zn * zf / (zn - zf);
        return p * v;
    }

    // Луч через точку окна (логические пиксели, начало в левом верхнем углу).
    [[nodiscard]] Ray ray(float px, float py, float w, float h) const {
        const auto [r, u, f] = basis();
        const float t = std::tan(fov_y * 0.5f);
        const float nx = (2.0f * px / w - 1.0f) * t * (w / h);
        const float ny = (1.0f - 2.0f * py / h) * t;
        return {eye(), normalize(f + r * nx + u * ny)};
    }

    // Пересечение с землёй (y = 0). Пусто, если луч уходит в небо или
    // попадает так далеко, что управлять по нему бессмысленно.
    [[nodiscard]] std::optional<Vec3> ground_at(float px, float py, float w, float h) const {
        const Ray q = ray(px, py, w, h);
        if (q.dir.y > -1e-4f) return std::nullopt;
        const float t = -q.origin.y / q.dir.y;
        if (t > distance * 12.0f) return std::nullopt;
        return q.origin + q.dir * t;
    }

    void rotate(float dx_px, float dy_px) {
        yaw -= dx_px * 0.006f;
        pitch = std::clamp(pitch + dy_px * 0.005f, kMinPitch, kMaxPitch);
    }

    // Земля «приклеена» к курсору: точка под ним остаётся под ним.
    void pan(float x0, float y0, float x1, float y1, float w, float h) {
        const auto a = ground_at(x0, y0, w, h);
        const auto b = ground_at(x1, y1, w, h);
        if (!a || !b) return;
        target.x += a->x - b->x;
        target.z += a->z - b->z;
    }

    // Зум к курсору: гомотетия с центром в точке земли под курсором, поэтому
    // эта точка не сдвигается на экране.
    void zoom_at(float factor, float px, float py, float w, float h) {
        const float next = std::clamp(distance * factor, min_distance, max_distance);
        const float k = next / distance;
        const Vec3 pivot = ground_at(px, py, w, h).value_or(target);
        target = pivot + (target - pivot) * k;
        distance = next;
    }

    // Плавно приближает камеру к goal. target и distance идут с одним
    // коэффициентом, иначе при зуме точка под курсором поплывёт.
    // Возвращает true, пока движение не закончено.
    bool approach(const Camera& goal, float dt) {
        const float a = 1.0f - std::exp(-dt * 16.0f);
        target = target + (goal.target - target) * a;
        distance += (goal.distance - distance) * a;
        yaw += (goal.yaw - yaw) * a;
        pitch += (goal.pitch - pitch) * a;
        const Vec3 d = goal.target - target;
        const float eps = goal.distance * 2e-4f;
        if (dot(d, d) < eps * eps && std::fabs(goal.distance - distance) < eps &&
            std::fabs(goal.yaw - yaw) < 2e-4f && std::fabs(goal.pitch - pitch) < 2e-4f) {
            *this = goal;
            return false;
        }
        return true;
    }
};

} // namespace diskcity
