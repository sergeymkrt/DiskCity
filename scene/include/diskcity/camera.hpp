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
    float bound = 1e9f; // дальше этого от центра сдвиг не уводит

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

    // Пересечение с горизонтальной плоскостью y = height (по умолчанию земля).
    // Пусто, если луч уходит в небо или попадает так далеко, что управлять по
    // нему бессмысленно.
    [[nodiscard]] std::optional<Vec3> ground_at(float px, float py, float w, float h,
                                                float height = 0) const {
        const Ray q = ray(px, py, w, h);
        if (q.dir.y > -1e-4f) return std::nullopt;
        const float t = (height - q.origin.y) / q.dir.y;
        if (t <= 0 || t > distance * 12.0f) return std::nullopt;
        return q.origin + q.dir * t;
    }

    void rotate(float dx_px, float dy_px) {
        yaw -= dx_px * 0.006f;
        pitch = std::clamp(pitch + dy_px * 0.005f, kMinPitch, kMaxPitch);
    }

    // Точка, за которую схватились (её высота height), остаётся под курсором.
    // Если курсор в небе, сдвигаем примерно на столько же пикселей.
    void pan(float x0, float y0, float x1, float y1, float w, float h, float height = 0) {
        const auto a = ground_at(x0, y0, w, h, height);
        const auto b = ground_at(x1, y1, w, h, height);
        Vec3 move;
        if (a && b) {
            move = *a - *b;
        } else {
            const float unit = 2.0f * std::tan(fov_y * 0.5f) * distance / h;
            move = along((x0 - x1) * unit, (y1 - y0) * unit);
        }
        shift(move);
    }

    // Сдвиг по земле относительно взгляда: вправо и вперёд.
    void walk(float right, float forward) { shift(along(right, forward)); }

    [[nodiscard]] Vec3 along(float right, float forward) const {
        return basis().right * right + Vec3{-std::sin(yaw), 0, -std::cos(yaw)} * forward;
    }
    void shift(Vec3 move) {
        target.x = std::clamp(target.x + move.x, -bound, bound);
        target.z = std::clamp(target.z + move.z, -bound, bound);
    }

    // Зум к точке pivot (крыша, стена или земля под курсором): глаз едет по
    // прямой к ней, поэтому она не сдвигается на экране. Взгляд не поворачивается,
    // а target снова оказывается на земле в центре окна.
    void zoom_to(float factor, Vec3 pivot) {
        const Vec3 from = eye();
        const Vec3 f = basis().forward;
        const float reach = std::sqrt(dot(from - pivot, from - pivot));
        if (reach < 1e-4f) return;
        float k = factor;
        if (k < 1) k = std::min(1.0f, std::max(k, min_distance / reach));
        // Расстояние до земли по центру окна линейно зависит от высоты глаза.
        const float limit = max_distance * -f.y;
        if (k > 1) k = std::max(1.0f, std::min(k, 1 + (limit - from.y) / std::max(from.y - pivot.y, 1e-3f)));
        const Vec3 to = pivot + (from - pivot) * k;
        if (to.y <= 0) return;
        distance = to.y / -f.y;
        target = to + f * distance;
        target.y = 0;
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

// Полёт к объекту: камера приподнимается, проносится над городом и опускается.
// Путь по ван Вейку и Нёю: скорость картинки на экране постоянна.
class Flight {
public:
    void start(const Camera& from, const Camera& to) {
        from_ = from;
        to_ = to;
        // Крутимся в ближнюю сторону.
        const float turn = std::remainder(to.yaw - from.yaw, 2 * Camera::kPi);
        to_.yaw = from.yaw + turn;
        const double dx = to.target.x - from.target.x, dz = to.target.z - from.target.z;
        w0_ = from.distance;
        const double w1 = to.distance;
        path_ = std::sqrt(dx * dx + dz * dz);
        if (path_ < 1e-3 * std::min(w0_, w1)) {
            path_ = 0;
            length_ = std::fabs(std::log(w1 / w0_)) / kRho;
        } else {
            const double r2 = kRho * kRho, d = w1 * w1 - w0_ * w0_, e = r2 * r2 * path_ * path_;
            r0_ = -std::asinh((d + e) / (2 * w0_ * r2 * path_));
            const double r1 = -std::asinh((d - e) / (2 * w1 * r2 * path_));
            length_ = (r1 - r0_) / kRho;
        }
        duration_ = std::clamp(0.4 + 0.3 * length_, 0.5, 2.0);
        time_ = 0;
        active_ = true;
    }
    void stop() { active_ = false; }
    [[nodiscard]] bool active() const { return active_; }

    Camera advance(double dt) {
        time_ += dt;
        if (time_ >= duration_) {
            active_ = false;
            return to_;
        }
        const double t = time_ / duration_, a = t * t * t * (t * (t * 6 - 15) + 10);
        const double s = a * length_;
        double share = 0, w = 0; // пройденная доля пути и расстояние
        if (path_ == 0) {
            w = w0_ * std::exp((to_.distance > w0_ ? 1 : -1) * kRho * s);
        } else {
            const double r = kRho * s + r0_;
            share = w0_ / (kRho * kRho) * (std::cosh(r0_) * std::tanh(r) - std::sinh(r0_)) / path_;
            w = w0_ * std::cosh(r0_) / std::cosh(r);
        }
        Camera c = to_;
        const Vec3 way = to_.target - from_.target;
        c.target = from_.target + way * float(path_ == 0 ? a : share);
        c.distance = float(w);
        c.yaw = from_.yaw + (to_.yaw - from_.yaw) * float(a);
        c.pitch = from_.pitch + (to_.pitch - from_.pitch) * float(a);
        return c;
    }

private:
    static constexpr double kRho = 1.4;
    Camera from_, to_;
    double w0_ = 1, r0_ = 0, path_ = 0, length_ = 0, duration_ = 1, time_ = 0;
    bool active_ = false;
};

} // namespace diskcity
